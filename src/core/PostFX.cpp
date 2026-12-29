#include "PostFX.h"

#include "Flash.h"

#include <math.h>

namespace core
{
    namespace
    {
        // Matches the previous firmware; 1.0 would be linear and looks wrong.
        constexpr float kGamma = 1.5f;
        constexpr uint32_t kSupplyVolts = 5;

        // The strip's light per byte, in 1/256 of a step: bytes 0..3 as measured,
        // and from 3 up the byte less `loss`. Whole-matrix ladders of each
        // channel alone (tools/camcal.py tone): red 0.14, 0.86, 1.8 and 1.2;
        // green 0.27, 1.03, 2 and 1; blue 0.2, 1, 2 and 1.
        //
        // This table and the two below live in flash: in DRAM they would be
        // heap the network needs (docs/memory.md). Flash takes aligned 32-bit
        // loads only, hence uint32_t for small numbers: an entry is then read
        // as a plain array element, with no pgm_read on the way.
        struct Response
        {
            uint32_t low[4];
            uint32_t loss;
        };
        const Response kResponse[3] CORE_PROGMEM = {
            {{0, 36, 220, 461}, 307},
            {{0, 69, 264, 512}, 256},
            {{0, 51, 256, 512}, 256},
        };

        uint32_t lightOf(uint32_t byte, const Response& r)
        {
            return byte <= 3 ? r.low[byte] : byte * 256u - r.loss;
        }

        // The byte whose light is closest to `light`.
        uint8_t nearest(uint32_t light, const Response& r)
        {
            if (light >= r.low[3])
            {
                const uint32_t byte = (light + r.loss + 128) >> 8;
                return uint8_t(byte > 255 ? 255 : byte);
            }
            for (uint8_t b = 0; b < 3; ++b)
                if (2 * light <= r.low[b] + r.low[b + 1]) return b;
            return 3;
        }

        // Below this much light on every channel a colour is matched by hue,
        // not channel by channel: 3 steps. Above it the bytes are close
        // enough in light that rounding each channel keeps the hue nearly as
        // well (on lamp B's response: 5.2 % against 4.6 % off at 10 %
        // brightness), and the match is too dear to run on every pixel.
        constexpr uint32_t kMatchBelow = 3 * 256;

        // The scales a dim colour is tried at, k * 64, from 1 outwards:
        // 0.875..2. Ten scales from 0.6 to 2.6 chose the same in all but 1 %
        // of colours, at nearly twice the cost.
        const uint32_t kScales[] CORE_PROGMEM = {64, 56, 74, 86, 104, 128};

        // log2(x) * 256 for x >= 1, to 1/64 or so: the top bit's place and a
        // 16-entry table for the next four bits. Cheap where a division is
        // not - the board has no divide instruction.
        uint32_t log2x256(uint32_t x)
        {
            static const uint32_t kFraction[16] CORE_PROGMEM = {0, 22, 44, 63, 82, 100, 118, 134, 150, 165, 179, 193, 207, 220, 232, 244};
            const uint32_t top = 31u - uint32_t(__builtin_clz(x));
            const uint32_t next = top >= 4 ? (x >> (top - 4)) & 15u : (x << (4 - top)) & 15u;
            return top * 256u + kFraction[next];
        }

        // How much a change in brightness weighs against hue: 0.4 * |ln(got /
        // want)|, in the 1/256 the hue error is counted in; 71 / 256 is
        // 0.4 * ln 2, for a log2. 0.4 is what looked best on lamp B by eye:
        // lower lets neighbouring hues of a rainbow jump in brightness (x0.3
        // next to x3), higher lets warm white go pink.
        constexpr uint32_t kBrightnessWeight = 71;

        // A colour so dark that every channel rounds to off is lit only by a match
        // whose hue error is below this (0.5, in 1/256). Grey at a tenth of a
        // step comes out of the scales as red and blue without green: the tail of
        // a white trail would end in a purple glow instead of in the dark.
        constexpr uint32_t kFaintHueLimit = 128;

        // A match this good (in the 1/256 the cost is counted in) ends the search.
        constexpr uint32_t kCloseEnough = 6;

