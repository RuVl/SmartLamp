#include "PostFX.h"

#include <math.h>

namespace core
{
    namespace
    {
        // Matches the previous firmware; 1.0 would be linear and looks wrong.
        constexpr float kGamma = 1.5f;
        constexpr uint32_t kSupplyVolts = 5;

        // The dither threshold of a pixel is (t * 4 + s) * 16 + 8. `s` is fixed
        // by the pixel's place in its 2x2 cell; `t` steps through 0, 2, 1, 3
        // over four frames, started at a different point in each of the four
        // cells of a 4x4 block. So a pixel goes round its cycle in four frames
        // - at ~120 frames a second, 30 times a second, past where the eye
        // still sees colour flicker - while every 4x4 block holds all 16
        // thresholds in every frame, and a 2x2 cell over the cycle gives the
        // fraction to 1/16. The order 0, 2, 1, 3 makes half lit every other
        // frame, not two on, two off.
        constexpr uint8_t kBayer2[4] = {0, 2, 3, 1};
        constexpr uint8_t kCycle[4] = {0, 2, 1, 3};

        // The strip's light per byte, in 1/256 of a step: bytes 0..3 as measured,
        // and from 3 up the byte less `loss`. Whole-matrix ladders of each
        // channel alone (tools/camcal.py tone): red 0.14, 0.86, 1.8 and 1.2;
        // green 0.27, 1.03, 2 and 1; blue 0.2, 1, 2 and 1.
        struct Response
        {
            uint16_t low[4];
            uint16_t loss;
        };
        constexpr Response kResponse[3] = {
            {{0, 36, 220, 461}, 307},
            {{0, 69, 264, 512}, 256},
            {{0, 51, 256, 512}, 256},
        };

        // The byte, in 1/256 steps, that gives `light`.
        uint32_t undoLoss(uint32_t light, const Response& r)
        {
            if (light >= r.low[3]) return light + r.loss;
            uint8_t v = 1;
            while (light > r.low[v]) ++v;
            return (v - 1) * 256u + (light - r.low[v - 1]) * 256u / (r.low[v] - r.low[v - 1]);
        }

        // The light of `byte`, in 1/256 steps: the response itself.
        uint32_t lightOf(uint32_t byte, const Response& r)
        {
            return byte <= 3 ? r.low[byte] : byte * 256u - r.loss;
        }

        // How far off a steady byte may be, as a share of the light asked for
        // (kSnapNum / kSnapDen = 15 %).
        constexpr uint32_t kSnapNum = 3;
        constexpr uint32_t kSnapDen = 20;

        // The byte for `light` on this frame. At the bottom neighbouring bytes
        // differ several times over (red 0.86 and 1.8 steps), so a pixel that
        // moves to the other byte is a flash. A fraction under a quarter (or
        // over three quarters) does that on only one frame of the four, and
        // only in some pixels of a cell: the sparsest flicker there is. So such
        // a fraction is rounded off when the nearest byte is within 15 % of the
        // light; the rest is dithered, which keeps the colour exact. White is
        // then steady at every brightness.
        uint8_t level(uint32_t light, const Response& r, uint8_t threshold)
        {
            const uint32_t value = undoLoss(light, r);
            const uint32_t lo = value >> 8;
            if (lo >= 255) return 255;
            const uint32_t fraction = value & 255;
            if (fraction < 64 || fraction >= 192)
            {
                const uint32_t below = lightOf(lo, r), above = lightOf(lo + 1, r);
                const uint32_t offLo = light > below ? light - below : below - light;
                const uint32_t offHi = above > light ? above - light : light - above;
                const bool down = offLo <= offHi;
                if ((down ? offLo : offHi) * kSnapDen <= light * kSnapNum) return uint8_t(down ? lo : lo + 1);
            }
            return uint8_t((value + threshold) >> 8);
        }
    }

    uint8_t gammaCorrect(uint8_t percent)
    {
        if (percent == 0) return 0;
        if (percent >= 100) return 255;
        // lroundf, not "+ 0.5 and truncate": the latter rounds incorrectly at the
        // representable edges and is a classic off-by-one source.
        const uint8_t scaled = uint8_t(lroundf(powf(float(percent) / 100.0f, kGamma) * 255.0f));
        // The curve rounds 1 % to zero, and zero is "off": the lowest setting
        // has to stay a visible night light, so it lands on the strip's own minimum.
        return scaled == 0 ? 1 : scaled;
    }

    uint32_t estimateCurrent(const CRGB* pixels, uint16_t count, uint8_t brightness)
    {
        const uint32_t mW = calculate_unscaled_power_mW(pixels, count);
        return mW * brightness / 255 / kSupplyVolts;
    }

    CRGB toStrip(const CRGB& c, uint8_t brightness, uint16_t index, uint8_t phase)
    {
        const uint8_t x = uint8_t(index & 3), y = uint8_t((index >> 4) & 3);
        const uint8_t s = kBayer2[(y & 1) * 2 + (x & 1)];
        const uint8_t t = kCycle[(phase + kBayer2[(y >> 1) * 2 + (x >> 1)]) & 3];
        // Mid-step thresholds (8..248): a value already whole never moves, so
        // a full-brightness frame reaches the strip exactly.
        const uint8_t threshold = uint8_t((t * 4 + s) * 16 + 8);
        // v * brightness / 255 in 1/256 steps; * 257 >> 8 stands in for the
        // division and lands within one 1/256 below it, which the threshold's
        // 8 covers.
        const auto light = [brightness](uint8_t v) { return uint32_t(v) * brightness * 257u >> 8; };
        return CRGB(level(light(c.r), kResponse[0], threshold),
                    level(light(c.g), kResponse[1], threshold),
                    level(light(c.b), kResponse[2], threshold));
    }

    uint8_t limitBrightness(const CRGB* pixels, uint16_t count, uint8_t brightness, uint16_t limitMa)
    {
        if (limitMa == 0) return brightness;
        return calculate_max_brightness_for_power_vmA(pixels, count, brightness, kSupplyVolts, limitMa);
    }
}
