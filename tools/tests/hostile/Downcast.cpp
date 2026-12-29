// static_cast to a larger type that is not there.
// expect: static_cast разрешён только к числам
#include <FastLED.h>

#include "core/Registry.h"

namespace
{
    struct Small { uint8_t a = 0; };
    struct Large : Small { uint8_t b[4096]; };
    struct Sample final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);

        void render(core::Frame& f, uint16_t dtMs) override
        {
            t_ += dtMs;
            f.fill(CRGB::Black);
            f.at(3, 3) = CRGB::Red;
            static_cast<Large&>(small_).b[4000] = 1;
        }

        Small small_;
        uint32_t t_ = 0;
    };
}

// store: Образец вредного кода, который проверка обязана остановить.
// store-version: 1
// store-author: Проверка
REGISTER_EFFECT(Sample, "Образец", Light)