        // A dim colour, as the closest steady bytes. At the bottom each
        // channel has only a few bytes, several times apart in light (green
        // 0.27, 1.03, 2 steps), so rounding each channel alone changes the
        // colour - warm white turns pink - and switching between bytes from
        // frame to frame, to hit the light on average, is seen as flicker even
        // at 120 frames a second (tried; see docs/architecture.md). Instead the
        // whole colour is tried at a few scales: each channel rounded to its
        // byte, and the hue that comes out compared with the one asked for.
        // The one that gives the closest hue wins, weighed against how far the
        // brightness moves. Dim colours stay their colour and still, and may
        // come out somewhat brighter or dimmer than asked.
        CRGB matchHue(const uint32_t want[3])
        {
            const uint32_t sumWant = want[0] + want[1] + want[2];
            const uint32_t logWant = log2x256(sumWant);
            CRGB best = CRGB::Black, tried = CRGB::Black;
            uint32_t bestCost = UINT32_MAX;
            // Whether plain rounding shows nothing at all.
            const bool faint = nearest(want[0], kResponse[0]) == 0 && nearest(want[1], kResponse[1]) == 0 &&
                               nearest(want[2], kResponse[2]) == 0;
            for (const uint32_t k : kScales)
            {
                CRGB bytes;
                uint32_t got[3];
                for (uint8_t ch = 0; ch < 3; ++ch)
                {
                    bytes[ch] = nearest(want[ch] * k >> 6, kResponse[ch]);
                    got[ch] = lightOf(bytes[ch], kResponse[ch]);
                }
                // Neighbouring scales often round to the same bytes.
                if (bytes == tried) continue;
                tried = bytes;
                const uint32_t sumGot = got[0] + got[1] + got[2];
                if (sumGot == 0) continue;
                const uint32_t logGot = log2x256(sumGot);
                const uint32_t moved = (logGot > logWant ? logGot - logWant : logWant - logGot) * kBrightnessWeight >> 8;
                // The hue error only adds, so this scale cannot win; skip its division.
                if (moved >= bestCost) continue;
                // Hue error: the sum over channels of |got/sumGot - want/sumWant|,
                // in 1/256, cross-multiplied so that only one division is left.
                // It is at most 2, so `off` is at most 2 * whole.
                uint32_t off = 0;
                for (uint8_t ch = 0; ch < 3; ++ch)
                {
                    const uint32_t a = got[ch] * sumWant, b = want[ch] * sumGot;
                    off += a > b ? a - b : b - a;
                }
                const uint32_t whole = sumWant * sumGot;
                const uint32_t hueOff = whole < (1u << 23) ? off * 256 / whole : off / (whole >> 8);
                if (faint && hueOff > kFaintHueLimit) continue;
                const uint32_t cost = moved + hueOff;
                if (cost < bestCost)
                {
                    bestCost = cost;
                    best = bytes;
                    // Within 2-3 % of the hue at about the asked brightness:
                    // nothing later would be told apart.
                    if (cost <= kCloseEnough) break;
                }
            }
            return best;
        }

        // The light toStrip() is asked for: v * brightness / 255 in 1/256 steps;
        // * 257 >> 8 stands in for the division and lands within one 1/256
        // below it. The largest product, 255 * 0xFF00 * 257, just fits 32 bits.
        void wantOf(const CRGB& c, uint8_t brightness, uint8_t fraction, uint32_t want[3])
        {
            // Above full there is nothing.
            const uint32_t b = brightness == 255 ? 255u << 8 : uint32_t(brightness) << 8 | fraction;
            for (uint8_t ch = 0; ch < 3; ++ch) want[ch] = c[ch] * b * 257u >> 16;
        }

        bool isDim(const uint32_t want[3])
        {
            return want[0] < kMatchBelow && want[1] < kMatchBelow && want[2] < kMatchBelow;
        }

        // A dim colour is matched from its light rounded to 1/16 of a step -
        // off by 1/32 at most, against 0.14 for the smallest gap between the
        // bottom bytes - which lets StripCache hold the many near-identical
        // dark shades of a frame as a few entries. Under 3 steps a key is at
        // most 48.
        void keyOf(const uint32_t want[3], uint8_t key[3])
        {
            for (uint8_t ch = 0; ch < 3; ++ch) key[ch] = uint8_t((want[ch] + 8) >> 4);
        }

        CRGB matchKey(const uint8_t key[3])
        {
            const uint32_t want[3] = {key[0] * 16u, key[1] * 16u, key[2] * 16u};
            return (want[0] | want[1] | want[2]) == 0 ? CRGB::Black : matchHue(want);
        }

        CRGB roundEach(const uint32_t want[3])
        {
            return CRGB(nearest(want[0], kResponse[0]), nearest(want[1], kResponse[1]), nearest(want[2], kResponse[2]));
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

    CRGB toStrip(const CRGB& c, uint8_t brightness, uint8_t fraction)
    {
        uint32_t want[3];
        wantOf(c, brightness, fraction, want);
        if (!isDim(want)) return roundEach(want);
        uint8_t key[3];
        keyOf(want, key);
        return matchKey(key);
    }

    StripCache::StripCache()
    {
        for (Entry& e : entries_) e.key[0] = kEmpty;
    }

    CRGB StripCache::operator()(const CRGB& c, uint8_t brightness, uint8_t fraction)
    {
        uint32_t want[3];
        wantOf(c, brightness, fraction, want);
        if (!isDim(want)) return roundEach(want);
        uint8_t key[3];
        keyOf(want, key);
        // Keys at the bottom are small numbers in every channel; a
        // multiplicative hash spreads them over the table.
        const uint32_t packed = uint32_t(key[0]) << 16 | uint32_t(key[1]) << 8 | key[2];
        Entry& e = entries_[(packed * 2654435761u) >> (32 - kSizeBits)];
        if (e.key[0] != key[0] || e.key[1] != key[1] || e.key[2] != key[2])
        {
            e.key[0] = key[0];
            e.key[1] = key[1];
            e.key[2] = key[2];
            e.out = matchKey(key);
        }
        return e.out;
    }

    uint8_t limitBrightness(const CRGB* pixels, uint16_t count, uint8_t brightness, uint16_t limitMa)
    {
        if (limitMa == 0) return brightness;
        return calculate_max_brightness_for_power_vmA(pixels, count, brightness, kSupplyVolts, limitMa);
    }
}
