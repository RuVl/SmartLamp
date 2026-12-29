// Host tests for the deferred settings write (core/SaveTimer.h).

#include <unity.h>

#include "core/SaveTimer.h"

using core::SaveTimer;

namespace {
    // The first moment in [from, to) take() says "write", or 0.
    uint32_t writtenAt(SaveTimer& t, uint32_t from, uint32_t to, bool dark = false) {
        for (uint32_t ms = from; ms != to; ms += 10)
            if (t.take(ms, dark)) return ms;
        return 0;
    }

    void test_a_slider_waits_for_quiet() {
        SaveTimer t;
        for (uint32_t ms = 1000; ms <= 5000; ms += 250) t.changed(ms);
        TEST_ASSERT_EQUAL_UINT32(15000, writtenAt(t, 5000, 30000));
        TEST_ASSERT_FALSE(t.pending());
        TEST_ASSERT_EQUAL_UINT32(0, writtenAt(t, 15010, 60000)); // once
    }

    void test_a_slider_waits_in_the_dark_too() {
        SaveTimer t;
        t.changed(1000);
        TEST_ASSERT_EQUAL_UINT32(11000, writtenAt(t, 1000, 30000, true));
    }

    void test_one_never_let_go_is_written_every_minute() {
        SaveTimer t;
        uint32_t at = 0;
        for (uint32_t ms = 1000; ms < 100000 && at == 0; ms += 250) {
            t.changed(ms);
            if (t.take(ms, false)) at = ms;
        }
        TEST_ASSERT_EQUAL_UINT32(61000, at);
    }

    void test_a_switch_goes_out_in_two_seconds() {
        SaveTimer t;
        t.changed(1000);
        t.urgent(1000);
        TEST_ASSERT_EQUAL_UINT32(3000, writtenAt(t, 1000, 30000));
        // The next effect within that time starts it again: no pause in the
        // middle of leafing through them.
        t.changed(40000);
        t.urgent(40000);
        TEST_ASSERT_EQUAL_UINT32(0, writtenAt(t, 40000, 41500));
        t.changed(41500);
        t.urgent(41500);
        TEST_ASSERT_EQUAL_UINT32(43500, writtenAt(t, 41500, 60000));
    }

    void test_the_dark_moment_is_used() {
        SaveTimer t;
        t.changed(1000);
        t.urgent(1000);
        TEST_ASSERT_FALSE(t.take(1290, false));
        TEST_ASSERT_TRUE(t.take(1300, true));
    }

    void test_nothing_changed_nothing_written() {
        SaveTimer t;
        t.urgent(1000); // the same effect chosen again
        TEST_ASSERT_EQUAL_UINT32(0, writtenAt(t, 1000, 90000, true));
        // And it does not make a later slider urgent.
        t.changed(90000);
        TEST_ASSERT_EQUAL_UINT32(100000, writtenAt(t, 90000, 120000));
    }

    void test_a_script_cannot_wear_the_flash() {
        SaveTimer t;
        uint32_t writes = 0;
        // A day of an effect change every three seconds.
        for (uint32_t ms = 0; ms < 86400000u; ms += 100) {
            if (ms % 3000 == 0) { t.changed(ms); t.urgent(ms); }
            if (t.take(ms, false)) ++writes;
        }
        // One a minute by either rule, plus the stock.
        TEST_ASSERT_LESS_THAN_UINT32(3000, writes);
    }

    void test_across_the_wrap() {
        SaveTimer t;
        const uint32_t start = 0xFFFFFC00u;
        t.take(start - 100, false);
        t.changed(start);
        t.urgent(start);
        TEST_ASSERT_FALSE(t.take(start + 1990, false));
        TEST_ASSERT_TRUE(t.take(start + 2000, false));
        t.changed(start);
        TEST_ASSERT_FALSE(t.take(start + 9990, false));
        TEST_ASSERT_TRUE(t.take(start + 10000, false));
    }
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_a_slider_waits_for_quiet);
    RUN_TEST(test_a_slider_waits_in_the_dark_too);
    RUN_TEST(test_one_never_let_go_is_written_every_minute);
    RUN_TEST(test_a_switch_goes_out_in_two_seconds);
    RUN_TEST(test_the_dark_moment_is_used);
    RUN_TEST(test_nothing_changed_nothing_written);
    RUN_TEST(test_a_script_cannot_wear_the_flash);
    RUN_TEST(test_across_the_wrap);
    return UNITY_END();
}
