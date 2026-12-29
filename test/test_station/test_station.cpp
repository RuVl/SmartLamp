// Host tests for the lamp's persistence on WiFi (net/Station.h): a simulated
// router that is slow, gone, or refuses, and a phone on the access point.

#include <unity.h>

#include <initializer_list>

#include "net/Station.h"

using net::JoinFailure;
using net::Station;

void setUp() {}
void tearDown() {}

namespace
{
    // The radio as Wifi.cpp drives it, in steps of 100 ms.
    struct World
    {
        Station station;
        uint32_t now = 0xFFFFF000; // millis() wraps early in every test
        bool searching = false;
        bool up = false;
        bool router = false;
        bool guests = false;
        uint8_t refusal = 0; // the reason code every second, 0: silence
        uint32_t searched = 0; // ms the radio was away from the access point
        int attempts = 0;
        JoinFailure failure = JoinFailure::None;

        void begin(bool watched)
        {
            station.started(now, watched, up);
            searching = true;
            up = false;
            ++attempts;
        }

        // Runs until connected or `ms` passed; returns the time it took.
        uint32_t run(uint32_t ms)
        {
            uint32_t t = 0;
            for (; t < ms; t += 100, now += 100)
            {
                if (searching && router && refusal == 0 && ++held > 30) up = true, searching = false;
                if (!searching) held = 0;
                if (up && !router) up = false, searching = true; // the SDK looks for it by itself
                if (searching && refusal != 0 && t % 1000 == 0) station.reason(refusal);
                if (searching) searched += 100;

                switch (station.tick(now, up, guests))
                {
                case Station::Act::Connect: searching = true, ++attempts; break;
                case Station::Act::Stop: searching = false; break;
                default: break;
                }
                const JoinFailure f = station.takeFailure();
                if (f != JoinFailure::None) failure = f;
                if (up && stopWhenUp) return t;
            }
            return t;
        }

        bool stopWhenUp = true;
        int held = 0;
    };

    constexpr uint32_t kMinute = 60000;
}

// The fault this replaces: 20 seconds after a power cut the lamp gave up for
// good, and a router takes longer than that to start.
void test_a_slow_router_is_waited_for()
{
    for (uint32_t boot = 0; boot < 8 * kMinute; boot += 7000)
    {
        World w;
        w.begin(false);
        w.stopWhenUp = false;
        w.run(boot);
        w.router = true;
        w.stopWhenUp = true;
        const uint32_t t = w.run(3 * kMinute);
        TEST_ASSERT_TRUE(w.up);
        TEST_ASSERT_LESS_OR_EQUAL(40000, t); // the end of an attempt, one rest, the connection
    }
}

void test_it_never_gives_up()
{
    World w;
    w.begin(false);
    w.run(3 * 24 * 60 * kMinute);
    TEST_ASSERT_FALSE(w.up);
    TEST_ASSERT_GREATER_THAN(1000, w.attempts);
    // And leaves the access point usable most of the time meanwhile.
    TEST_ASSERT_LESS_THAN(3u * 24 * 60 * kMinute / 6, w.searched);
    w.router = true;
    TEST_ASSERT_LESS_OR_EQUAL(130000, w.run(5 * kMinute));
    TEST_ASSERT_TRUE(w.up);
}

void test_a_router_that_goes_away_and_comes_back()
{
    World w;
    w.router = true;
    w.begin(false);
    w.run(kMinute);
    TEST_ASSERT_TRUE(w.up);
    for (uint32_t gone : {5000u, 90000u, 20 * kMinute})
    {
        w.router = false;
        w.stopWhenUp = false;
        w.run(gone);
        TEST_ASSERT_FALSE(w.up);
        w.router = true;
        w.stopWhenUp = true;
        w.run(3 * kMinute);
        TEST_ASSERT_TRUE(w.up);
    }
}

void test_a_phone_on_the_access_point_is_not_thrown_off()
{
    World w;
    w.begin(false);
    w.run(25000); // resting
    w.guests = true;
    w.searched = 0;
    const int before = w.attempts;
    w.run(9 * kMinute);
    TEST_ASSERT_EQUAL(before, w.attempts);
    TEST_ASSERT_EQUAL_UINT32(0, w.searched);
    // It left: the lamp goes on at once.
    w.guests = false;
    w.router = true;
    TEST_ASSERT_LESS_OR_EQUAL(5000, w.run(kMinute));
    TEST_ASSERT_TRUE(w.up);
}

