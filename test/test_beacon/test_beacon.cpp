// Host tests for the beacon (core/Beacon.h): who may light up, for how long,
// and that its light never jumps.

#include <unity.h>

#include <cstdlib>

#include <FastLED.h>

#include "core/Beacon.h"
#include "core/Matrix.h"

using namespace core;

void setUp() {}
void tearDown() {}

namespace
{
    constexpr uint8_t kW = MATRIX_WIDTH, kH = MATRIX_HEIGHT;
    constexpr uint32_t kStart = UINT32_MAX - 4000; // millis() wraps during every test

    CRGB pixels[kW * kH];
    uint16_t map[kW * kH];
    const Geometry geometry{kW, kH, MatrixType::Serpentine, Corner::BottomLeft, Direction::Right};

    Frame frame()
    {
        buildIndexMap(map, geometry);
        return Frame(pixels, map, geometry);
    }

    // The picture over a frame of one colour.
    Frame drawn(const Beacon& b, uint32_t now, CRGB under = CRGB::Black, uint8_t keep = 255)
    {
        Frame f = frame();
        f.fill(under);
        b.draw(f, now, keep);
        return f;
    }
}

void test_a_call_lasts_until_it_is_answered()
{
    Beacon b;
    TEST_ASSERT_FALSE(b.active());
    TEST_ASSERT_FALSE(b.answer(kStart)); // an ordinary touch
    b.call(kStart);
    TEST_ASSERT_TRUE(b.calling());
    TEST_ASSERT_FALSE(b.step(kStart + 60000));
    TEST_ASSERT_TRUE(b.answer(kStart + 60000));
    TEST_ASSERT_FALSE(b.calling());
    TEST_ASSERT_FALSE(b.answer(kStart + 60010)); // one answer to a call
    TEST_ASSERT_TRUE(b.active()); // going out softly
    b.step(kStart + 62000);
    TEST_ASSERT_FALSE(b.active());
}

void test_an_unanswered_call_ends_after_half_an_hour()
{
    Beacon b;
    b.call(kStart);
    TEST_ASSERT_FALSE(b.step(kStart + Beacon::kCallMs - 1));
    TEST_ASSERT_TRUE(b.step(kStart + Beacon::kCallMs));
    TEST_ASSERT_FALSE(b.calling());
}

void test_greetings_do_not_pile_up()
{
    Beacon b;
    b.call(kStart);
    b.call(kStart + 1000);
    b.call(kStart + 600000); // starts the half hour again
    TEST_ASSERT_FALSE(b.step(kStart + Beacon::kCallMs + 1000));
    TEST_ASSERT_TRUE(b.answer(kStart + Beacon::kCallMs + 2000));
    b.step(kStart + Beacon::kCallMs + 5000);
    TEST_ASSERT_FALSE(b.active());
}

void test_sending_is_paced()
{
    Beacon b;
    TEST_ASSERT_TRUE(b.maySend(kStart));
    b.step(kStart + 4999);
    TEST_ASSERT_FALSE(b.maySend(kStart + 4999));
    b.step(kStart + 5000);
    TEST_ASSERT_TRUE(b.maySend(kStart + 5000));
}

void test_only_a_waiting_lamp_shows_the_answer()
{
    Beacon b;
    b.seen(kStart);
    TEST_ASSERT_FALSE(b.active());
    b.sent(kStart);
    b.step(kStart + 5000);
    TEST_ASSERT_FALSE(b.active());
    b.seen(kStart + 9000);
    TEST_ASSERT_TRUE(b.active());
    b.step(kStart + 14000);
    b.seen(kStart + 15000); // a second answer to the same greeting
    TEST_ASSERT_FALSE(b.active());
}

void test_nothing_covers_a_call()
{
    Beacon b;
    b.sent(kStart);
    b.call(kStart + 100); // both greeted at once
    b.seen(kStart + 200);
    b.failed(kStart + 300);
    TEST_ASSERT_TRUE(b.calling());
}

void test_brightness_on_a_dark_lamp()
{
    Clock night, day;
    night.valid = day.valid = true;
    night.hour = 23;
    day.hour = 14;
    TEST_ASSERT_EQUAL(15, Beacon::percent(100, night));
    TEST_ASSERT_EQUAL(40, Beacon::percent(100, day));
    TEST_ASSERT_EQUAL(15, Beacon::percent(100, Clock{})); // no time: careful
    TEST_ASSERT_EQUAL(10, Beacon::percent(10, day));
    TEST_ASSERT_EQUAL(5, Beacon::percent(0, night));
}

void test_the_light_never_jumps()
{
    for (int kind = 0; kind < 4; ++kind)
    {
        Beacon b;
        if (kind == 0) b.call(kStart);
        else if (kind == 1) b.sent(kStart);
        else if (kind == 2) { b.sent(kStart - 9000); b.seen(kStart); }
        else b.failed(kStart);

        CRGB before[kW * kH] = {};
        uint8_t brightest = 0;
        for (uint32_t t = 0; t < 30000; t += 16)
        {
            if (kind == 0 && t == 16 * 1000) b.answer(kStart + t);
            b.step(kStart + t);
            const Frame f = drawn(b, kStart + t);
            for (uint16_t i = 0; i < f.count(); ++i)
            {
                TEST_ASSERT_LESS_OR_EQUAL(16, abs(int(f[i].r) - int(before[i].r)));
                before[i] = f[i];
                if (f[i].r > brightest) brightest = f[i].r;
            }
        }
        TEST_ASSERT_GREATER_THAN(150, brightest);
        TEST_ASSERT_FALSE(b.active());
        for (const CRGB& c : before) TEST_ASSERT_TRUE(c == CRGB(CRGB::Black));
    }
}

void test_it_is_the_same_all_round_the_lamp()
{
    Beacon b;
    b.call(kStart);
    const Frame f = drawn(b, kStart + 2400);
    for (uint8_t y = 0; y < kH; ++y)
        for (uint8_t x = 1; x < kW; ++x) TEST_ASSERT_TRUE(f.at(x, y) == f.at(0, y));
    TEST_ASSERT_GREATER_THAN(f.at(0, kH - 1).r, f.at(0, 0).r);
}

void test_the_effect_steps_back_and_returns()
{
    Beacon b;
    b.call(kStart);
    TEST_ASSERT_EQUAL(200, drawn(b, kStart, CRGB(0, 0, 200)).at(3, 15).b); // the first frame: untouched
    const uint8_t during = drawn(b, kStart + 7900, CRGB(0, 0, 200)).at(3, 15).b; // between two breaths
    TEST_ASSERT_LESS_THAN(110, during);
    TEST_ASSERT_GREATER_THAN(40, during);
    TEST_ASSERT_LESS_THAN(during, drawn(b, kStart + 7900, CRGB(0, 0, 200), 100).at(3, 15).b);
}

int main(int, char**)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_call_lasts_until_it_is_answered);
    RUN_TEST(test_an_unanswered_call_ends_after_half_an_hour);
    RUN_TEST(test_greetings_do_not_pile_up);
    RUN_TEST(test_sending_is_paced);
    RUN_TEST(test_only_a_waiting_lamp_shows_the_answer);
    RUN_TEST(test_nothing_covers_a_call);
    RUN_TEST(test_brightness_on_a_dark_lamp);
    RUN_TEST(test_the_light_never_jumps);
    RUN_TEST(test_it_is_the_same_all_round_the_lamp);
    RUN_TEST(test_the_effect_steps_back_and_returns);
    return UNITY_END();
}
