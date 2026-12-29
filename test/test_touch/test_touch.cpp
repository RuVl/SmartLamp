// Host tests for core/TouchPad.h: which levels on the pad's line are a finger.

#include <unity.h>

#include "core/TouchPad.h"

using core::TouchPad;

namespace {
    // Holds the line at one level for a while, polled every 5 ms; how long a
    // touch was reported meanwhile, in ms.
    struct Line {
        TouchPad pad;
        uint32_t now = 1;

        uint32_t hold(bool high, uint32_t ms) {
            uint32_t touched = 0;
            for (uint32_t t = 0; t < ms; t += 5, now += 5)
                if (pad.touched(high, now)) touched += 5;
            return touched;
        }
    };

    void test_a_good_pad() {
        Line l;
        TEST_ASSERT_EQUAL_UINT32(0, l.hold(false, 2000));
        TEST_ASSERT_TRUE(l.pad.ready());
        TEST_ASSERT_FALSE(l.pad.restsHigh());
        TEST_ASSERT_EQUAL_UINT32(100, l.hold(true, 100)); // a tap, in full
        TEST_ASSERT_EQUAL_UINT32(0, l.hold(false, 500));
        TEST_ASSERT_EQUAL_UINT32(4000, l.hold(true, 4000)); // a brightness sweep
        TEST_ASSERT_EQUAL_UINT32(0, l.hold(false, 500));
    }

    void test_a_line_high_from_the_start_is_never_a_touch() {
        Line l; // a broken wire on the pull-up
        TEST_ASSERT_EQUAL_UINT32(0, l.hold(true, 3600000));
    }

    void test_an_inverted_module() {
        Line l;
        l.hold(true, 15000);
        TEST_ASSERT_TRUE(l.pad.restsHigh());
        TEST_ASSERT_EQUAL_UINT32(100, l.hold(false, 100));
        TEST_ASSERT_EQUAL_UINT32(0, l.hold(true, 500));
    }

    void test_a_finger_on_the_pad_at_power_up() {
        Line l;
        TEST_ASSERT_EQUAL_UINT32(0, l.hold(true, 5000));
        TEST_ASSERT_EQUAL_UINT32(0, l.hold(false, 2000));
        TEST_ASSERT_FALSE(l.pad.restsHigh());
        TEST_ASSERT_EQUAL_UINT32(200, l.hold(true, 200));
    }

    void test_a_stuck_line_lets_go_and_recovers() {
        Line l;
        l.hold(false, 2000);
        TEST_ASSERT_EQUAL_UINT32(TouchPad::kLongestTouchMs, l.hold(true, 3600000));
        TEST_ASSERT_EQUAL_UINT32(0, l.hold(false, 500));
        TEST_ASSERT_EQUAL_UINT32(100, l.hold(true, 100));
    }

    void test_a_wire_that_makes_contact_again() {
        Line l;
        l.hold(true, 15000);
        // One false hold at most, then the line is learned anew.
        TEST_ASSERT_EQUAL_UINT32(TouchPad::kLongestTouchMs, l.hold(false, 70000));
        TEST_ASSERT_FALSE(l.pad.restsHigh());
        TEST_ASSERT_EQUAL_UINT32(100, l.hold(true, 100));
    }

    void test_chatter_from_the_start_is_no_gesture() {
        Line l;
        uint32_t touched = 0;
        for (int i = 0; i < 500; ++i) touched += l.hold(i % 2 == 0, 300);
        TEST_ASSERT_EQUAL_UINT32(0, touched);
    }

    void test_a_stuck_line_across_the_wrap() {
        TouchPad pad;
        pad.touched(false, 0);
        pad.touched(false, 1000);
        pad.touched(true, 2000);
        TEST_ASSERT_FALSE(pad.touched(true, 12000));
        TEST_ASSERT_FALSE(pad.touched(true, 2100)); // 49 days later
    }
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_a_good_pad);
    RUN_TEST(test_a_line_high_from_the_start_is_never_a_touch);
    RUN_TEST(test_an_inverted_module);
    RUN_TEST(test_a_finger_on_the_pad_at_power_up);
    RUN_TEST(test_a_stuck_line_lets_go_and_recovers);
    RUN_TEST(test_a_wire_that_makes_contact_again);
    RUN_TEST(test_chatter_from_the_start_is_no_gesture);
    RUN_TEST(test_a_stuck_line_across_the_wrap);
    return UNITY_END();
}
