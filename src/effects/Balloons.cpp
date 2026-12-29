// Hot air balloons over the hills at dusk.
//
// Everything a balloon does comes from its burner: the flame lights the
// envelope from inside, the warmed balloon climbs, then for a long while it
// only cools and sinks. So the light and the motion belong together, and no
// two balloons are ever in step.
//
// Two near ones on opposite sides of the lamp and two far ones between them,
// so there is always one to look at from the front. One wind carries them all,
// the far ones slower; it dies down and turns round.
// Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Flash.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    using core::Q8;

    constexpr uint8_t kBalloons = 4;
    constexpr uint8_t kStars = 5;

    // Half the width of a balloon from the basket up, Q4 px at full size. The
    // nearly empty row is the ropes: what sets the basket apart.
    constexpr uint8_t kProfile = 10;
    const uint8_t kHalf[kProfile] CORE_PROGMEM = {12, 3, 14, 26, 36, 43, 46, 43, 33, 14};

    // Sky at the top, in the middle, at the horizon; the hills.
    constexpr uint8_t kMoods = 3;
    const uint8_t kSkyRgb[kMoods][4][3] CORE_PROGMEM = {
        {{2, 4, 20}, {12, 6, 22}, {92, 28, 5}, {5, 6, 9}},     // Закат
        {{1, 2, 12}, {2, 4, 18}, {8, 12, 34}, {1, 4, 6}},     // Ночь
        {{7, 12, 34}, {30, 16, 30}, {110, 48, 12}, {4, 12, 8}}, // Рассвет
    };
    // The stripe down the middle and the sides, balloon by balloon.
    const uint8_t kClothRgb[kBalloons][2][3] CORE_PROGMEM = {
        {{255, 150, 40}, {190, 26, 6}},
        {{255, 176, 92}, {12, 92, 110}},
        {{255, 120, 20}, {170, 60, 6}},
        {{240, 90, 50}, {120, 14, 40}},
    };

    CRGB rgbAt(const uint8_t* p)
    {
        return core::rgb(CORE_READ_BYTE(p), CORE_READ_BYTE(p + 1), CORE_READ_BYTE(p + 2));
    }

    // Size of a balloon, 256 is the biggest.
    uint16_t sizeOf(uint8_t i) { return i == 0 ? 240 : (i == 1 ? 215 : (i == 2 ? 120 : 100)); }

    struct Balloons final : core::Effect
    {
        PARAM(mood, "Время", core::Select{FSTR("Закат;Ночь;Рассвет"), 0});
        PARAM(wind, "Ветер", 0, 100, 40);
        PARAM(speed, "Скорость", 1, 100, 40);

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t i = 0; i < kBalloons; ++i)
            {
                Balloon& b = fleet_[i];
                b.x = (i * 8 % 15 + 7) * 65536 + int32_t(random16()) / 2;
                b.y = i < 2 ? core::q8(3) * 256 : core::q8(8) * 256;
                b.wait = uint16_t(1500 + i * 2700);
            }
            // A breeze from the start, or the balloons hang still for the first minute.
            breeze_.from = 60000 - 32768;
            breeze_.to = 50000 - 32768;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const int16_t sp = speed;
            if (sp != speedSeen_)
            {
                speedSeen_ = sp;
                rate_ = core::sliderMap(sp, 96, 1150);   // 256: the speeds named below
            }
            const uint32_t moved = uint32_t(rate_) * dtMs + rest_;
            rest_ = uint8_t(moved);
            const auto ms = uint16_t(moved >> 8);

            sky(f, ms);
            const int32_t blow = (int32_t(breeze_.advance(ms, 25) >> 8) - 100) * int16_t(wind) / 40;  // Q8 px/s, 0.6 at most by default
            for (uint8_t i = kBalloons; i-- > 0;)
            {
                fly(fleet_[i], i, blow, ms);
                draw(f, fleet_[i], i);
            }
            hills(f);
        }

    private:
        struct Balloon
        {
            int32_t x;       // Q16 px
            int32_t y;       // Q16 px, the basket
            int32_t vy;      // Q20 px/s: slow air needs the small change
            uint16_t wait;   // ms to the next burn
            uint16_t burn;   // ms left of this one
            uint8_t heat;    // the light inside, 0..255
            uint8_t part;    // what is left of the heat below one step
        };

        void sky(const core::Frame& f, uint16_t ms)
        {
            const uint8_t m = uint8_t(mood) < kMoods ? uint8_t(mood) : 0;
            const CRGB top = rgbAt(kSkyRgb[m][0]);
            const CRGB mid = rgbAt(kSkyRgb[m][1]);
            const CRGB low = rgbAt(kSkyRgb[m][2]);
            const uint16_t side = side_.advance(ms, 6);
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                // The sun is under one side of the horizon.
                const uint8_t there = core::osc8(uint16_t(x * 4096 + side), 130, 255);
                for (uint8_t y = 0; y < f.height(); ++y)
                {
                    const CRGB c = y < 7 ? blend(mid, low, scale8(there, uint8_t(255 - y * 36)))
                                         : blend(mid, top, uint8_t((y - 7) * 31));
                    f.at(x, y) = c;
                }
            }
            if (m != 1) return;
            const uint16_t tw = twinkle_.advance(ms, 30);
            for (uint8_t i = 0; i < kStars; ++i)
            {
                const uint8_t b = core::osc8(uint16_t(tw * (i + 2) + i * 13007), 30, 90);
                core::plot(f, i * 7 + 2, 15 - i * 5 % 4, CRGB(b, b, b), core::Blend::Max);
            }
        }

        static void hills(const core::Frame& f)
        {
            const CRGB c = core::rgb(3, 6, 8);
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                const Q8 h = 160 + core::isin8(uint8_t(x * 32 + 10)) + core::isin8(uint8_t(x * 48 + 90)) / 2;
                for (uint8_t y = 0; core::q8(y) < h; ++y)
                {
                    const Q8 in = h - core::q8(y);
                    core::plot(f, x, y, c, core::Blend::Over, uint16_t(in > 256 ? 256 : in));
                }
            }
        }

        static void fly(Balloon& b, uint8_t i, int32_t blow, uint16_t ms)
        {
            const uint16_t size = sizeOf(i);
            // The two near ones keep to opposite sides: they go at one pace.
            b.x += blow * (i < 2 ? 256 : 120) / 256 * ms * 32 / 125;
            if (b.x < 0) b.x += 16 * 65536;
            if (b.x >= 16 * 65536) b.x -= 16 * 65536;

            const Q8 y = b.y >> 8;
            if (b.burn > 0) b.burn = b.burn > ms ? uint16_t(b.burn - ms) : 0;
            else if (b.wait > ms) b.wait = uint16_t(b.wait - ms);
            else
            {
                // Low ones burn longer: that is what keeps them in the sky.
                const Q8 floor = i < 2 ? core::q8(2) : core::q8(6);
                const Q8 lack = floor + 700 - y;
                b.burn = uint16_t(1100 + (lack > 0 ? lack * 5 / 2 : 0) + random16(500));
                b.wait = random16(7000, 15000);
            }
            // Light follows the flame in half a second and leaves in three.
            const int32_t want = b.burn > 0 ? 65535 : 0;
            int32_t heat = b.heat * 256 + b.part;
            heat += (want - heat) * ms / (ms + (b.burn > 0 ? 600 : 2600));
            b.heat = uint8_t(heat >> 8);
            b.part = uint8_t(heat);
            // Warm air lifts, slowly: up to half a pixel a second either way.
            const int32_t v = b.heat * 12 - 620;
            b.vy += (v * 256 - b.vy) * ms / (ms + 2500);
            b.y += (b.vy >> 8) * 2 * ms / 125 * size / 256;
            const int32_t low = (i < 2 ? 1 : 5) * 65536;
            const int32_t high = (i < 2 ? 7 : 11) * 65536;
            if (b.y < low) b.y = low;
            if (b.y > high) b.y = high;
        }

        static void draw(const core::Frame& f, const Balloon& b, uint8_t i)
        {
            const uint16_t size = sizeOf(i);
            const Q8 cx = b.x >> 8;
            const Q8 cy = b.y >> 8;
            const CRGB mid = rgbAt(kClothRgb[i][0]);
            const CRGB side = rgbAt(kClothRgb[i][1]);
            const CRGB basket = core::rgb(70, 26, 6);
            const uint8_t rest = i < 2 ? 105 : 70;
            const int32_t top = core::q8Floor(cy + (kProfile * size)) + 1;
            for (int32_t y = core::q8Floor(cy); y <= top; ++y)
            {
                // Where this row is on the balloon, Q8 rows of the profile.
                const int32_t v = (core::q8(y) - cy) * 256 / size;
                // The last row at either end comes and goes by degrees.
                const int32_t end = v < 0 ? 256 + v : (v > (kProfile - 1) * 256 ? kProfile * 256 - v : 256);
                if (end <= 0) continue;
                const int32_t row = v < 0 ? 0 : v >> 8;
                const int32_t part = v < 0 ? 0 : v & 255;
                const int32_t a = CORE_READ_BYTE(&kHalf[row]);
                const int32_t c = row + 1 < kProfile ? CORE_READ_BYTE(&kHalf[row + 1]) : 0;
                const Q8 half = (a * 256 + (c - a) * part) * size >> 12;
                // Lit from the mouth: brightest low down in the envelope.
                const uint8_t inside = v < 384 ? 0 : uint8_t(255 - (v - 384) / 14);
                const uint8_t light = qadd8(rest, scale8(scale8(b.heat, inside), uint8_t(255 - rest)));
                const int32_t reach = core::q8Floor(half + 128) + 1;
                const int32_t ix = core::q8Round(cx);
                for (int32_t d = -reach; d <= reach; ++d)
                {
                    Q8 off = core::q8(ix + d) - cx;
                    if (off < 0) off = -off;
                    Q8 cover = half + 128 - off;
                    if (cover <= 0) continue;
                    if (cover > 256) cover = 256;
                    CRGB p = basket;
                    if (v >= 384)
                    {
                        const Q8 t = half > 0 ? off * 420 / half : 0;    // the stripe is the middle third
                        p = blend(mid, side, uint8_t(t < 120 ? 0 : (t > 250 ? 255 : (t - 120) * 255 / 130)));
                        p.nscale8(light);
                    }
                    core::plot(f, ix + d, y, p, core::Blend::Over, uint16_t(cover * end >> 8));
                }
            }
            CRGB flame = core::rgb(255, 150, 40);
            core::pointWu(f, cx, cy + 420 * size / 256, flame.nscale8(scale8(b.heat, uint8_t(size - 1))), core::Blend::Add);
        }

        Balloon fleet_[kBalloons] = {};
        core::Drift breeze_;
        core::Phase side_;
        core::Phase twinkle_;
        int16_t speedSeen_ = -1;
        uint16_t rate_ = 256;
        uint8_t rest_ = 0;
    };
}

// store: Воздушные шары над холмами: вспыхнет горелка, шар засветится изнутри и поднимется, потом долго остывает.
// store-version: 1
REGISTER_EFFECT(Balloons, "Воздушные шары", Sky)
