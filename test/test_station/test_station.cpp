// Host tests for the lamp's persistence on WiFi (net/Station.h): a simulated
// router that is slow, gone, hidden or refuses, and a phone on the access point.

#include <unity.h>

#include <initializer_list>

#include "net/Station.h"

using net::JoinFailure;
using net::Station;

void setUp() {}
void tearDown() {}

namespace
{
    constexpr uint32_t kSecond = 1000;
    constexpr uint32_t kMinute = 60000;
    constexpr uint8_t kRouterChannel = 11;

    // The radio as Wifi.cpp drives it, in steps of 100 ms.
    struct World
    {
        Station station;
        uint32_t now = 0xFFFFF000; // millis() wraps early in every test
        bool searching = false; // the station is, hopping over the channels
        bool up = false;
        bool router = false;
        bool hidden = false; // a scan does not show it
        bool deaf = false; // the SDK never answers a scan
        bool apOpen = false;
        bool help = false; // the access point is wanted open whatever happens
        bool inUse = false;
        bool radioTaken = false;
        uint8_t refusal = 0; // the reason code every second, 0: silence
        uint32_t searched = 0; // ms the radio was away from an open access point
        int attempts = 0;
        int looks = 0;
        uint32_t apOpenedAfter = 0;
        JoinFailure failure = JoinFailure::None;

        bool stopWhenUp = true;
        int held = 0;
        uint32_t looked = 0; // when the scan under way began, 0: none
        uint32_t since = 0; // since begin(), the clock that does not wrap

        void begin(bool watched)
        {
            station.started(now, watched, up);
            searching = true;
            up = false;
            ++attempts;
            since = 0;
        }

        // Runs until connected or `ms` passed; returns the time it took.
        uint32_t run(uint32_t ms)
        {
            uint32_t t = 0;
            for (; t < ms; t += 100, now += 100, since += 100)
            {
                if (searching && router && refusal == 0 && ++held > 30) up = true, searching = false;
                if (!searching) held = 0;
                if (up && !router) up = false, searching = true; // the SDK looks for it by itself
                if (searching && since % 1000 == 0)
                {
                    if (refusal != 0) station.reason(refusal);
                    else if (!router && since % 3000 == 0) station.reason(201); // a round over all channels
                }
                if (searching && apOpen) searched += 100;
                if (looked != 0 && !deaf && ++looked > 2)
                {
                    station.scanned(router && !hidden && station.channel() == kRouterChannel);
                    looked = 0;
                }

                switch (station.tick(now, {up, help, inUse, radioTaken}))
                {
                case Station::Act::Connect:
                    TEST_ASSERT_TRUE(apOpen); // the lamp stays reachable
                    searching = true, ++attempts;
                    break;
                case Station::Act::Stop: searching = false; break;
                case Station::Act::Look:
                    TEST_ASSERT_FALSE(searching);
                    TEST_ASSERT_FALSE(radioTaken);
                    ++looks;
                    looked = 1;
                    if (apOpen) searched += 100;
                    break;
                default: break;
                }
                const JoinFailure f = station.takeFailure();
                if (f != JoinFailure::None) failure = f;

                // As Wifi.cpp does it.
                if ((station.searching() || help) && !apOpen) apOpen = true, apOpenedAfter = since;
                else if ((up || station.alone()) && !station.trying() && !help) apOpen = false;
                if (up && stopWhenUp) return t;
            }
            return t;
        }
    };
}

// The owner's words: the first 50 seconds are for the network alone, then the
// access point opens and stays.
void test_the_access_point_opens_after_fifty_seconds()
{
    World w;
    w.begin(false);
    w.run(49 * kSecond);
    TEST_ASSERT_FALSE(w.apOpen);
    TEST_ASSERT_EQUAL(0, w.looks);
    TEST_ASSERT_TRUE(w.searching);
    w.run(2 * kSecond);
    TEST_ASSERT_TRUE(w.apOpen);
    TEST_ASSERT_EQUAL_UINT32(50 * kSecond, w.apOpenedAfter);
    for (int i = 0; i < 3 * 60 * 10; ++i)
    {
        w.run(kSecond);
        TEST_ASSERT_TRUE(w.apOpen);
    }
}

void test_a_network_that_is_there_needs_no_access_point()
{
    World w;
    w.router = true;
    w.begin(false);
    TEST_ASSERT_LESS_OR_EQUAL(5 * kSecond, w.run(kMinute));
    TEST_ASSERT_TRUE(w.up);
    TEST_ASSERT_FALSE(w.apOpen);
    TEST_ASSERT_EQUAL(0, w.looks);
}

