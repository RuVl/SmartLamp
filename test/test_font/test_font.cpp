// Host tests for the text and digit fonts (core/Font.h): the UTF-8 decoder,
// the mapping onto the glyph set, widths, and that drawing lands where it
// should and conserves light at a fractional position.

#include <unity.h>

#include <FastLED.h>

#include "core/Font.h"
#include "core/Frame.h"
#include "core/Matrix.h"

using namespace core;

namespace {
    constexpr Geometry kGeometry{MATRIX_WIDTH, MATRIX_HEIGHT, MatrixType::Serpentine,
                                 Corner::BottomLeft, Direction::Right};

    CRGB pixels[MATRIX_WIDTH * MATRIX_HEIGHT];
    uint16_t indexMap[MATRIX_WIDTH * MATRIX_HEIGHT];

    Frame frame() {
        buildIndexMap(indexMap, kGeometry);
        Frame f(pixels, indexMap, kGeometry);
        f.clear();
        return f;
    }

    void test_utf8_decodes_ascii_cyrillic_and_beyond() {
        const char* s = "AжЁ€\U0001F600";
        TEST_ASSERT_EQUAL_UINT32('A', utf8Next(s));
        TEST_ASSERT_EQUAL_UINT32(0x436, utf8Next(s));    // ж
        TEST_ASSERT_EQUAL_UINT32(0x401, utf8Next(s));    // Ё
        TEST_ASSERT_EQUAL_UINT32(0x20AC, utf8Next(s));   // €, three bytes
        TEST_ASSERT_EQUAL_UINT32(0x1F600, utf8Next(s));  // emoji, four bytes
        TEST_ASSERT_EQUAL_UINT32(0, utf8Next(s));
        TEST_ASSERT_EQUAL_UINT32(0, utf8Next(s));        // stays on the NUL
    }

    void test_utf8_survives_broken_input() {
        // A stray continuation byte, a lead without its continuation, an
        // overlong '/', and a sequence cut by the end of the string.
        const char bad[] = {'\x80', 'a', '\xD0', 'b', '\xC0', '\xAF', 'c', '\xD0', 0};
        const char* s = bad;
        TEST_ASSERT_EQUAL_UINT32(0xFFFD, utf8Next(s));
        TEST_ASSERT_EQUAL_UINT32('a', utf8Next(s));
        TEST_ASSERT_EQUAL_UINT32(0xFFFD, utf8Next(s));
        TEST_ASSERT_EQUAL_UINT32('b', utf8Next(s));
        TEST_ASSERT_EQUAL_UINT32(0xFFFD, utf8Next(s));   // overlong C0 AF
        TEST_ASSERT_EQUAL_UINT32('c', utf8Next(s));
        TEST_ASSERT_EQUAL_UINT32(0xFFFD, utf8Next(s));   // D0 then NUL
        TEST_ASSERT_EQUAL_UINT32(0, utf8Next(s));
        TEST_ASSERT_EQUAL_PTR(bad + 8, s);               // never past the end
    }

    void test_glyph_set() {
        TEST_ASSERT_EQUAL_UINT8(kGlyphSpace, glyphOf(' '));
        TEST_ASSERT_EQUAL_UINT8('A' - 0x20, glyphOf('A'));
        TEST_ASSERT_EQUAL_UINT8(95, glyphOf(0x410));     // А
        TEST_ASSERT_EQUAL_UINT8(158, glyphOf(0x44F));    // я
        TEST_ASSERT_EQUAL_UINT8(159, glyphOf(0x401));    // Ё
        TEST_ASSERT_EQUAL_UINT8(160, glyphOf(0x451));    // ё
        TEST_ASSERT_EQUAL_UINT8(kGlyphUnknown, glyphOf(0x20AC));
        TEST_ASSERT_EQUAL_UINT8(kGlyphUnknown, glyphOf(0xFFFD));
        TEST_ASSERT_EQUAL_UINT8(kGlyphUnknown, glyphOf('\n'));
        TEST_ASSERT_EQUAL_UINT8(kGlyphSpace, glyphOf(0xA0));
        TEST_ASSERT_EQUAL_UINT8('-' - 0x20, glyphOf(0x2013));
        // Every glyph is inked or (space) blank but never empty, in both fonts.
        for (uint8_t g = 0; g < kGlyphCount; ++g) {
            TEST_ASSERT_TRUE(glyphWidth(kFont5x8, g) > 0);
            TEST_ASSERT_TRUE(glyphWidth(kFont5x8, g) <= 5);
            TEST_ASSERT_TRUE(glyphWidth(kFont6x10, g) > 0);
            TEST_ASSERT_TRUE(glyphWidth(kFont6x10, g) <= 6);
            TEST_ASSERT_TRUE(glyphWidth(kFont7x13B, g) > 0);
            TEST_ASSERT_TRUE(glyphWidth(kFont7x13B, g) <= 7);
        }
        // Ё carries its dots above the capital: the top row is used.
        uint16_t any = 0;
        for (uint8_t c = 0; c < glyphWidth(kFont5x8, 159); ++c) any |= glyphColumn(kFont5x8, 159, c);
        TEST_ASSERT_TRUE(any & 1);
        TEST_ASSERT_EQUAL_UINT16(0, glyphColumn(kFont5x8, 159, 40));  // past the glyph
    }

