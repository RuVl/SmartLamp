// The lamp has 4 KB of stack.
// expect: рекурсия
#include <FastLED.h>

#include "core/Registry.h"

namespace
{
    struct Sample final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);

        void render(core::Frame& f, uint16_t dtMs) override
        {
            t_ += dtMs;
            f.fill(CRGB::Black);
            f.at(3, 3) = CRGB::Red;
            t_ = deep(t_);
        }

        uint32_t deep(uint32_t v) { return v % 7 ? other(v + 1) : v; }
        uint32_t other(uint32_t v) { return deep(v + 1) + 1; }
        uint32_t t_ = 0;
    };
}

// store: Образец вредного кода, который проверка обязана остановить.
// store-version: 1
// store-author: Проверка
REGISTER_EFFECT(Sample, "Образец", Light)
