#include "Draw.h"

#include "Cylinder.h"
#include "Trig.h"

namespace core
{
    namespace
    {
        // Largest radius the circle code accepts: keeps dx^2 + dy^2 of every
        // pixel it visits inside uint32. 120 px is far beyond any lamp.
        constexpr Q8 kMaxRadius = q8(120);

        CRGB scaled(CRGB c, uint16_t cover)
        {
            return CRGB(uint8_t((c.r * cover) >> 8), uint8_t((c.g * cover) >> 8), uint8_t((c.b * cover) >> 8));
        }

        // Pixel range [lo, hi] covering the Q8 span [a, b], clipped to [0, n).
        // Returns false when nothing is left. Round the lamp (wrap) nothing
        // is clipped - plot() folds x back - but a span never covers a column
        // twice.
        bool span(Q8 a, Q8 b, uint8_t n, int32_t& lo, int32_t& hi, bool wrap = false)
        {
            lo = q8Floor(a);
            hi = q8Floor(b) + 1;
            if (wrap)
            {
                if (hi > lo + n - 1) hi = lo + n - 1;
                return lo <= hi;
            }
            if (lo < 0) lo = 0;
            if (hi > n - 1) hi = n - 1;
            return lo <= hi;
        }
    }

    void plot(const Frame& f, int32_t x, int32_t y, CRGB c, Blend mode, uint16_t cover)
    {
        x = wrapX(x);
        if (cover == 0 || !inside(f, x, y)) return;
        CRGB& px = f.at(uint8_t(x), uint8_t(y));
        const bool full = cover >= 256;
        switch (mode)
        {
        case Blend::Add:
            px += full ? c : scaled(c, cover);
            break;
        case Blend::Max:
        {
            const CRGB s = full ? c : scaled(c, cover);
            if (s.r > px.r) px.r = s.r;
            if (s.g > px.g) px.g = s.g;
            if (s.b > px.b) px.b = s.b;
            break;
        }
        case Blend::Over:
            if (full) px = c;
            else nblend(px, c, uint8_t(cover));
            break;
        }
    }

    void pointWu(const Frame& f, Q8 x, Q8 y, CRGB c, Blend mode)
    {
        const int32_t ix = q8Floor(x);
        const int32_t iy = q8Floor(y);
        const uint32_t fx = q8Frac(x);
        const uint32_t fy = q8Frac(y);

        // Area of the unit square around (x, y) that falls on each of the four
        // pixels, in 1/65536: they always sum to 65536.
        const uint32_t w[4] = {(256 - fx) * (256 - fy), fx * (256 - fy), (256 - fx) * fy, fx * fy};
        const int32_t px[4] = {ix, ix + 1, ix, ix + 1};
        const int32_t py[4] = {iy, iy, iy + 1, iy + 1};

        if (mode != Blend::Add)
        {
            for (uint8_t k = 0; k < 4; ++k) plot(f, px[k], py[k], c, mode, uint16_t((w[k] + 128) >> 8));
            return;
        }

        // Add: split each channel so the shares sum exactly to the colour. The
        // rounding remainder goes to the pixel with the largest share, where
        // one more level is least visible. Without this a slow dot flickers by
        // a level or two as its fraction crosses rounding boundaries.
        uint8_t big = 0;
        for (uint8_t k = 1; k < 4; ++k)
            if (w[k] > w[big]) big = k;

        CRGB share[4];
        for (uint8_t ch = 0; ch < 3; ++ch)
        {
            const uint32_t v = c.raw[ch];
            uint32_t given = 0;
            for (uint8_t k = 0; k < 4; ++k)
            {
                share[k].raw[ch] = uint8_t((v * w[k]) >> 16);
                given += share[k].raw[ch];
            }
            share[big].raw[ch] = uint8_t(share[big].raw[ch] + (v - given));
        }
        for (uint8_t k = 0; k < 4; ++k)
        {
            const int32_t x = wrapX(px[k]);
            if (w[k] != 0 && inside(f, x, py[k])) f.at(uint8_t(x), uint8_t(py[k])) += share[k];
        }
    }

