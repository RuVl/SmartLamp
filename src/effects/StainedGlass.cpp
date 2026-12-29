// Stained glass: a Voronoi mosaic of coloured cells with dark leading. The
// seeds drift and bounce off the top, the bottom and each other, so borders
// slide and cells squeeze their neighbours without ever vanishing.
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
    // Closer than this two seeds bounce off each other, Q8 px. The border
    // between two nearly coincident seeds turns with every 1/16 px they
    // move, which on the lamp is a line spinning in place.
    constexpr int32_t kMinGap = 3 * 256;
    // A seed this far round the lamp from a pixel, Q4 px, may border it
    // the long way too.
    constexpr int32_t kOtherWay = 5 * 16;
    // How far past the border the neon glow reaches, Q8 px.
    constexpr int32_t kNeonFade = 256;

    // The same x offset (Q4) the other way round the lamp.
    int32_t otherWay(int32_t d) { return d > 0 ? d - int32_t(kN) * 16 : d + int32_t(kN) * 16; }

    // Distance from a pixel to the border between its own seed and another,
    // Q8 px: (d2^2 - d1^2) / (2 |s2 - s1|), diff = d2^2 - d1^2 in Q8. gx is
    // the own seed's x offset minus the other's, both seen from the pixel
    // (Q4). Further apart than half the lamp the two meet at their far
    // border; further than the whole lamp it is a third copy of the other
    // seed, never the nearer border.
    uint32_t border(int32_t gx, uint32_t diff, uint16_t inv, uint16_t invLong)
    {
        if (gx > int32_t(kN) * 16 || gx < -int32_t(kN) * 16) return UINT32_MAX;
        const bool far = core::kWrapX && (gx > int32_t(kN) * 8 || gx < -int32_t(kN) * 8);
        return (diff * (far ? invLong : inv)) >> 13;
    }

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
        PARAM(mode, "Режим", core::Select{FSTR("Витраж;Неон;Мягкий"), 2});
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
                pxPerS_ = uint16_t(core::sliderMapF(speedSeen_, 0.12f, 5.0f) * 256.0f); // Q8 px/s, 0.8 in the middle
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
            // A cell is one colour: looked up once a seed, not once a pixel.
            CRGB col[kMax];
            for (uint8_t i = 0; i < n; ++i) col[i] = p(uint8_t(seeds_[i].hue + drift));
            // x offsets from each seed, the short way round the lamp, and
            // their squares. The offset only picks the border below: int8,
            // with +8 px folded to -8 (the same distance).
            //
            // Round the lamp a seed is also there the long way. Near the
            // point opposite a pixel the two ways are equally far and the
            // short one flips from side to side, so both have to count or
            // the border jumps as a seed passes it. The long way's square,
            // where it can matter: within kOtherWay of the short way it
            // never gives the nearer border (gaps <= 22 px, borders that
            // matter <= 2.2 px), and 0xFFFF there keeps it out of reach.
            int8_t dx[kMax][kN];
            uint16_t dx2[kMax][kN];
            uint16_t dxOther2[kMax][kN];
            for (uint8_t i = 0; i < n; ++i)
                for (uint8_t x = 0; x < kN; ++x)
                {
                    const int16_t d = dxWrapQ4(int32_t(x) * 16 - sx[i]);
                    dx[i][x] = int8_t(d > 127 ? -128 : d);
                    dx2[i][x] = uint16_t(d * d);
                    const int32_t o = otherWay(d);
                    dxOther2[i][x] = core::kWrapX && (d > kOtherWay || d < -kOtherWay) ? uint16_t(o * o) : 0xFFFF;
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
            // A border further than reach is drawn as no border at all in
            // every mode. Per pair, the squared-distance difference under
            // which one of its two borders can be within reach: most seeds
            // are ruled out per pixel with one compare, no multiply.
            const uint32_t reach = uint32_t(m == 1 ? half + kNeonFade : m == 2 ? 384 : half + 256);
            // Under 24 700 (reach <= 564, gap <= 351 Q4); two coincident
            // seeds have no border and get the ceiling.
            uint16_t within[kMax][kMax];
            for (uint8_t i = 0; i < n; ++i)
                for (uint8_t j = uint8_t(i + 1); j < n; ++j)
                {
                    const uint32_t lo = inv[i][j] < invLong[i][j] ? inv[i][j] : invLong[i][j];
                    within[i][j] = within[j][i] = uint16_t(lo == 0 ? 0xFFFF : ((reach << 13) + lo - 1) / lo);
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
                    // The nearest seed: this pixel's cell.
                    uint32_t dist[kMax];
                    uint32_t d1 = UINT32_MAX;
                    uint8_t o1 = 0;
                    for (uint8_t i = 0; i < n; ++i)
                    {
                        const uint32_t d = uint32_t(dx2[i][x]) + dy2[i];
                        dist[i] = d;
                        if (d < d1)
                        {
                            d1 = d;
                            o1 = i;
                        }
                    }
                    // The nearest border, against every other seed. The
                    // second-nearest seed is not always the one: when the
                    // second and the third swap, its border would jump by
                    // pixels in one frame, and the leading flickers.
                    uint32_t e = reach;
                    uint8_t o2 = o1;
                    const uint16_t* const near = within[o1];
                    for (uint8_t j = 0; j < n; ++j)
                    {
                        if (j == o1) continue;
                        const int32_t a = dx[j][x];
                        const uint32_t diff = dist[j] - d1;
                        // The long way: a 0xFFFF square is >= 59 000 here
                        // (d1 <= dist[j] <= 6400 + dy2), never under near[j].
                        const uint32_t diffOther = uint32_t(dxOther2[j][x]) + dy2[j] - d1;
                        uint32_t ej = e;
                        if (diff < near[j]) ej = border(dx[o1][x] - a, diff, inv[o1][j], invLong[o1][j]);
                        if (diffOther < near[j])
                        {
                            const uint32_t eo = border(dx[o1][x] - otherWay(a), diffOther, inv[o1][j], invLong[o1][j]);
                            if (eo < ej) ej = eo;
                        }
                        if (ej < e)
                        {
                            e = ej;
                            o2 = j;
                        }
                    }
                    const auto edge = core::Q8(e);

                    if (m == 1)
                    {
                        // Neon: light only along the borders, each side in
                        // its own cell's colour. The glow eases out over a
                        // pixel: any narrower than the pixel pitch and a
                        // sliding border hops from LED to LED.
                        // Most of the panel is dark and skips the colours.
                        const core::Q8 t = edge - half;
                        if (t >= kNeonFade)
                        {
                            f.at(x, y) = CRGB::Black;
                            continue;
                        }
                        const auto glow = uint8_t(t <= 0 ? 255 : (kNeonFade - t) * (kNeonFade - t) / (kNeonFade * kNeonFade / 255));
                        CRGB c = blend(col[o1], col[o2], 60);
                        c.nscale8(glow);
                        f.at(x, y) = c;
                        continue;
                    }
                    const CRGB own = col[o1];
                    CRGB c;
                    if (m == 2)
                    {
                        // Soft: each cell a pool of light, brightest at its
                        // seed, and the colours melt into each other across
                        // the border instead of meeting at a line.
                        const uint8_t b = shade(curve, d1);
                        const auto mix = uint8_t(edge >= 384 ? 0 : 128 - edge / 3); // half at the border, none 1.5 px in
                        c = blend(own, col[o2], mix);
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
            // Positions are Q16, so even 0.12 px/s moves a little every frame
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
            for (uint8_t i = 0; i < n; ++i)
                for (uint8_t j = uint8_t(i + 1); j < n; ++j) bounce(seeds_[i], seeds_[j]);
        }

        // Two seeds closer than kMinGap: each one moving towards the other
        // turns away as off a wall, mirrored in the line between them.
        static void bounce(Seed& a, Seed& b)
        {
            const int32_t gx = core::dxWrapQ8((b.x - a.x) >> 8); // Q8 px, the short way round
            const int32_t gy = (b.y - a.y) >> 8;
            if (gx >= kMinGap || gx <= -kMinGap || gy >= kMinGap || gy <= -kMinGap) return;
            const uint32_t g = core::isqrt32(uint32_t(gx * gx + gy * gy));
            if (g == 0 || g >= uint32_t(kMinGap)) return;
            const int32_t nx = gx * 256 / int32_t(g); // unit a -> b, Q8
            const int32_t ny = gy * 256 / int32_t(g);
            mirror(a, nx, ny);
            mirror(b, -nx, -ny);
        }

        static void mirror(Seed& s, int32_t nx, int32_t ny)
        {
            const int32_t dot = int32_t(s.vx) * nx + s.vy * ny; // Q16
            if (dot <= 0) return; // already moving away
            int32_t vx = s.vx - ((2 * dot * nx) >> 16);
            int32_t vy = s.vy - ((2 * dot * ny) >> 16);
            // Back to unit length, so rounding never slows a seed down.
            const uint32_t len = core::isqrt32(uint32_t(vx * vx + vy * vy));
            if (len == 0) return;
            s.vx = int16_t(vx * 256 / int32_t(len));
            s.vy = int16_t(vy * 256 / int32_t(len));
        }

        Seed seeds_[kMax] = {};
        core::Phase drift_;
        uint16_t pxPerS_ = 0;
        int16_t speedSeen_ = -1;
    };
}

// store: Цветные стёкла медленно сдвигаются и теснят друг друга; их можно видеть мягкими пятнами света или с тёмными швами, как в витраже.
REGISTER_EFFECT(StainedGlass, "Витраж", Blends)
