// Host tests of the whole lamp - app::Lamp on the simulator's HAL - by a clock
// of the test's own: what it shows and what it saves at a given hour. A new
// Lamp on the same database is the lamp after a power cut.

#include <unity.h>

#include <algorithm>
#include <memory>

#include "app/Keys.h"
#include "app/Lamp.h"
#include "hal/Storage.h"
#include "sim/hal/SimClock.h"
#include "sim/hal/SimFrame.h"
#include "sim/hal/SimTouch.h"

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
            hal::storage().setInt(app::keys::kPower, 1);
            hal::storage().setInt(app::keys::kNight, int32_t(core::QuietHours{}.pack()));
            hal::storage().setInt(app::keys::kAlarm, int32_t(core::Alarm{}.pack()));
            hal::storage().setInt(app::keys::kBrightness, 50);
            hal::storage().setInt(app::keys::kEffect, int32_t(core::Registry::find("Белый свет")->id()));
            boot();
        }
        ~Rig() { hal::simClock(nullptr); }

        void tellTime() { clock = core::civilTime(startS + now / 1000, 0, uint16_t(now % 1000)); }

        void boot(bool timeKnown = true, bool plain = false) {
            clock.valid = false;
            if (timeKnown) tellTime();
            lamp = std::make_unique<app::Lamp>();
            lamp->begin(plain);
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

    core::Alarm wake(int hour, int minute) {
        core::Alarm a;
        a.at = uint16_t(hour * 60 + minute);
        a.days = core::Alarm::Daily;
        return a;
    }

    void assertOwnersChoiceKept(bool on) {
        TEST_ASSERT_EQUAL_INT32(on, saved(app::keys::kPower));
        TEST_ASSERT_EQUAL_INT32(50, saved(app::keys::kBrightness));
        TEST_ASSERT_EQUAL_INT32(int32_t(core::Registry::find("Белый свет")->id()), saved(app::keys::kEffect));
    }

    void assertNothingSaved(bool on) {
        assertOwnersChoiceKept(on);
        const uint32_t sunrise = core::Registry::find("Рассвет")->id();
        for (const char* key : {"duration", "wake", "bri", "cycle"})
            TEST_ASSERT_EQUAL_INT32_MESSAGE(-1, saved(hal::paramKey(sunrise, core::Flash(key))), key);
    }

    void test_alarm_wakes_with_a_lamp_that_is_off() {
        Rig rig(6, 39);
        rig.lamp->setQuietHours(quiet(5));
        rig.lamp->setAlarm(wake(7, 0));
        rig.lamp->setPower(false);
        rig.run(kMinute);
        TEST_ASSERT_EQUAL_UINT32(0, rig.light());
        uint32_t last = 0;
        for (int m = 0; m < 20; ++m) {
            for (int s = 0; s < 60; ++s) {
                rig.run(1000);
                const uint32_t light = rig.light();
                // No jumps: 2 % of the day's light or a tenth of what there is.
                TEST_ASSERT_LESS_THAN_UINT32(last + last / 10 + 2000, light);
                last = light;
            }
        }
        TEST_ASSERT_GREATER_THAN_UINT32(40000, last); // all the supply gives, quiet hours or not
        TEST_ASSERT_TRUE(rig.lamp->dawn());
        TEST_ASSERT_FALSE(rig.lamp->isOn());
        TEST_ASSERT_FALSE(rig.lamp->hasParams());
        TEST_ASSERT_TRUE(rig.lamp->effect() == core::Registry::find("Белый свет"));
        assertNothingSaved(false);
        rig.run(28 * kMinute);
        // Out in one go: no flash in the dark room when the dawn hands over.
        for (uint32_t least = last, t = 0; t < 3 * kMinute; t += 50) {
            rig.run(50);
            TEST_ASSERT_LESS_OR_EQUAL_UINT32(least + least / 10 + 300, rig.light());
            if (rig.light() < least) least = rig.light();
        }
        TEST_ASSERT_EQUAL_UINT32(0, rig.light());
        for (int i = 0; i < 200; ++i) {
            rig.run(50);
            TEST_ASSERT_EQUAL_UINT32(0, rig.light());
        }
        assertNothingSaved(false);
    }

    void test_alarm_gives_a_lit_lamp_back() {
        Rig rig(6, 39);
        rig.lamp->setAlarm(wake(7, 0));
        rig.run(30000);
        const uint32_t before = rig.light();
        rig.run(20 * kMinute);
        TEST_ASSERT_TRUE(rig.lamp->dawn());
        rig.run(31 * kMinute);
        TEST_ASSERT_FALSE(rig.lamp->dawn());
        TEST_ASSERT_EQUAL_UINT32(before, rig.light());
        TEST_ASSERT_TRUE(rig.lamp->hasParams());
        assertNothingSaved(true);
    }

    void test_command_stops_the_dawn_and_counts() {
        Rig rig(6, 39);
        rig.lamp->setAlarm(wake(7, 0));
        rig.lamp->setPower(false);
        rig.run(15 * kMinute);
        TEST_ASSERT_GREATER_THAN_UINT32(1000, rig.light());
        rig.lamp->setPower(false); // it is off, and still: enough of this
        rig.run(1000);
        TEST_ASSERT_EQUAL_UINT32(0, rig.light());
        rig.run(20 * kMinute);
        TEST_ASSERT_EQUAL_UINT32(0, rig.light());
        rig.run(1440 * kMinute - 20 * kMinute, 100); // the next morning again
        TEST_ASSERT_TRUE(rig.lamp->dawn());
        rig.lamp->setPower(true); // and now the lamp itself
        rig.run(1000);
        TEST_ASSERT_FALSE(rig.lamp->dawn());
        TEST_ASSERT_TRUE(rig.lamp->isOn());
        TEST_ASSERT_TRUE(rig.lamp->hasParams());
        assertNothingSaved(true);
    }

    void test_own_sunrise_keeps_its_settings() {
        Rig rig(6, 39);
        rig.lamp->selectEffect("Рассвет");
        rig.run(1000);
        rig.lamp->setParam("duration", "33");
        rig.lamp->setAlarm(wake(7, 0));
        rig.run(10 * kMinute);
        TEST_ASSERT_TRUE(rig.lamp->dawn());
        rig.lamp->stopDawn();
        rig.run(1000);
        int duration = 0;
        rig.lamp->forEachParam([&](core::Param& p) { if (p.key().equals("duration")) duration = p.get(); });
        TEST_ASSERT_EQUAL_INT(33, duration);
    }

    void test_power_cut_during_the_dawn() {
        Rig rig(6, 39);
        rig.lamp->setAlarm(wake(7, 0));
        rig.lamp->setPower(false);
        rig.run(15 * kMinute);
        const uint32_t before = rig.light();
        rig.boot(false);
        rig.run(5000);
        TEST_ASSERT_EQUAL_UINT32(0, rig.light()); // dark until it knows the time
        rig.tellTime();
        rig.run(3000);
        TEST_ASSERT_TRUE(rig.lamp->dawn());
        TEST_ASSERT_GREATER_OR_EQUAL_UINT32(before, rig.light());
    }

    void test_switching_on_with_an_effect_does_not_flash_the_old_one() {
        Rig rig(12, 0);
        rig.lamp->setPower(false);
        rig.run(1000);
        rig.lamp->setPower(true); // as Home Assistant sends them, in one burst
        rig.lamp->selectEffect("Рассвет");
        uint32_t most = 0;
        for (int i = 0; i < 6; ++i) {
            rig.run(50);
            if (rig.light() > most) most = rig.light();
        }
        TEST_ASSERT_LESS_THAN_UINT32(8000, most); // white at 50 % is three times that
        rig.lamp->selectEffect("Белый свет");
        rig.run(1000);
    }

    // --- features that meet ---

    bool shows(const Rig& rig, const char* name) { return rig.lamp->selectedEffect() == core::Registry::find(name); }

    // The database of a lamp that had favourites and the carousel: three marks
    // and a change every five minutes, shuffled. Nothing reads it any more.
    void test_settings_of_the_shelved_carousel_change_nothing() {
        Rig rig(12, 0);
        const uint32_t left[] = {0x66617630, 0x66617631, 0x66617632, 0x6361726d, 0x73686666};
        const int32_t value[] = {int32_t(core::fnv1a("Рассвет")), int32_t(core::fnv1a("Огонь")),
                                 int32_t(core::fnv1a("Эффект из магазина")), 5, 1};
        for (int i = 0; i < 5; ++i) hal::storage().setInt(left[i], value[i]);
        rig.boot();
        rig.run(12 * kMinute);
        TEST_ASSERT_TRUE(shows(rig, "Белый свет"));
        assertOwnersChoiceKept(true);
        for (int i = 0; i < 5; ++i) TEST_ASSERT_EQUAL_INT32(value[i], saved(left[i]));

        // Two taps walk the whole catalogue in its order, and back to the start.
        const core::EffectInfo* const start = rig.lamp->selectedEffect();
        const core::EffectInfo* expected = start;
        do {
            expected = core::Registry::next(expected);
            hal::simTouch(hal::Gesture::DoubleClick);
            rig.run(50);
            TEST_ASSERT_TRUE(rig.lamp->selectedEffect() == expected);
            TEST_ASSERT_EQUAL_INT32(int32_t(expected->id()), saved(app::keys::kEffect));
        } while (expected != start);
        for (const uint32_t key : left) hal::storage().remove(key);
    }

    void test_call_in_quiet_hours_is_seen_and_does_not_dazzle() {
        Rig rig(2, 0);
        rig.lamp->setPower(false);
        rig.run(2000);
        rig.lamp->beacon().call(rig.now);
        uint32_t loud = 0;
        for (int i = 0; i < 600; ++i) {
            rig.run(50);
            loud = std::max(loud, rig.light());
        }
        rig.lamp->setQuietHours(quiet(3));
        rig.run(1000);
        uint32_t soft = 0;
        for (int i = 0; i < 600; ++i) {
            rig.run(50);
            soft = std::max(soft, rig.light());
        }
        TEST_ASSERT_GREATER_THAN_UINT32(0, soft);
        TEST_ASSERT_LESS_THAN_UINT32(loud, soft);
    }

    void test_one_touch_answers_and_stops_the_dawn() {
        Rig rig(6, 39);
        rig.lamp->setAlarm(wake(7, 0));
        rig.lamp->setPower(false);
        rig.run(10 * kMinute);
        rig.lamp->beacon().call(rig.now);
        rig.run(2000);
        hal::simTouch(hal::Gesture::Click);
        rig.run(5000);
        TEST_ASSERT_FALSE(rig.lamp->beacon().calling());
        TEST_ASSERT_TRUE(rig.lamp->takeBeacon() == app::BeaconOut::Answer);
        TEST_ASSERT_FALSE(rig.lamp->dawn());
        TEST_ASSERT_FALSE(rig.lamp->isOn());
        TEST_ASSERT_EQUAL_UINT32(0, rig.light());
        TEST_ASSERT_FALSE(rig.lamp->engaged());
    }

    void test_matrix_check_gives_the_lamp_back() {
        Rig rig(6, 39);
        rig.lamp->setPower(false);
        rig.run(1000);
        rig.lamp->checkMatrix();
        rig.run(3000);
        TEST_ASSERT_GREATER_THAN_UINT32(0, rig.light());
        TEST_ASSERT_TRUE(rig.lamp->effect() == core::Registry::find("Белый свет"));
        rig.run(25000);
        TEST_ASSERT_EQUAL_UINT32(0, rig.light());
        assertOwnersChoiceKept(false);

        // The alarm goes off in the middle of it: the dawn comes after.
        rig.lamp->setAlarm(wake(7, 0));
        rig.run(8 * kMinute);
        TEST_ASSERT_TRUE(rig.lamp->dawn());
        rig.lamp->checkMatrix();
        rig.run(30000);
        TEST_ASSERT_TRUE(rig.lamp->dawn());
        TEST_ASSERT_FALSE(rig.lamp->hasParams());
        TEST_ASSERT_GREATER_THAN_UINT32(0, rig.light());
        assertOwnersChoiceKept(false);
    }

    void test_after_repeated_crashes_nothing_brings_another_effect() {
        Rig rig(6, 39);
        rig.lamp->selectEffect("Рассвет"); // the owner's, and say it crashes
        rig.lamp->setAlarm(wake(7, 0));
        rig.boot(true, true);
        const int32_t alarm = saved(app::keys::kAlarm);
        for (int i = 0; i < 45 * 60; ++i) {
            if (i == 300) rig.lamp->beacon().call(rig.now);
            if (i == 400) hal::simTouch(hal::Gesture::Click);
            rig.run(1000);
            TEST_ASSERT_TRUE(rig.lamp->effect() == core::Registry::find("Белый свет"));
            TEST_ASSERT_FALSE(rig.lamp->dawn());
        }
        TEST_ASSERT_TRUE(rig.lamp->isOn());
        TEST_ASSERT_EQUAL_INT32(int32_t(core::Registry::find("Рассвет")->id()), saved(app::keys::kEffect));
        TEST_ASSERT_EQUAL_INT32(alarm, saved(app::keys::kAlarm));
        TEST_ASSERT_TRUE(rig.lamp->alarm().days == core::Alarm::Daily);
        rig.boot(); // the next start is an ordinary one
        rig.run(1000);
        TEST_ASSERT_TRUE(shows(rig, "Рассвет"));
    }

    void test_a_missing_effect_stays_the_owners_choice() {
        Rig rig(6, 39);
        const int32_t module = int32_t(core::fnv1a("Эффект из магазина"));
        hal::storage().setInt(app::keys::kEffect, module); // its module is switched off
        rig.boot();
        rig.run(5000);
        TEST_ASSERT_TRUE(rig.lamp->effect() == core::Registry::fallback());
        TEST_ASSERT_EQUAL_INT32(module, saved(app::keys::kEffect));
        rig.lamp->selectEffect("Рассвет"); // a real choice replaces it
        TEST_ASSERT_EQUAL_INT32(int32_t(core::fnv1a("Рассвет")), saved(app::keys::kEffect));
    }

    void test_a_restart_waits_for_what_it_would_spoil() {
        Rig rig(6, 39);
        rig.run(1000);
        TEST_ASSERT_FALSE(rig.lamp->engaged());
        rig.lamp->sleep(30);
        rig.run(100);
        TEST_ASSERT_TRUE(rig.lamp->engaged());
        rig.lamp->sleep(0);
        rig.run(100);
        TEST_ASSERT_FALSE(rig.lamp->engaged());
        rig.lamp->beacon().call(rig.now);
        TEST_ASSERT_TRUE(rig.lamp->engaged());
        rig.lamp->beacon().answer(rig.now);
        rig.run(10000);
        TEST_ASSERT_FALSE(rig.lamp->engaged());
        rig.lamp->selectEffect("Таймер");
        TEST_ASSERT_TRUE(rig.lamp->engaged());
        rig.lamp->selectEffect("Белый свет");
        rig.lamp->setAlarm(wake(7, 0));
        rig.run(5 * kMinute);
        TEST_ASSERT_TRUE(rig.lamp->engaged());
    }

    // loop() takes its time before the network's turn, in which a self-update
    // draws frames of its own: loop()'s frame then comes with a time gone by.
    void test_a_frame_from_the_past_moves_nothing() {
        const auto halfFaded = [](bool late) {
            Rig rig(12, 0);
            rig.run(2000);
            const uint32_t full = rig.light();
            rig.lamp->setPower(false);
            for (int i = 0; i < 6; ++i) {
                rig.run(20, 20);
                if (late) rig.lamp->render(rig.now - 15);
            }
            const uint32_t left = rig.light();
            TEST_ASSERT_GREATER_THAN_UINT32(0, left);
            TEST_ASSERT_LESS_THAN_UINT32(full, left);
            return left;
        };
        TEST_ASSERT_EQUAL_UINT32(halfFaded(false), halfFaded(true));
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
    // The first of these checks that nothing of «Рассвет» is in the database
    // yet; the ones after the dawns put it there.
    RUN_TEST(test_alarm_wakes_with_a_lamp_that_is_off);
    RUN_TEST(test_alarm_gives_a_lit_lamp_back);
    RUN_TEST(test_command_stops_the_dawn_and_counts);
    RUN_TEST(test_power_cut_during_the_dawn);
    RUN_TEST(test_own_sunrise_keeps_its_settings);
    RUN_TEST(test_switching_on_with_an_effect_does_not_flash_the_old_one);
    RUN_TEST(test_settings_of_the_shelved_carousel_change_nothing);
    RUN_TEST(test_call_in_quiet_hours_is_seen_and_does_not_dazzle);
    RUN_TEST(test_one_touch_answers_and_stops_the_dawn);
    RUN_TEST(test_matrix_check_gives_the_lamp_back);
    RUN_TEST(test_after_repeated_crashes_nothing_brings_another_effect);
    RUN_TEST(test_a_missing_effect_stays_the_owners_choice);
    RUN_TEST(test_a_restart_waits_for_what_it_would_spoil);
    RUN_TEST(test_a_frame_from_the_past_moves_nothing);
    return UNITY_END();
}