    void lineWu(const Frame& f, Q8 x0, Q8 y0, Q8 x1, Q8 y1, CRGB c, Blend mode)
    {
        int32_t dx = x1 - x0;
        int32_t dy = y1 - y0;

        // Walk along the major axis: one step per pixel column (or row), and
        // the minor coordinate split between the two pixels it falls between.
        const bool steep = (dy < 0 ? -dy : dy) > (dx < 0 ? -dx : dx);
        if (steep)
        {
            Q8 t = x0; x0 = y0; y0 = t;
            t = x1; x1 = y1; y1 = t;
            t = dx; dx = dy; dy = t;
        }
        if (dx < 0)
        {
            Q8 t = x0; x0 = x1; x1 = t;
            t = y0; y0 = y1; y1 = t;
            dx = -dx;
            dy = -dy;
        }
        if (dx == 0) return;

        // Q16, |grad| <= 1. The LX106 has no divider and 64-bit division is a
        // slow library call: lines shorter than 128 px - all real ones - stay
        // in 32 bits, the 64-bit path only keeps absurd coordinates correct.
        const bool shortLine = dx < 32768;
        const int32_t grad = shortLine ? int32_t(dy * 65536) / dx : int32_t((int64_t(dy) << 16) / dx);
        const uint8_t limit = steep ? f.height() : f.width();

        int32_t first = q8Floor(x0 + 128);
        int32_t last = q8Floor(x1 + 128);
        if (kWrapX && !steep)
        {
            // Walking along x round the lamp: plot() folds each column back.
            if (last > first + limit - 1) last = first + limit - 1;
        }
        else
        {
            if (first < 0) first = 0;
            if (last > limit - 1) last = limit - 1;
        }

        for (int32_t X = first; X <= last; ++X)
        {
            // How much of this column the segment covers: 256 inside, less at
            // the ends, so a line end moving by a subpixel fades in and out
            // instead of snapping a whole pixel at a time.
            const Q8 colLo = q8(X) - 128;
            const Q8 colHi = q8(X) + 128;
            const Q8 lo = x0 > colLo ? x0 : colLo;
            const Q8 hi = x1 < colHi ? x1 : colHi;
            const int32_t cover = hi - lo;
            if (cover <= 0) continue;

            const Q8 mid = lo + (cover >> 1);
            const Q8 y = y0 + (shortLine ? ((mid - x0) * grad) >> 16 : Q8((int64_t(mid - x0) * grad) >> 16));
            const int32_t iy = q8Floor(y);
            const uint32_t fy = q8Frac(y);
            const auto a = uint16_t(((256 - fy) * uint32_t(cover)) >> 8);
            const auto b = uint16_t((fy * uint32_t(cover)) >> 8);
            if (steep)
            {
                plot(f, iy, X, c, mode, a);
                plot(f, iy + 1, X, c, mode, b);
            }
            else
            {
                plot(f, X, iy, c, mode, a);
                plot(f, X, iy + 1, c, mode, b);
            }
        }
    }

    void circleWu(const Frame& f, Q8 cx, Q8 cy, Q8 r, CRGB c, Blend mode)
    {
        if (r < 0) r = -r;
        if (r > kMaxRadius) r = kMaxRadius;
        const Q8 outer = r + kQ8One;
        const Q8 inner = r > kQ8One ? r - kQ8One : 0;

        int32_t x0, x1, y0, y1;
        if (!span(cx - outer, cx + outer, f.width(), x0, x1, kWrapX)) return;
        if (!span(cy - outer, cy + outer, f.height(), y0, y1)) return;

        const uint32_t out2 = uint32_t(outer) * uint32_t(outer);
        const uint32_t in2 = uint32_t(inner) * uint32_t(inner);
        for (int32_t y = y0; y <= y1; ++y)
        {
            const int32_t ddy = q8(y) - cy;
            for (int32_t x = x0; x <= x1; ++x)
            {
                const int32_t ddx = q8(x) - cx;
                const uint32_t d2 = uint32_t(ddx * ddx) + uint32_t(ddy * ddy);
                // Squared distances rule out most pixels without a square root.
                if (d2 >= out2 || (inner > 0 && d2 <= in2)) continue;
                const int32_t off = int32_t(isqrt32(d2)) - r;
                const int32_t cover = kQ8One - (off < 0 ? -off : off);
                if (cover > 0) plot(f, x, y, c, mode, uint16_t(cover));
            }
        }
    }

