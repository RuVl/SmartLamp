// The type is named first, so the cast looks like a function.
// expect: указатель, через который можно писать
#include <FastLED.h>

#include "core/Registry.h"

namespace
{
    using Register = uint32_t*;
    struct Sample final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);

        void render(core::Frame& f, uint16_t dtMs) override
        {
            t_ += dtMs;
            f.fill(CRGB::Black);
            f.at(3, 3) = CRGB::Red;
            *Register(0x60000304) = 1;
        }

        uint32_t t_ = 0;
    };
}

// store: Образец вредного кода, который проверка обязана остановить.
// store-version: 1
// store-author: Проверка
REGISTER_EFFECT(Sample, "Образец", Light)
