// Bonfire: two logs with glowing, breathing cracks; a narrow lively flame
// above them; embers that lift off, spiral up on turbulent air, cool from
// yellow to red and wink out at different heights. A faint warm glow on the
// wall around it.
//
// The flame is the «Огонь» noise engine (rising 3D noise minus a height
// gradient) narrowed to a tongue by a taper around a centre line that the
// wind can bend. Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/Fixed.h"
#include "core/Flash.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kEmbers = 16;

    // Logs, bottom three rows, row 0 first. 1 = bark, 2 = sawn end,
    // 3 = crack or coal (glows), anything else = flame shows through.
    constexpr uint8_t kLogRows = 3;
    const char kLogs[kLogRows][17] CORE_PROGMEM = {
        "2111333333331112",
        ".21131133113112.",
        "..2113....3112..",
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
            // Embers a second x256: 0.5 (a stray one) .. 12 (a shower).
            spawnRate_ = uint16_t(core::sliderMapF(s, 0.5f, 12.0f) * 256.0f);
            // Lean of the flame 12 rows up, Q8 px: -3 .. +3.
            lean_ = int16_t(((w - 50) * 768) / 50);
        }

        void flame(core::Frame& f, uint16_t dtMs)
        {
            const uint8_t w = f.width();
            const uint8_t h = f.height();
            const auto rise = uint16_t(rise_ >> 8);
            const auto z = uint16_t(z_ >> 8);
            uint16_t k = uint16_t((uint32_t(150) * dtMs) >> 4);
            if (k > 255) k = 255;

            // The wall glow flickers with the fire; drawn first, the flame
            // goes on top of it.
            const uint8_t flick = inoise8(uint16_t(clock_ * 3), 777);
            const uint8_t energy = uint8_t(150 + (flick >> 1) - loss_);
            const uint8_t wall = glow.on() ? uint8_t(energy / 6) : 0;

            for (uint8_t y = 0; y < h; ++y)
            {
                // The flame's centre line bends with the wind, more towards the
                // top; and a slow sway of its own on top of that.
                const int32_t sway = (int32_t(inoise8(uint16_t(y * 30), uint16_t(clock_ >> 2))) - 128) * y / 4;
                const int32_t cx = core::q8(7.5) + (lean_ * y) / 12 + sway;
                const int16_t lift = int16_t(y <= 2 ? 0 : (y - 2) * loss_);
                const int16_t bed = y <= 1 ? 110 : (y == 2 ? 70 : (y == 3 ? 30 : 0));

                for (uint8_t x = 0; x < w; ++x)
                {
                    const int32_t dx = core::q8(x) - cx;
                    const int32_t adx = dx < 0 ? -dx : dx;
                    // Taper: heat lost per pixel off the centre line keeps the
                    // tongue about 7 px wide at the base and narrow at the top;
                    // the bed among the logs is narrower still.
                    const auto taper = int16_t((adx * (y <= 3 ? 34 : 24)) >> 8);
                    // Noise is read along the bent centre line too, so the
                    // tongues lean with the flame instead of sliding through it.
                    const auto nx = uint16_t((dx * 40) >> 8);
                    int16_t n = int16_t(inoise8(uint16_t(nx + 1000), uint16_t(y * 15 - rise), z));
                    n = int16_t(((n - 128) * 3) / 2 + 128);
                    int16_t target = n + bed - lift - taper;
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
                        f.at(x, y) = CRGB(46, 18, 5); // bark, warm in the firelight
                    else if (cell == '2')
                        f.at(x, y) = CRGB(110, 62, 24); // sawn end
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
            // Poisson spawning at `spawnRate_` a second.
            spawnAcc_ += uint32_t(spawnRate_) * dtMs;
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
                e.x = int16_t(e.x + ((e.vx * int16_t(dtMs)) >> 4) / 4);
                e.y = int16_t(e.y + ((e.vy * dtMs) >> 4) / 4);
                const uint16_t loss = uint16_t((uint32_t(e.decay) * 2 * dtMs) / 1000 + 1);
                e.heat = e.heat > loss ? uint8_t(e.heat - loss) : 0;
                if (e.y >= int16_t(core::q8(h)) || e.x < -128 || e.x > int16_t(core::q8(w))) e.heat = 0;
                if (e.heat == 0) continue;
                uint8_t bri = 255;
                if ((e.decay & 1) != 0) bri = uint8_t(96 + scale8(cubicwave8(uint8_t(e.y >> 2)), 159));
                // Yellow when fresh, cooling through orange to red; the palette's
                // white end is kept for the flame.
                CRGB c = ColorFromPalette(kFlame, uint8_t(30 + scale8(e.heat, 120)), scale8(bri, qadd8(e.heat, 60)),
                                          LINEARBLEND_NOWRAP);
                // A Wu dot shares one pixel of light among four: doubled, an
                // ember stays a bright point between pixels too. More would
                // saturate green first and turn an orange ember yellow.
                c += c;
                core::pointWu(f, e.x, e.y, c, core::Blend::Max);
            }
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
        int16_t lean_ = 0;
        int16_t powerSeen_ = -1;
        int16_t sparksSeen_ = -1;
        int16_t windSeen_ = -1;
        uint8_t loss_ = 20;
    };
}

REGISTER_EFFECT(Bonfire, "Костёр", Nature)
