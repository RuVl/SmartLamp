// Host tests of the whole lamp - app::Lamp on the simulator's HAL - by a clock
// of the test's own: what it shows and what it saves at a given hour. A new
// Lamp on the same database is the lamp after a power cut.

#include <unity.h>

#include <memory>

#include "app/Keys.h"
#include "app/Lamp.h"
#include "hal/Storage.h"
#include "sim/hal/SimClock.h"
#include "sim/hal/SimFrame.h"

namespace {
    constexpr uint32_t kMinute = 60000;

    int32_t saved(uint32_t key) { return hal::storage().getInt(key, -1); }

    struct Rig {
        core::Clock clock;
        int64_t startS;      // local time at now == 0
        uint32_t now = 0;
        std::unique_ptr<app::Lamp> lamp;

        // Monday, 5 January 2026, plus days.
        Rig(int hour, int minute, int day = 0) : startS(1767571200LL + (day * 24 + hour) * 3600LL + minute * 60) {
            hal::simClock(&clock);
            for (const uint32_t key : {app::keys::kPower, app::keys::kNight}) hal::storage().setInt(key, key == app::keys::kPower);
            hal::storage().setInt(app::keys::kBrightness, 50);
            hal::storage().setInt(app::keys::kEffect, int32_t(core::Registry::find("Белый свет")->id()));
            boot();
        }
        ~Rig() { hal::simClock(nullptr); }

        void tellTime() { clock = core::civilTime(startS + now / 1000, 0, uint16_t(now % 1000)); }

        void boot(bool timeKnown = true) {
            clock.valid = false;
            if (timeKnown) tellTime();
            lamp = std::make_unique<app::Lamp>();
            lamp->begin();
        }

        void run(uint32_t ms, uint32_t stepMs = 50) {
            for (uint32_t t = 0; t < ms; t += stepMs) {
                now += stepMs;
                if (clock.valid) tellTime();
                lamp->tick(now);
                lamp->render(now);
            }
        }

        // The sum of all bytes on the strip.
        uint32_t light() const {
            uint8_t rgb[MATRIX_WIDTH * MATRIX_HEIGHT * 3];
            hal::simSnapshot(rgb, lamp->indexMap());
            uint32_t sum = 0;
            for (const uint8_t v : rgb) sum += v;
            return sum;
        }
    };

    void test_sleep_ends_dark_and_keeps_the_brightness() {
        Rig rig(23, 0);
        rig.run(2000);
        const uint32_t before = rig.light();
        TEST_ASSERT_GREATER_THAN_UINT32(1000, before);
        rig.lamp->sleep(15);
        uint32_t last = before + 256;
        for (int i = 0; i < 15 * 60; ++i) {
            rig.run(1000);
            // The match by hue may lift a dim colour by a step, not more.
            TEST_ASSERT_LESS_OR_EQUAL_UINT32(last + 512, rig.light());
            last = rig.light();
        }
        rig.run(1000);
        TEST_ASSERT_EQUAL_UINT32(0, rig.light());
        TEST_ASSERT_FALSE(rig.lamp->isOn());
        TEST_ASSERT_EQUAL_INT32(50, saved(app::keys::kBrightness));
        for (int i = 0; i < 40; ++i) { // and no flash after
            rig.run(50);
            TEST_ASSERT_EQUAL_UINT32(0, rig.light());
        }
        rig.lamp->setPower(true);
        rig.run(2000);
        TEST_ASSERT_EQUAL_UINT32(before, rig.light());
    }

    void test_power_cut_during_sleep_comes_back_dark() {
        Rig rig(23, 0);
        rig.lamp->sleep(30);
        rig.run(25 * kMinute);
        rig.boot();
        rig.run(2000);
        TEST_ASSERT_FALSE(rig.lamp->isOn());
        TEST_ASSERT_EQUAL_UINT32(0, rig.light());
        // Switched on, it is an ordinary lamp again, also after another cut.
        rig.lamp->setPower(true);
        rig.run(2000);
        rig.boot();
        rig.run(2000);
        TEST_ASSERT_TRUE(rig.lamp->isOn());
        TEST_ASSERT_GREATER_THAN_UINT32(1000, rig.light());
    }

    void test_command_during_the_fade_keeps_the_lamp_on() {
        Rig rig(23, 0);
        rig.run(2000);
        const uint32_t before = rig.light();
        rig.lamp->sleep(15);
        rig.run(14 * kMinute);
        TEST_ASSERT_LESS_THAN_UINT32(before / 8, rig.light());
        rig.lamp->setPower(true); // it is on already: still a word from a person
        rig.run(2000);
        TEST_ASSERT_EQUAL_UINT32(before, rig.light());
        rig.run(10 * kMinute);
        TEST_ASSERT_TRUE(rig.lamp->isOn());
    }

    void test_no_status_pixel_in_the_fade() {
        Rig rig(23, 0);
        rig.lamp->setStatus(app::Status::NoWifi);
        rig.lamp->sleep(15);
        rig.run(15 * kMinute - 3000);
        TEST_ASSERT_LESS_THAN_UINT32(30, rig.light());
    }
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_sleep_ends_dark_and_keeps_the_brightness);
    RUN_TEST(test_power_cut_during_sleep_comes_back_dark);
    RUN_TEST(test_command_during_the_fade_keeps_the_lamp_on);
    RUN_TEST(test_no_status_pixel_in_the_fade);
    return UNITY_END();
}
