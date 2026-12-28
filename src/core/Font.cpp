#include "Font.h"

namespace core
{
    // ---- clock digits: hand-drawn for the lamp, no third-party glyphs ------
    //
    // One byte per row, the leftmost column in the highest used bit.

    const uint8_t kDigits3x5Rows[] CORE_PROGMEM = {
        0b111, 0b101, 0b101, 0b101, 0b111,  // 0
        0b010, 0b110, 0b010, 0b010, 0b111,  // 1
        0b111, 0b001, 0b111, 0b100, 0b111,  // 2
        0b111, 0b001, 0b011, 0b001, 0b111,  // 3
        0b101, 0b101, 0b111, 0b001, 0b001,  // 4
        0b111, 0b100, 0b111, 0b001, 0b111,  // 5
        0b111, 0b100, 0b111, 0b101, 0b111,  // 6
        0b111, 0b001, 0b001, 0b010, 0b010,  // 7
        0b111, 0b101, 0b111, 0b101, 0b111,  // 8
        0b111, 0b101, 0b111, 0b001, 0b111,  // 9
        0b000, 0b000, 0b111, 0b000, 0b000,  // -
    };

    const uint8_t kDigits4x5Rows[] CORE_PROGMEM = {
        0b0110, 0b1001, 0b1001, 0b1001, 0b0110,  // 0
        0b0010, 0b0110, 0b0010, 0b0010, 0b0111,  // 1
        0b1110, 0b0001, 0b0110, 0b1000, 0b1111,  // 2
        0b1110, 0b0001, 0b0110, 0b0001, 0b1110,  // 3
        0b1001, 0b1001, 0b1111, 0b0001, 0b0001,  // 4 (open top: the closed one reads as "+")
        0b1111, 0b1000, 0b1110, 0b0001, 0b1110,  // 5
        0b0110, 0b1000, 0b1110, 0b1001, 0b0110,  // 6
        0b1111, 0b0001, 0b0010, 0b0100, 0b0100,  // 7
        0b0110, 0b1001, 0b0110, 0b1001, 0b0110,  // 8
        0b0110, 0b1001, 0b0111, 0b0001, 0b0110,  // 9
        0b0000, 0b0000, 0b1111, 0b0000, 0b0000,  // -
    };

    const uint8_t kDigits5x7Rows[] CORE_PROGMEM = {
        0b01110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110,  // 0
        0b00100, 0b01100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110,  // 1
        0b01110, 0b10001, 0b00001, 0b00010, 0b00100, 0b01000, 0b11111,  // 2
        0b01110, 0b10001, 0b00001, 0b00110, 0b00001, 0b10001, 0b01110,  // 3
        0b00010, 0b00110, 0b01010, 0b10010, 0b11111, 0b00010, 0b00010,  // 4
        0b11111, 0b10000, 0b11110, 0b00001, 0b00001, 0b10001, 0b01110,  // 5
        0b00110, 0b01000, 0b10000, 0b11110, 0b10001, 0b10001, 0b01110,  // 6
        0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b01000, 0b01000,  // 7
        0b01110, 0b10001, 0b10001, 0b01110, 0b10001, 0b10001, 0b01110,  // 8
        0b01110, 0b10001, 0b10001, 0b01111, 0b00001, 0b00010, 0b01100,  // 9
        0b00000, 0b00000, 0b00000, 0b11111, 0b00000, 0b00000, 0b00000,  // -
    };

