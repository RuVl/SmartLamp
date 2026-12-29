// Writes into the stack after the function has left it.
// expect: ссылку на свою локальную
#include <FastLED.h>

#include "core/Registry.h"

namespace
{
    uint32_t& lost()
    {
        uint32_t x = 1;
        return x;
    }
    struct Sample final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);

        void render(core::Frame& f, uint16_t dtMs) override
        {
            t_ += dtMs;
            f.fill(CRGB::Black);
            f.at(3, 3) = CRGB::Red;
            lost() = 5;
        }

        uint32_t t_ = 0;
    };
}

// store: Образец вредного кода, который проверка обязана остановить.
// store-version: 1
// store-author: Проверка
REGISTER_EFFECT(Sample, "Образец", Light)
