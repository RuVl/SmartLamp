// Host tests for what the lamp does by itself (core/Routine.h): the logic
// alone, a step at a time. test_lamp runs the same through the whole lamp.

#include <unity.h>

#include "core/PostFX.h"
#include "core/Routine.h"

using namespace core;

namespace {
    constexpr uint32_t kMinute = 60000;

    // A lamp that is on, stepped twenty times a second.
    struct Rig {
        Routine r;
        uint32_t now;
        bool on = true;
        bool expired = false;

        explicit Rig(uint32_t start = 1000) : now(start) {}

        void run(uint32_t ms) {
            for (uint32_t t = 0; t < ms; t += 50) {
                now += 50;
                if (r.step(now, 50, on, false)) {
                    expired = true;
                    on = false;
                }
            }
        }
    };

    void test_no_timer_no_change() {
        Rig rig;
        rig.run(kMinute);
        for (int b = 0; b < 256; ++b) TEST_ASSERT_EQUAL_UINT16(b * 256, rig.r.light(uint8_t(b)));
        TEST_ASSERT_FALSE(rig.expired);
        TEST_ASSERT_EQUAL_UINT8(0, rig.r.sleepLeft());
    }

    void test_sleep_holds_then_fades_to_dark(uint32_t start) {
        Rig rig(start);
        rig.r.sleep(30);
        rig.run(20 * kMinute - 1000);
        TEST_ASSERT_EQUAL_UINT16(200 * 256, rig.r.light(200)); // two thirds as it was
        TEST_ASSERT_FALSE(rig.r.fading());
        uint16_t last = rig.r.light(200);
        for (int s = 0; s < 599; ++s) {
            rig.run(1000);
            const uint16_t light = rig.r.light(200);
            TEST_ASSERT_LESS_OR_EQUAL_UINT16(last, light);
            TEST_ASSERT_LESS_THAN_UINT16(256, last - light); // no step anybody could see
            last = light;
        }
        TEST_ASSERT_TRUE(rig.r.looksOff());
        TEST_ASSERT_FALSE(rig.expired);
        rig.run(3000);
        TEST_ASSERT_TRUE(rig.expired);
        TEST_ASSERT_EQUAL_UINT8(0, rig.r.sleepLeft());
    }

    void test_sleep() { test_sleep_holds_then_fades_to_dark(1000); }
    void test_sleep_across_the_millis_wrap() { test_sleep_holds_then_fades_to_dark(0xFFFFFFFFu - 25 * kMinute); }

    void test_long_timer_fades_for_twenty_minutes() {
        Rig rig;
        rig.r.sleep(90);
        rig.run(69 * kMinute + 100);
        TEST_ASSERT_FALSE(rig.r.fading());
        TEST_ASSERT_EQUAL_UINT8(21, rig.r.sleepLeft());
        rig.run(2 * kMinute);
        TEST_ASSERT_TRUE(rig.r.fading());
    }

    void test_touch_counts_only_in_the_fade() {
        Rig rig;
        rig.r.sleep(30);
        rig.run(5 * kMinute + 100);
        rig.r.touch(); // picks an effect, turns it down: still going to sleep
        rig.run(kMinute);
        TEST_ASSERT_EQUAL_UINT8(24, rig.r.sleepLeft());
        rig.run(20 * kMinute);
        TEST_ASSERT_TRUE(rig.r.fading());
        const uint16_t dimmed = rig.r.light(255);
        TEST_ASSERT_LESS_THAN_UINT16(100 * 256, dimmed);
        rig.r.touch();
        rig.run(50);
        TEST_ASSERT_LESS_THAN_UINT16(dimmed + 20 * 256, rig.r.light(255)); // no flash
        rig.run(1000);
        TEST_ASSERT_EQUAL_UINT16(255 * 256, rig.r.light(255));
        TEST_ASSERT_EQUAL_UINT8(0, rig.r.sleepLeft());
        rig.run(60 * kMinute);
        TEST_ASSERT_FALSE(rig.expired);
    }

    void test_switching_off_or_zero_calls_it_off() {
        Rig rig;
        rig.r.sleep(15);
        rig.run(kMinute);
        rig.on = false;
        rig.run(1000);
        rig.on = true;
        rig.run(30 * kMinute);
        TEST_ASSERT_FALSE(rig.expired);
        rig.r.sleep(15);
        rig.run(14 * kMinute);
        rig.r.sleep(0);
        rig.run(30 * kMinute);
        TEST_ASSERT_FALSE(rig.expired);
        TEST_ASSERT_EQUAL_UINT16(256, rig.r.light(1));
    }

    void test_same_number_again_starts_over() {
        Rig rig;
        rig.r.sleep(15);
        rig.run(14 * kMinute);
        rig.r.sleep(15);
        rig.run(2000);
        TEST_ASSERT_EQUAL_UINT8(15, rig.r.sleepLeft());
        TEST_ASSERT_EQUAL_UINT16(255 * 256, rig.r.light(255));
    }

    void test_nothing_brightens_a_lamp_going_out() {
        Rig rig;
        rig.r.sleep(15);
        rig.run(15 * kMinute - 5000);
        const uint16_t dark = rig.r.light(255);
        rig.r.touch();
        for (int i = 0; i < 6; ++i) rig.r.step(rig.now += 50, 50, false, true);
        TEST_ASSERT_LESS_OR_EQUAL_UINT16(dark, rig.r.light(255));
    }

    // The fraction handed to toStrip(): between two steps of brightness the
    // light lies between theirs, and none is as it was without it.
    void test_fraction_is_between_steps() {
        for (int b = 1; b < 255; ++b)
            for (int v = 0; v < 256; v += 5) {
                const CRGB c{uint8_t(v), uint8_t(v), uint8_t(v)};
                TEST_ASSERT_TRUE(toStrip(c, uint8_t(b), 0) == toStrip(c, uint8_t(b)));
                if (v * b < 255 * 8) continue; // matched by hue: not monotonic by design
                const CRGB lo = toStrip(c, uint8_t(b)), mid = toStrip(c, uint8_t(b), 128), hi = toStrip(c, uint8_t(b + 1));
                TEST_ASSERT_TRUE(lo.g <= mid.g && mid.g <= hi.g);
            }
        TEST_ASSERT_TRUE(toStrip(CRGB(255, 255, 255), 255, 255) == CRGB(255, 255, 255));
    }
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_no_timer_no_change);
    RUN_TEST(test_sleep);
    RUN_TEST(test_sleep_across_the_millis_wrap);
    RUN_TEST(test_long_timer_fades_for_twenty_minutes);
    RUN_TEST(test_touch_counts_only_in_the_fade);
    RUN_TEST(test_switching_off_or_zero_calls_it_off);
    RUN_TEST(test_same_number_again_starts_over);
    RUN_TEST(test_nothing_brightens_a_lamp_going_out);
    RUN_TEST(test_fraction_is_between_steps);
    return UNITY_END();
}
