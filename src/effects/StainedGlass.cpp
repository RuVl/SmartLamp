// Stained glass: a Voronoi mosaic of coloured cells with dark leading. The
// seeds drift and bounce, so borders slide and cells swallow each other.
// "Неон" keeps only the borders, glowing; "Мягкий" melts the cells into soft
// pools of light around their seeds.
//
// The lamp is a cylinder: the seeds drift round it instead of bouncing off
// the joint, and every distance along x goes the short way round, so a cell
// that straddles the joint is one piece of glass.
// Own implementation (Voronoi / Worley distance).

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Fixed.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMax = 10;
    constexpr uint8_t kN = 16;
    static_assert(MATRIX_WIDTH == kN, "StainedGlass caches a row of 16");
    // The shading curve: kCurve points 2^kCurveShift apart in squared Q4 px,
    // i.e. up to 5.7 px from the seed.
    constexpr uint8_t kCurve = 8;
    constexpr uint8_t kCurveShift = 10;

    // A Q4 x offset the short way round the lamp: -128..128.
    int16_t dxWrapQ4(int32_t d) { return int16_t(core::dxWrapQ8(d * 16) / 16); }

    uint8_t shade(const uint8_t* curve, uint32_t d)
    {
        const uint32_t k = d >> kCurveShift;
        if (k >= kCurve) return curve[kCurve];
        const int32_t frac = int32_t(d & ((1u << kCurveShift) - 1));
        return uint8_t(curve[k] + (((int32_t(curve[k + 1]) - curve[k]) * frac) >> kCurveShift));
    }

    struct Seed
    {
        int32_t x, y; // Q16 px
        int16_t vx, vy; // direction, Q8 of a unit vector
        uint8_t hue;
    };

    struct StainedGlass final : core::Effect
    {
        PARAM(cells, "Ячейки", 3, kMax, 7);
        PARAM(speed, "Скорость", 1, 100, 35);
        PARAM(seam, "Швы", 1, 100, 50);
        PARAM(mode, "Режим", core::Select{FSTR("Витраж;Неон;Мягкий"), 0});
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t i = 0; i < kMax; ++i)
            {
                Seed& s = seeds_[i];
                s.x = int32_t(random16()) * (core::kWrapX ? 16 : 15); // round the lamp: column 16 is column 0
                s.y = int32_t(random16()) * 15;
                const uint16_t a = random16();
                s.vx = int16_t(core::q8Cos(a, 256));
                s.vy = int16_t(core::q8Sin(a, 256));
                // Spread the colours evenly round the palette, then shuffle a
                // little: neighbours rarely end up the same colour.
                s.hue = uint8_t(i * 256 / kMax * 3 + random8(16));
            }
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (int16_t(speed) != speedSeen_)
            {
                speedSeen_ = speed;
                pxPerS_ = uint16_t(core::sliderMapF(speedSeen_, 0.3f, 6.0f) * 256.0f); // Q8 px/s
            }
            const uint8_t n = uint8_t(cells);
            move(n, dtMs);

            const core::PaletteRef p = core::palette(uint8_t(palette));
            const uint8_t drift = uint8_t(drift_.advance(dtMs, 12) >> 8);
            const int m = int(mode);
            // Half the width of the leading, Q8 px: 0.15 .. 1.2.
            const core::Q8 half = core::Q8(38 + (int32_t(seam) - 1) * 270 / 99);

            // Everything that depends only on the seeds is worked out once a
            // frame, so a pixel costs additions, compares and one multiply:
            // no square root and no division per pixel.
            //
            // Seeds and pixels in Q4 px; squared distances are then Q8 and
            // the squares of one axis fit 16 bits (15 px x 16 = 240).
            int16_t sx[kMax];
            int16_t sy[kMax];
            for (uint8_t i = 0; i < n; ++i)
            {
                sx[i] = int16_t(seeds_[i].x >> 12);
                sy[i] = int16_t(seeds_[i].y >> 12);
            }
            // x offsets from each seed, the short way round the lamp, and
            // their squares. The offset only picks the border below: int8,
            // with +8 px folded to -8 (the same distance).
            int8_t dx[kMax][kN];
            uint16_t dx2[kMax][kN];
            for (uint8_t i = 0; i < n; ++i)
                for (uint8_t x = 0; x < kN; ++x)
                {
                    const int16_t d = dxWrapQ4(int32_t(x) * 16 - sx[i]);
                    dx[i][x] = int8_t(d > 127 ? -128 : d);
                    dx2[i][x] = uint16_t(d * d);
                }
            // The distance from a pixel to the border of two cells is
            // (d2^2 - d1^2) / (2 |s2 - s1|): exact, so the leading is equally
            // wide everywhere. 1 / |s2 - s1| per pair, Q16. Round the lamp a
            // pair has two borders, one each way: a pixel between them the
            // long way is bounded by the far one. Both are kept.
            uint16_t inv[kMax][kMax];
            uint16_t invLong[kMax][kMax];
            for (uint8_t i = 0; i < n; ++i)
                for (uint8_t j = uint8_t(i + 1); j < n; ++j)
                {
                    const int32_t gx = dxWrapQ4(sx[j] - sx[i]);
                    const int32_t gy = sy[j] - sy[i];
                    const int32_t gl = int32_t(kN) * 16 - (gx < 0 ? -gx : gx);
                    const uint32_t gap = core::isqrt32(uint32_t(gx * gx + gy * gy)); // Q4
                    const uint32_t gapLong = core::isqrt32(uint32_t(gl * gl + gy * gy));
                    inv[i][j] = inv[j][i] = uint16_t(gap == 0 ? 0 : 65535u / gap);
                    invLong[i][j] = invLong[j][i] = uint16_t(65535u / gapLong);
                }
            // Brightness against squared distance to the own seed, as a few
            // points of a curve in r: linear in r is what looked right, and
            // interpolating between the points costs no square root.
            uint8_t curve[kCurve + 1];
            for (uint8_t k = 0; k <= kCurve; ++k)
            {
                const uint32_t r = core::isqrt32(uint32_t(k) << kCurveShift); // Q4 px
                curve[k] = m == 2 ? uint8_t(r >= 72 ? 70 : 255 - r * 185 / 72) : uint8_t(r >= 80 ? 170 : 255 - r * 85 / 80);
            }

            for (uint8_t y = 0; y < f.height(); ++y)
            {
                uint16_t dy2[kMax];
                for (uint8_t i = 0; i < n; ++i)
                {
                    const int32_t d = int32_t(y) * 16 - sy[i];
                    dy2[i] = uint16_t(d * d);
                }
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    // The nearest two seeds.
                    uint32_t d1 = UINT32_MAX, d2 = UINT32_MAX;
                    uint8_t o1 = 0, o2 = 0;
                    for (uint8_t i = 0; i < n; ++i)
                    {
                        const uint32_t d = uint32_t(dx2[i][x]) + dy2[i];
                        if (d < d1)
                        {
                            d2 = d1;
                            o2 = o1;
                            d1 = d;
                            o1 = i;
                        }
                        else if (d < d2)
                        {
                            d2 = d;
                            o2 = i;
                        }
                    }
                    // Q8 px. Past 2^16 the border is several pixels away
                    // (gap <= 340), which every mode treats as "far".
                    const uint32_t diff = d2 - d1;
                    // The two seeds seen from this pixel lie further apart
                    // than half the lamp: they meet at the far border.
                    const int32_t gx = int32_t(dx[o1][x]) - dx[o2][x];
                    const bool far = core::kWrapX && (gx > int32_t(kN) * 8 || gx < -int32_t(kN) * 8);
                    const uint32_t e = diff >= 65536 ? 2047 : (diff * (far ? invLong : inv)[o1][o2]) >> 13;
                    const auto edge = core::Q8(e > 2047 ? 2047 : e);

                    if (m == 1)
                    {
                        // Neon: light only along the borders, fading within
                        // about a pixel, each side in its own cell's colour.
                        // Most of the panel is dark and skips the colours.
                        const core::Q8 t = edge - half;
                        if (t >= 160)
                        {
                            f.at(x, y) = CRGB::Black;
                            continue;
                        }
                        const auto glow = uint8_t(t <= 0 ? 255 : 255 - (t * t) / 101); // 160^2 / 255
                        CRGB c = blend(p(uint8_t(seeds_[o1].hue + drift)), p(uint8_t(seeds_[o2].hue + drift)), 60);
                        c.nscale8(glow);
                        f.at(x, y) = c;
                        continue;
                    }
                    const CRGB own = p(uint8_t(seeds_[o1].hue + drift));
                    CRGB c;
                    if (m == 2)
                    {
                        // Soft: each cell a pool of light, brightest at its
                        // seed, and the colours melt into each other across
                        // the border instead of meeting at a line.
                        const uint8_t b = shade(curve, d1);
                        const auto mix = uint8_t(edge >= 384 ? 0 : 128 - edge / 3); // half at the border, none 1.5 px in
                        c = blend(own, p(uint8_t(seeds_[o2].hue + drift)), mix);
                        c.nscale8(b);
                    }
                    else
                    {
                        // Glass: lead is dark, a soft pixel-wide shoulder,
                        // and the glass a touch brighter towards its middle.
                        const core::Q8 t = edge - half;
                        const auto lead = uint8_t(t <= 0 ? 0 : (t >= 256 ? 255 : t));
                        c = own;
                        c.nscale8(scale8(lead, shade(curve, d1)));
                    }
                    f.at(x, y) = c;
                }
            }
        }

    private:
        void move(uint8_t n, uint16_t dtMs)
        {
            // Positions are Q16, so even 0.3 px/s moves a little every frame
            // instead of in visible ticks. A stall moves them a pixel at most.
            const auto dt = int32_t(dtMs > 250 ? 250 : dtMs);
            constexpr int32_t kLo = 0;
            constexpr int32_t kHi = int32_t(15) << 16;
            for (uint8_t i = 0; i < n; ++i)
            {
                Seed& s = seeds_[i];
                s.x += int32_t(s.vx) * pxPerS_ * dt / 1000;
                s.y += int32_t(s.vy) * pxPerS_ * dt / 1000;
                // Round the lamp in x (Q16 is Q8 << 8); only the top and
                // the bottom are walls.
                if (core::kWrapX) s.x = core::wrapQ8(s.x >> 8) << 8 | (s.x & 0xFF);
                else if (s.x < kLo || s.x > kHi)
                {
                    s.vx = int16_t(-s.vx);
                    s.x = s.x < kLo ? kLo : kHi;
                }
                if (s.y < kLo || s.y > kHi)
                {
                    s.vy = int16_t(-s.vy);
                    s.y = s.y < kLo ? kLo : kHi;
                }
            }
        }

        Seed seeds_[kMax] = {};
        core::Phase drift_;
        uint16_t pxPerS_ = 0;
        int16_t speedSeen_ = -1;
    };
}

REGISTER_EFFECT(StainedGlass, "Витраж", Patterns)
