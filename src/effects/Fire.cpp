// Fire: tongues of flame rising off a solid bed of embers, with sparks.
//
// The flame is not simulated, it is sampled: a 3D noise field scrolls upwards
// through the matrix, and every row subtracts a little more "heat" than the
// one below, so the noise survives as tall tongues at the bottom and only its
// peaks reach the top. Noise is continuous in space and time, so neighbouring
// columns belong to the same tongue and no slider position can make it blink.
// The lamp is a cylinder, so the noise is sampled on a ring (core::CylNoise):
// the flame burns all the way round with no joint and no "sides".
// Idea: Fire2021 by Stefan Petrick (noise minus a height gradient). Own code.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Flash.h"
#include "core/Noise.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMaxSparks = 8;
    constexpr int16_t kTrim = 24;

    // Flame colours, cold to hot: 5 stops at fixed heat values. Each is a
    // metal salt or a fuel the colour comes from, which is how people know
    // fire colours - softened: a pure hue running into white is a gas torch,
    // so the salts stay below full light and warm up towards the core.
    // Index 0 (Обычный) is rebuilt from the hue parameter.
    // The stops sit low, so most of the flame's body is past the red stop
    // and the yellow core reaches half way up. Tables indexed at run time go
    // to flash: a constexpr array would be copied into RAM.
    constexpr uint8_t kStops = 5;
    const uint8_t kStopAt[kStops] CORE_PROGMEM = {0, 40, 90, 150, 230};
    constexpr uint8_t kFlames = 7;
    const uint8_t kFlameRgb[kFlames][kStops][3] CORE_PROGMEM = {
        {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}},                         // Обычный
        {{0, 0, 0}, {70, 0, 6}, {170, 6, 22}, {215, 44, 30}, {235, 110, 60}},            // Литий
        {{0, 0, 0}, {0, 32, 22}, {4, 100, 66}, {44, 140, 70}, {150, 165, 70}},           // Медь
        {{0, 0, 0}, {30, 2, 56}, {88, 20, 130}, {165, 52, 120}, {230, 110, 90}},         // Калий
        {{0, 0, 0}, {2, 8, 60}, {10, 46, 150}, {56, 90, 160}, {220, 130, 70}},           // Спирт
        {{0, 0, 0}, {48, 0, 36}, {130, 8, 74}, {190, 44, 84}, {225, 105, 105}},          // Рубидий
        {{0, 0, 0}, {60, 0, 0}, {170, 10, 0}, {240, 70, 0}, {255, 160, 40}},             // Магма
    };

    struct Fire final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(cooling, "Остывание", 10, 100, 55);
        PARAM(spark, "Искры", 10, 200, 120);
        PARAM(hue, "Оттенок пламени", 0, 60, 10);
        PARAM(scale, "Масштаб", 1, 100, 40);
        PARAM(palette, "Палитра", core::Select{FSTR("Обычный;Литий;Медь;Калий;Спирт;Рубидий;Магма"), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t& h : heat_) h = 0;
            cu_ = uint32_t(random16()) << 8;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            // A stalled frame (a flash write, a WiFi reconnect) must not throw
            // the noise forward by a lattice cell: past ~3 frames the jump would
            // read as a cut, so the flame just runs a little late instead.
            if (dtMs > 50) dtMs = 50;
            configure();

            // Everything moves by time, not by call count: the lamp renders at a
            // fixed rate and a late frame simply covers more ground. Positions
            // are in noise units x256 so a slow flame still moves every frame.
            rise_ += uint32_t(risePerMs_) * dtMs;
            drift_ += uint32_t(risePerMs_ / 2) * dtMs;
            // On a ring there is no free noise axis left for time, so the
            // ring's centre wanders through the noise plane instead. Any
            // straight path would slide the tongues sideways on two sides of
            // the lamp for ever; turning the heading slowly makes that slide a
            // gentle wind that comes and goes.
            const auto heading = uint16_t(drift_ >> 4);
            const int32_t zStep = int32_t(risePerMs_ / 3) * dtMs;
            cu_ += uint32_t((zStep * core::icos16(heading)) >> 15);
            cv_ += uint32_t((zStep * core::isin16(heading)) >> 15);

            burn(f, dtMs);
            sparks(f, dtMs);
        }

    private:
        // Slider values are turned into rates only when they change: a few
        // float operations per frame would be cheap, but there is no reason to
        // pay for them, and the palette has to be rebuilt anyway.
        void configure()
        {
            const int16_t s = speed;
            const int16_t c = cooling;
            const int16_t k = scale;
            const int16_t h = hue;
            const int16_t p = palette;
            if (s == speedSeen_ && c == coolingSeen_ && k == scaleSeen_ && h == hueSeen_ && p == paletteSeen_) return;
            speedSeen_ = s;
            coolingSeen_ = c;
            scaleSeen_ = k;
            hueSeen_ = h;
            paletteSeen_ = p;

            // Noise units per pixel: 256 is one lattice cell of inoise8, so 90
            // puts a tongue every ~3 px and 30 one every ~8 px.
            // Rise speed is set in pixels a second and converted to noise
            // units, so the scale does not change it: 1 is a lazy hearth, 100
            // a roaring one at 1 px a frame, which still reads as rising
            // tongues because the noise is continuous.
            stepX_ = uint8_t(core::expMap(k, 1, 100, 90, 30)); // big slider = big tongues
            stepY_ = uint8_t(stepX_ / 3);                      // tongues taller than wide
            ring_.setup(stepX_);
            turnPerUnit_ = uint16_t((uint32_t(65536 / MATRIX_WIDTH) << 8) / stepX_);
            const float pxPerS = core::sliderMapF(s, 5.0f, 60.0f);
            risePerMs_ = uint32_t(pxPerS * float(stepY_) * 256.0f / 1000.0f + 0.5f);
            // Spark rise in Q8 pixels per ms, x256 for the vy share.
            sparkRise_ = uint16_t(pxPerS * 1.4f * 256.0f * 65536.0f / 255000.0f + 0.5f);

            // "Остывание" keeps its old meaning: more = a lower flame. It is the
            // heat every row above the bed loses, in palette units. Even the
            // bottom of the slider keeps tongues rather than a wall of fire.
            loss_ = uint8_t(5 + ((c - 10) * 11) / 90);

            buildPalette(uint8_t(p), uint8_t(h));
        }

        void buildPalette(uint8_t which, uint8_t tint)
        {
            CRGB stop[kStops];
            if (which == 0 || which >= kFlames)
            {
                // The classic flame, turned by "Оттенок пламени": 0 is a deep red
                // fire, 60 a yellow-green one. Saturation falls towards the core
                // so the hottest part is always near white.
                // The default 10 lands on the red-orange-yellow of wood fire;
                // 0 wraps a little into crimson.
                const auto b = uint8_t(tint - 8);
                stop[0] = CRGB::Black;
                stop[1] = CHSV(b, 255, 190);
                stop[2] = CHSV(uint8_t(b + 14), 255, 255);
                stop[3] = CHSV(uint8_t(b + 30), 200, 255);
                stop[4] = CHSV(uint8_t(b + 40), 90, 255);
            }
            else
            {
                for (uint8_t i = 0; i < kStops; ++i)
                    stop[i] = CRGB(CORE_READ_BYTE(&kFlameRgb[which][i][0]), CORE_READ_BYTE(&kFlameRgb[which][i][1]),
                                   CORE_READ_BYTE(&kFlameRgb[which][i][2]));
            }
            // Sixteen entries, each a linear blend between the stops around it.
            for (uint8_t e = 0; e < 16; ++e)
            {
                const uint8_t at = uint8_t(e * 17);
                uint8_t i = 0;
                while (i + 2 < kStops && CORE_READ_BYTE(&kStopAt[i + 1]) < at) ++i;
                const uint8_t lo = CORE_READ_BYTE(&kStopAt[i]);
                const uint8_t hi = CORE_READ_BYTE(&kStopAt[i + 1]);
                const uint8_t t = at >= hi ? 255 : uint8_t(((at - lo) * 255) / (hi - lo));
                pal_[e] = blend(stop[i], stop[i + 1], t);
            }
        }

        void burn(core::Frame& f, uint16_t dtMs)
        {
            const uint8_t w = f.width();
            const uint8_t h = f.height();
            const uint16_t rise = uint16_t(rise_ >> 8);
            const uint16_t cu = uint16_t(cu_ >> 8);
            const uint16_t cv = uint16_t(cv_ >> 8);

            // Temporal low-pass on the heat map: the noise is already smooth, but
            // at a high speed one frame can still swap a dark and a bright cell,
            // which is exactly the flicker the eye reads as a strobe. The share
            // of the new value is per 16 ms, so late frames catch up more.
            uint16_t k = uint16_t((uint32_t(150) * dtMs) >> 4);
            if (k > 255) k = 255;

            for (uint8_t y = 0; y < h; ++y)
            {
                // The flame leans and sways as a whole: each row is turned
                // round the ring by a slow 1D noise, so a tongue bends instead
                // of every column twitching on its own. The sway is in noise
                // units, as a sideways shift; one column is stepX_ of them and
                // the whole ring 65536 of turn.
                const int16_t sway =
                    int16_t((int16_t(core::noise8(uint16_t(y * 40), uint16_t(drift_ >> 8))) - 128) * y / 8);
                const auto turn = uint16_t((int32_t(sway) * turnPerUnit_) >> 8);
                const int32_t ct = core::icos16(turn);
                const int32_t st = core::isin16(turn);
                // Heat this row loses. Growing faster than the height (y * (8 + y))
                // keeps the body of the flame full and thins out only the tips;
                // a straight ramp gives a flat-topped wall of fire.
                const int16_t lift = y < 2 ? 0 : int16_t((uint16_t(loss_) * (y - 1) * (8 + y)) >> 4);
                // The bottom rows are the bed of embers: always burning.
                const int16_t bed = y < 4 ? int16_t(100 - y * 30) : 0;

                for (uint8_t x = 0; x < w; ++x)
                {
                    // The column's point on the ring, turned by the sway.
                    // inoise8 repeats every 65536 units, so the wandering
                    // centre may wrap freely.
                    const int32_t du = int32_t(ring_.u(x)) - 32768;
                    const int32_t dv = int32_t(ring_.v(x)) - 32768;
                    const auto nu = uint16_t(cu + ((du * ct - dv * st) >> 15));
                    const auto nv = uint16_t(cv + ((du * st + dv * ct) >> 15));
                    const uint16_t ny = uint16_t(y * stepY_ - rise);
                    // inoise8 hugs the middle of its range; stretch it so a
                    // tongue is either clearly burning or clearly gone.
                    int16_t n = int16_t(core::noise8(nu, nv, ny));
                    n = int16_t(((n - 128) * 3) / 2 + 128);

                    // No taper towards the sides: a cylinder has none. The
                    // constant takes back what the taper took away, so the
                    // flame keeps the height it had on the flat panel.
                    int16_t target = n + bed - lift - kTrim;
                    if (target < 0) target = 0;
                    if (target > 255) target = 255;

                    uint8_t& cell = heat_[uint16_t(y) * w + x];
                    cell = uint8_t(cell + ((int16_t(target) - cell) * int16_t(k) >> 8));
                    f.at(x, y) = ColorFromPalette(pal_, cell, 255, LINEARBLEND_NOWRAP);
                }
            }
        }

        // Sparks: a few bright dots that leave the flame tips and climb on,
        // wobbling, until they burn out. "Искры" 10 is none, 11 is one, 200 is
        // eight.
        void sparks(core::Frame& f, uint16_t dtMs)
        {
            const uint8_t want = uint8_t(((int16_t(spark) - 10) * kMaxSparks + 189) / 190);
            const uint8_t w = f.width();
            const uint8_t h = f.height();
            for (uint8_t i = 0; i < kMaxSparks; ++i)
            {
                Spark& s = sparks_[i];
                if (s.life == 0)
                {
                    // Only the first `want` slots respawn, and each one waits a
                    // random while, so sparks leave one by one, not in volleys.
                    if (i >= want || random8() > uint8_t(dtMs / 2)) continue;
                    // Born at the tip of whatever tongue is under it, so a spark
                    // always comes out of the fire, never out of the dark.
                    const uint8_t x = random8(w);
                    uint8_t y = uint8_t(h - 1);
                    while (y > 2 && heat_[uint16_t(y) * w + x] < 80) --y;
                    if (y < 4) continue; // no tongue here right now: try later
                    s.x = int16_t(core::q8(x));
                    s.y = int16_t(core::q8(y));
                    s.vy = random8(150, 255);
                    s.life = random8(180, 255);
                    continue;
                }
                // Faster than the flame that threw it: up to 1.4x its rise.
                s.y = int16_t(s.y + int16_t((uint32_t(sparkRise_) * s.vy * dtMs) >> 16));
                // Sideways along a slow noise curve per spark: a random step
                // every frame would make it jitter instead of drift.
                const int16_t wob = int16_t(core::noise8(uint16_t(i * 97), uint16_t(s.y)) - 128);
                // Round the lamp, not off its side.
                s.x = int16_t(core::wrapQ8(s.x + ((wob * int16_t(dtMs)) >> 7)));
                const uint8_t decay = uint8_t(1 + (dtMs * 3 >> 4));
                s.life = s.life > decay ? uint8_t(s.life - decay) : 0;
                if (s.y >= int16_t(core::q8(h))) s.life = 0;
                if (s.life == 0) continue;
                // Orange to yellow as it cools, never the near-white top of the
                // palette. A Wu dot spreads one pixel of light over four, so the
                // colour is pushed to full brightness and then scaled by life:
                // doubling the channels would clip red first and turn the
                // spark khaki.
                CRGB c = ColorFromPalette(pal_, uint8_t(100 + scale8(s.life, 60)), 255, LINEARBLEND_NOWRAP);
                c.maximizeBrightness(s.life);
                core::pointWu(f, s.x, s.y, c, core::Blend::Max);
            }
        }

        struct Spark
        {
            int16_t x, y; // Q8.8 pixels
            uint8_t vy;   // share of the flame's rise, 255 = 1.4x
            uint8_t life;
        };

        uint8_t heat_[MATRIX_WIDTH * MATRIX_HEIGHT] = {};
        CRGBPalette16 pal_;
        Spark sparks_[kMaxSparks] = {};
        uint32_t rise_ = 0;
        core::CylNoise ring_;
        uint32_t cu_ = 0;
        uint32_t cv_ = 0;
        uint32_t drift_ = 0;
        uint32_t risePerMs_ = 0;
        uint16_t sparkRise_ = 0;
        uint16_t turnPerUnit_ = 0; // ring turn per noise unit of sway, x256
        int16_t speedSeen_ = -1;
        int16_t coolingSeen_ = -1;
        int16_t scaleSeen_ = -1;
        int16_t hueSeen_ = -1;
        int16_t paletteSeen_ = -1;
        uint8_t stepX_ = 40;
        uint8_t stepY_ = 30;
        uint8_t loss_ = 16;
    };
}

// store: Языки пламени с искрами поднимаются над углями по всей окружности лампы, а цвет огня меняется, как в опытах по химии: медь, литий, калий.
REGISTER_EFFECT(Fire, "Огонь", Flame)
