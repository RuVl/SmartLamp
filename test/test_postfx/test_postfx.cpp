#include <stdio.h>
// Host tests for the brightness curve and the strip's output stage.
//
// The percent -> 0..255 mapping is what the slider, the button sweep and the
// MQTT command all go through; an off-by-one at either end is a lamp that
// never goes fully dark or one that goes dark one step too early.

#include <unity.h>

#include <math.h>

#include "core/PostFX.h"

using namespace core;

namespace {
    void test_ends_of_the_scale() {
        TEST_ASSERT_EQUAL_UINT8(0, gammaCorrect(0));
        TEST_ASSERT_EQUAL_UINT8(255, gammaCorrect(100));
        TEST_ASSERT_EQUAL_UINT8(255, gammaCorrect(200)); // clamped, not wrapped
    }

    // 1 % rounds to zero on the gamma curve; the lamp must still light there.
    void test_lowest_setting_is_lit() {
        TEST_ASSERT_EQUAL_UINT8(1, gammaCorrect(1));
        TEST_ASSERT_EQUAL_UINT8(1, gammaCorrect(2));
    }

    void test_monotonic() {
        uint8_t prev = gammaCorrect(0);
        for (uint8_t p = 1; p <= 100; ++p) {
            const uint8_t v = gammaCorrect(p);
            TEST_ASSERT_GREATER_OR_EQUAL_UINT8(prev, v);
            prev = v;
        }
    }

    // Half the slider is half the light to the eye, i.e. well under half in linear terms.
    void test_perceptual_midpoint() {
        const uint8_t mid = gammaCorrect(50);
        TEST_ASSERT_GREATER_THAN_UINT8(80, mid);
        TEST_ASSERT_LESS_THAN_UINT8(100, mid);
    }

    // ------------------------------------------------------------ toStrip --
    // The strip's measured response (docs/sim-calibration.md), in steps of
    // light: what toStrip() has to undo.
    float lightOf(uint8_t byte, int channel) {
        static const float low[3][3] = {{0.0f, 0.14f, 0.86f}, {0.0f, 0.27f, 1.03f}, {0.0f, 0.2f, 1.0f}};
        static const float loss[3] = {1.2f, 1.0f, 1.0f};
        return byte < 3 ? low[channel][byte] : byte - loss[channel];
    }

    uint8_t channelOf(const CRGB& c, int channel) { return channel == 0 ? c.r : channel == 1 ? c.g : c.b; }

    CRGB grey(uint8_t v) { return CRGB(v, v, v); }

    // At full brightness the frame must reach the strip as drawn, only lifted
    // by the step each channel loses: green and blue exactly one, red one or
    // two (it loses 1.2). Black and full stay put.
    void test_full_brightness_is_the_frame() {
        for (int v = 0; v < 256; ++v) {
            const CRGB o = toStrip(grey(uint8_t(v)), 255);
            if (v == 0 || v == 255) {
                TEST_ASSERT_EQUAL_UINT8(v, o.r);
                TEST_ASSERT_EQUAL_UINT8(v, o.g);
                TEST_ASSERT_EQUAL_UINT8(v, o.b);
            } else if (v >= 3) {
                TEST_ASSERT_EQUAL_UINT8(v + 1, o.g);
                TEST_ASSERT_EQUAL_UINT8(v + 1, o.b);
                TEST_ASSERT_TRUE(o.r == v + 1 || o.r == v + 2);
            }
        }
    }

    void test_black_stays_black() {
        for (int b = 0; b < 256; ++b) {
            const CRGB o = toStrip(CRGB::Black, uint8_t(b));
            TEST_ASSERT_EQUAL_UINT8(0, o.r | o.g | o.b);
        }
    }

    // A bright colour gets, on each channel, the byte whose light is closest
    // to v * brightness / 255 steps: half a step off at most.
    void test_bright_light_is_proportional() {
        const uint8_t brightness[] = {64, 128, 200, 255};
        const uint8_t values[] = {64, 100, 127, 128, 180, 255};
        for (uint8_t b : brightness)
            for (uint8_t v : values)
                for (int ch = 0; ch < 3; ++ch) {
                    const float want = fminf(v * b / 255.0f, lightOf(255, ch));
                    const float got = lightOf(channelOf(toStrip(grey(v), b), ch), ch);
                    TEST_ASSERT_FLOAT_WITHIN(0.51f, want, got);
                }
    }

    // How far a pixel's hue is from the colour asked for: the sum over the
    // channels of the difference in their share of the light, 0..2.
    float hueError(const CRGB& asked, uint8_t b, const CRGB& shown) {
        float want[3], got[3], sumWant = 0, sumGot = 0;
        for (int ch = 0; ch < 3; ++ch) {
            want[ch] = channelOf(asked, ch) * b / 255.0f;
            got[ch] = lightOf(channelOf(shown, ch), ch);
            sumWant += want[ch];
            sumGot += got[ch];
        }
        if (sumGot == 0) return 2;
        float e = 0;
        for (int ch = 0; ch < 3; ++ch) e += fabsf(got[ch] / sumGot - want[ch] / sumWant);
        return e;
    }

    CRGB roundEach(const CRGB& c, uint8_t b) {
        uint8_t out[3];
        for (int ch = 0; ch < 3; ++ch) {
            const float want = channelOf(c, ch) * b / 255.0f;
            int best = 0;
            for (int v = 1; v < 256; ++v)
                if (fabsf(lightOf(uint8_t(v), ch) - want) < fabsf(lightOf(uint8_t(best), ch) - want)) best = v;
            out[ch] = uint8_t(best);
        }
        return CRGB(out[0], out[1], out[2]);
    }

