#pragma once
// Polar coordinates of every pixel about the matrix centre.
//
// Spirals, tunnels, radar sweeps, kaleidoscopes and "octopus" patterns are
// all a formula of (angle, radius). atan2 and sqrt per pixel per frame would
// eat the frame budget, so both are precomputed - at compile time, by the
// same integer code as core::angle16/isqrt32, into flash. No RAM, no arena,
// nothing to build at boot.
//
//   for (uint8_t y = 0; y < f.height(); ++y)
//       for (uint8_t x = 0; x < f.width(); ++x) {
//           const uint8_t a = core::polarAngle(x, y), r = core::polarRadius(x, y);
//           f.at(x, y) = CHSV(uint8_t(a * 2 + r - t), 255, 255);   // a spiral
//       }
//
// The centre is between the four middle pixels, (7.5, 7.5) on 16x16. For a
// centre that moves, use core::angle8/hypot32 from Fixed.h per pixel instead.

#include <stdint.h>

#include <FastLED.h>

#include "Fixed.h"

namespace core
{
    constexpr uint8_t kPolarWidth = MATRIX_WIDTH;
    constexpr uint8_t kPolarHeight = MATRIX_HEIGHT;

    // Radius unit: 16 per pixel, so the 8-bit value is pixels in Q4.4.
    // On 16x16: 11 for the four centre pixels, 120 at the middle of an edge,
    // 170 in a corner.
    constexpr uint8_t kPolarRadiusPerPixel = 16;

    struct PolarTable
    {
        uint8_t angle[kPolarWidth * kPolarHeight];
        uint8_t radius[kPolarWidth * kPolarHeight];
    };

    // Lives in flash (Polar.cpp). Not marked FL_PROGMEM here: on the ESP8266
    // PROGMEM names a section per source line, and a declaration and a
    // definition on different lines would disagree. Read it only through the
    // accessors - a plain load from flash of a single byte faults the ESP8266.
    extern const PolarTable kPolarTable;

    // Angle of pixel (x, y) seen from the centre: 0 = right, 64 = up,
    // 128 = left, 192 = down. Out-of-range coordinates clamp to the edge.
    inline uint8_t polarAngle(uint8_t x, uint8_t y)
    {
        if (x >= kPolarWidth) x = kPolarWidth - 1;
        if (y >= kPolarHeight) y = kPolarHeight - 1;
        return FL_PGM_READ_BYTE_NEAR(&kPolarTable.angle[(uint16_t(y) * kPolarWidth) + x]);
    }

    // Distance of pixel (x, y) from the centre, 16 per pixel (see above).
    inline uint8_t polarRadius(uint8_t x, uint8_t y)
    {
        if (x >= kPolarWidth) x = kPolarWidth - 1;
        if (y >= kPolarHeight) y = kPolarHeight - 1;
        return FL_PGM_READ_BYTE_NEAR(&kPolarTable.radius[(uint16_t(y) * kPolarWidth) + x]);
    }

    // The table, as a constexpr function, so tests can compare it against the
    // run-time helpers and the definition can be checked at compile time.
    constexpr PolarTable makePolarTable()
    {
        PolarTable t{};
        for (uint8_t y = 0; y < kPolarHeight; ++y)
            for (uint8_t x = 0; x < kPolarWidth; ++x)
            {
                // Offsets from the centre in half pixels: exact integers even
                // when the centre falls between pixels.
                const int32_t dx = 2 * x - (kPolarWidth - 1);
                const int32_t dy = 2 * y - (kPolarHeight - 1);
                const uint16_t i = uint16_t((y * kPolarWidth) + x);
                t.angle[i] = angle8(dx, dy);
                // r * 16 = sqrt(dx^2 + dy^2) / 2 * 16, rounded.
                const uint32_t r = (isqrt32(uint32_t(256 * (dx * dx + dy * dy))) + 1) / 2;
                t.radius[i] = uint8_t(r > 255 ? 255 : r);
            }
        return t;
    }
}