void test_a_phone_joining_in_the_middle_of_a_retry_stops_it()
{
    World w;
    w.begin(false);
    w.run(5000);
    w.guests = true;
    w.searched = 0;
    w.run(kMinute);
    TEST_ASSERT_LESS_OR_EQUAL(200, w.searched);
    TEST_ASSERT_EQUAL(int(JoinFailure::None), int(w.failure)); // stopped, not failed
}

void test_a_forgotten_tablet_does_not_keep_the_lamp_offline()
{
    World w;
    w.guests = true;
    w.begin(false);
    w.router = false;
    w.run(kMinute);
    w.router = true;
    TEST_ASSERT_LESS_OR_EQUAL(11 * kMinute, w.run(60 * kMinute));
    TEST_ASSERT_TRUE(w.up);
}

void test_the_owner_hears_soon_that_the_password_is_wrong()
{
    for (uint8_t code : {2, 15, 202, 204})
    {
        World w;
        w.guests = true; // the phone the owner typed it on
        w.router = true;
        w.refusal = code;
        w.begin(true);
        const uint32_t from = w.now;
        while (w.failure == JoinFailure::None && w.now - from < kMinute) w.run(100);
        TEST_ASSERT_EQUAL(int(JoinFailure::Password), int(w.failure));
        TEST_ASSERT_LESS_THAN(5000, w.now - from);
        TEST_ASSERT_FALSE(w.searching);
    }
}

void test_what_went_wrong_is_told_apart()
{
    World w;
    w.refusal = 201;
    w.begin(true);
    w.run(kMinute);
    TEST_ASSERT_EQUAL(int(JoinFailure::NotFound), int(w.failure));

    World silent;
    silent.begin(true);
    silent.run(19000);
    TEST_ASSERT_EQUAL(int(JoinFailure::None), int(silent.failure));
    silent.run(2000);
    TEST_ASSERT_EQUAL(int(JoinFailure::NoAnswer), int(silent.failure));
}

void test_a_single_refusal_is_not_a_verdict()
{
    World w;
    w.router = true;
    w.begin(true);
    w.station.reason(2);
    w.run(kMinute);
    TEST_ASSERT_TRUE(w.up);
    TEST_ASSERT_EQUAL(int(JoinFailure::None), int(w.failure));
}

// Right after "reconnect" the SDK still reports the old connection.
void test_the_old_connection_is_not_taken_for_the_new_one()
{
    Station s;
    s.started(1000, true, true);
    s.tick(1016, true, false);
    TEST_ASSERT_TRUE(s.trying());
    s.tick(1200, false, false);
    s.tick(1300, true, false); // back that fast is a real one
    TEST_ASSERT_FALSE(s.trying());

    s.started(5000, true, true);
    s.tick(5000 + Station::kSettleMs, true, false); // never went away
    TEST_ASSERT_FALSE(s.trying());
}

void test_without_a_network_nothing_is_tried()
{
    World w;
    w.station.forget();
    w.run(60 * kMinute);
    TEST_ASSERT_EQUAL(0, w.attempts);
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_a_slow_router_is_waited_for);
    RUN_TEST(test_it_never_gives_up);
    RUN_TEST(test_a_router_that_goes_away_and_comes_back);
    RUN_TEST(test_a_phone_on_the_access_point_is_not_thrown_off);
    RUN_TEST(test_a_phone_joining_in_the_middle_of_a_retry_stops_it);
    RUN_TEST(test_a_forgotten_tablet_does_not_keep_the_lamp_offline);
    RUN_TEST(test_the_owner_hears_soon_that_the_password_is_wrong);
    RUN_TEST(test_what_went_wrong_is_told_apart);
    RUN_TEST(test_a_single_refusal_is_not_a_verdict);
    RUN_TEST(test_the_old_connection_is_not_taken_for_the_new_one);
    RUN_TEST(test_without_a_network_nothing_is_tried);
    return UNITY_END();
}
