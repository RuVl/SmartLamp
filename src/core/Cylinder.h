#pragma once
// The lamp is a cylinder: the matrix is rolled up, so its last column sits
// right next to column 0. There is a top and a bottom, but no left or right
// edge - anything that crosses x = width - 1 must come back at x = 0, and a
// picture must not change abruptly across that joint.
//
// core/Draw.h and blurRows()/blur2d() already wrap x. What is here is for an
// effect's own geometry: distances that go the short way round, coordinates
// folded back into the matrix, and noise that closes into a ring.
//
// MATRIX_WRAP_X=0 builds the same effects for a flat panel: nothing wraps.

#include <stdint.h>

#include "Fixed.h"
#include "Trig.h"

#ifndef MATRIX_WRAP_X
#define MATRIX_WRAP_X 1
#endif

namespace core
{
    constexpr bool kWrapX = MATRIX_WRAP_X != 0;
    constexpr uint8_t kCylWidth = MATRIX_WIDTH;

    // Column x folded into 0..width-1. On a flat panel x is returned as is.
    constexpr int32_t wrapX(int32_t x)
    {
        if (!kWrapX) return x;
        x %= kCylWidth;
        return x < 0 ? x + kCylWidth : x;
    }

    // The same for a Q8 x (256 = one column).
    constexpr Q8 wrapQ8(Q8 x)
    {
        if (!kWrapX) return x;
        constexpr int32_t span = int32_t(kCylWidth) * kQ8One;
        x %= span;
        return x < 0 ? x + span : x;
    }

    // Horizontal distance b - a the short way round: -width/2..width/2.
    // Use it for every "how far apart" along x - a glow, a repulsion, a
    // nearest-cell test - or the joint becomes a wall.
    constexpr int32_t dxWrap(int32_t dx)
    {
        if (!kWrapX) return dx;
        dx = wrapX(dx);
        return dx > kCylWidth / 2 ? dx - kCylWidth : dx;
    }

    constexpr Q8 dxWrapQ8(Q8 dx)
    {
        if (!kWrapX) return dx;
        constexpr int32_t span = int32_t(kCylWidth) * kQ8One;
        dx = wrapQ8(dx);
        return dx > span / 2 ? dx - span : dx;
    }

    // Noise that closes round the lamp. Column x is put on a circle in the
    // noise plane, so column width-1 and column 0 are neighbours there too;
    // the height is the third noise axis. Feed u(x), v(x) and your y to
    // noise8 (core/Noise.h) or inoise16:
    //
    //   core::CylNoise ring;                         // effect state, 64 B
    //   ring.setup(40, zoomAngle, t >> 4, t >> 5);   // per frame or on change
    //   core::noise8(ring.u(x), ring.v(x), y * 40 + rise);
    //
    // `step` is the noise distance between neighbouring columns (what an
    // effect multiplied x by for flat noise). `turn` (65536 = once round)
    // spins the pattern round the lamp; moving the centre (cu, cv) changes
    // the pattern as time goes on, like the third axis did on a flat panel.
    struct CylNoise
    {
        uint16_t uu[kCylWidth];
        uint16_t vv[kCylWidth];

        void setup(uint16_t step, uint16_t turn = 0, uint16_t cu = 0, uint16_t cv = 0)
        {
            // circumference = width * step, radius = circumference / 2pi.
            const uint32_t radius = (uint32_t(kCylWidth) * step * 10430u) >> 16; // 10430 = 65536 / 2pi
            for (uint8_t x = 0; x < kCylWidth; ++x)
            {
                const auto a = uint16_t(turn + uint16_t((uint32_t(x) << 16) / kCylWidth));
                // Centred on 32768 so the circle never goes below zero.
                uu[x] = uint16_t(32768u + cu + ((int32_t(radius) * icos16(a)) >> 15));
                vv[x] = uint16_t(32768u + cv + ((int32_t(radius) * isin16(a)) >> 15));
            }
        }

        [[nodiscard]] uint16_t u(uint8_t x) const { return uu[x < kCylWidth ? x : kCylWidth - 1]; }
        [[nodiscard]] uint16_t v(uint8_t x) const { return vv[x < kCylWidth ? x : kCylWidth - 1]; }
    };
}
