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
            for (const uint32_t key : {app::keys::kPower, app::keys::kNight}) hal::storage().setInt(key, key == app::keys::kPower ? 1 : int32_t(core::QuietHours{}.word()));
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

    core::QuietHours quiet(uint8_t percent) {
        core::QuietHours q;
        q.percent = percent;
        return q;
    }

    void test_dark_lamp_shows_a_trouble_for_ten_minutes() {
        Rig rig(12, 0);
        rig.lamp->setStatus(app::Status::NoWifi);
        rig.lamp->setPower(false);
        uint32_t most = 0;
        for (int i = 0; i < 9 * 60; ++i) {
            rig.run(1000);
            if (rig.light() > most) most = rig.light();
        }
        TEST_ASSERT_GREATER_THAN_UINT32(10, most);
        // The access point comes and goes meanwhile: the same trouble.
        rig.lamp->setStatus(app::Status::AccessPoint);
        rig.run(2 * kMinute);
        for (int i = 0; i < 1000; ++i) {
            rig.run(50);
            TEST_ASSERT_EQUAL_UINT32(0, rig.light());
        }
        rig.lamp->setStatus(app::Status::Updating);
        rig.run(1000);
        TEST_ASSERT_GREATER_THAN_UINT32(0, rig.light());
        // Solved and back again: a new one.
        rig.lamp->setStatus(app::Status::Ok);
        rig.run(1000);
        rig.lamp->setStatus(app::Status::NoWifi);
        rig.run(1000);
        TEST_ASSERT_GREATER_THAN_UINT32(0, rig.light());
    }

    void test_quiet_night() {
        Rig rig(22, 59);
        rig.lamp->setQuietHours(quiet(10));
        rig.run(20000);
        const uint32_t evening = rig.light();
        rig.run(kMinute);
        const uint32_t night = rig.light();
        TEST_ASSERT_LESS_THAN_UINT32(evening / 5, night);
        TEST_ASSERT_GREATER_THAN_UINT32(0, night);
        rig.lamp->setBrightness(80); // saved, but no brighter now
        rig.run(1000);
        TEST_ASSERT_EQUAL_UINT32(night, rig.light());
        TEST_ASSERT_EQUAL_INT32(80, saved(app::keys::kBrightness));
        // Switched off it is dark, whatever is wrong with the network.
        rig.lamp->setPower(false);
        rig.lamp->setStatus(app::Status::NoBroker);
        rig.run(1000);
        for (int i = 0; i < 200; ++i) {
            rig.run(50);
            TEST_ASSERT_EQUAL_UINT32(0, rig.light());
        }
    }

    void test_power_cut_in_quiet_hours_does_not_dazzle() {
        Rig rig(3, 0);
        rig.lamp->setQuietHours(quiet(10));
        rig.run(20000);
        const uint32_t night = rig.light();
        const uint32_t bootedAt = rig.now;
        rig.startS += bootedAt / 1000; // the board counts from zero again
        rig.now = 0;
        rig.boot(false);
        for (int i = 0; i < 400; ++i) {
            rig.run(50);
            TEST_ASSERT_LESS_OR_EQUAL_UINT32(night, rig.light());
        }
        rig.tellTime();
        for (int i = 0; i < 400; ++i) {
            rig.run(50);
            TEST_ASSERT_LESS_OR_EQUAL_UINT32(night, rig.light());
        }
    }
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_sleep_ends_dark_and_keeps_the_brightness);
    RUN_TEST(test_power_cut_during_sleep_comes_back_dark);
    RUN_TEST(test_command_during_the_fade_keeps_the_lamp_on);
    RUN_TEST(test_no_status_pixel_in_the_fade);
    RUN_TEST(test_dark_lamp_shows_a_trouble_for_ten_minutes);
    RUN_TEST(test_quiet_night);
    RUN_TEST(test_power_cut_in_quiet_hours_does_not_dazzle);
    return UNITY_END();
}
