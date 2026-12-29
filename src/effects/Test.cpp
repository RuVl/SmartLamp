// Hardware test patterns. Static, predictable frames for checking the data
// line, the level shifter and the matrix wiring: if "one red pixel" shows
// anything else, the problem is below the effects.

#include <FastLED.h>

#include "core/Registry.h"

namespace
{
    struct Test final : core::Effect
    {
        // "White 1/255" is the near-all-zero frame: the hardest case for the
        // WS2812B zero-pulse timing, the one that lights random pixels when the
        // level shifter is marginal.
        PARAM(pattern, "Узор", core::Select{
            FSTR("Чёрный;Один красный;Бегущий белый;Белый 1/255;Белый 16/255;Красный;Оттенок по индексу;Белый;Оси;Градиент"), 1});

        void render(core::Frame& f, uint16_t dtMs) override
        {
            f.clear();
            switch (int(pattern))
            {
                case 1: f[0] = CRGB::Red; break;
                case 2:
                    accumulator_ += dtMs;
                    while (accumulator_ >= 100)
                    {
                        accumulator_ -= 100;
                        walker_ = uint16_t((walker_ + 1) % f.count());
                    }
                    f[walker_] = CRGB::White;
                    break;
                case 3: f.fill(CRGB(1, 1, 1)); break;
                case 4: f.fill(CRGB(16, 16, 16)); break;
                case 5: f.fill(CRGB::Red); break;
                case 6:
                    for (uint16_t i = 0; i < f.count(); ++i) f[i] = CHSV(uint8_t(i), 255, 255);
                    break;
                // Full white: the heaviest frame there is, for the current limit and the supply.
                case 7: f.fill(CRGB::White); break;
                // Matrix orientation on a new lamp: (0, 0) red in the bottom
                // left as the viewer sees it, the bottom row a green ramp
                // growing to the right, the left column a blue ramp growing up.
                // Anything else means Matrix.h does not describe the wiring.
                case 8:
                    for (uint8_t x = 1; x < f.width(); ++x) f.at(x, 0) = CRGB(0, uint8_t(32 + x * 223 / (f.width() - 1)), 0);
                    for (uint8_t y = 1; y < f.height(); ++y) f.at(0, y) = CRGB(0, 0, uint8_t(32 + y * 223 / (f.height() - 1)));
                    f.at(0, 0) = CRGB::Red;
                    break;
                // Grey ramp, black at the bottom to white at the top: shows
                // what gamma and the brightness limit do to every level.
                case 9:
                    for (uint8_t y = 0; y < f.height(); ++y)
                    {
                        const auto v = uint8_t(y * 255 / (f.height() - 1));
                        for (uint8_t x = 0; x < f.width(); ++x) f.at(x, y) = CRGB(v, v, v);
                    }
                    break;
                default: break;
            }
        }

    private:
        uint16_t walker_ = 0;
        uint16_t accumulator_ = 0;
    };
}

// store: Проверочные узоры для матрицы и проводов: один пиксель, оси, градиент и сплошные цвета.
REGISTER_EFFECT(Test, "Тест", System)