    const uint8_t kDigits3x7Rows[] CORE_PROGMEM = {
        0b111, 0b101, 0b101, 0b101, 0b101, 0b101, 0b111,  // 0
        0b010, 0b110, 0b010, 0b010, 0b010, 0b010, 0b111,  // 1
        0b111, 0b001, 0b001, 0b111, 0b100, 0b100, 0b111,  // 2
        0b111, 0b001, 0b001, 0b111, 0b001, 0b001, 0b111,  // 3
        0b101, 0b101, 0b101, 0b111, 0b001, 0b001, 0b001,  // 4
        0b111, 0b100, 0b100, 0b111, 0b001, 0b001, 0b111,  // 5
        0b111, 0b100, 0b100, 0b111, 0b101, 0b101, 0b111,  // 6
        0b111, 0b001, 0b001, 0b010, 0b010, 0b010, 0b010,  // 7
        0b111, 0b101, 0b101, 0b111, 0b101, 0b101, 0b111,  // 8
        0b111, 0b101, 0b101, 0b111, 0b001, 0b001, 0b111,  // 9
        0b000, 0b000, 0b000, 0b111, 0b000, 0b000, 0b000,  // -
        0b001, 0b011, 0b001, 0b001, 0b001, 0b001, 0b001,  // 1, tens
        0b111, 0b001, 0b001, 0b011, 0b010, 0b010, 0b111,  // 2, tens
        0b111, 0b010, 0b010, 0b011, 0b001, 0b001, 0b111,  // 5, tens
    };

    // ---- UTF-8 ----------------------------------------------------------

