#pragma once
// Whole-frame operations: blur, scroll, mirror, time-correct fade.
//
// The frame buffer persists between render() calls, so "fade a little, then
// draw" gives trails for free, "blur, then draw" gives glow, and "scroll, then
// draw a new edge" gives rain and tickers. These are the operations that make
// those idioms one line each. They work in place, keep no state and use at
// most one row of stack; all of them go through Frame::at().

#include <stdint.h>

#include <FastLED.h>

#include "Fixed.h"
#include "Frame.h"

namespace core
{
    // FastLED's blur1d along every row, then every column: each pixel keeps
    // 255 - amount of itself and gives amount/2 to each neighbour. Rows are
    // rings round the lamp (core/Cylinder.h); light that would leave over the
    // top or the bottom is lost, so a blurred frame also slowly dims.
    // `amount` is per frame: 16 is a soft glow, 64 a haze, 128+ a smear.
    void blur2d(const Frame& f, fract8 amount);
    void blurRows(const Frame& f, fract8 amount);
    void blurColumns(const Frame& f, fract8 amount);

    // Scrolls the picture by whole pixels: dx > 0 moves it right, dy > 0 up.
    // Without wrap the uncovered edge turns black; with wrap what leaves one
    // side comes back on the other.
    void shift(const Frame& f, int8_t dx, int8_t dy, bool wrap = false);

    // Scrolls one row (one column) by a subpixel amount, blending neighbours.
    // Shifting every row by its own small amount - from inoise8, a sine - is
    // the "noise smear" behind comets, smoke and soap films.
    void shiftRow(const Frame& f, uint8_t y, Q8 dx, bool wrap = false);
    void shiftColumn(const Frame& f, uint8_t x, Q8 dy, bool wrap = false);

    // Copy one half onto the other, mirrored: draw in one part, get symmetry.
    void mirrorX(const Frame& f); // left half -> right half
    void mirrorY(const Frame& f); // bottom half -> top half
    void mirrorQuad(const Frame& f); // bottom-left quadrant -> all four
    // Below the x = y diagonal -> above it (square part of the frame). After
    // drawing in the bottom-left quadrant, mirrorDiagonal() then mirrorQuad()
    // is an eight-way kaleidoscope.
    void mirrorDiagonal(const Frame& f);

    // Fade amount for this frame so that trails last the same time whatever
    // dtMs is. `perFrame` is what one frame at 60 fps should take:
    // `f.fade(core::dtFade(dtMs, 24))`. A frame that comes late fades more.
    uint8_t dtFade(uint16_t dtMs, uint8_t perFrame);
}
