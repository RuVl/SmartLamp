// A raw string hides what follows from a naive lexer.
// expect: перед "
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
            const char* s = R"x(" /*)x"; f.at(0, 0).r = uint8_t(s[0]); /* */
        }

        uint32_t t_ = 0;
    };
}

// store: Образец вредного кода, который проверка обязана остановить.
// store-version: 1
// store-author: Проверка
REGISTER_EFFECT(Sample, "Образец", Light)