    // The case that started it: warm white at 1-3 % (brightness 1) rounded
    // channel by channel is (2, 1, 1) and shows pink. Matched by hue it is
    // (3, 2, 1) - the same colour, a little brighter.
    void test_dim_warm_white_keeps_its_hue() {
        const CRGB warm(255, 144, 32);
        TEST_ASSERT_TRUE(roundEach(warm, 1) == CRGB(2, 1, 1));
        TEST_ASSERT_TRUE(hueError(warm, 1, CRGB(2, 1, 1)) > 0.2f);
        const CRGB o = toStrip(warm, 1);
        TEST_ASSERT_TRUE(o == CRGB(3, 2, 1));
        TEST_ASSERT_TRUE(hueError(warm, 1, o) < 0.05f);
    }

    // What toStrip() trades off for a dim colour: hue error plus 0.4 of how
    // far the brightness moved, |ln(got / want)|.
    float matchError(const CRGB& asked, uint8_t b, const CRGB& shown) {
        float want = 0, got = 0;
        for (int ch = 0; ch < 3; ++ch) {
            want += channelOf(asked, ch) * b / 255.0f;
            got += lightOf(channelOf(shown, ch), ch);
        }
        return got == 0 ? 10 : hueError(asked, b, shown) + 0.4f * fabsf(logf(got / want));
    }

    // Over the colour wheel and at every dim brightness the match is never
    // worse than rounding each channel would give, and the light stays
    // within the scales tried (0.875..2) and a rounding step.
    void test_dim_colours_keep_their_hue() {
        for (int h = 0; h < 256; h += 8)
            for (uint8_t sat : {uint8_t(255), uint8_t(170), uint8_t(100)})
                for (uint8_t b : {uint8_t(1), uint8_t(2), uint8_t(3), uint8_t(5), uint8_t(8), uint8_t(12)}) {
                    CRGB c;
                    hsv2rgb_rainbow(CHSV(uint8_t(h), sat, 255), c);
                    const CRGB o = toStrip(c, b);
                    const CRGB r = roundEach(c, b);
                    if (r == CRGB::Black) continue;
                    char msg[160];
                    snprintf(msg, sizeof msg, "c=(%d,%d,%d) b=%d out=(%d,%d,%d) round=(%d,%d,%d) error %.3f vs %.3f",
                             c.r, c.g, c.b, b, o.r, o.g, o.b, r.r, r.g, r.b, matchError(c, b, o), matchError(c, b, r));
                    // 0.06: toStrip() takes ln from a 16-entry log2 table and
                    // matches the light rounded to 1/16 of a step
                    TEST_ASSERT_TRUE_MESSAGE(matchError(c, b, o) <= matchError(c, b, r) + 0.06f, msg);
                    float want = 0, got = 0;
                    for (int ch = 0; ch < 3; ++ch) {
                        want += channelOf(c, ch) * b / 255.0f;
                        got += lightOf(channelOf(o, ch), ch);
                    }
                    snprintf(msg, sizeof msg, "c=(%d,%d,%d) b=%d out=(%d,%d,%d) light %.2f want %.2f", c.r, c.g, c.b, b, o.r, o.g, o.b, got, want);
                    TEST_ASSERT_TRUE_MESSAGE(got >= 0.35f * want && got <= 2.0f * want + 1.1f, msg);
                }
    }

    // Greys too dark for the strip go dark; none of them may light red and blue
    // without green (bytes (1,0,1), a purple glow at the end of white trails).
    void test_dark_greys_never_turn_purple() {
        for (int b = 1; b <= 40; ++b)
            for (int v = 0; v < 256; ++v) {
                const CRGB o = toStrip(CRGB(uint8_t(v), uint8_t(v), uint8_t(v)), uint8_t(b));
                char msg[80];
                snprintf(msg, sizeof msg, "grey %d b=%d out=(%d,%d,%d)", v, b, o.r, o.g, o.b);
                TEST_ASSERT_TRUE_MESSAGE(o.g != 0 || (o.r == 0 && o.b == 0), msg);
            }
        TEST_ASSERT_TRUE(toStrip(CRGB(12, 12, 12), 1) == CRGB::Black);
        // A saturated colour this dark still glows in its own hue.
        TEST_ASSERT_TRUE(toStrip(CRGB(16, 0, 0), 1) == CRGB(1, 0, 0));
    }

    // The driver's cache must never show a colour toStrip() would not: run
    // a mix of colours and brightnesses through one cache, out of order - a
    // key is light, not colour, so it holds across brightnesses.
    void test_cache_gives_what_toStrip_gives() {
        StripCache cache;
        for (int round = 0; round < 3; ++round)
            for (uint8_t b : {uint8_t(1), uint8_t(3), uint8_t(8), uint8_t(40), uint8_t(255), uint8_t(2)})
                for (int i = 0; i < 400; ++i) {
                    const CRGB c(uint8_t(i * 37 + round), uint8_t(i * 101), uint8_t(i * 13 + 7));
                    TEST_ASSERT_TRUE(cache(c, b) == toStrip(c, b));
                }
    }
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_ends_of_the_scale);
    RUN_TEST(test_lowest_setting_is_lit);
    RUN_TEST(test_monotonic);
    RUN_TEST(test_perceptual_midpoint);
    RUN_TEST(test_full_brightness_is_the_frame);
    RUN_TEST(test_black_stays_black);
    RUN_TEST(test_bright_light_is_proportional);
    RUN_TEST(test_dim_warm_white_keeps_its_hue);
    RUN_TEST(test_dim_colours_keep_their_hue);
    RUN_TEST(test_dark_greys_never_turn_purple);
    RUN_TEST(test_cache_gives_what_toStrip_gives);
    return UNITY_END();
}