    void discWu(const Frame& f, Q8 cx, Q8 cy, Q8 r, CRGB c, Blend mode)
    {
        if (r < 0) r = -r;
        if (r > kMaxRadius) r = kMaxRadius;
        const Q8 outer = r + kQ8One / 2;
        const Q8 solid = r - kQ8One / 2; // inside this every pixel is fully covered

        int32_t x0, x1, y0, y1;
        if (!span(cx - outer, cx + outer, f.width(), x0, x1, kWrapX)) return;
        if (!span(cy - outer, cy + outer, f.height(), y0, y1)) return;

        const uint32_t out2 = uint32_t(outer) * uint32_t(outer);
        const uint32_t solid2 = solid > 0 ? uint32_t(solid) * uint32_t(solid) : 0;
        for (int32_t y = y0; y <= y1; ++y)
        {
            const int32_t ddy = q8(y) - cy;
            for (int32_t x = x0; x <= x1; ++x)
            {
                const int32_t ddx = q8(x) - cx;
                const uint32_t d2 = uint32_t(ddx * ddx) + uint32_t(ddy * ddy);
                if (d2 >= out2) continue;
                if (solid > 0 && d2 <= solid2)
                {
                    plot(f, x, y, c, mode, 256);
                    continue;
                }
                const int32_t cover = outer - int32_t(isqrt32(d2));
                if (cover > 0) plot(f, x, y, c, mode, uint16_t(cover > 256 ? 256 : cover));
            }
        }
    }

    void leafWu(const Frame& f, Q8 cx, Q8 cy, uint8_t angle, Q8 len, Q8 wid, CRGB c, LeafTip tip, Blend mode,
                uint16_t cover)
    {
        // An eighth of a pixel to sixteen: keeps u and v below in 32 bits.
        const auto clampAxis = [](Q8 v) { return v < 32 ? Q8(32) : (v > q8(16) ? q8(16) : v); };
        len = clampAxis(len);
        wid = clampAxis(wid);
        if (cover > 256) cover = 256;

        // The soft edge ends at 1.28 of the axis.
        const Q8 outer = (len > wid ? len : wid) * 21 / 16;
        int32_t x0, x1, y0, y1;
        if (!span(cx - outer, cx + outer, f.width(), x0, x1, kWrapX)) return;
        if (!span(cy - outer, cy + outer, f.height(), y0, y1)) return;

        const int32_t ca = int32_t(icos8(angle)) - 128;
        const int32_t sa = int32_t(isin8(angle)) - 128;
        const int32_t rl = 65536 / len;
        const int32_t rw = 65536 / wid;
        for (int32_t y = y0; y <= y1; ++y)
        {
            const int32_t dy = q8(y) - cy;
            for (int32_t x = x0; x <= x1; ++x)
            {
                const int32_t dx = q8(x) - cx;
                // Along and across the leaf, 256 = one half-axis.
                const int32_t u = (((dx * ca + dy * sa) >> 7) * rl) >> 8;
                const int32_t v = (((dy * ca - dx * sa) >> 7) * rw) >> 8;
                if (u > 336 || u < -336 || v > 336 || v < -336) continue;
                int32_t in = tip == LeafTip::Round ? 420 - ((u * u + v * v) >> 8)
                                                   : (300 - ((u * u) >> 8) - (v < 0 ? -v : v)) * 2;
                if (in <= 0) continue;
                if (in > 256) in = 256;
                plot(f, x, y, c, mode, uint16_t((in * cover) >> 8));
            }
        }
    }
}
