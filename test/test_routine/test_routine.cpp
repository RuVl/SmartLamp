// Host tests for what the lamp does by itself (core/Routine.h): the logic
// alone, a step at a time. test_lamp runs the same through the whole lamp.

#include <unity.h>

#include <initializer_list>
#include <memory>

#include "core/Effect.h"
#include "core/Frame.h"
#include "core/PostFX.h"
#include "core/Registry.h"
#include "core/Routine.h"

using namespace core;

namespace {
    constexpr uint32_t kMinute = 60000;

    // Monday, 5 January 2026, 00:00.
    constexpr int64_t kMonday = 1767571200LL;

    Clock at(int hour, int minute, int second = 0, int day = 0) {
        return civilTime(kMonday + (day * 24 + hour) * 3600LL + minute * 60 + second, 0);
    }

    // A lamp that is on, stepped twenty times a second.
    struct Rig {
        Routine r;
        uint32_t now;
        Clock clock; // stands still; not valid until set
        bool on = true;
        bool expired = false;

        explicit Rig(uint32_t start = 1000) : now(start) {}

        void run(uint32_t ms) {
            for (uint32_t t = 0; t < ms; t += 50) {
                now += 50;
                if (r.step(now, 50, clock, on, false)) {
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
        for (int i = 0; i < 6; ++i) rig.r.step(rig.now += 50, 50, rig.clock, false, true);
        TEST_ASSERT_LESS_OR_EQUAL_UINT16(dark, rig.r.light(255));
    }

    void test_quiet_hours_and_the_clock() {
        QuietHours q;
        const auto covers = [&](int h, int m) { return q.covers(uint16_t(h * 60 + m)); };
        TEST_ASSERT_FALSE(covers(22, 59)); // 23:00 to 7:00
        TEST_ASSERT_TRUE(covers(23, 0));
        TEST_ASSERT_TRUE(covers(0, 0));
        TEST_ASSERT_TRUE(covers(6, 59));
        TEST_ASSERT_FALSE(covers(7, 0));
        q.from = 13 * 60; // within a day
        q.to = 15 * 60;
        TEST_ASSERT_FALSE(covers(12, 59));
        TEST_ASSERT_TRUE(covers(13, 0));
        TEST_ASSERT_FALSE(covers(15, 0));
        q.from = q.to;
        for (int m = 0; m < 1440; ++m) TEST_ASSERT_FALSE(q.covers(uint16_t(m)));
    }

    void test_quiet_hours_word() {
        QuietHours q;
        q.from = 1439;
        q.to = 1438;
        q.percent = 100;
        const QuietHours back = QuietHours::of(q.pack());
        TEST_ASSERT_EQUAL_UINT16(1439, back.from);
        TEST_ASSERT_EQUAL_UINT16(1438, back.to);
        TEST_ASSERT_EQUAL_UINT8(100, back.percent);
        TEST_ASSERT_LESS_THAN_UINT32(1u << 30, q.pack()); // app::keys::kNightAsleep is free
        TEST_ASSERT_EQUAL_UINT8(0, QuietHours::of(0xFFFFFFFF).percent);
        TEST_ASSERT_EQUAL_UINT16(23 * 60, QuietHours::of(0xFFFFFFFF).from);
    }

    void test_parse_time() {
        uint16_t m = 0;
        TEST_ASSERT_TRUE(parseTime("7:05", m));
        TEST_ASSERT_EQUAL_UINT16(425, m);
        TEST_ASSERT_TRUE(parseTime("23:59", m));
        TEST_ASSERT_EQUAL_UINT16(1439, m);
        TEST_ASSERT_TRUE(parseTime("00:00", m));
        TEST_ASSERT_EQUAL_UINT16(0, m);
        for (const char* bad : {"", ":", "7", "7:", ":30", "24:00", "7:60", "7:5", "007:00", "7:00:00", "7.00", "-1:00"})
            TEST_ASSERT_FALSE_MESSAGE(parseTime(bad, m), bad);
    }

    void test_quiet_limit_glides_in_and_out() {
        QuietHours q;
        q.percent = 10;
        const uint16_t limit = uint16_t(gammaCorrect(10) << 8);
        Rig rig;
        rig.clock = at(22, 59);
        rig.r.begin(QuietHours{}, Alarm{});
        rig.r.setQuiet(q);
        rig.run(1000);
        TEST_ASSERT_EQUAL_UINT16(200 * 256, rig.r.light(200));
        rig.clock = at(23, 0);
        rig.run(50);
        TEST_ASSERT_GREATER_THAN_UINT16(190 * 256, rig.r.light(200));
        rig.run(5000);
        TEST_ASSERT_LESS_THAN_UINT16(100 * 256, rig.r.light(200));
        TEST_ASSERT_GREATER_THAN_UINT16(limit, rig.r.light(200));
        rig.run(6000);
        TEST_ASSERT_EQUAL_UINT16(limit, rig.r.light(200));
        TEST_ASSERT_EQUAL_UINT16(256, rig.r.light(1)); // dimmer than the limit stays
        rig.clock = at(7, 0);
        rig.run(1000);
        TEST_ASSERT_LESS_THAN_UINT16(60 * 256, rig.r.light(200));
        rig.run(10000);
        TEST_ASSERT_EQUAL_UINT16(200 * 256, rig.r.light(200));
    }

    void test_no_time_quiet_for_a_minute_only() {
        QuietHours q;
        q.percent = 10;
        Rig rig(0);
        rig.r.begin(q, Alarm{});
        rig.run(50);
        TEST_ASSERT_EQUAL_UINT16(gammaCorrect(10) << 8, rig.r.light(200)); // from the first frame
        rig.run(80000);
        TEST_ASSERT_FALSE(rig.r.quiet());
        TEST_ASSERT_EQUAL_UINT16(200 * 256, rig.r.light(200));
    }

    // --------------------------------------------------------------- alarm --

    Alarm wake(int hour, int minute, Alarm::Days days = Alarm::Daily) {
        Alarm a;
        a.at = uint16_t(hour * 60 + minute);
        a.days = days;
        return a;
    }

    int32_t secondsIn(const Alarm& a, const Clock& c, uint8_t expectedDay = 0) {
        uint8_t day = 0;
        const int32_t t = a.secondsIn(c, day);
        TEST_ASSERT_EQUAL_UINT8(expectedDay, day);
        return t;
    }

    void test_alarm_window() {
        const Alarm a = wake(7, 0); // dawn from 6:40, day until 7:30
        TEST_ASSERT_EQUAL_INT32(-1, secondsIn(a, at(6, 39, 59)));
        TEST_ASSERT_EQUAL_INT32(0, secondsIn(a, at(6, 40), 1));
        TEST_ASSERT_EQUAL_INT32(1200, secondsIn(a, at(7, 0), 1));
        TEST_ASSERT_EQUAL_INT32(2999, secondsIn(a, at(7, 29, 59), 1));
        TEST_ASSERT_EQUAL_INT32(-1, secondsIn(a, at(7, 30)));
        Clock unknown = at(7, 0);
        unknown.valid = false;
        TEST_ASSERT_EQUAL_INT32(-1, secondsIn(a, unknown));
        TEST_ASSERT_EQUAL_INT32(-1, secondsIn(wake(7, 0, Alarm::Off), at(7, 0)));
    }

    void test_alarm_days() {
        for (int day = 0; day < 7; ++day) {
            const bool weekend = day >= 5;
            const uint8_t iso = uint8_t(day + 1);
            TEST_ASSERT_EQUAL_INT32(weekend ? -1 : 1200, secondsIn(wake(7, 0, Alarm::Weekdays), at(7, 0, 0, day), weekend ? 0 : iso));
            TEST_ASSERT_EQUAL_INT32(weekend ? 1200 : -1, secondsIn(wake(7, 0, Alarm::Weekend), at(7, 0, 0, day), weekend ? iso : 0));
        }
    }

    void test_dawn_across_midnight_belongs_to_the_waking_day() {
        // Monday 0:10: the dawn begins on Sunday at 23:50.
        const Alarm early = wake(0, 10, Alarm::Weekdays);
        TEST_ASSERT_EQUAL_INT32(60, secondsIn(early, at(23, 51, 0, 6), 1));
        TEST_ASSERT_EQUAL_INT32(660, secondsIn(early, at(0, 1, 0, 7), 1));
        TEST_ASSERT_EQUAL_INT32(-1, secondsIn(early, at(23, 51, 0, 4))); // Friday night: Saturday
        // Friday 23:50: the light lasts into Saturday.
        const Alarm late = wake(23, 50, Alarm::Weekdays);
        TEST_ASSERT_EQUAL_INT32(1200 + 20 * 60, secondsIn(late, at(0, 10, 0, 5), 5));
    }

    void test_alarm_word() {
        Alarm a = wake(23, 59, Alarm::Weekend);
        a.dawn = 60;
        a.percent = 1;
        const Alarm back = Alarm::of(a.pack());
        TEST_ASSERT_EQUAL_UINT16(1439, back.at);
        TEST_ASSERT_EQUAL_UINT8(60, back.dawn);
        TEST_ASSERT_EQUAL_UINT8(1, back.percent);
        TEST_ASSERT_EQUAL_UINT8(Alarm::Weekend, back.days);
        for (const uint32_t garbage : {0u, 0xFFFFFFFFu}) {
            TEST_ASSERT_EQUAL_UINT8(Alarm::Off, Alarm::of(garbage).days);
            TEST_ASSERT_EQUAL_UINT16(7 * 60, Alarm::of(garbage).at);
        }
    }

    // Whether the lamp shows the dawn after a while at this time.
    bool dawnAt(Rig& rig, const Clock& c) {
        rig.clock = c;
        rig.run(200);
        return rig.r.dawn();
    }

    void test_once_a_day_whatever_the_clock_does() {
        Rig rig;
        rig.r.begin(QuietHours{}, wake(7, 0));
        TEST_ASSERT_FALSE(dawnAt(rig, at(6, 39)));
        TEST_ASSERT_FALSE(dawnAt(rig, at(6, 40, 5))); // a lit lamp goes dark first
        TEST_ASSERT_TRUE(rig.r.light(255) < 128 * 256);
        TEST_ASSERT_TRUE(dawnAt(rig, at(6, 40, 10)));
        TEST_ASSERT_TRUE(dawnAt(rig, at(7, 29, 59)));
        TEST_ASSERT_FALSE(dawnAt(rig, at(7, 30)));
        TEST_ASSERT_FALSE(dawnAt(rig, at(6, 50))); // set back
        TEST_ASSERT_TRUE(dawnAt(rig, at(6, 50, 0, 1)));
        TEST_ASSERT_FALSE(dawnAt(rig, at(5, 50, 0, 1))); // set back before anybody woke
        TEST_ASSERT_TRUE(dawnAt(rig, at(6, 50, 0, 1)));
        TEST_ASSERT_TRUE(dawnAt(rig, at(7, 0, 0, 1)));
        TEST_ASSERT_FALSE(dawnAt(rig, at(6, 0, 0, 1))); // and after
        TEST_ASSERT_FALSE(dawnAt(rig, at(6, 50, 0, 1)));
        TEST_ASSERT_TRUE(dawnAt(rig, at(6, 50, 0, 2)));
    }

    void test_touch_ends_the_dawn_until_the_next_day() {
        Rig rig;
        rig.r.begin(QuietHours{}, wake(7, 0));
        TEST_ASSERT_TRUE(dawnAt(rig, at(6, 50)));
        rig.r.touch();
        TEST_ASSERT_FALSE(dawnAt(rig, at(6, 50)));
        TEST_ASSERT_FALSE(dawnAt(rig, at(7, 10)));
        TEST_ASSERT_TRUE(dawnAt(rig, at(6, 50, 0, 1)));
        rig.r.touch(); // a week of ignored mornings later it still rings
        TEST_ASSERT_FALSE(dawnAt(rig, at(6, 51, 0, 1)));
        TEST_ASSERT_TRUE(dawnAt(rig, at(6, 50, 0, 2)));
    }

    void test_editing_the_alarm() {
        Rig rig;
        rig.r.begin(QuietHours{}, wake(7, 0));
        TEST_ASSERT_TRUE(dawnAt(rig, at(6, 50)));
        rig.r.touch();
        TEST_ASSERT_FALSE(dawnAt(rig, at(6, 55)));
        rig.r.setAlarm(wake(8, 0)); // half an hour more
        TEST_ASSERT_FALSE(dawnAt(rig, at(7, 0)));
        TEST_ASSERT_TRUE(dawnAt(rig, at(7, 45)));
        // At 8:10 for 8:05 tomorrow: not now.
        rig.r.touch();
        TEST_ASSERT_FALSE(dawnAt(rig, at(8, 10)));
        rig.r.setAlarm(wake(8, 5));
        TEST_ASSERT_FALSE(dawnAt(rig, at(8, 10)));
        TEST_ASSERT_TRUE(dawnAt(rig, at(7, 50, 0, 1)));
        // Switched off in the middle.
        rig.r.setAlarm(wake(8, 5, Alarm::Off));
        TEST_ASSERT_FALSE(dawnAt(rig, at(7, 50, 0, 1)));
    }

    void test_alarm_moved_later_during_the_dawn() {
        // 6:45 is before the new dawn, 7:05 just in it, 7:15 in the light after.
        for (const int now : {6 * 60 + 45, 7 * 60 + 5, 7 * 60 + 15}) {
            Rig rig;
            rig.r.begin(QuietHours{}, wake(7, 0));
            TEST_ASSERT_TRUE(dawnAt(rig, at(0, now)));
            rig.r.setAlarm(wake(7, 40));
            TEST_ASSERT_FALSE(dawnAt(rig, at(0, now, 30)));
            TEST_ASSERT_FALSE(dawnAt(rig, at(7, 19)));
            TEST_ASSERT_TRUE(dawnAt(rig, at(7, 21))); // the same day
            TEST_ASSERT_TRUE(dawnAt(rig, at(8, 9)));
            TEST_ASSERT_FALSE(dawnAt(rig, at(8, 10)));
            TEST_ASSERT_FALSE(dawnAt(rig, at(7, 30))); // once
            TEST_ASSERT_TRUE(dawnAt(rig, at(7, 30, 0, 1)));
        }
        // By so little that the new dawn has begun as well: it starts over.
        Rig rig;
        rig.r.begin(QuietHours{}, wake(7, 0));
        TEST_ASSERT_TRUE(dawnAt(rig, at(6, 50)));
        rig.r.setAlarm(wake(7, 5));
        TEST_ASSERT_TRUE(dawnAt(rig, at(6, 50)));
        TEST_ASSERT_EQUAL_UINT8(45, rig.r.dawnClock().minute);
    }

    void test_alarm_moved_earlier_during_the_dawn() {
        // To 6:30, whose light would still be on at 6:50, and to 6:00, long over.
        for (const int to : {30, 0}) {
            Rig rig;
            rig.r.begin(QuietHours{}, wake(7, 0));
            TEST_ASSERT_TRUE(dawnAt(rig, at(6, 50)));
            rig.r.setAlarm(wake(6, to));
            for (int m = 50; m < 180; m += 5) TEST_ASSERT_FALSE(dawnAt(rig, at(6, m)));
            TEST_ASSERT_TRUE(dawnAt(rig, at(6, 15, 0, 1)));
        }
    }

    void test_alarm_days_changed_during_the_dawn() {
        Rig rig; // a Monday
        rig.r.begin(QuietHours{}, wake(7, 0));
        TEST_ASSERT_TRUE(dawnAt(rig, at(6, 50)));
        rig.r.setAlarm(wake(7, 0, Alarm::Weekdays)); // Monday still counts
        TEST_ASSERT_TRUE(dawnAt(rig, at(7, 10)));
        rig.r.setAlarm(wake(7, 0, Alarm::Daily));
        TEST_ASSERT_TRUE(dawnAt(rig, at(7, 15)));
        rig.r.setAlarm(wake(7, 0, Alarm::Weekend)); // and now it does not
        TEST_ASSERT_FALSE(dawnAt(rig, at(7, 16)));
        TEST_ASSERT_FALSE(dawnAt(rig, at(6, 50, 0, 1)));
        TEST_ASSERT_TRUE(dawnAt(rig, at(6, 50, 0, 5)));
    }

    void test_alarm_off_and_on_during_the_dawn() {
        Rig rig;
        rig.r.begin(QuietHours{}, wake(7, 0));
        TEST_ASSERT_TRUE(dawnAt(rig, at(6, 45)));
        rig.r.setAlarm(wake(7, 0, Alarm::Off));
        TEST_ASSERT_FALSE(dawnAt(rig, at(6, 46)));
        rig.r.setAlarm(wake(7, 0)); // changed their mind: 7:00 is still ahead
        TEST_ASSERT_TRUE(dawnAt(rig, at(6, 47)));
        TEST_ASSERT_TRUE(dawnAt(rig, at(7, 5)));
        rig.r.setAlarm(wake(7, 0, Alarm::Off));
        TEST_ASSERT_FALSE(dawnAt(rig, at(7, 6)));
        rig.r.setAlarm(wake(7, 0)); // over: tomorrow
        TEST_ASSERT_FALSE(dawnAt(rig, at(7, 7)));
        TEST_ASSERT_TRUE(dawnAt(rig, at(6, 45, 0, 1)));
    }

    void test_other_settings_do_not_bring_a_dawn_back() {
        Rig rig;
        rig.r.begin(QuietHours{}, wake(7, 0));
        TEST_ASSERT_TRUE(dawnAt(rig, at(6, 50)));
        Alarm a = wake(7, 0);
        a.percent = 40; // on the fly
        rig.r.setAlarm(a);
        TEST_ASSERT_TRUE(dawnAt(rig, at(6, 51)));
        a.dawn = 30; // the sun stays where it was: nine minutes to go
        rig.r.setAlarm(a);
        TEST_ASSERT_TRUE(dawnAt(rig, at(6, 51)));
        TEST_ASSERT_EQUAL_UINT8(51, rig.r.dawnClock().minute);
        rig.r.touch();
        TEST_ASSERT_FALSE(dawnAt(rig, at(6, 52)));
        a.percent = 60;
        rig.r.setAlarm(a);
        TEST_ASSERT_FALSE(dawnAt(rig, at(6, 53)));
        a.dawn = 10;
        rig.r.setAlarm(a);
        TEST_ASSERT_FALSE(dawnAt(rig, at(6, 54)));
        TEST_ASSERT_TRUE(dawnAt(rig, at(6, 51, 0, 1)));
    }

    void test_reboot_in_the_middle_goes_on() {
        Rig rig;
        rig.r.touch(); // begin() of the lamp selects the saved effect
        rig.r.begin(QuietHours{}, wake(7, 0));
        TEST_ASSERT_FALSE(dawnAt(rig, Clock{})); // no time yet
        TEST_ASSERT_TRUE(dawnAt(rig, at(6, 55)));
        const Clock c = rig.r.dawnClock(); // the effect's sun is up at 5:00
        TEST_ASSERT_EQUAL_UINT8(4, c.hour);
        TEST_ASSERT_EQUAL_UINT8(55, c.minute);
    }

    void test_dawn_is_not_dimmed_by_night_settings() {
        QuietHours q;
        q.percent = 5;
        q.to = 9 * 60;
        Rig rig;
        rig.r.begin(q, wake(7, 0));
        rig.clock = at(7, 0);
        rig.run(2000);
        TEST_ASSERT_EQUAL_UINT16(255 * 256, rig.r.light(1, true));
        rig.r.sleep(15);
        rig.run(14 * kMinute);
        TEST_ASSERT_FALSE(rig.r.fading());
        TEST_ASSERT_EQUAL_UINT16(255 * 256, rig.r.light(1, true));
    }

    // The effect that draws it, dressed and driven by dawnClock(): black at the
    // start, brighter all the way, full day at the time set.
    void test_the_sunrise_effect_follows() {
        const EffectInfo* info = Registry::byId(Routine::kDawnEffect);
        TEST_ASSERT_NOT_NULL(info);
        static CRGB pixels[MATRIX_WIDTH * MATRIX_HEIGHT];
        static uint16_t map[MATRIX_WIDTH * MATRIX_HEIGHT];
        const Geometry g{MATRIX_WIDTH, MATRIX_HEIGHT, MatrixType::Serpentine, Corner::BottomLeft, Direction::Right};
        buildIndexMap(map, g);
        Frame f(pixels, map, g);
        alignas(8) static uint8_t arena[EFFECT_ARENA_SIZE];
        for (const uint8_t minutes : {uint8_t(10), uint8_t(20), uint8_t(30)}) {
            Rig rig;
            Alarm a = wake(7, 0);
            a.dawn = minutes;
            rig.r.begin(QuietHours{}, a);
            Effect* e = info->construct(arena);
            e->begin(f);
            rig.r.dress(e->params());
            uint32_t last = 0;
            for (int s = 10; s <= (minutes + 29) * 60; s += 10) {
                rig.clock = at(7, 0, s - minutes * 60);
                rig.run(1000);
                TEST_ASSERT_TRUE(rig.r.dawn());
                envWritable().clock = rig.r.dawnClock();
                e->render(f, 16);
                uint32_t sum = 0;
                for (const CRGB& c : pixels) sum += c.r + c.g + c.b;
                sum = uint32_t(uint64_t(sum) * rig.r.light(0, true) >> 16);
                if (s == 10) TEST_ASSERT_LESS_THAN_UINT32(20, sum);
                TEST_ASSERT_GREATER_OR_EQUAL_UINT32(last * 9 / 10, sum); // the stars twinkle
                last = sum;
                if (s >= minutes * 60) TEST_ASSERT_GREATER_THAN_UINT32(80000, sum);
            }
            e->~Effect();
        }
        envWritable().clock = Clock{};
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
    RUN_TEST(test_quiet_hours_and_the_clock);
    RUN_TEST(test_quiet_hours_word);
    RUN_TEST(test_parse_time);
    RUN_TEST(test_quiet_limit_glides_in_and_out);
    RUN_TEST(test_no_time_quiet_for_a_minute_only);
    RUN_TEST(test_alarm_window);
    RUN_TEST(test_alarm_days);
    RUN_TEST(test_dawn_across_midnight_belongs_to_the_waking_day);
    RUN_TEST(test_alarm_word);
    RUN_TEST(test_once_a_day_whatever_the_clock_does);
    RUN_TEST(test_touch_ends_the_dawn_until_the_next_day);
    RUN_TEST(test_editing_the_alarm);
    RUN_TEST(test_alarm_moved_later_during_the_dawn);
    RUN_TEST(test_alarm_moved_earlier_during_the_dawn);
    RUN_TEST(test_alarm_days_changed_during_the_dawn);
    RUN_TEST(test_alarm_off_and_on_during_the_dawn);
    RUN_TEST(test_other_settings_do_not_bring_a_dawn_back);
    RUN_TEST(test_reboot_in_the_middle_goes_on);
    RUN_TEST(test_dawn_is_not_dimmed_by_night_settings);
    RUN_TEST(test_the_sunrise_effect_follows);
    RUN_TEST(test_fraction_is_between_steps);
    return UNITY_END();
}
