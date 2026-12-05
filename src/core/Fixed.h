#pragma once
// Fixed-point helpers for effects.
//
// The ESP8266 has no FPU: a float multiply is a library call, a sinf() is a
// thousand cycles. At 256 pixels and 60 frames a second, anything per pixel
// has to be integer. These are the few pieces of fixed-point arithmetic the
// drawing and polar helpers are built on, exposed so effects can share them.

#include <stdint.h>

namespace core
{
    // A coordinate or length with 8 fractional bits: 256 is one pixel, 384 is
    // 1.5 pixels. Held in 32 bits rather than 16 so that squaring a distance,
    // or a line whose far end lies well outside the matrix, does not overflow.
    using Q8 = int32_t;

    constexpr Q8 kQ8One = 256;

    constexpr Q8 q8(int v) { return Q8(v) * kQ8One; }

    // For constants only: `constexpr Q8 kRadius = q8(2.5);`. At run time this
    // is a soft-float conversion - keep it out of render().
    constexpr Q8 q8(double v) { return Q8(v * kQ8One + (v >= 0 ? 0.5 : -0.5)); }

    // Whole pixel, rounded towards minus infinity: -0.5 px is pixel -1, which
    // is what clipping and anti-aliasing need (plain division would give 0).
    constexpr int32_t q8Floor(Q8 v) { return v >> 8; }

    // Nearest whole pixel.
    constexpr int32_t q8Round(Q8 v) { return (v + kQ8One / 2) >> 8; }

    // Fractional part, 0..255.
    constexpr uint8_t q8Frac(Q8 v) { return uint8_t(v & 0xFF); }

    constexpr Q8 q8Mul(Q8 a, Q8 b) { return Q8((int64_t(a) * b) >> 8); }

    // a + (b - a) * t, t in 0..256 (256 lands exactly on b).
    constexpr Q8 q8Lerp(Q8 a, Q8 b, uint16_t t) { return a + Q8((int64_t(b - a) * t) >> 8); }

    // Integer square root, rounded down. Bit by bit, 16 iterations, no
    // division: ~100 cycles on the LX106, and constexpr, so the polar table is
    // built with the same code the effects call at run time.
    constexpr uint16_t isqrt32(uint32_t v)
    {
        uint32_t res = 0;
        uint32_t bit = uint32_t(1) << 30;
        while (bit > v) bit >>= 2;
        while (bit != 0)
        {
            if (v >= res + bit)
            {
                v -= res + bit;
                res = (res >> 1) + bit;
            }
            else
            {
                res >>= 1;
            }
            bit >>= 2;
        }
        return uint16_t(res);
    }

    // Length of (dx, dy), in the same units. Exact to the unit for inputs up
    // to +-32767 (128 px in Q8); beyond that both are scaled down first, so a
    // far-away point is still measured, just less precisely.
    constexpr uint32_t hypot32(int32_t dx, int32_t dy)
    {
        uint32_t ax = uint32_t(dx < 0 ? -int64_t(dx) : dx);
        uint32_t ay = uint32_t(dy < 0 ? -int64_t(dy) : dy);
        uint8_t shift = 0;
        while (ax > 0x7FFF || ay > 0x7FFF)
        {
            ax >>= 1;
            ay >>= 1;
            ++shift;
        }
        return uint32_t(isqrt32(ax * ax + ay * ay)) << shift;
    }

    // Direction of (dx, dy) as a 16-bit angle: 0 points right (+x), 16384 up
    // (+y), 32768 left, 49152 down - counter-clockwise, the same turn as
    // sin16/cos16, so `cos16(angle16(dx, dy))` points back along the vector.
    // (0, 0) is 0. Any units, only the ratio matters.
    //
    // atan(t) on [0, 1] is approximated by t * (pi/4 + 0.273 * (1 - t)); the
    // error is under 0.3 degree, a fifth of a step of an 8-bit angle. Octant
    // folding keeps it exactly symmetric, which the polar table relies on.
    constexpr uint16_t angle16(int32_t dx, int32_t dy)
    {
        if (dx == 0 && dy == 0) return 0;
        const uint32_t ax = uint32_t(dx < 0 ? -int64_t(dx) : dx);
        const uint32_t ay = uint32_t(dy < 0 ? -int64_t(dy) : dy);
        const bool swap = ay > ax;
        const uint32_t lo = swap ? ax : ay;
        const uint32_t hi = swap ? ay : ax;
        // t = lo / hi in Q16 (0..65536). The LX106 has no divider: keep it a
        // 32-bit division whenever the operands allow, which is always for
        // pixel offsets.
        const uint32_t t = lo < 65536 ? (lo << 16) / hi : uint32_t((uint64_t(lo) << 16) / hi);
        // 8192 is pi/4 in 16-bit angle units; 0.273 rad is 2847 units. The
        // product stays under 2^30, so 32 bits suffice.
        const uint32_t a = (t * (8192 + ((2847 * (65536 - t)) >> 16))) >> 16;
        uint32_t r = swap ? 16384 - a : a; // first quadrant, 0..16384
        if (dx < 0) r = 32768 - r;
        if (dy < 0) r = 65536 - r;
        return uint16_t(r);
    }

    constexpr uint8_t angle8(int32_t dx, int32_t dy) { return uint8_t((angle16(dx, dy) + 128) >> 8); }
}
