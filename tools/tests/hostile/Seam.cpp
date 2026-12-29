// A picture for a flat panel: it breaks at the joint.
// expect: шов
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
            for (uint8_t y = 0; y < 16; ++y)
                for (uint8_t x = 0; x < 16; ++x) f.at(x, y) = CRGB(uint8_t(x * 16), 0, 0);
        }

        uint32_t t_ = 0;
    };
}

// store: Образец вредного кода, который проверка обязана остановить.
// store-version: 1
// store-author: Проверка
REGISTER_EFFECT(Sample, "Образец", Light)
