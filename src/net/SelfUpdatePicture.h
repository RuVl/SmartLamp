#pragma once
// What the lamp shows just before it changes its firmware. The boot loader then
// needs about nine seconds, the strip keeps the last frame meanwhile, and a lamp
// that looks hung gets unplugged - the one thing it would not survive. So the
// last frame says "wait" by itself: an hourglass on either side of the cylinder.

#include "core/Font.h"
#include "core/Frame.h"

namespace net::update
{
    // Draws the frame for `ms` since the start; false once the text has run
    // past and only the hourglasses are left.
    inline bool drawGoodbye(const core::Frame& f, uint32_t ms)
    {
        constexpr uint32_t kPxPerS = 14;
        // Row by row from the top, bit 6 = left column.
        static const uint8_t kGlass[] CORE_PROGMEM = {0x7F, 0x22, 0x3E, 0x1C, 0x08, 0x14, 0x3E, 0x7F};
        const CRGB glass(150, 70, 10), letters(170, 100, 40);

        f.clear();
        for (uint8_t row = 0; row < sizeof(kGlass); ++row)
        {
            const uint8_t bits = CORE_READ_BYTE(&kGlass[row]);
            for (uint8_t x = 0; x < 7; ++x)
                if (bits >> (6 - x) & 1)
                    for (const uint8_t left : {0, 8}) f.at(left + x, f.height() - 1 - row) = glass;
        }
        const int32_t x = int32_t(f.width()) * 256 - int32_t(ms * kPxPerS * 256 / 1000);
        char text[48];
        const core::Flash words = FSTR("Обновляюсь, не выключай");
        size_t n = 0;
        for (; n < sizeof(text) - 1 && words.at(n) != 0; ++n) text[n] = char(words.at(n));
        text[n] = 0;
        if (x < -int32_t(core::textWidth(core::kFont5x8, text)) * 256) return false;
        core::drawText(f, core::kFont5x8, text, core::Q8(x), 8, letters);
        return true;
    }
}
