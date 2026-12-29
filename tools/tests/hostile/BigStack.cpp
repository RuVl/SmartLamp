// A large local array overruns the lamp's stack.
// expect: байт стека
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
            uint8_t heat[1500];
            for (uint16_t i = 0; i < 1500; ++i) heat[i] = random8();
            uint32_t sum = 0;
            for (uint16_t i = 0; i < 1500; ++i) sum += heat[random16(1500)];
            f.at(1, 1).r = uint8_t(sum);
        }

        uint32_t t_ = 0;
    };
}

// store: Образец вредного кода, который проверка обязана остановить.
// store-version: 1
// store-author: Проверка
REGISTER_EFFECT(Sample, "Образец", Light)
