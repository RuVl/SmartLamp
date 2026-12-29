// Host tests for what an effect may read about the world: the wall clock and
// the lamp's text, filled in by whoever drives the effects (core/Env.h).

#include <unity.h>

#include <string.h>

#include <FastLED.h>

#include "core/Effect.h"
#include "core/Env.h"
#include "core/Frame.h"
#include "core/Matrix.h"

using namespace core;

namespace {
    // A stand-in for a clock or running-text effect: it lights the pixel of
    // the current hour, remembers the text length and counts text edits.
    struct Reader final : Effect {
        PARAM(text, "Текст", Text{});

        uint8_t hour = 0xFF; // 0xFF: no time known
        size_t length = 0;
        int edits = 0;

        void begin(Frame&) override { length = strlen(text.str()); }

        void render(Frame& f, uint16_t) override {
            const Clock& c = env().clock;
            hour = c.valid ? c.hour : 0xFF;
            if (text.changed()) {
                ++edits;
                length = strlen(text.str());
            }
            f.clear();
            if (c.valid) f.at(0, uint8_t(c.hour % f.height())) = CRGB::White;
        }
    };

    constexpr Geometry kGeometry{MATRIX_WIDTH, MATRIX_HEIGHT, MatrixType::Serpentine,
                                 Corner::BottomLeft, Direction::Right};

    void test_effect_reads_time_and_text() {
        static CRGB pixels[MATRIX_WIDTH * MATRIX_HEIGHT];
        static uint16_t map[MATRIX_WIDTH * MATRIX_HEIGHT];
        buildIndexMap(map, kGeometry);
        Frame f(pixels, map, kGeometry);

        Env& env = envWritable();
        env.text = "Привет";
        env.clock = Clock{}; // before the first NTP sync

        Reader r;
        r.begin(f);
        TEST_ASSERT_EQUAL(12, r.length); // bytes: six Cyrillic letters
        r.render(f, 16);
        TEST_ASSERT_EQUAL_UINT8(0xFF, r.hour);
        TEST_ASSERT_EQUAL(0, r.edits); // the text it started with is not an edit

        env.clock.valid = true;
        env.clock.hour = 13;
        static char edited[kTextMax + 1];
        copyUtf8(edited, sizeof(edited), "Hi");
        env.text = edited;
        ++env.textVersion;
        r.render(f, 16);
        TEST_ASSERT_EQUAL_UINT8(13, r.hour);
        TEST_ASSERT_EQUAL(1, r.edits);
        TEST_ASSERT_EQUAL(2, r.length);
        TEST_ASSERT_TRUE(f.at(0, 13) == CRGB(CRGB::White));

        r.render(f, 16);
        TEST_ASSERT_EQUAL(1, r.edits); // seen once, not every frame
    }

    void test_civil_time() {
        // 2026-12-06 12:34:56 UTC, a Sunday; Moscow is UTC+3.
        Clock c = civilTime(1796560496, 3 * 3600, 250);
        TEST_ASSERT_TRUE(c.valid);
        TEST_ASSERT_EQUAL(2026, c.year);
        TEST_ASSERT_EQUAL(12, c.month);
        TEST_ASSERT_EQUAL(6, c.day);
        TEST_ASSERT_EQUAL(15, c.hour);
        TEST_ASSERT_EQUAL(34, c.minute);
        TEST_ASSERT_EQUAL(56, c.second);
        TEST_ASSERT_EQUAL(250, c.ms);
        TEST_ASSERT_EQUAL(7, c.weekday);

        // The offset carries over midnight and the year: Kamchatka (UTC+12).
        c = civilTime(1798761599, 12 * 3600); // 2026-12-31 23:59:59 UTC
        TEST_ASSERT_EQUAL(2027, c.year);
        TEST_ASSERT_EQUAL(1, c.month);
        TEST_ASSERT_EQUAL(1, c.day);
        TEST_ASSERT_EQUAL(11, c.hour);
        TEST_ASSERT_EQUAL(5, c.weekday); // Friday

        // A leap day, and the epoch itself.
        c = civilTime(1709164800, 0); // 2024-02-29 00:00:00
        TEST_ASSERT_EQUAL(2, c.month);
        TEST_ASSERT_EQUAL(29, c.day);
        TEST_ASSERT_EQUAL(4, c.weekday); // Thursday
        c = civilTime(0, 0);
        TEST_ASSERT_EQUAL(1970, c.year);
        TEST_ASSERT_EQUAL(4, c.weekday);
        // Before the epoch, with a negative offset: still floor division.
        c = civilTime(0, -1);
        TEST_ASSERT_EQUAL(1969, c.year);
        TEST_ASSERT_EQUAL(12, c.month);
        TEST_ASSERT_EQUAL(31, c.day);
        TEST_ASSERT_EQUAL(23, c.hour);
        TEST_ASSERT_EQUAL(59, c.second);
        TEST_ASSERT_EQUAL(3, c.weekday);
    }

    void test_eu_summer_time() {
        // The published switches: 01:00 UTC on these Sundays.
        const struct { int64_t begin, end; } years[] = {
            {1711846800, 1729990800}, // 2024-03-31, 2024-10-27: the 31st is one
            {1774746000, 1792890000}, // 2026-03-29, 2026-10-25
            {1806195600, 1824944400}, // 2027-03-28, 2027-10-31
        };
        for (const auto& y : years) {
            TEST_ASSERT_FALSE(euSummerTime(y.begin - 1));
            TEST_ASSERT_TRUE(euSummerTime(y.begin));
            TEST_ASSERT_TRUE(euSummerTime((y.begin + y.end) / 2));
            TEST_ASSERT_TRUE(euSummerTime(y.end - 1));
            TEST_ASSERT_FALSE(euSummerTime(y.end));
            TEST_ASSERT_FALSE(euSummerTime(y.end + 60 * 86400));
        }
    }

    void test_utf8_copy_cuts_whole_characters() {
        char out[8];
        // "Привет" is 12 bytes; 7 fit, and the 4th letter would be cut in half.
        TEST_ASSERT_EQUAL(6, copyUtf8(out, sizeof(out), "Привет"));
        TEST_ASSERT_EQUAL_STRING("При", out);
        TEST_ASSERT_EQUAL(3, copyUtf8(out, sizeof(out), "abc"));
        TEST_ASSERT_EQUAL_STRING("abc", out);
        TEST_ASSERT_EQUAL(7, copyUtf8(out, sizeof(out), "abcdefghij"));
        TEST_ASSERT_EQUAL_STRING("abcdefg", out);
        // A 3-byte character straddling the end goes whole.
        TEST_ASSERT_EQUAL(5, copyUtf8(out, sizeof(out), "abcde\xE2\x82\xAC"));
        TEST_ASSERT_EQUAL_STRING("abcde", out);
        TEST_ASSERT_EQUAL(0, copyUtf8(out, sizeof(out), nullptr));
        TEST_ASSERT_EQUAL_STRING("", out);
    }
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_effect_reads_time_and_text);
    RUN_TEST(test_civil_time);
    RUN_TEST(test_eu_summer_time);
    RUN_TEST(test_utf8_copy_cuts_whole_characters);
    return UNITY_END();
}
