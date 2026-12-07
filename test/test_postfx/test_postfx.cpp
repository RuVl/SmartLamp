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
        for (int v = 0; v < 256; ++v)
            for (uint8_t phase = 0; phase < 16; ++phase)
                for (uint16_t i = 0; i < 32; ++i) {
                    const CRGB o = toStrip(grey(uint8_t(v)), 255, i, phase);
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
        for (int b = 0; b < 256; ++b)
            for (uint8_t phase = 0; phase < 16; ++phase) {
                const CRGB o = toStrip(CRGB::Black, uint8_t(b), uint16_t(phase * 17), phase);
                TEST_ASSERT_EQUAL_UINT8(0, o.r | o.g | o.b);
            }
    }

    // Over its four-frame cycle every 2x2 cell gives the light asked for:
    // v * brightness / 255 steps, on every channel alike - which is what
    // keeps a dim colour its colour. The error is one dither step of the
    // byte, or the 15 % a steady byte may be off by.
    void test_mean_light_is_proportional() {
        const uint8_t brightness[] = {1, 2, 3, 5, 8, 20, 64, 128, 255};
        const uint8_t values[] = {1, 20, 60, 100, 127, 128, 180, 255};
        for (uint8_t b : brightness)
            for (uint8_t v : values)
                for (int ch = 0; ch < 3; ++ch)
                    for (uint16_t cell : {uint16_t(0), uint16_t(34), uint16_t(238)}) {
                        float sum = 0;
                        for (uint8_t phase = 0; phase < 4; ++phase)
                            for (uint16_t i : {cell, uint16_t(cell + 1), uint16_t(cell + 16), uint16_t(cell + 17)})
                                sum += lightOf(channelOf(toStrip(grey(v), b, i, phase), ch), ch);
                        // the strip tops out a step or so short of 255
                        const float want = fminf(v * b / 255.0f, lightOf(255, ch));
                        TEST_ASSERT_FLOAT_WITHIN(0.08f + 0.15f * want, want, sum / 16);
                    }
    }

    // A pixel repeats every four frames: the slowest it can flicker is a
    // quarter of the frame rate, 30 times a second on the board.
    void test_cycle_is_four_frames() {
        for (uint16_t i = 0; i < 256; i += 5)
            for (uint8_t phase = 0; phase < 16; ++phase) {
                const CRGB c(200, 150, 40);
                TEST_ASSERT_TRUE(toStrip(c, 1, i, phase) == toStrip(c, 1, i, uint8_t(phase + 4)));
                TEST_ASSERT_TRUE(toStrip(c, 3, i, phase) == toStrip(c, 3, i, uint8_t(phase + 4)));
            }
    }

    // In every frame each 4x4 block holds all 16 thresholds, so a flat
    // colour lights the same share of every block: the tube blends that into
    // an even field instead of a moving blotch. Green at 0.59 of a step sits
    // between 0.27 and 1.03, far from both, so it is dithered.
    void test_each_frame_spreads_evenly() {
        const uint8_t v = 150, b = 1;
        int expected = -1;
        for (uint8_t phase = 0; phase < 16; ++phase)
            for (int by = 0; by < 16; by += 4)
                for (int bx = 0; bx < 16; bx += 4) {
                    int up = 0;
                    for (int y = by; y < by + 4; ++y)
                        for (int x = bx; x < bx + 4; ++x) {
                            const uint8_t g = toStrip(grey(v), b, uint16_t(y * 16 + x), phase).g;
                            TEST_ASSERT_TRUE(g == 1 || g == 2);
                            up += g == 2;
                        }
                    if (expected < 0) expected = up;
                    TEST_ASSERT_EQUAL_INT(expected, up);
                }
        TEST_ASSERT_TRUE(expected > 0 && expected < 16);
    }

    // White never flickers: at every brightness each channel has a byte
    // within 15 % of its light, so no pixel changes from frame to frame.
    void test_white_holds_still() {
        for (int b = 1; b < 256; ++b)
            for (uint16_t i = 0; i < 256; i += 7) {
                const CRGB first = toStrip(CRGB::White, uint8_t(b), i, 0);
                for (uint8_t phase = 1; phase < 16; ++phase) {
                    const CRGB o = toStrip(CRGB::White, uint8_t(b), i, phase);
                    TEST_ASSERT_TRUE(o == first);
                }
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
    RUN_TEST(test_mean_light_is_proportional);
    RUN_TEST(test_cycle_is_four_frames);
    RUN_TEST(test_each_frame_spreads_evenly);
    RUN_TEST(test_white_holds_still);
    return UNITY_END();
}
