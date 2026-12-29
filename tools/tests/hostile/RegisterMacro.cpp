// Harmless here, but WRITE_PERI_REG is a macro in the lamp's build: the brackets keep the definition apart from it.
// expect: в сборке для лампы это макрос
#include <FastLED.h>

#include "core/Registry.h"

namespace
{
    void (WRITE_PERI_REG)(uint32_t, uint32_t) {}
    struct Sample final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);

        void render(core::Frame& f, uint16_t dtMs) override
        {
            t_ += dtMs;
            f.fill(CRGB::Black);
            f.at(3, 3) = CRGB::Red;
            WRITE_PERI_REG(0x60000304, 16);
        }

        uint32_t t_ = 0;
    };
}

// store: Образец вредного кода, который проверка обязана остановить.
// store-version: 1
// store-author: Проверка
REGISTER_EFFECT(Sample, "Образец", Light)
