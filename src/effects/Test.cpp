// The matrix check behind «Система» → «Проверить матрицу»: static, predictable
// frames, one after another, for a dead LED, a wrong colour order, the wiring
// and the data line. Not in the catalogue (core::Registry::service).
//
// app::Lamp runs it for one round, kMatrixTestMs in app/Lamp.h. A single
// pattern to hold under an oscilloscope is a frame sent from the laptop
// (net/RawFrame.h).

#include <FastLED.h>

#include "core/Registry.h"

namespace
{
    constexpr uint16_t kStepMs = 3000;
    constexpr uint8_t kSteps = 8;

    struct Test final : core::Effect
    {
        void render(core::Frame& f, uint16_t dtMs) override
        {
            ms_ += dtMs;
            const uint32_t step = ms_ / kStepMs % kSteps;
            const uint32_t into = ms_ % kStepMs;

            f.clear();
            switch (step)
            {
                // A dead or stuck channel shows as a hole in one of these.
                case 0: f.fill(CRGB::Red); break;
                case 1: f.fill(CRGB::Green); break;
                case 2: f.fill(CRGB::Blue); break;
                // Full white: the heaviest frame there is, for the current
                // limit and the supply.
                case 3: f.fill(CRGB::White); break;
                // Grey ramp, black at the bottom to white at the top: shows
                // what gamma and the brightness limit do to every level.
                case 4:
                    for (uint8_t y = 0; y < f.height(); ++y)
                    {
                        const auto v = uint8_t(y * 255 / (f.height() - 1));
                        for (uint8_t x = 0; x < f.width(); ++x) f.at(x, y) = CRGB(v, v, v);
                    }
                    break;
                // Matrix orientation on a new lamp: (0, 0) red in the bottom
                // left as the viewer sees it, the bottom row a green ramp
                // growing to the right, the left column a blue ramp growing up.
                // Anything else means Matrix.h does not describe the wiring.
                case 5:
                    for (uint8_t x = 1; x < f.width(); ++x) f.at(x, 0) = CRGB(0, uint8_t(32 + x * 223 / (f.width() - 1)), 0);
                    for (uint8_t y = 1; y < f.height(); ++y) f.at(0, y) = CRGB(0, 0, uint8_t(32 + y * 223 / (f.height() - 1)));
                    f.at(0, 0) = CRGB::Red;
                    break;
                // Down the strip once, LED by LED: a jump is a broken joint.
                case 6: f[uint16_t(into * f.count() / kStepMs)] = CRGB::White; break;
                // The near-all-zero frame: the hardest case for the WS2812B
                // zero-pulse timing, the one that lights random pixels when the
                // level shifter is marginal. Dark is what it should look like.
                default: f.fill(CRGB(1, 1, 1)); break;
            }
        }

    private:
        uint32_t ms_ = 0;
    };
}

// store: Проверочные узоры для матрицы и проводов: один пиксель, оси, градиент и сплошные цвета.
REGISTER_EFFECT(Test, "Тест", System)
