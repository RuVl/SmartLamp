// A fir tree on New Year's Eve: it stands in the snow by itself, its lights
// glow up and die down each on its own time, and snow comes down round it.
//
// The tree is one dark mass of three tiers; each tier is lighter at its hem
// than under the one above, which is all it takes to read as a fir. The lamps
// are the picture: seven of them, far enough apart to stay seven behind the shade.
// Once in a while a brighter light climbs the string from the bottom to the
// top and the star takes it up.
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

    constexpr uint8_t kFoot = 2;       // the lowest row of branches
    constexpr uint8_t kRows = 12;
    constexpr uint8_t kLamps = 7;
    constexpr uint8_t kFlakes = 14;
    constexpr Q8 kAxis = core::q8(7.5);

    // Half the width of the tree from its foot up, and how light the needles
    // are there. Q4 px and 0..255.
    const uint8_t kHalf[kRows] CORE_PROGMEM = {66, 58, 44, 26, 50, 40, 26, 14, 32, 22, 12, 5};
    const uint8_t kNeedles[kRows] CORE_PROGMEM = {255, 170, 80, 10, 255, 170, 70, 10, 255, 170, 90, 70};

    // The string, bottom to top, winding round the tree. Q4 px, x from the axis.
    const int8_t kLampX[kLamps] CORE_PROGMEM = {-40, 6, 44, -34, 16, 26, -14};
    const uint8_t kLampY[kLamps] CORE_PROGMEM = {36, 56, 44, 100, 114, 160, 172};

    constexpr uint8_t kMoods = 3;
    constexpr uint8_t kColours = 4;
    const uint8_t kLampRgb[kMoods][kColours][3] CORE_PROGMEM = {
        {{255, 122, 18}, {255, 146, 34}, {255, 104, 10}, {255, 132, 26}}, // Тёплые
        {{255, 34, 10}, {255, 140, 20}, {40, 110, 255}, {255, 60, 110}}, // Разноцветные
        {{170, 190, 255}, {255, 176, 100}, {130, 165, 255}, {220, 200, 190}}, // Серебро
    };

    CRGB lampRgb(uint8_t mood, uint8_t i)
    {
        const uint8_t* p = kLampRgb[mood < kMoods ? mood : 0][i];
        return core::rgb(CORE_READ_BYTE(p), CORE_READ_BYTE(p + 1), CORE_READ_BYTE(p + 2));
    }

    struct FirTree final : core::Effect
    {
        PARAM(lights, "Огни", core::Select{FSTR("Тёплые;Разноцветные;Серебро"), 0});
        PARAM(snow, "Снег", 0, 100, 45);
        PARAM(speed, "Скорость", 1, 100, 40);

        void begin(core::Frame& f) override
        {
            f.clear();
            for (Flake& k : flakes_)
            {
                launch(k);
                k.y = int32_t(random16(16 * 256)) * 256;
            }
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

            climb(ms);
            const uint16_t slow = breath_.advance(ms, 10);
            CRGB lit[kLamps];
            uint16_t glow = 0;
            for (uint8_t i = 0; i < kLamps; ++i)
            {
                // Periods of 6 to 12 s that share no common multiple worth
                // waiting for.
                const uint8_t b = core::osc8(uint16_t(slow_[i].advance(ms, 83 + i * 37 % 89) + i * 9973), 120, 235);
                const uint8_t all = qadd8(b, passing(i));
                glow += all;
                lit[i] = lampRgb(uint8_t(lights), uint8_t(i * 7 % kColours)).nscale8(all);
            }
            night(f, uint8_t(glow / kLamps), lampRgb(uint8_t(lights), 1));
            fall(f, ms, 0, kFlakes / 2);
            tree(f, slow);
            for (uint8_t i = 0; i < kLamps; ++i) lamp(f, i, lit[i]);
            star(f);
            fall(f, ms, kFlakes / 2, kFlakes);
        }

    private:
        struct Flake
        {
            int32_t y;      // Q16 px
            int16_t x;      // Q8 px
            uint8_t depth;
        };

        static constexpr uint16_t kClimbMs = 7000;

        // Sky, the wood round the back, the snow, and the light of the tree on
        // all of it.
        static void night(const core::Frame& f, uint8_t glow, CRGB warm)
        {
            const CRGB top = core::rgb(1, 3, 15);
            const CRGB low = core::rgb(4, 9, 34);
            const CRGB wood = core::rgb(1, 9, 11);
            const CRGB drift = core::rgb(20, 28, 56);
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                Q8 away = core::q8(x) - kAxis;
                if (away < 0) away = -away;
                // A few dark firs on the far side; they end before the front.
                const Q8 firs = away < core::q8(4.5) ? 0 : 700 + core::isin8(uint8_t(x * 112 + 20)) * 5;
                for (uint8_t y = 0; y < f.height(); ++y)
                {
                    CRGB c = blend(low, top, uint8_t(y * 17));
                    const Q8 in = firs - core::q8(y);
                    if (in > 0) nblend(c, wood, uint8_t(in > 255 ? 255 : in));
                    if (y < kFoot) c = y == 0 ? drift : blend(drift, wood, uint8_t(away > core::q8(5) ? 90 : 0));
                    // Falls off sideways and upwards, strongest on the snow.
                    const Q8 far = away + core::q8(y) / 3;
                    if (far < core::q8(8))
                    {
                        const auto near = uint8_t((core::q8(8) - far) >> 3);
                        c += CRGB(warm).nscale8(scale8(scale8(near, glow), y < kFoot ? 90 : 12));
                    }
                    f.at(x, y) = c;
                }
            }
        }

        static void tree(const core::Frame& f, uint16_t slow)
        {
            const CRGB dark = core::rgb(2, 15, 3);
            const CRGB hem = core::rgb(12, 62, 7);
            for (uint8_t i = 0; i < kRows; ++i)
            {
                // The upper branches give a little in the air.
                const Q8 cx = kAxis + (((int32_t(core::isin8(uint8_t(slow >> 8))) - 128) * i) >> 6);
                const Q8 half = Q8(CORE_READ_BYTE(&kHalf[i])) * 16;
                const CRGB c = blend(dark, hem, CORE_READ_BYTE(&kNeedles[i]));
                for (int8_t x = 2; x <= 13; ++x)
                {
                    Q8 off = core::q8(x) - cx;
                    if (off < 0) off = -off;
                    const Q8 cover = half + 128 - off;
                    if (cover > 0) core::plot(f, x, kFoot + i, c, core::Blend::Over, uint16_t(cover > 256 ? 256 : cover));
                }
            }
        }

        static void lamp(const core::Frame& f, uint8_t i, CRGB c)
        {
            const Q8 x = kAxis + Q8(int8_t(CORE_READ_BYTE(&kLampX[i]))) * 16;
            const Q8 y = Q8(CORE_READ_BYTE(&kLampY[i])) * 16;
            CRGB halo = c;
            halo.nscale8(50);
            core::discWu(f, x, y, core::q8(1.1), halo, core::Blend::Max);
            core::discWu(f, x, y, core::q8(0.65), c, core::Blend::Max);
        }

        void star(const core::Frame& f) const
        {
            const auto b = uint8_t(150 + scale8(core::wave8(breath_.get()), 40) + scale8(passing(kLamps), 60));
            CRGB halo = core::rgb(44, 17, 2);
            CRGB core_ = core::rgb(255, 170, 60);
            core::discWu(f, kAxis, core::q8(14.3), core::q8(1.5), halo.nscale8(b), core::Blend::Max);
            core::discWu(f, kAxis, core::q8(14.3), core::q8(0.7), core_.nscale8(b), core::Blend::Max);
        }

        void climb(uint16_t ms)
        {
            if (wait_ > ms)
            {
                wait_ = uint16_t(wait_ - ms);
                return;
            }
            wait_ = 0;
            climbed_ = uint16_t(climbed_ + ms);
            if (climbed_ < kClimbMs) return;
            climbed_ = 0;
            wait_ = random16(18000, 45000);
        }

        // How much of the climbing light is at lamp i (the star is one past
        // the last lamp).
        [[nodiscard]] uint8_t passing(uint8_t i) const
        {
            if (climbed_ == 0) return 0;
            int32_t d = int32_t(climbed_) - 1000 - i * 650;
            if (d < 0) d = -d;
            return d >= 1000 ? 0 : scale8(ease8InOutCubic(uint8_t(255 - d * 255 / 1000)), 130);
        }

        static void launch(Flake& k)
        {
            k.y = int32_t(core::q8(16)) * 256;
            k.x = int16_t(random16(16 * 256));
            k.depth = random8();
        }

        void fall(const core::Frame& f, uint16_t ms, uint8_t from, uint8_t to)
        {
            const auto n = uint8_t((int16_t(snow) * kFlakes + 99) / 100);
            for (uint8_t i = from; i < to; ++i)
            {
                Flake& k = flakes_[i];
                // 0.5..1.2 px/s, the near ones quicker.
                k.y -= int32_t(130 + k.depth * 2 / 3) * ms * 32 / 125;
                if (k.y < 256 * 256) launch(k);
                if (uint8_t(i * 5 % kFlakes) >= n) continue;
                const Q8 x = k.x + core::q8Sin(uint16_t(k.y / 24 + i * 9000), 150);
                CRGB c = core::rgb(120, 130, 160);
                c.nscale8(uint8_t(90 + k.depth / 2));
                core::pointWu(f, x, k.y >> 8, c, core::Blend::Max);
            }
        }

        Flake flakes_[kFlakes] = {};
        core::Phase slow_[kLamps];
        core::Phase breath_;
        int16_t speedSeen_ = -1;
        uint16_t rate_ = 256;
        uint16_t wait_ = 12000;
        uint16_t climbed_ = 0;
        uint8_t rest_ = 0;
    };
}

// store: Ёлка в снегу: гирлянда медленно дышит, снег идёт, а изредка по огням поднимается свет до самой звезды.
// store-version: 1
REGISTER_EFFECT(FirTree, "Новогодняя ёлка", Scenes)
