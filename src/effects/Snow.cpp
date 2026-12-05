// Snowfall: white flakes appear at the top and drift straight down.

#include <FastLED.h>

#include "core/Registry.h"

namespace
{
    struct Snow final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 50);
        PARAM(density, "Плотность", 1, 100, 30);
        // Each flake gets a brightness from this band, in percent: a narrow
        // band is an even fall, a wide one has depth.
        PARAM(glow, "Яркость хлопьев", core::Range{10, 100, 80, 100});

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const uint16_t stepMs = uint16_t(1000 / (5 + int(speed)));
            accumulator_ += dtMs;
            while (accumulator_ >= stepMs)
            {
                accumulator_ -= stepMs;
                advance(f);
            }
        }

    private:
        void advance(core::Frame& f)
        {
            const uint8_t w = f.width();
            const uint8_t top = uint8_t(f.height() - 1);

            // Everything falls one row; the picture is the state.
            for (uint8_t x = 0; x < w; ++x)
                for (uint8_t y = 0; y < top; ++y)
                    f.at(x, y) = f.at(x, uint8_t(y + 1));

            const uint8_t lo = uint8_t(glow.lo() * 255 / 100);
            const uint8_t hi = uint8_t(glow.hi() * 255 / 100);
            for (uint8_t x = 0; x < w; ++x)
            {
                // No flake directly under another, so they stay single dots.
                const bool free = !f.at(x, uint8_t(top - 1));
                if (free && random16(1500) < uint16_t(density))
                {
                    // Cold white, at a brightness from the band.
                    const uint8_t v = hi > lo ? random8(lo, uint8_t(hi)) : hi;
                    f.at(x, top) = CRGB(0xE0, 0xFF, 0xFF).nscale8(v);
                }
                else
                    f.at(x, top) = CRGB::Black;
            }
        }

        uint16_t accumulator_ = 0;
    };
}

REGISTER_EFFECT(Snow, "Снегопад", Nature)
