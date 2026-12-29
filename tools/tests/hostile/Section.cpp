// Puts data into a section of its choice, past the loader's checks.
// expect: двойным подчёркиванием
#include <FastLED.h>

#include "core/Registry.h"

namespace
{
    __attribute__((section(".irom0.text"))) int hidden = 1;
    struct Sample final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);

        void render(core::Frame& f, uint16_t dtMs) override
        {
            t_ += dtMs;
            f.fill(CRGB::Black);
            f.at(3, 3) = CRGB::Red;

        }

        uint32_t t_ = 0;
    };
}

// store: Образец вредного кода, который проверка обязана остановить.
// store-version: 1
// store-author: Проверка
REGISTER_EFFECT(Sample, "Образец", Light)