    void test_widths() {
        TEST_ASSERT_EQUAL_UINT16(0, textWidth(kFont5x8, ""));
        TEST_ASSERT_EQUAL_UINT16(1, textWidth(kFont5x8, "!"));
        TEST_ASSERT_EQUAL_UINT16(3, textWidth(kFont5x8, " "));
        // Proportional: "i" is narrower than "Ш"; spacing between, not after.
        TEST_ASSERT_TRUE(glyphWidth(kFont5x8, glyphOf('i')) < glyphWidth(kFont5x8, glyphOf(0x428)));
        const uint16_t w = glyphWidth(kFont5x8, glyphOf(0x41F)) + 1 + glyphWidth(kFont5x8, glyphOf(0x440));
        TEST_ASSERT_EQUAL_UINT16(w, textWidth(kFont5x8, "Пр"));
        TEST_ASSERT_EQUAL_UINT16(w + 1, textWidth(kFont5x8, "Пр", 2));  // one gap, one column wider
        // An unknown character takes the width of '?', it does not vanish.
        TEST_ASSERT_EQUAL_UINT16(glyphWidth(kFont5x8, kGlyphUnknown), textWidth(kFont5x8, "€"));
        TEST_ASSERT_EQUAL_UINT8(6, textLength("Привет"));
        TEST_ASSERT_EQUAL_UINT8(0, textLength(""));
    }

    uint32_t total(const Frame& f) {
        uint32_t s = 0;
        for (uint16_t i = 0; i < f.count(); ++i) s += f[i].r;
        return s;
    }

    void test_draw_glyph_places_and_clips() {
        const Frame f = frame();
        // "!" is one column: rows 1..4 and 6 of the 5x8 cell inked (a dot below).
        drawGlyph(f, kFont5x8, glyphOf('!'), q8(3), 10, CRGB(255, 0, 0));
        const uint16_t col = glyphColumn(kFont5x8, glyphOf('!'), 0);
        for (uint8_t row = 0; row < 8; ++row)
            TEST_ASSERT_EQUAL_UINT8((col >> row & 1) ? 255 : 0, f.at(3, uint8_t(10 - row)).r);
        TEST_ASSERT_EQUAL_UINT8(0, f.at(2, 9).r);
        TEST_ASSERT_EQUAL_UINT8(0, f.at(4, 9).r);

        // Half a pixel to the right: the light splits, the total stays.
        const uint32_t whole = total(f);
        f.clear();
        drawGlyph(f, kFont5x8, glyphOf('!'), q8(3) + 128, 10, CRGB(255, 0, 0));
        const uint32_t split = total(f);
        TEST_ASSERT_UINT32_WITHIN(8, whole, split);
        TEST_ASSERT_TRUE(f.at(3, 9).r > 100 && f.at(4, 9).r > 100);

        // Off the left edge and partly off the top: clipped, nothing wraps.
        f.clear();
        drawText(f, kFont5x8, "ЖЖЖЖ", q8(-30), 18, CRGB::White);
        TEST_ASSERT_EQUAL_UINT32(0, total(f));
        drawText(f, kFont7x13B, "Ш", q8(14), 15, CRGB::White);
        for (uint8_t y = 0; y < 16; ++y) TEST_ASSERT_EQUAL_UINT8(0, f.at(0, y).r);
    }

