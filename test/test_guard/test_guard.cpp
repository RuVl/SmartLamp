// Host tests for the crash guard (src/modules/Guard.h): what the lamp does on
// the boot after a crash.

#include <unity.h>

#include "modules/Guard.h"

using namespace modules;

void setUp() {}
void tearDown() {}

namespace
{
    constexpr uint32_t kAurora = 0xA0, kIvy = 0x17, kFire = 0xF1;

    // Aurora and Ivy are modules, Fire is built in.
    bool isModule(uint32_t id) { return id == kAurora || id == kIvy; }

    // One run of the lamp: it boots, draws `effect`, and goes on until the
    // next boot, which is told how this run ended.
    struct Lamp
    {
        GuardRecord memory{0x12345678, 0x9ABCDEF0, 0x55555555}; // RTC memory after power-on: noise

        uint32_t build = 0xC4C1;

        GuardAction boot(bool afterCrash) { return guardBoot(memory, build, afterCrash, isModule); }
        void draws(uint32_t effect) { guardActive(memory, effect); }
    };
}

void test_a_clean_boot_loads_everything()
{
    Lamp lamp;
    TEST_ASSERT_TRUE(lamp.boot(false) == GuardAction{});
}

void test_one_crash_is_forgiven()
{
    Lamp lamp;
    lamp.boot(false);
    lamp.draws(kAurora);
    TEST_ASSERT_TRUE(lamp.boot(true) == GuardAction{});
}

void test_two_crashes_of_one_module_switch_it_off()
{
    Lamp lamp;
    lamp.boot(false);
    lamp.draws(kAurora);
    lamp.boot(true);
    lamp.draws(kAurora);
    const GuardAction a = lamp.boot(true);
    TEST_ASSERT_TRUE(a.kind == GuardAction::SwitchOff);
    TEST_ASSERT_EQUAL_HEX32(kAurora, a.effect);

    // The count starts over for whatever runs next.
    lamp.draws(kIvy);
    TEST_ASSERT_TRUE(lamp.boot(true) == GuardAction{});
}

void test_two_crashes_of_different_modules_blame_nobody()
{
    Lamp lamp;
    lamp.boot(false);
    lamp.draws(kAurora);
    lamp.boot(true);
    lamp.draws(kIvy);
    TEST_ASSERT_TRUE(lamp.boot(true).kind == GuardAction::SkipAll);
}

void test_a_built_in_effect_is_not_switched_off()
{
    Lamp lamp;
    lamp.boot(false);
    lamp.draws(kFire);
    lamp.boot(true);
    lamp.draws(kFire);
    TEST_ASSERT_TRUE(lamp.boot(true).kind == GuardAction::SkipAll);
    // For one start only.
    TEST_ASSERT_TRUE(lamp.boot(false) == GuardAction{});
}

void test_a_crash_before_any_effect_blames_nobody()
{
    Lamp lamp;
    lamp.boot(false);
    lamp.draws(kAurora);
    lamp.boot(true); // and dies again before the effect is built
    TEST_ASSERT_TRUE(lamp.boot(true).kind == GuardAction::SkipAll);
}

void test_a_restart_in_between_clears_the_count()
{
    Lamp lamp;
    lamp.boot(false);
    lamp.draws(kAurora);
    lamp.boot(true);
    lamp.draws(kAurora);
    lamp.boot(false);
    lamp.draws(kAurora);
    TEST_ASSERT_TRUE(lamp.boot(true) == GuardAction{});
}

void test_a_long_quiet_run_clears_the_count()
{
    Lamp lamp;
    lamp.boot(false);
    lamp.draws(kAurora);
    lamp.boot(true);
    lamp.draws(kAurora);
    guardStable(lamp.memory);
    TEST_ASSERT_TRUE(lamp.boot(true) == GuardAction{});
    lamp.draws(kAurora);
    TEST_ASSERT_TRUE(lamp.boot(true).kind == GuardAction::SwitchOff);
}

// An update that fails, and the old firmware brought back by a reset that looks
// like a crash (docs/rollback.md).
void test_the_crashes_of_a_failed_update_are_not_the_old_firmwares()
{
    for (int crashesInLoop = 0; crashesInLoop <= 5; ++crashesInLoop)
    {
        Lamp lamp;
        lamp.boot(false);
        lamp.draws(kAurora);
        lamp.boot(true); // one of its own, not five minutes ago
        lamp.draws(kAurora);
        guardClosed(lamp.memory);

        // None: the new one hangs before it looks at the record.
        lamp.build = 0xBAD;
        for (int i = 0; i < crashesInLoop; ++i)
        {
            lamp.boot(i != 0);
            lamp.draws(kAurora);
        }

        lamp.build = 0xC4C1;
        TEST_ASSERT_TRUE(lamp.boot(true) == GuardAction{});
        lamp.draws(kAurora);
        TEST_ASSERT_TRUE(lamp.boot(true) == GuardAction{}); // the first of its own
        lamp.draws(kAurora);
        TEST_ASSERT_TRUE(lamp.boot(true).kind == GuardAction::SwitchOff);
    }
}

// What the chip reports, and what custom_crash_callback() leaves behind.
void test_what_counts_as_a_crash()
{
    const uint32_t noise = 0x5A5A1234;
    TEST_ASSERT_FALSE(endedInCrash(0, noise)); // power on
    TEST_ASSERT_TRUE(endedInCrash(1, noise));  // hardware watchdog: no callback
    TEST_ASSERT_TRUE(endedInCrash(2, kCrashMark)); // exception
    TEST_ASSERT_TRUE(endedInCrash(3, kCrashMark)); // software watchdog
    TEST_ASSERT_TRUE(endedInCrash(4, kCrashMark)); // abort(), a failed new, the stack check
    TEST_ASSERT_FALSE(endedInCrash(4, 0));         // ESP.restart()
    TEST_ASSERT_FALSE(endedInCrash(6, 0));         // the reset button
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_a_clean_boot_loads_everything);
    RUN_TEST(test_one_crash_is_forgiven);
    RUN_TEST(test_two_crashes_of_one_module_switch_it_off);
    RUN_TEST(test_two_crashes_of_different_modules_blame_nobody);
    RUN_TEST(test_a_built_in_effect_is_not_switched_off);
    RUN_TEST(test_a_crash_before_any_effect_blames_nobody);
    RUN_TEST(test_a_restart_in_between_clears_the_count);
    RUN_TEST(test_a_long_quiet_run_clears_the_count);
    RUN_TEST(test_the_crashes_of_a_failed_update_are_not_the_old_firmwares);
    RUN_TEST(test_what_counts_as_a_crash);
    return UNITY_END();
}
