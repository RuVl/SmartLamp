// Host tests for the perceptual slider map (core/Curve.h): the endpoints an
// effect author picks are hit exactly, and equal slider steps are equal ratios.

#include <unity.h>

#include <stdint.h>

#include "core/Curve.h"

using namespace core;

namespace {
    void test_endpoints_are_exact() {
        TEST_ASSERT_EQUAL_UINT16(400, sliderMap(1, 400, 15));
        TEST_ASSERT_EQUAL_UINT16(15, sliderMap(100, 400, 15));
        TEST_ASSERT_EQUAL_UINT16(2, sliderMap(1, 2, 200));
        TEST_ASSERT_EQUAL_UINT16(200, sliderMap(100, 2, 200));
        TEST_ASSERT_EQUAL_FLOAT(0.5f, sliderMapF(1, 0.5f, 8.0f));
        TEST_ASSERT_EQUAL_FLOAT(8.0f, sliderMapF(100, 0.5f, 8.0f));
    }

    // Exponential: the middle of the slider is the geometric mean, and equal
    // slider steps are equal ratios - which is what the eye sees as equal.
    void test_middle_is_geometric_mean() {
        TEST_ASSERT_FLOAT_WITHIN(0.01f, 10.0f, expMapF(50, 0, 100, 1.0f, 100.0f));
        TEST_ASSERT_FLOAT_WITHIN(0.01f, 10.0f, expMapF(50, 0, 100, 100.0f, 1.0f));
        const float a = expMapF(10, 0, 100, 1.0f, 100.0f);
        const float b = expMapF(20, 0, 100, 1.0f, 100.0f);
        const float c = expMapF(30, 0, 100, 1.0f, 100.0f);
        TEST_ASSERT_FLOAT_WITHIN(0.001f, b / a, c / b);
    }

    void test_monotonic_both_ways() {
        uint16_t up = 0;
        uint16_t down = UINT16_MAX;
        for (int16_t v = 1; v <= 100; ++v) {
            const uint16_t u = sliderMap(v, 3, 3000);
            const uint16_t d = sliderMap(v, 3000, 3);
            TEST_ASSERT_TRUE(u >= up);
            TEST_ASSERT_TRUE(d <= down);
            up = u;
            down = d;
        }
    }

    void test_out_of_range_is_clamped() {
        TEST_ASSERT_EQUAL_UINT16(400, sliderMap(-5, 400, 15));
        TEST_ASSERT_EQUAL_UINT16(400, sliderMap(0, 400, 15));
        TEST_ASSERT_EQUAL_UINT16(15, sliderMap(1000, 400, 15));
        TEST_ASSERT_EQUAL_UINT16(7, expMap(5, 5, 5, 7, 70)); // empty range: lo
    }

    // No exponential passes through zero; the map degrades to linear.
    void test_zero_bound_falls_back_to_linear() {
        TEST_ASSERT_EQUAL_UINT16(0, expMap(0, 0, 100, 0, 100));
        TEST_ASSERT_EQUAL_UINT16(50, expMap(50, 0, 100, 0, 100));
        TEST_ASSERT_EQUAL_UINT16(100, expMap(100, 0, 100, 0, 100));
    }
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_endpoints_are_exact);
    RUN_TEST(test_middle_is_geometric_mean);
    RUN_TEST(test_monotonic_both_ways);
    RUN_TEST(test_out_of_range_is_clamped);
    RUN_TEST(test_zero_bound_falls_back_to_linear);
    return UNITY_END();
}
