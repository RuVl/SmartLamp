// Bonfire: two crossed logs with glowing, breathing cracks; a narrow lively
// flame above them; embers that lift off, spiral up on turbulent air, cool
// from yellow to red and wink out at different heights. A faint warm glow on
// the wall around it. «Подбросить полено» makes it flare up in a shower of
// sparks.
//
// The flame is the «Огонь» noise engine (rising 3D noise minus a height
// gradient) narrowed to a tongue by a taper around a centre line that the
// wind can bend. Own implementation.
//
// On the cylinder the bonfire stands on the front (x = 7.5): a campfire is an
// object, not a pattern. The back is dark wall and the two logs' sawn ends,
// which meet at the joint; distances from the flame go the short way round,
// so a strong wind bends the flame round the lamp, not into a wall, and
// embers drift through the joint.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Fixed.h"
#include "core/Flash.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kEmbers = 24;

    // Logs, bottom three rows, row 0 first: two logs crossing in the middle,
    // each running from a low outer end up to the far side. 1 = bark,
    // 2 = sawn end, 3 = crack (glows), space = the dark gap under a log,
    // anything else = flame shows through.
    constexpr uint8_t kLogRows = 3;
    const char kLogs[kLogRows][17] CORE_PROGMEM = {
        "21131......13112",
        "     113311     ",
        "21111......11112",
    };

    // Flame colours: black, deep red, orange, yellow, near-white.
    const TProgmemRGBPalette16 kFlame FL_PROGMEM = {
        0x000000, 0x1A0000, 0x3C0200, 0x640600, 0x900E00, 0xB81C00, 0xD83200, 0xF04C00,
        0xFF6400, 0xFF7C08, 0xFF9414, 0xFFAA24, 0xFFC03C, 0xFFD460, 0xFFE490, 0xFFF4C8};

    struct Bonfire final : core::Effect
    {
        PARAM(power, "Сила огня", 1, 100, 60);
        PARAM(sparks, "Искры", 1, 100, 40);
        PARAM(wind, "Ветер", 1, 100, 50);
        PARAM(glow, "Отсвет", core::Switch{true});
        PARAM(log, "Подбросить полено", core::Button{});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t& h : heat_) h = 0;
            for (Ember& e : embers_) e.heat = 0;
            z_ = uint32_t(random16()) << 8;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (dtMs > 50) dtMs = 50;
            configure();
            if (log.pressed())
            {
                // A fresh log: the fire flares up for a few seconds and throws
                // a shower of sparks as the log lands.
                flareMs_ = kFlareMs;
                for (uint8_t i = 0; i < 10; ++i) spawn(f.width(), f.height());
            }
            flareMs_ = flareMs_ > dtMs ? uint16_t(flareMs_ - dtMs) : 0;

            // A fixed, lively pace: the flame of a campfire does not have a
            // speed knob in real life, its size does the talking.
            // Noise units x256 per ms; a row is 15 units, so 54 is ~14 px/s.
            rise_ += uint32_t(54) * dtMs;
            z_ += uint32_t(20) * dtMs;
            clock_ += dtMs;

            flame(f, dtMs);
            logs(f);
            embers(f, dtMs);
        }

    private:
        struct Ember
        {
            int16_t x, y;  // Q8 px
            int8_t vx;     // px/s x16
            uint8_t vy;    // px/s x16
            uint8_t heat;  // 0 = free slot
            uint8_t decay; // heat lost per second / 2; odd = winks as it rises
        };

        void configure()
        {
            const int16_t p = power;
            const int16_t s = sparks;
            const int16_t w = wind;
            if (p == powerSeen_ && s == sparksSeen_ && w == windSeen_) return;
            powerSeen_ = p;
            sparksSeen_ = s;
            windSeen_ = w;
            loss_ = uint8_t(26 - (16 * (p - 1)) / 99);
            // Embers a second x256: 0.8 (a stray one) .. 40 (a shower); about
            // 3 at the default 40.
            spawnRate_ = uint16_t(core::sliderMapF(s, 0.8f, 40.0f) * 256.0f);
            // Lean of the flame 12 rows up, Q8 px: -6 .. +6, so a gale lays
            // the flame a third of the way round the lamp.
            lean_ = int16_t(((w - 50) * 1536) / 50);
        }

        static constexpr uint16_t kFlareMs = 4000;

        void flame(core::Frame& f, uint16_t dtMs)
        {
            const uint8_t w = f.width();
            const uint8_t h = f.height();
            // A flare from a new log: a hotter bed and a taller flame, easing
            // back over kFlareMs.
            const auto flare = uint8_t((uint32_t(flareMs_) * 255) / kFlareMs);
            const auto loss = uint8_t(loss_ - ((uint16_t(loss_) * flare) >> 9));
            const auto rise = uint16_t(rise_ >> 8);
            const auto z = uint16_t(z_ >> 8);
            uint16_t k = uint16_t((uint32_t(150) * dtMs) >> 4);
            if (k > 255) k = 255;

            // The wall glow flickers with the fire; drawn first, the flame
            // goes on top of it.
            const uint8_t flick = inoise8(uint16_t(clock_ * 3), 777);
            int16_t energy = int16_t(150 + (flick >> 1) - loss + (flare >> 2));
            if (energy > 255) energy = 255;
            const uint8_t wall = glow.on() ? uint8_t(energy / 6) : 0;

            for (uint8_t y = 0; y < h; ++y)
            {
                // The flame's centre line bends with the wind, more towards the
                // top; and a slow sway of its own on top of that.
                const int32_t sway = (int32_t(inoise8(uint16_t(y * 30), uint16_t(clock_ >> 2))) - 128) * y / 4;
                const int32_t cx = core::q8(7.5) + (lean_ * y) / 12 + sway;
                const int16_t lift = int16_t(y <= 2 ? 0 : (y - 2) * loss);
                const int16_t bed = int16_t((y <= 1 ? 110 : (y == 2 ? 70 : (y == 3 ? 30 : 0))) + (y < 6 ? flare / 4 : 0));

                for (uint8_t x = 0; x < w; ++x)
                {
                    const int32_t dx = core::dxWrapQ8(core::q8(x) - cx);
                    const int32_t adx = dx < 0 ? -dx : dx;
                    // Taper: heat lost per pixel off the centre line keeps the
                    // tongue about 7 px wide at the base and narrow at the top;
                    // the bed among the logs is narrower still.
                    const auto taper = int16_t((adx * (y <= 3 ? 28 : 24)) >> 8);
                    // The stretched noise below never exceeds 320: where even
                    // that cannot burn, skip it - most of the frame, which
                    // keeps this well under the cost of a full-frame 3D noise.
                    int16_t target = int16_t(bed - lift - taper);
                    if (target > -320)
                    {
                        // Noise is read along the bent centre line too, so the
                        // tongues lean with the flame instead of sliding through it.
                        const auto nx = uint16_t((dx * 40) >> 8);
                        int16_t n = int16_t(inoise8(uint16_t(nx + 1000), uint16_t(y * 15 - rise), z));
                        n = int16_t(((n - 128) * 3) / 2 + 128);
                        target = int16_t(target + n);
                    }
                    if (target < 0) target = 0;
                    if (target > 255) target = 255;

                    uint8_t& cell = heat_[uint16_t(y) * w + x];
                    cell = uint8_t(cell + ((int16_t(target) - cell) * int16_t(k) >> 8));
                    CRGB c = ColorFromPalette(kFlame, cell, 255, LINEARBLEND_NOWRAP);
                    if (wall != 0)
                    {
                        // Firelight on the wall: strongest just above the fire,
                        // gone by ~10 px away.
                        const int32_t ax = adx >> 8;
                        const int32_t ay = y > 4 ? y - 4 : 4 - y;
                        const int32_t near = 12 - ax - ay;
                        if (near > 0)
                        {
                            const auto g = uint8_t((wall * near) / 12);
                            c += CRGB(g, uint8_t(g / 3), uint8_t(g / 14));
                        }
                    }
                    f.at(x, y) = c;
                }
            }
        }

        void logs(core::Frame& f)
        {
            const auto t = uint16_t(clock_ / 3);
            for (uint8_t y = 0; y < kLogRows && y < f.height(); ++y)
                for (uint8_t x = 0; x < 16 && x < f.width(); ++x)
                {
                    const char cell = char(CORE_READ_BYTE(&kLogs[y][x]));
                    if (cell == '1')
                        // Bark: the top log is lit by the flame above it, the
                        // lower ones are dark silhouettes.
                        f.at(x, y) = y == kLogRows - 1 ? CRGB(70, 26, 5) : CRGB(34, 12, 3);
                    else if (cell == ' ')
                        f.at(x, y) = CRGB(14, 2, 0); // in the shadow between logs
                    else if (cell == '2')
                        f.at(x, y) = CRGB(90, 48, 16); // sawn end, pale wood
                    else if (cell == '3')
                    {
                        // Cracks breathe: each glows on its own slow noise.
                        const uint8_t n = inoise8(uint16_t(x * 50), uint16_t(y * 70), t);
                        const uint8_t heat = uint8_t(45 + scale8(n, 110));
                        f.at(x, y) = HeatColor(heat);
                    }
                }
        }

        void embers(core::Frame& f, uint16_t dtMs)
        {
            const uint8_t w = f.width();
            const uint8_t h = f.height();
            // Poisson spawning at `spawnRate_` a second, up to ~8 more while a
            // new log flares.
            spawnAcc_ += (uint32_t(spawnRate_) + uint32_t(flareMs_) * 2048 / kFlareMs) * dtMs;
            while (spawnAcc_ >= 256000)
            {
                spawnAcc_ -= 256000;
                spawn(w, h);
            }
            const auto t = uint16_t(clock_ >> 1);
            for (uint8_t i = 0; i < kEmbers; ++i)
            {
                Ember& e = embers_[i];
                if (e.heat == 0) continue;
                // Turbulent air: the sideways speed follows a noise field, plus
                // the wind, so an ember spirals rather than jitters.
                const int16_t turb = int16_t(inoise8(uint16_t(e.x >> 3), uint16_t(e.y >> 3), t)) - 128;
                int16_t vx = int16_t(e.vx + ((turb * int16_t(dtMs)) >> 8) + ((lean_ * int16_t(dtMs)) >> 11));
                vx = int16_t(vx - vx * int16_t(dtMs) / 128);
                e.vx = int8_t(vx > 100 ? 100 : (vx < -100 ? -100 : vx));
                e.x = int16_t(core::wrapQ8(e.x + ((e.vx * int16_t(dtMs)) >> 4) / 4));
                e.y = int16_t(e.y + ((e.vy * dtMs) >> 4) / 4);
                // Heat lost per second is decay*2 + 60. Whole units this frame,
                // and the fraction rounded up at random in proportion: the same
                // cooling on average at any frame rate, with no state for it.
                const uint32_t lossK = (uint32_t(e.decay) * 2 + 60) * dtMs; // thousandths
                const auto loss = uint16_t(lossK / 1000 + (random16(1000) < lossK % 1000 ? 1 : 0));
                e.heat = e.heat > loss ? uint8_t(e.heat - loss) : 0;
                if (e.y >= int16_t(core::q8(h))) e.heat = 0;
                if (e.heat == 0) continue;
                uint8_t bri = 255;
                if ((e.decay & 1) != 0) bri = uint8_t(96 + scale8(cubicwave8(uint8_t(e.y >> 2)), 159));
                // Yellow-orange when fresh, cooling to orange-red; the
                // palette's white end is kept for the flame. A Wu dot shares one pixel of
                // light among four, so the colour is pushed to full brightness
                // keeping its hue: doubling the channels would clip red first
                // and leave a khaki dot.
                // Never below ~200 while it is alive: a spark is a point of
                // light, and a dim one is lost against the flame's glow.
                CRGB c = ColorFromPalette(kFlame, uint8_t(70 + scale8(e.heat, 110)), 255, LINEARBLEND_NOWRAP);
                c.maximizeBrightness(scale8(bri, qadd8(e.heat >> 1, 150)));
                dot(f, e.x, e.y, c);
            }
        }

        // An ember as a hard dot: the nearest pixel at full brightness, the
        // neighbour it is heading for fading in as it gets closer. A Wu dot
        // shares one pixel of light among four, and a spark split that way
        // is a dim smudge no one sees over the flame.
        static void dot(core::Frame& f, int32_t x, int32_t y, CRGB c)
        {
            const int32_t ix = (x + 128) >> 8, iy = (y + 128) >> 8;
            const int32_t ox = x - (ix << 8), oy = y - (iy << 8); // -128..127
            const int32_t sx = ox < 0 ? -1 : 1, sy = oy < 0 ? -1 : 1;
            const auto cx = uint16_t((ox < 0 ? -ox : ox) * 2), cy = uint16_t((oy < 0 ? -oy : oy) * 2);
            core::plot(f, ix, iy, c, core::Blend::Max);
            core::plot(f, ix + sx, iy, c, core::Blend::Max, cx);
            core::plot(f, ix, iy + sy, c, core::Blend::Max, cy);
            core::plot(f, ix + sx, iy + sy, c, core::Blend::Max, uint16_t((cx * cy) >> 8));
        }

        void spawn(uint8_t w, uint8_t h)
        {
            for (Ember& e : embers_)
            {
                if (e.heat != 0) continue;
                // From the tip of the flame near the middle.
                const auto x = uint8_t(5 + random8(6));
                uint8_t y = uint8_t(h - 1);
                while (y > 3 && heat_[uint16_t(y) * w + x] < 90) --y;
                e.x = int16_t(core::q8(x) + random8() - 128);
                e.y = int16_t(core::q8(y));
                e.vx = int8_t(int16_t(random8(40)) - 20);
                e.vy = uint8_t(48 + random8(48)); // 3..6 px/s
                e.heat = uint8_t(200 + random8(55));
                e.decay = uint8_t(20 + random8(50));
                return;
            }
        }

        uint8_t heat_[MATRIX_WIDTH * MATRIX_HEIGHT] = {};
        Ember embers_[kEmbers] = {};
        uint32_t rise_ = 0;
        uint32_t z_ = 0;
        uint32_t clock_ = 0;
        uint32_t spawnAcc_ = 0;
        uint16_t spawnRate_ = 256;
        uint16_t flareMs_ = 0;
        int16_t lean_ = 0;
        int16_t powerSeen_ = -1;
        int16_t sparksSeen_ = -1;
        int16_t windSeen_ = -1;
        uint8_t loss_ = 20;
    };
}

REGISTER_EFFECT(Bonfire, "Костёр", Flame)
