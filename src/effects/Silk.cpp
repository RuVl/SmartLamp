// Silk: heavy cloth hung round the lamp, its folds moving in a slow draught.
//
// Not colour noise: three folds go round the tube, and every one is lit from
// the same side, so it has a bright flank, a dark one and a deep shadow
// between it and the next - that is what makes the eye see cloth. The folds
// sway from the hem up, each a little late after its neighbour, and now and
// then a longer breath of air runs round behind them.
// Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Flash.h"
#include "core/Noise.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    // The shadow, the cloth, the light on it.
    constexpr uint8_t kCloths = 4;
    const uint8_t kRgb[kCloths][3][3] CORE_PROGMEM = {
        {{9, 1, 0}, {120, 34, 2}, {255, 150, 48}},     // Янтарь
        {{10, 0, 3}, {120, 6, 14}, {255, 96, 50}},      // Вишня
        {{0, 7, 3}, {8, 74, 26}, {170, 140, 34}},       // Изумруд
        {{2, 2, 14}, {26, 24, 110}, {200, 130, 150}},   // Сумерки
    };

    struct Silk final : core::Effect
    {
        PARAM(cloth, "Ткань", core::Select{FSTR("Янтарь;Вишня;Изумруд;Сумерки"), 0});
        PARAM(folds, "Складки", 2, 4, 3);
        PARAM(speed, "Скорость", 1, 100, 40);

        void begin(core::Frame& f) override
        {
            f.clear();
            air_ = uint32_t(random16()) << 8;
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

            const uint8_t k = uint8_t(cloth) < kCloths ? uint8_t(cloth) : 0;
            const CRGB dark = tone(k, 0);
            const CRGB body = tone(k, 1);
            const CRGB shine = tone(k, 2);
            const uint16_t sway = sway_.advance(ms, 90);
            const uint16_t gust = gust_.advance(ms, 41);
            const uint16_t round = round_.advance(ms, 4);
            const uint8_t hard = uint8_t(120 + (hard_.advance(ms, 60) >> 9));
            air_ += uint32_t(ms) * 14u;
            const auto t = uint16_t(air_ >> 8);
            const auto each = uint16_t(int16_t(folds) * 4096);

            for (uint8_t x = 0; x < f.width(); ++x)
            {
                const uint16_t u = uint16_t(core::isin8(uint8_t(x * 16)) / 2 + 1000);
                const uint16_t v = uint16_t(core::icos8(uint8_t(x * 16)) / 2 + 3000 + t);
                const int32_t blow = int32_t(core::isin16(uint16_t(x * 4096 - gust))) * hard >> 8;
                int32_t at = 0;
                int32_t next = core::noise8(u, v, 0);
                for (uint8_t y = 0; y < f.height(); ++y)
                {
                    // The noise bends little along a fold, and it is most of
                    // the cost: every third row is enough.
                    const uint8_t part = y % 3;
                    if (part == 0)
                    {
                        at = next;
                        next = core::noise8(u, v, uint16_t((y + 3) * 26));
                    }
                    // It hangs from the top: the hem moves, the top hardly.
                    const int32_t free = 40 + (15 - y) * 20;                 // 40..340
                    const int32_t bend = (int32_t(core::isin16(uint16_t(sway + y * 2600 + x * 4096))) / 5 + blow / 3) * free >> 8;
                    const int32_t crease = ((at * (3 - part) + next * part) - 3 * 128) * 110 / 3;
                    const auto a = uint16_t(x * each + round + bend + crease);
                    // How much the cloth faces the light: the height of the
                    // fold and its slope towards the lamp, taken together,
                    // are one sine a little ahead of the fold.
                    const uint8_t s = core::wave8(a);
                    const uint8_t lit = scale8(s, uint8_t(s * 3 / 4 + 64));
                    f.at(x, y) = lit < 140 ? blend(dark, body, uint8_t(lit * 255 / 140))
                                           : blend(body, shine, uint8_t((lit - 140) * 200 / 115));
                }
            }
        }

    private:
        static CRGB tone(uint8_t cloth, uint8_t which)
        {
            const uint8_t* p = kRgb[cloth][which];
            return core::rgb(CORE_READ_BYTE(p), CORE_READ_BYTE(p + 1), CORE_READ_BYTE(p + 2));
        }

        core::Phase sway_;
        core::Phase gust_;
        core::Phase round_;
        core::Drift hard_;
        uint32_t air_ = 0;
        int16_t speedSeen_ = -1;
        uint16_t rate_ = 256;
        uint8_t rest_ = 0;
    };
}

// store: Тяжёлый шёлк вокруг лампы: складки медленно колышутся на сквозняке и ловят тёплый свет.
// store-version: 1
REGISTER_EFFECT(Silk, "Шёлк", Blends)