// A router takes minutes to start after a power cut.
void test_a_slow_router_is_joined_soon_after_it_is_up()
{
    for (uint32_t boot = 0; boot < 12 * kMinute; boot += 7000)
    {
        World w;
        w.begin(false);
        w.stopWhenUp = false;
        w.run(boot);
        w.router = true;
        w.stopWhenUp = true;
        const uint32_t t = w.run(3 * kMinute);
        TEST_ASSERT_TRUE(w.up);
        TEST_ASSERT_LESS_OR_EQUAL(20 * kSecond, t); // a round over the channels, the connection
    }
}

void test_it_never_gives_up()
{
    World w;
    w.begin(false);
    w.run(3 * 24 * 60 * kMinute);
    TEST_ASSERT_FALSE(w.up);
    // And the access point has the radio for nearly all the time.
    TEST_ASSERT_LESS_THAN(3u * 24 * 60 * kMinute / 8, w.searched);
    w.router = true;
    TEST_ASSERT_LESS_OR_EQUAL(20 * kSecond, w.run(5 * kMinute));
    TEST_ASSERT_TRUE(w.up);
}

void test_a_router_that_goes_away_and_comes_back()
{
    World w;
    w.router = true;
    w.begin(false);
    w.run(kMinute);
    TEST_ASSERT_TRUE(w.up);
    for (uint32_t gone : {5 * kSecond, 49 * kSecond, 90 * kSecond, 20 * kMinute})
    {
        w.router = false;
        w.stopWhenUp = false;
        w.run(gone);
        TEST_ASSERT_FALSE(w.up);
        TEST_ASSERT_EQUAL(gone > 50 * kSecond, w.apOpen);
        w.router = true;
        w.stopWhenUp = true;
        TEST_ASSERT_LESS_OR_EQUAL(20 * kSecond, w.run(3 * kMinute));
        TEST_ASSERT_TRUE(w.up);
        w.run(kSecond);
        TEST_ASSERT_FALSE(w.apOpen);
    }
}

// It never shows in a scan, so it is tried without having been seen.
void test_a_hidden_network_is_found_too()
{
    World w;
    w.hidden = true;
    w.begin(false);
    w.stopWhenUp = false;
    w.run(2 * kMinute);
    w.router = true;
    w.stopWhenUp = true;
    TEST_ASSERT_LESS_OR_EQUAL(6 * kMinute, w.run(20 * kMinute));
    TEST_ASSERT_TRUE(w.up);
}

void test_an_open_page_is_not_disturbed()
{
    World w;
    w.begin(false);
    w.run(55 * kSecond);
    w.inUse = true;
    w.router = true;
    w.searched = 0;
    const int before = w.attempts, looks = w.looks;
    w.run(9 * kMinute);
    TEST_ASSERT_EQUAL(before, w.attempts);
    TEST_ASSERT_EQUAL(looks, w.looks);
    TEST_ASSERT_EQUAL_UINT32(0, w.searched);
    // Closed: the lamp goes on at once.
    w.inUse = false;
    TEST_ASSERT_LESS_OR_EQUAL(20 * kSecond, w.run(kMinute));
    TEST_ASSERT_TRUE(w.up);
}

void test_a_forgotten_tablet_does_not_keep_the_lamp_offline()
{
    World w;
    w.inUse = true;
    w.begin(false);
    w.run(kMinute);
    w.router = true;
    TEST_ASSERT_LESS_OR_EQUAL(11 * kMinute, w.run(60 * kMinute));
    TEST_ASSERT_TRUE(w.up);
}

// Five quick power-ons: the access point is wanted at once, and a station
// hopping over the channels would keep the phone from joining it.
void test_asked_for_help_it_only_looks()
{
    World w;
    w.help = true;
    w.begin(false);
    w.run(200);
    TEST_ASSERT_TRUE(w.apOpen);
    TEST_ASSERT_FALSE(w.searching);
    TEST_ASSERT_EQUAL(int(JoinFailure::None), int(w.failure)); // stopped, not failed
    w.router = true;
    TEST_ASSERT_LESS_OR_EQUAL(20 * kSecond, w.run(kMinute));
    TEST_ASSERT_TRUE(w.up);
}

