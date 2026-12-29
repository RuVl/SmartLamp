// Defines a firmware function: the linker might take this one.
// expect: вне безымянного namespace
#include <FastLED.h>

#include "core/Registry.h"

namespace core { uint16_t dtFade(uint16_t, uint8_t) { return 0; } }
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

        }

        uint32_t t_ = 0;
    };
}

// store: Образец вредного кода, который проверка обязана остановить.
// store-version: 1
// store-author: Проверка
REGISTER_EFFECT(Sample, "Образец", Light)
