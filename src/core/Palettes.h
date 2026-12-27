#pragma once
// A shared catalogue of colour palettes, for any effect that offers a
// "Палитра" choice.
//
//   PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});
//   ...
//   const core::PaletteRef p = core::palette(uint8_t(pal));   // once per frame
//   f.at(x, y) = p(index, bri);                                // per pixel
//
// Every palette is 16 colours in flash (64 bytes), read in place by FastLED's
// ColorFromPalette: choosing one costs no RAM and no arena. An effect that
// wants to cross-fade palettes copies one into its own CRGBPalette16
// (`CRGBPalette16 mine = p.colors();`, 48 bytes of arena).
//
// Every palette here is a ring of colours of about the same light: any index
// can be a dot on its own, and neighbours differ in hue rather than jump
// between dark and bright.
//
// The Select stores the index, in the database and in MQTT. Append new
// palettes at the end only; reordering silently changes every saved choice.

#include <stdint.h>

#include <FastLED.h>

#include "Flash.h"

namespace core
{
    // ";"-separated Russian names, in catalogue order, for core::Select.
    extern const char kPaletteOptions[];
    constexpr uint8_t kPaletteCount = 14;

    // For a Select: PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});
    inline Flash paletteOptions() { return Flash(kPaletteOptions); }

    struct PaletteRef
    {
        const TProgmemRGBPalette16* entries;

        // A cyclic palette returns to its first colour; a linear one (black to
        // white, say) does not, and FastLED's blending would wrap
        // index 255 back to black. Linear ones are sampled without wrap, so
        // index 0 is the first colour and 255 the last for both kinds.
        bool cyclic;

        [[nodiscard]] CRGB operator()(uint8_t index, uint8_t brightness = 255) const
        {
            return ColorFromPalette(*entries, index, brightness, cyclic ? LINEARBLEND : LINEARBLEND_NOWRAP);
        }

        [[nodiscard]] CRGBPalette16 colors() const { return CRGBPalette16(*entries); }
    };

    // Out-of-range indices give the first palette.
    PaletteRef palette(uint8_t which);
}
