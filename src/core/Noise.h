#pragma once
// FastLED's inoise8() with its hole mended.
//
// The raw noise is said to span -64..64 but now and then reaches -65, and the
// scaling to 0..255 then wraps: the very darkest point of the field comes out
// as 255. In a slow effect that is a flash, or a lantern hopping aside, a few
// times an hour. Same cost, same values everywhere else.

#include <FastLED.h>

namespace core
{
    inline uint8_t noiseFromRaw(int8_t raw)
    {
        const uint8_t n = raw < -64 ? 0 : uint8_t(raw + 64);
        return qadd8(n, n);
    }

    inline uint8_t noise8(uint16_t x, uint16_t y) { return noiseFromRaw(inoise8_raw(x, y)); }
    inline uint8_t noise8(uint16_t x, uint16_t y, uint16_t z) { return noiseFromRaw(inoise8_raw(x, y, z)); }
}