void test_the_setup_page_has_the_radio_to_itself()
{
    World w;
    w.router = true;
    w.help = true;
    w.radioTaken = true;
    w.begin(false);
    w.run(kMinute);
    TEST_ASSERT_EQUAL(0, w.looks);
    w.radioTaken = false;
    w.run(kMinute);
    TEST_ASSERT_TRUE(w.up);
}

void test_a_scan_that_never_ends_is_given_up()
{
    World w;
    w.deaf = true;
    w.begin(false);
    w.run(2 * kMinute);
    w.deaf = false;
    w.router = true;
    TEST_ASSERT_LESS_OR_EQUAL(30 * kSecond, w.run(5 * kMinute));
    TEST_ASSERT_TRUE(w.up);
}

// Visible and refusing, say after its password was changed: every attempt
// moves the access point, so they come seldom.
void test_a_router_that_refuses_is_not_pestered()
{
    World w;
    w.router = true;
    w.refusal = 15;
    w.begin(false);
    w.run(60 * kMinute);
    TEST_ASSERT_LESS_THAN(40, w.attempts);
    TEST_ASSERT_LESS_THAN(60 * kMinute / 3, w.searched);
    w.refusal = 0;
    TEST_ASSERT_LESS_OR_EQUAL(3 * kMinute, w.run(10 * kMinute));
    TEST_ASSERT_TRUE(w.up);
}

void test_the_owner_hears_soon_that_the_password_is_wrong()
{
    for (uint8_t code : {2, 15, 202, 204})
    {
        World w;
        w.apOpen = true; // with the phone the owner typed it on
        w.inUse = true;
        w.router = true;
        w.refusal = code;
        w.begin(true);
        const uint32_t from = w.now;
        while (w.failure == JoinFailure::None && w.now - from < kMinute) w.run(100);
        TEST_ASSERT_EQUAL(int(JoinFailure::Password), int(w.failure));
        TEST_ASSERT_LESS_THAN(5000, w.now - from);
        TEST_ASSERT_FALSE(w.searching);
        // The verdict can be read before the lamp goes on to the saved network.
        const int before = w.attempts;
        w.run(5 * kMinute);
        TEST_ASSERT_EQUAL(before, w.attempts);
    }
}

void test_what_went_wrong_is_told_apart()
{
    World w;
    w.refusal = 201;
    w.begin(true);
    w.run(kMinute);
    TEST_ASSERT_EQUAL(int(JoinFailure::NotFound), int(w.failure));
    TEST_ASSERT_TRUE(w.apOpen); // the network typed in the panel was wrong: come and correct it

    World silent;
    silent.router = true;
    silent.refusal = 1; // tells nothing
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
    s.tick(1016, {true});
    TEST_ASSERT_TRUE(s.trying());
    s.tick(1200, {});
    s.tick(1300, {true}); // back that fast is a real one
    TEST_ASSERT_FALSE(s.trying());

    s.started(5000, true, true);
    s.tick(5000 + Station::kSettleMs, {true}); // never went away
    TEST_ASSERT_FALSE(s.trying());
}

void test_without_a_network_nothing_is_tried()
{
    World w;
    w.station.forget();
    w.run(60 * kMinute);
    TEST_ASSERT_EQUAL(0, w.attempts);
    TEST_ASSERT_EQUAL(0, w.looks);
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_the_access_point_opens_after_fifty_seconds);
    RUN_TEST(test_a_network_that_is_there_needs_no_access_point);
    RUN_TEST(test_a_slow_router_is_joined_soon_after_it_is_up);
    RUN_TEST(test_it_never_gives_up);
    RUN_TEST(test_a_router_that_goes_away_and_comes_back);
    RUN_TEST(test_a_hidden_network_is_found_too);
    RUN_TEST(test_an_open_page_is_not_disturbed);
    RUN_TEST(test_a_forgotten_tablet_does_not_keep_the_lamp_offline);
    RUN_TEST(test_asked_for_help_it_only_looks);
    RUN_TEST(test_the_setup_page_has_the_radio_to_itself);
    RUN_TEST(test_a_scan_that_never_ends_is_given_up);
    RUN_TEST(test_a_router_that_refuses_is_not_pestered);
    RUN_TEST(test_the_owner_hears_soon_that_the_password_is_wrong);
    RUN_TEST(test_what_went_wrong_is_told_apart);
    RUN_TEST(test_a_single_refusal_is_not_a_verdict);
    RUN_TEST(test_the_old_connection_is_not_taken_for_the_new_one);
    RUN_TEST(test_without_a_network_nothing_is_tried);
    return UNITY_END();
}
