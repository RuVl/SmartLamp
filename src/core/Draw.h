#pragma once
// Anti-aliased drawing at subpixel coordinates.
//
// A 16x16 matrix has no room for jagged motion: a dot that moves in whole
// pixels visibly hops, a line drawn with Bresenham is a staircase. Everything
// here takes Q8 coordinates (core/Fixed.h, 256 = one pixel) and spreads the
// colour over the pixels it partly covers, so a dot gliding by a tenth of a
// pixel per frame glides.
//
// Pixel (x, y) has its centre at exactly (q8(x), q8(y)); the matrix centre is
// (q8(7.5), q8(7.5)). Anything may lie partly or wholly outside the matrix.
// The lamp is a cylinder (core/Cylinder.h): what goes past the last column
// comes back at column 0, so a dot can circle the lamp without a jump; past
// the top or the bottom it is dropped.
//
// All of it goes through Frame::at(), so the matrix geometry stays in Matrix.h.

#include <stdint.h>

#include <FastLED.h>

#include "Fixed.h"
#include "Frame.h"

namespace core
{
    // How a colour lands on what is already there.
    enum class Blend : uint8_t
    {
        Add, // light adds up (saturating): glows, sparks, overlapping trails
        Max, // per-channel maximum: crossing trails do not burn out to white
        Over, // paint over: opaque objects in front of a background
    };

    [[nodiscard]] inline bool inside(const Frame& f, int32_t x, int32_t y)
    {
        return x >= 0 && y >= 0 && x < f.width() && y < f.height();
    }

    // One pixel at whole coordinates, clipped: unlike Frame::at(), a point off
    // the matrix is dropped rather than clamped onto the corner pixel.
    // `cover` is how much of the pixel the colour covers, 0..256 (256 = all).
    void plot(const Frame& f, int32_t x, int32_t y, CRGB c, Blend mode = Blend::Add, uint16_t cover = 256);

    // A dot of one pixel's worth of light at a subpixel position, shared
    // between up to four pixels. With Blend::Add the four shares sum exactly
    // to `c` (when nothing saturates and nothing is clipped), so a moving dot
    // keeps a constant brightness - the Wu "pixelF" of the lamp firmwares.
    void pointWu(const Frame& f, Q8 x, Q8 y, CRGB c, Blend mode = Blend::Add);

    // Xiaolin Wu line, one pixel wide. Brightness is per unit of length along
    // the major axis, so a line shorter than a pixel is dimmer, and a line of
    // zero length draws nothing - use pointWu() for a dot. Drawing a moving
    // object as a line from its previous position to the current one leaves a
    // continuous trail however fast it goes.
    void lineWu(const Frame& f, Q8 x0, Q8 y0, Q8 x1, Q8 y1, CRGB c, Blend mode = Blend::Add);

    // Ring of radius r, about one pixel thick, brightest on the radius.
    void circleWu(const Frame& f, Q8 cx, Q8 cy, Q8 r, CRGB c, Blend mode = Blend::Add);

    // Filled disc of radius r with a soft one-pixel edge. A disc below half a
    // pixel is just a faint dot; use pointWu() for those.
    void discWu(const Frame& f, Q8 cx, Q8 cy, Q8 r, CRGB c, Blend mode = Blend::Add);

    enum class LeafTip : uint8_t
    {
        Round, // an oval
        Pointed, // a lens: |v| < 1 - u^2
    };

    // A tilted leaf with a soft edge: `len` and `wid` are half-axes, `angle`
    // the direction of the long one (core::angle8: 0 right, 64 up). The edge
    // softens in proportion to the size, not over a fixed pixel, so a leaf
    // that turns edge on thins out smoothly instead of losing its rows one by
    // one. `cover`, 0..256, fades the whole of it.
    void leafWu(const Frame& f, Q8 cx, Q8 cy, uint8_t angle, Q8 len, Q8 wid, CRGB c, LeafTip tip,
                Blend mode = Blend::Over, uint16_t cover = 256);
}
