// White light: a plain lamp, warm to cold, in a band of rows - the whole
// matrix for a desk lamp, a few bottom rows for a night light.
#include <FastLED.h>

#include "core/Flash.h"
#include "core/Registry.h"

namespace
{
    constexpr uint16_t kMinK = 2200;
    constexpr uint16_t kMaxK = 6500;
    constexpr uint8_t kSteps = 16;

    // Blackbody whites from 2200 K to 6500 K in equal steps, as strip values.
    // The strip's own full white is near 12000 K (three LEDs, blue strong,
    // green dominant in lumens), so these are not the textbook sRGB whites:
    // they are the Planckian locus mapped through the WS2812B primaries the
    // simulator models (src/sim/index.html, ledToSrgb), normalised to 255 in
    // the strongest channel. 6500 K comes out with a lot less blue than one
    // would guess - that is the strip's blue being strong, not a warm tint.
    const uint8_t kKelvin[kSteps][3] CORE_PROGMEM = {
        {255, 105, 10}, {255, 121, 17}, {255, 135, 25}, {255, 147, 34},
        {255, 158, 44}, {255, 167, 54}, {255, 176, 64}, {255, 183, 75},
        {255, 190, 85}, {255, 196, 95}, {255, 202, 105}, {255, 207, 115},
        {255, 211, 124}, {255, 215, 133}, {255, 219, 142}, {255, 222, 150},
    };

    CRGB kelvin(uint16_t k)
    {
        if (k < kMinK) k = kMinK;
        if (k > kMaxK) k = kMaxK;
        // Position along the table in 1/256 steps.
        const uint32_t pos = (uint32_t(k - kMinK) * (kSteps - 1) * 256) / (kMaxK - kMinK);
        const uint8_t i = uint8_t(pos >> 8);
        const uint8_t t = uint8_t(pos & 0xFF);
        const uint8_t j = i + 1 < kSteps ? uint8_t(i + 1) : i;
        CRGB c;
        for (uint8_t ch = 0; ch < 3; ++ch)
        {
            const int16_t a = CORE_READ_BYTE(&kKelvin[i][ch]);
            const int16_t b = CORE_READ_BYTE(&kKelvin[j][ch]);
            c[ch] = uint8_t(a + (((b - a) * t) >> 8));
        }
        return c;
    }

    struct WhiteLight final : core::Effect
    {
        PARAM(temperature, "Температура, K", kMinK, kMaxK, 3000);
        PARAM(band, "Строки", core::Range{0, MATRIX_HEIGHT - 1, 0, MATRIX_HEIGHT - 1});
        PARAM(soft, "Мягкость", 0, 4, 1);

        void render(core::Frame& f, uint16_t) override
        {
            // Brightness is the lamp's (PostFX), not ours: full strength here.
            const CRGB white = kelvin(uint16_t(temperature));
            const uint8_t lo = band.lo();
            const uint8_t hi = band.hi();
            const uint8_t edge = uint8_t(soft);
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                // Rows outside the band fade out over "soft" rows, squared:
                // the strip is linear, and a linear ramp reads as a hard step
                // with a bright fringe.
                const uint8_t d = y < lo ? uint8_t(lo - y) : (y > hi ? uint8_t(y - hi) : 0);
                uint8_t level = 255;
                if (d > 0)
                {
                    const uint8_t keep = d > edge ? 0 : uint8_t(255 - (255 * d) / (edge + 1));
                    level = scale8(keep, keep);
                }
                CRGB c = white;
                c.nscale8_video(level);
                for (uint8_t x = 0; x < f.width(); ++x) f.at(x, y) = c;
            }
        }
    };
}

// store: Ровный белый свет от тёплого до холодного: вся лампа для работы или несколько нижних рядов вместо ночника.
REGISTER_EFFECT(WhiteLight, "Белый свет", Light)
