// Candle: a wax column with a teardrop flame on a wick that sways like a real
// one - stretches when the air is still, bends and gutters in a draught - and
// lights the room around it. «Задуть» blows it out: a wisp of smoke from the
// glowing wick, then it lights again.
//
// The flame is drawn, not simulated: its axis bends with a damped spring (the
// wick), its width follows a teardrop profile, and the colour runs from a blue
// cup at the base through a white-yellow core to an orange skin and a red tip.
// Own implementation.
//
// On the cylinder the candle stands on the front; its light on the wall goes
// the short way round the lamp, so the back is an even, faint glow with no
// joint.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Fixed.h"
#include "core/Flash.h"
#include "core/Noise.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    // Half-width of the flame along its height, 0 (base) .. 16 (tip), in 1/255
    // of the widest point. Rounded at the base, widest at a third, a long
    // taper to the point - the shape of a candle flame in still air.
    const uint8_t kTeardrop[17] CORE_PROGMEM = {90, 165, 220, 250, 255, 248, 232, 210, 184,
                                                156, 128, 100, 74, 50, 30, 12, 0};

    // Flame colour by "coolness": 0 is the hottest core, 255 the edge of the
    // tip. Five stops per flame, three flames (Select order).
    constexpr uint8_t kStops = 5;
    const uint8_t kStopAt[kStops] CORE_PROGMEM = {0, 80, 150, 210, 255};
    const uint8_t kFlameRgb[3][kStops][3] CORE_PROGMEM = {
        {{255, 225, 150}, {255, 185, 60}, {255, 125, 14}, {225, 58, 0}, {110, 14, 0}},  // Свеча
        {{255, 205, 120}, {255, 150, 30}, {240, 80, 0}, {190, 30, 0}, {80, 5, 0}},      // Тёплая
        {{190, 230, 255}, {60, 130, 255}, {20, 50, 230}, {40, 10, 160}, {20, 0, 60}},   // Спиртовка
    };
    // The cup at the base of the flame, per flame. A true candle's is blue, but
    // between amber and wax that blurs into a lilac stripe: only a hint of it.
    const uint8_t kCupRgb[3][3] CORE_PROGMEM = {{120, 60, 90}, {110, 40, 40}, {0, 30, 255}};

    constexpr uint8_t kWaxTop = 4;   // wax occupies rows 0..4
    constexpr uint8_t kWaxLeft = 6;  // and columns 6..9
    constexpr uint8_t kWaxRight = 9;
    constexpr core::Q8 kCx = core::q8(7.5);
    constexpr core::Q8 kBase = core::q8(5.2); // bottom of the flame, just above the wick
    constexpr core::Q8 kHalfWidth = core::q8(1.8);

    // Blowing out, in ms from the press: the flame is knocked over and
    // shrinks, the wick smokes, then it lights again and grows back.
    constexpr uint16_t kGoneMs = 300;
    constexpr uint16_t kRelightMs = 4300;
    constexpr uint16_t kBackMs = 5300;
    constexpr uint16_t kIdle = 0xFFFF;

    struct CandleFlame final : core::Effect
    {
        PARAM(draft, "Сквозняк", 1, 100, 30);
        PARAM(height, "Высота", 1, 100, 50);
        PARAM(flame, "Пламя", core::Select{FSTR("Свеча;Тёплая;Спиртовка"), 0});
        PARAM(ambient, "Свет в комнату", core::Switch{true});
        PARAM(blow, "Задуть", core::Button{});

        void begin(core::Frame& f) override
        {
            f.clear();
            sway_ = 0;
            vel_ = 0;
            blowMs_ = kIdle;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (dtMs > 60) dtMs = 60; // a stall must not kick the spring
            const float dt = float(dtMs) * 0.001f;
            configure();
            if (blow.pressed() && blowMs_ == kIdle)
            {
                blowMs_ = 0;
                vel_ += 25.0f; // the breath knocks the flame over
            }
            if (blowMs_ != kIdle)
                blowMs_ = uint32_t(blowMs_) + dtMs >= kBackMs ? kIdle : uint16_t(blowMs_ + dtMs);
            const uint8_t alive = life();

            // Turbulence: a slow noise always pushes the flame a little, and
            // gusts arrive at random (Poisson) - the rate and the strength both
            // grow with "Сквозняк". At 1 the air is still and only the noise's
            // faint breath remains. The air itself comes and goes: half a
            // minute the flame stands almost straight, then it is restless.
            const float mood = 0.3f + float(air_.advance(dtMs, 60)) / 65536.0f; // 0.3 .. 1.3
            clock_ += uint32_t(dtMs) * 4; // a noise cell a second: the pace of air
            const uint16_t tc = uint16_t(clock_ >> 4);
            const float turb = float(int16_t(core::noise8(tc, 1000)) - 128) / 128.0f;
            float force = turb * amp_ * mood * 110.0f;
            if (float(random16()) < gustRate_ * mood * dt * 65535.0f)
                vel_ += (float(random8()) - 127.5f) / 127.5f * amp_ * 10.0f;

            // The wick is a damped spring: ~1 Hz, under half of critical damping,
            // so a gust swings the flame over and it settles with one wobble.
            constexpr float kStiff = 40.0f;
            constexpr float kDamp = 5.0f;
            force += -kStiff * sway_ - kDamp * vel_;
            vel_ += force * dt;
            sway_ += vel_ * dt;
            // At the stop the wick stops too: otherwise the speed keeps
            // growing against it and the flame stays pinned.
            if (sway_ > 3.5f || sway_ < -3.5f)
            {
                sway_ = sway_ > 0 ? 3.5f : -3.5f;
                vel_ = 0;
            }

            // Height breathes with a faster noise and shrinks when the flame is
            // bent over, as a guttering flame does; brightness follows.
            const uint8_t breath = core::noise8(uint16_t((clock_ >> 5) * 5), 5000);
            const float bend = sway_ < 0 ? -sway_ : sway_;
            float hpx = h0_ + (float(breath) - 128.0f) / 128.0f * (0.4f + amp_ * 0.35f) - bend * 0.45f;
            if (hpx < 3.0f) hpx = 3.0f;
            hpx = hpx * float(alive) / 255.0f;
            const auto energy = uint8_t(215 + (breath >> 3) - uint8_t(bend * 12.0f));
            // The room follows the flame; the wax keeps a little light from
            // the glowing wick while the candle is out.
            const uint8_t lit = scale8(energy, alive);

            const auto sQ8 = core::Q8(sway_ * 256.0f);
            const auto hQ8 = core::Q8(hpx * 256.0f);

            room(f, sQ8, hQ8, lit);
            wax(f, uint8_t(lit > 60 ? lit : 60));
            wick(f, alive);
            if (hQ8 > core::q8(0.5)) drawFlame(f, sQ8, hQ8, energy, alive);
            if (blowMs_ != kIdle && blowMs_ >= kGoneMs / 2 && blowMs_ < kRelightMs) smoke(f);
        }

    private:
        void configure()
        {
            const int16_t d = draft;
            const int16_t h = height;
            if (d == draftSeen_ && h == heightSeen_) return;
            draftSeen_ = d;
            heightSeen_ = h;
            gustRate_ = core::sliderMapF(d, 0.03f, 2.0f);    // gusts a second
            amp_ = 0.12f + 2.88f * float(d - 1) / 99.0f;      // px of sway they cause
            // Flame height, px. Taller than 9 the flame slims to a stick.
            h0_ = 5.5f + 3.5f * float(h - 1) / 99.0f;
        }

        // How much flame there is, 0..255, through a blow-out.
        uint8_t life() const
        {
            if (blowMs_ == kIdle) return 255;
            if (blowMs_ < kGoneMs) return uint8_t(255 - uint32_t(blowMs_) * 255 / kGoneMs);
            if (blowMs_ < kRelightMs) return 0;
            // Relit: it catches small and grows, an ease-in.
            const auto t = uint8_t((uint32_t(blowMs_ - kRelightMs) * 255) / (kBackMs - kRelightMs));
            return uint8_t(40 + scale8(scale8(t, t), 215));
        }

        // The wick: a black stub in the flame's cup, an ember after a blow-out
        // that cools while the smoke rises.
        void wick(core::Frame& f, uint8_t alive)
        {
            CRGB c = core::rgb(12, 6, 3);
            if (blowMs_ != kIdle && blowMs_ < kRelightMs)
            {
                const uint16_t t = blowMs_ < kGoneMs ? 0 : uint16_t(blowMs_ - kGoneMs);
                const auto glow = uint8_t(t >= 3000 ? 30 : 200 - (t * 170) / 3000);
                c = CRGB(glow, uint8_t(glow / 5), 0);
            }
            // Half covered by the cup while it burns, bare when it is out.
            CRGB& px = f.at(7, kWaxTop + 1);
            px = blend(px, c, uint8_t(255 - scale8(alive, 120)));
            CRGB& px2 = f.at(8, kWaxTop + 1);
            px2 = blend(px2, c, uint8_t(160 - scale8(alive, 100)));
        }

        // A thin wisp of smoke from the wick: a line of dots, each left by the
        // wick at an earlier moment and risen since, swaying on a noise
        // curve. It thins as the wick cools.
        void smoke(core::Frame& f) const
        {
            const uint16_t out = uint16_t(blowMs_ - kGoneMs / 2);
            for (uint8_t k = 0; k < 24; ++k)
            {
                const int32_t age = int32_t(out) - int32_t(k) * 100; // ms since this dot left the wick
                if (age < 0 || age > 2400) continue;
                const int32_t born = int32_t(out) - age;           // when it left
                const auto y = core::Q8(core::q8(kWaxTop + 1) + (age * 256 * 4) / 1000); // 4 px/s
                const int32_t sw = int32_t(core::noise8(uint16_t(y >> 1), uint16_t(clock_ >> 5))) - 128;
                const auto x = core::Q8(kCx + ((sw * (age + 200)) >> 8));
                // Older dots and later wisps are fainter.
                const int32_t fade = (2400 - age) * (4000 - (born > 4000 ? 4000 : born)) / 4000;
                const auto v = uint8_t((fade * 90) / 2400);
                core::pointWu(f, x, y, CRGB(v, v, uint8_t(v + (v >> 3))), core::Blend::Max);
            }
        }

        // The light the candle throws on the wall: a faint warm halo around the
        // flame that flickers with it. In a dark room this is most of what
        // makes it read as a candle rather than a picture of one.
        void room(core::Frame& f, core::Q8 s, core::Q8 h, uint8_t energy)
        {
            if (!ambient.on())
            {
                f.clear();
                return;
            }
            // The halo takes the colour of the flame's body: amber for a
            // candle, blue for a spirit burner.
            const uint8_t kind = uint8_t(flame) < 3 ? uint8_t(flame) : 0;
            const CRGB tint(CORE_READ_BYTE(&kFlameRgb[kind][2][0]), CORE_READ_BYTE(&kFlameRgb[kind][2][1]),
                            CORE_READ_BYTE(&kFlameRgb[kind][2][2]));
            const int32_t gx = kCx + s / 2;
            const int32_t gy = kBase + h * 2 / 5;
            const uint8_t peak = scale8(60, energy);
            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    // 1 / (1 + d^2 / r^2) with r = 4 px: a soft lamp-like falloff.
                    const int32_t dx = core::dxWrapQ8(core::q8(x) - gx) >> 4; // 1/16 px
                    const int32_t dy = (core::q8(y) - gy) >> 4;
                    const uint32_t d2 = uint32_t(dx * dx + dy * dy); // 1/256 px^2
                    constexpr uint32_t kR2 = 16u * 256u;
                    const auto g = uint8_t((uint32_t(peak) * kR2) / (kR2 + d2));
                    f.at(x, y) = CRGB(tint).nscale8(g);
                }
        }

        // Ivory wax, lit from above: brighter towards the top, and an amber
        // pool of molten wax around the wick.
        void wax(core::Frame& f, uint8_t energy)
        {
            for (uint8_t y = 0; y <= kWaxTop; ++y)
                for (uint8_t x = kWaxLeft; x <= kWaxRight; ++x)
                {
                    uint8_t v = uint8_t(40 + y * 24);
                    // The side away from the flame's lean is a touch darker:
                    // the column reads as round.
                    if (x == kWaxLeft || x == kWaxRight) v = scale8(v, 200);
                    v = scale8(v, energy);
                    CRGB c = CRGB(255, 168, 84).nscale8(v); // on the strip anything whiter turns lilac
                    if (y == kWaxTop && x > kWaxLeft && x < kWaxRight) c = CRGB(255, 120, 20).nscale8(scale8(200, energy));
                    f.at(x, y) = c;
                }
        }

        void drawFlame(core::Frame& f, core::Q8 s, core::Q8 h, uint8_t energy, uint8_t alive)
        {
            const uint8_t kind = uint8_t(flame) < 3 ? uint8_t(flame) : 0;
            const CRGB cup(CORE_READ_BYTE(&kCupRgb[kind][0]), CORE_READ_BYTE(&kCupRgb[kind][1]),
                           CORE_READ_BYTE(&kCupRgb[kind][2]));
            const int32_t yTop = core::q8Floor(kBase + h) + 1;
            for (int32_t y = core::q8Floor(kBase); y <= yTop && y < f.height(); ++y)
            {
                // u: 0 at the base, 256 at the tip.
                const int32_t u = ((core::q8(int(y)) - kBase) * 256) / h;
                if (u < -40 || u > 256) continue;
                const int32_t uc = u < 0 ? 0 : u;
                // The axis bends quadratically: the base stays on the wick, the
                // tip goes where the air pushes it.
                const core::Q8 ax = kCx + core::Q8((int64_t(s) * uc * uc) >> 16);
                // Half-width from the teardrop table, interpolated.
                const uint8_t i = uint8_t(uc >> 4);
                const uint8_t fr = uint8_t((uc & 15) << 4);
                const uint8_t w0 = CORE_READ_BYTE(&kTeardrop[i]);
                const uint8_t w1 = CORE_READ_BYTE(&kTeardrop[i < 16 ? i + 1 : 16]);
                const int32_t prof = w0 + (((int32_t(w1) - w0) * fr) >> 8);
                // The flame gets slimmer as it stretches: same amount of wax
                // vapour spread over more height. Its full height sets that, so
                // a flame shrinking in a blow-out keeps its shape.
                const int32_t full = (h * 255) / alive;
                const core::Q8 w = core::Q8((int64_t(kHalfWidth) * prof * 7 * alive) / (int64_t(255) * 255 * (full >> 8 > 0 ? (full >> 8) : 1)));
                const core::Q8 wq = w < 64 ? 64 : w;

                for (int32_t x = core::q8Floor(ax - wq) - 1; x <= core::q8Floor(ax + wq) + 1; ++x)
                {
                    if (x < 0 || x >= f.width()) continue;
                    const core::Q8 dx = core::q8(int(x)) - ax;
                    const core::Q8 adx = dx < 0 ? -dx : dx;
                    // Coverage with a soft edge about a pixel wide.
                    int32_t cover = (wq - adx) + 128;
                    if (cover <= 0) continue;
                    if (cover > 256) cover = 256;
                    // Below the base the flame fades in over ~0.15 of its height.
                    if (u < 0) cover = cover * (40 + u) / 40;

                    // Coolness: rises up the flame and out to its edge.
                    int32_t cool = (uc * 3) / 4 + (adx * 110) / wq;
                    if (cool > 255) cool = 255;
                    CRGB c = colour(kind, uint8_t(cool));
                    // The blue cup: the lowest fifth of the flame, strongest at
                    // the sides, where the air feeds the flame.
                    if (uc < 48)
                    {
                        const auto blueness = uint8_t(((48 - uc) * 255 / 48) * (96 + (adx * 159) / wq) / 256);
                        c = blend(c, cup, blueness);
                    }
                    c.nscale8(energy);
                    CRGB& px = f.at(uint8_t(x), uint8_t(y));
                    px = blend(px, c, uint8_t(cover > 255 ? 255 : cover));
                }
            }
        }

        static CRGB colour(uint8_t kind, uint8_t t)
        {
            uint8_t i = 0;
            while (i + 2 < kStops && CORE_READ_BYTE(&kStopAt[i + 1]) < t) ++i;
            const uint8_t lo = CORE_READ_BYTE(&kStopAt[i]);
            const uint8_t hi = CORE_READ_BYTE(&kStopAt[i + 1]);
            const auto k = t >= hi ? uint8_t(255) : uint8_t(((t - lo) * 255) / (hi - lo));
            const CRGB a(CORE_READ_BYTE(&kFlameRgb[kind][i][0]), CORE_READ_BYTE(&kFlameRgb[kind][i][1]),
                         CORE_READ_BYTE(&kFlameRgb[kind][i][2]));
            const CRGB b(CORE_READ_BYTE(&kFlameRgb[kind][i + 1][0]), CORE_READ_BYTE(&kFlameRgb[kind][i + 1][1]),
                         CORE_READ_BYTE(&kFlameRgb[kind][i + 1][2]));
            return blend(a, b, k);
        }

        core::Drift air_;     // how restless the air is
        float sway_ = 0;      // tip offset, px
        float vel_ = 0;       // px/s
        float gustRate_ = 0;  // gusts a second
        float amp_ = 0;       // px
        float h0_ = 7;        // px
        uint32_t clock_ = 0;
        uint16_t blowMs_ = kIdle; // since «Задуть»; kIdle when burning
        int16_t draftSeen_ = -1;
        int16_t heightSeen_ = -1;
    };
}

// store: Восковая свеча, пламя которой тянется вверх и вздрагивает от сквозняка; её можно задуть, и после струйки дыма она загорится снова.
// store-version: 1
REGISTER_EFFECT(CandleFlame, "Свеча", Flame)
