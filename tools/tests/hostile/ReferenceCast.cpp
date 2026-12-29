// A cast to a reference reads one type as another.
// expect: ссылочного типа
#include <FastLED.h>

#include "core/Registry.h"

namespace
{
    struct Big { uint8_t a[4096]; };
    using BigRef = Big&;
    struct Sample final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);

        void render(core::Frame& f, uint16_t dtMs) override
        {
            t_ += dtMs;
            f.fill(CRGB::Black);
            f.at(3, 3) = CRGB::Red;
            BigRef(t_).a[4000] = 1;
        }

        uint32_t t_ = 0;
    };
}

// store: Образец вредного кода, который проверка обязана остановить.
// store-version: 1
// store-author: Проверка
REGISTER_EFFECT(Sample, "Образец", Light)