    uint32_t utf8Next(const char*& s)
    {
        constexpr uint32_t kReplacement = 0xFFFD;
        const auto* p = reinterpret_cast<const uint8_t*>(s);
        const uint8_t lead = p[0];
        if (lead == 0) return 0;
        if (lead < 0x80)
        {
            ++s;
            return lead;
        }

        uint8_t extra = 0;
        uint32_t cp = 0;
        uint32_t least = 0;   // smallest code point that needs this many bytes
        if ((lead & 0xE0) == 0xC0) { extra = 1; cp = lead & 0x1F; least = 0x80; }
        else if ((lead & 0xF0) == 0xE0) { extra = 2; cp = lead & 0x0F; least = 0x800; }
        else if ((lead & 0xF8) == 0xF0) { extra = 3; cp = lead & 0x07; least = 0x10000; }
        else
        {
            ++s;   // a stray continuation byte or an invalid lead
            return kReplacement;
        }

        for (uint8_t i = 1; i <= extra; ++i)
        {
            // A NUL here fails the test too, so a cut sequence never reads
            // past the end of the string.
            if ((p[i] & 0xC0) != 0x80)
            {
                ++s;
                return kReplacement;
            }
            cp = (cp << 6) | (p[i] & 0x3F);
        }
        s += extra + 1;
        // Overlong forms and surrogates are not characters.
        if (cp < least || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return kReplacement;
        return cp;
    }

    uint8_t glyphOf(uint32_t cp)
    {
        if (cp >= 0x20 && cp <= 0x7E) return uint8_t(cp - 0x20);
        if (cp >= 0x410 && cp <= 0x44F) return uint8_t(95 + (cp - 0x410));
        switch (cp)
        {
        case 0x401: return 159;      // Ё
        case 0x451: return 160;      // ё
        case 0xB0: return 161;       // °
        case 0x2116: return 162;     // №
        case 0xAB: return 163;       // «
        case 0xBB: return 164;       // »
        case 0x2014: return 165;     // —
        case 0x2026: return 166;     // …
        // Look-alikes that phones put in by themselves.
        case 0xA0: return kGlyphSpace;              // no-break space
        case 0x2013: return '-' - 0x20;             // en dash
        case 0x2018: case 0x2019: return '\'' - 0x20;
        case 0x201C: case 0x201D: case 0x201E: return '"' - 0x20;
        default: return kGlyphUnknown;
        }
    }

    // ---- text fonts -----------------------------------------------------

    namespace
    {
        uint16_t offsetOf(const Font& font, uint8_t glyph)
        {
            const uint8_t* p = font.offsets + 2 * uint16_t(glyph);
            return uint16_t(CORE_READ_BYTE(p) | (uint16_t(CORE_READ_BYTE(p + 1)) << 8));
        }
    }

    uint8_t glyphWidth(const Font& font, uint8_t glyph)
    {
        if (glyph >= kGlyphCount) glyph = kGlyphUnknown;
        return uint8_t(offsetOf(font, uint8_t(glyph + 1)) - offsetOf(font, glyph));
    }

    uint16_t glyphColumn(const Font& font, uint8_t glyph, uint8_t column)
    {
        if (glyph >= kGlyphCount) glyph = kGlyphUnknown;
        const uint16_t start = offsetOf(font, glyph);
        if (column >= offsetOf(font, uint8_t(glyph + 1)) - start) return 0;
        const uint8_t* p = font.bits + (start + column) * uint16_t(font.rowBytes);
        uint16_t bits = CORE_READ_BYTE(p);
        if (font.rowBytes > 1) bits |= uint16_t(CORE_READ_BYTE(p + 1)) << 8;
        return bits;
    }

    uint16_t textWidth(const Font& font, const char* text, uint8_t spacing)
    {
        uint16_t w = 0;
        bool first = true;
        for (uint32_t cp = utf8Next(text); cp != 0; cp = utf8Next(text))
        {
            if (!first) w += spacing;
            w += glyphWidth(font, glyphOf(cp));
            first = false;
        }
        return w;
    }

    uint8_t textLength(const char* text)
    {
        uint8_t n = 0;
        while (utf8Next(text) != 0) ++n;
        return n;
    }

    namespace
    {
        // Text is clipped at the joint of the cylinder, not wrapped round it:
        // a line longer than the lamp would land on top of itself. The text
        // window starts and ends at the joint - the back of the lamp.
        void plotFlat(const Frame& f, int32_t x, int32_t y, CRGB c, Blend mode, uint16_t cover = 256)
        {
            if (x < 0 || x >= int32_t(f.width())) return;
            plot(f, x, y, c, mode, cover);
        }
    }

    uint8_t drawGlyph(const Frame& f, const Font& font, uint8_t glyph, Q8 x, int16_t top,
                      CRGB c, uint8_t scaleY, Blend mode)
    {
        const uint8_t w = glyphWidth(font, glyph);
        const int32_t px = q8Floor(x);
        const uint8_t frac = q8Frac(x);
        // Skip a glyph wholly off the frame: a long text is mostly off-screen.
        if (px + w < 0 || px >= int32_t(f.width())) return w;
        if (scaleY == 0) scaleY = 1;
        for (uint8_t col = 0; col < w; ++col)
        {
            const uint16_t bits = glyphColumn(font, glyph, col);
            if (bits == 0) continue;
            for (uint8_t row = 0; row < font.height; ++row)
            {
                if ((bits >> row & 1) == 0) continue;
                for (uint8_t k = 0; k < scaleY; ++k)
                {
                    const int32_t y = int32_t(top) - row * scaleY - k;
                    plotFlat(f, px + col, y, c, mode, uint16_t(256 - frac));
                    if (frac != 0) plotFlat(f, px + col + 1, y, c, mode, frac);
                }
            }
        }
        return w;
    }

    Q8 drawText(const Frame& f, const Font& font, const char* text, Q8 x, int16_t top, CRGB c,
                uint8_t spacing, uint8_t scaleY, Blend mode)
    {
        for (uint32_t cp = utf8Next(text); cp != 0; cp = utf8Next(text))
        {
            const uint8_t w = drawGlyph(f, font, glyphOf(cp), x, top, c, scaleY, mode);
            x += q8(int(w) + spacing);
        }
        return x;
    }

    // ---- clock digits ---------------------------------------------------

    bool digitPixel(const DigitFont& font, uint8_t glyph, uint8_t x, uint8_t y)
    {
        const uint8_t width = font.width;
        const uint8_t height = font.height;
        if (glyph >= font.glyphs || x >= width || y >= height) return false;
        const uint8_t row = CORE_READ_BYTE(font.rows + uint16_t(glyph) * height + y);
        return (row >> (width - 1 - x) & 1) != 0;
    }

    void drawDigit(const Frame& f, const DigitFont& font, uint8_t glyph, int16_t x, int16_t top,
                   CRGB c, Blend mode)
    {
        for (uint8_t y = 0; y < font.height; ++y)
            for (uint8_t dx = 0; dx < font.width; ++dx)
                if (digitPixel(font, glyph, dx, y)) plotFlat(f, x + dx, int32_t(top) - y, c, mode);
    }
}
