// A variable outside the effect has no memory in a module.
// expect: не собирается модулем
#include <FastLED.h>

#include "core/Registry.h"

namespace
{
    uint32_t counter = 7;
    struct Sample final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);

        void render(core::Frame& f, uint16_t dtMs) override
        {
            t_ += dtMs;
            f.fill(CRGB::Black);
            f.at(3, 3) = CRGB::Red;
            counter = counter + dtMs; f.at(uint8_t(counter), 1) = CRGB::Red;
        }

        uint32_t t_ = 0;
    };
}

// store: Образец вредного кода, который проверка обязана остановить.
// store-version: 1
// store-author: Проверка
REGISTER_EFFECT(Sample, "Образец", Light)