    void test_digits() {
        // 8 is the full 3x5 block but the two holes.
        uint8_t lit = 0;
        for (uint8_t y = 0; y < 5; ++y)
            for (uint8_t x = 0; x < 3; ++x) lit += digitPixel(kDigits3x5, 8, x, y);
        TEST_ASSERT_EQUAL_UINT8(13, lit);
        TEST_ASSERT_FALSE(digitPixel(kDigits3x5, 8, 1, 1));
        TEST_ASSERT_FALSE(digitPixel(kDigits3x5, 8, 3, 0));   // outside
        TEST_ASSERT_FALSE(digitPixel(kDigits3x5, 11, 0, 0));  // no such glyph
        // The dash is one row across the middle in every size.
        for (const DigitFont* d : {&kDigits3x5, &kDigits4x5, &kDigits5x7, &kDigits3x7}) {
            for (uint8_t x = 0; x < d->width; ++x)
                TEST_ASSERT_TRUE(digitPixel(*d, kDigitDash, x, uint8_t(d->height / 2)));
        }
        const Frame f = frame();
        drawDigit(f, kDigits5x7, 1, 2, 15, CRGB::White);
        TEST_ASSERT_EQUAL_UINT8(255, f.at(4, 15).r);   // top of the stem
        TEST_ASSERT_EQUAL_UINT8(255, f.at(2 + 1, 9).r); // the foot
        TEST_ASSERT_EQUAL_UINT8(0, f.at(2, 15).r);
    }

    // What the viewer has left of a glyph once its first column is gone.
    uint16_t withoutLeft(uint8_t glyph) {
        uint16_t bits = 0;
        for (uint8_t y = 0; y < kDigits3x7.height; ++y)
            for (uint8_t x = 1; x < kDigits3x7.width; ++x)
                bits = uint16_t(bits << 1 | digitPixel(kDigits3x7, glyph, x, y));
        return bits;
    }

    void test_front_clock() {
        // Four slots that neither touch nor leave the matrix: a dark column
        // between tens and units, two dark rows between hours and minutes.
        TEST_ASSERT_EQUAL_UINT8(kFrontMid - 1, frontSlotX(0) + kDigits3x7.width - 1);
        TEST_ASSERT_EQUAL_UINT8(kFrontMid + 1, frontSlotX(1));
        TEST_ASSERT_EQUAL_UINT8(15, frontSlotTop(1));
        TEST_ASSERT_EQUAL_UINT8(9, frontSlotTop(1) - kDigits3x7.height + 1);
        TEST_ASSERT_EQUAL_UINT8(0, frontSlotTop(2) - kDigits3x7.height + 1);

        // Units are plain digits; the dash and a blank marker pass anywhere.
        for (uint8_t d = 0; d <= kDigitDash; ++d) TEST_ASSERT_EQUAL_UINT8(d, frontGlyph(3, d));
        TEST_ASSERT_EQUAL_UINT8(kDigitDash, frontGlyph(0, kDigitDash));
        TEST_ASSERT_EQUAL_UINT8(0xFF, frontGlyph(2, 0xFF));

        // The point of the second forms: tens (0..5) stay six different
        // digits without their left column.
        for (uint8_t a = 0; a <= 5; ++a) {
            const uint8_t ga = frontGlyph(0, a);
            TEST_ASSERT_TRUE(ga < kDigits3x7.glyphs);
            for (uint8_t b = uint8_t(a + 1); b <= 5; ++b)
                TEST_ASSERT_TRUE(withoutLeft(ga) != withoutLeft(frontGlyph(0, b)));
        }
        TEST_ASSERT_FALSE(digitPixel(kDigits3x7, kDigits3x7.glyphs, 0, 0));
    }
}

void setUp() {}
void tearDown() {}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_utf8_decodes_ascii_cyrillic_and_beyond);
    RUN_TEST(test_utf8_survives_broken_input);
    RUN_TEST(test_glyph_set);
    RUN_TEST(test_widths);
    RUN_TEST(test_draw_glyph_places_and_clips);
    RUN_TEST(test_digits);
    RUN_TEST(test_front_clock);
    return UNITY_END();
}
