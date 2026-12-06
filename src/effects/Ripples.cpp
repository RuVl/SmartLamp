// Ripples: a pond seen from above. Raindrops send out rings that interfere,
// bounce off the edges and die away; the floor - pebbles or tiles - wobbles
// through the refracting surface, and the slopes catch white glints.
//
// The water is the classic two-buffer height field (Hugo Elias, "2D water"):
// the next height of a cell is half the sum of its four neighbours minus its
// height a step ago, which is a discrete wave equation in two arrays and no
// velocities.
#include <FastLED.h>
#include "core/Curve.h"
#include "core/Fixed.h"
#include "core/Flash.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kW = MATRIX_WIDTH;
    constexpr uint8_t kH = MATRIX_HEIGHT;
    constexpr uint16_t kCells = uint16_t(kW) * kH;
    // The wave moves about a cell per step. A ring that takes a second or so
    // to cross the matrix reads as a pond; at 30 steps a second it is gone in
    // a quarter of a second and reads as a shock wave. draw() interpolates
    // between steps, so the slow step rate does not show as jerks.
    constexpr uint16_t kStepMs = 80;

    // ---- pebble floor, built at compile time ------------------------------
    //
    // A periodic Voronoi map: 16 jittered seeds on a 4x4 grid, wrapped, so the
    // floor tiles seamlessly when refraction pushes a sample off the edge.
    // Each pixel stores which pebble it is on (top 3 bits) and how far it is
    // from the nearest gap (low 4 bits, ~1/8 px units, capped), which gives
    // both the dark gaps and a domed shading. 256 bytes of flash, no RAM, no
    // per-frame noise.
    struct PebbleMap
    {
        uint8_t cell[kCells];
    };

    constexpr uint32_t lcg(uint32_t s) { return s * 1664525u + 1013904223u; }

    constexpr PebbleMap makePebbles()
    {
        PebbleMap m{};
        int32_t sx[16] = {}, sy[16] = {}; // Q4 pixels
        uint32_t r = 12345;
        for (int i = 0; i < 16; ++i)
        {
            r = lcg(r);
            const int jx = int((r >> 8) % 40) - 20;
            r = lcg(r);
            const int jy = int((r >> 8) % 40) - 20;
            sx[i] = ((i % 4) * 4 + 2) * 16 + jx;
            sy[i] = ((i / 4) * 4 + 2) * 16 + jy;
        }
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x)
            {
                uint32_t d1 = 0xFFFFFFFFu, d2 = 0xFFFFFFFFu;
                int id = 0;
                for (int i = 0; i < 16; ++i)
                {
                    int dx = x * 16 - sx[i];
                    int dy = y * 16 - sy[i];
                    // Wrapped distance: the map repeats every 16 pixels.
                    if (dx > 128) dx -= 256;
                    if (dx < -128) dx += 256;
                    if (dy > 128) dy -= 256;
                    if (dy < -128) dy += 256;
                    const uint32_t d = core::isqrt32(uint32_t(dx * dx + dy * dy));
                    if (d < d1)
                    {
                        d2 = d1;
                        d1 = d;
                        id = i;
                    }
                    else if (d < d2)
                    {
                        d2 = d;
                    }
                }
                // Half the gap between the two nearest seeds is the distance to
                // the border; 1/8 px units.
                uint32_t edge = d2 - d1;
                if (edge > 15) edge = 15;
                m.cell[(y * kW) + x] = uint8_t(((id * 5) & 7) << 4 | edge);
            }
        return m;
    }

    alignas(4) const PebbleMap kPebbles CORE_PROGMEM = makePebbles();

    // Pebble tones: river-stone greys, sand, rust, slate.
    const uint8_t kStones[8][3] CORE_PROGMEM = {
        {140, 120, 90}, {80, 78, 76}, {170, 140, 90}, {130, 80, 50},
        {70, 80, 100}, {150, 150, 140}, {110, 100, 60}, {150, 105, 85},
    };

    CRGB pebbleAt(uint8_t x, uint8_t y)
    {
        const uint8_t v = CORE_READ_BYTE(&kPebbles.cell[(uint16_t(y & (kH - 1)) * kW) + (x & (kW - 1))]);
        const uint8_t id = v >> 4;
        const uint8_t edge = v & 15;
        const uint8_t* s = kStones[id];
        CRGB c(CORE_READ_BYTE(s), CORE_READ_BYTE(s + 1), CORE_READ_BYTE(s + 2));
        // Gaps between pebbles, rounded tops in the middle - low contrast,
        // so the rings and not the gravel are the subject.
        c.nscale8_video(uint8_t(edge < 3 ? 60 : 170 + edge * 4));
        return c;
    }

    struct Ripples final : core::Effect
    {
        PARAM(rain, "Дождь", 1, 100, 45);
        PARAM(damp, "Вязкость", 1, 100, 40);
        // Open water by default: over the pebbles the rings read as sparkles
        // on gravel, over deep water as rings.
        PARAM(floor, "Дно", core::Select{FSTR("Галька;Плитка;Без дна"), 2});
        PARAM(splash, "Камень", core::Button{});

        void begin(core::Frame& f) override
        {
            for (uint16_t i = 0; i < kCells; ++i) cur_[i] = prev_[i] = 0;
            untilDrop_ = 300;
            (void)f;
        }

        // A drop at (x, y): a dent in the surface that the wave equation turns
        // into a ring.
        void drop(uint8_t x, uint8_t y, int8_t depth)
        {
            if (x >= kW || y >= kH) return;
            dent(x, y, depth);
            dent(x - 1, y, int8_t(depth / 2));
            dent(x + 1, y, int8_t(depth / 2));
            dent(x, y - 1, int8_t(depth / 2));
            dent(x, y + 1, int8_t(depth / 2));
            // The diagonals too: a round dent rings round, a plus-shaped one
            // rings as a diamond.
            dent(x - 1, y - 1, int8_t(depth / 4));
            dent(x + 1, y - 1, int8_t(depth / 4));
            dent(x - 1, y + 1, int8_t(depth / 4));
            dent(x + 1, y + 1, int8_t(depth / 4));
        }

        // The «Камень» button: one heavy splash in the middle of the pond.
        void stone() { drop(uint8_t(random8(5, 11)), uint8_t(random8(5, 11)), 127); }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (splash.pressed()) stone();
            rainDrops(dtMs);
            acc_ += dtMs;
            if (acc_ > 200) acc_ = 200; // after a stall, do not run a burst of steps
            while (acc_ >= kStepMs)
            {
                acc_ -= kStepMs;
                step();
            }
            draw(f, uint8_t(acc_ * 256 / kStepMs));
        }

    private:
        void dent(int x, int y, int8_t depth)
        {
            if (x < 0 || y < 0 || x >= kW || y >= kH) return;
            const int v = cur_[(y * kW) + x] - depth;
            cur_[(y * kW) + x] = int8_t(v < -127 ? -127 : (v > 127 ? 127 : v));
        }

        void rainDrops(uint16_t dtMs)
        {
            if (untilDrop_ > dtMs)
            {
                untilDrop_ -= dtMs;
                return;
            }
            drop(uint8_t(random8(1, kW - 1)), uint8_t(random8(1, kH - 1)), int8_t(random8(90, 127)));
            // Irregular, around the mean, so drops do not land on a beat.
            const float mean = 1000.0f / core::sliderMapF(rain, 0.2f, 6.0f);
            untilDrop_ = uint16_t(mean * (0.3f + float(random8()) / 182.0f));
        }

        // One step of the wave equation, then damping. Edges reflect: a cell
        // off the matrix reads as the cell on the edge.
        void step()
        {
            // Energy kept per step: 252/256 at 1 (long rings), 222/256 at 100.
            const int keep = 252 - ((int(damp) - 1) * 30) / 99;
            for (uint8_t y = 0; y < kH; ++y)
                for (uint8_t x = 0; x < kW; ++x)
                {
                    const uint16_t i = uint16_t(y * kW + x);
                    const int l = cur_[x > 0 ? i - 1 : i];
                    const int r = cur_[x + 1 < kW ? i + 1 : i];
                    const int d = cur_[y > 0 ? i - kW : i];
                    const int u = cur_[y + 1 < kH ? i + kW : i];
                    int v = ((l + r + u + d) >> 1) - prev_[i];
                    // Integer division truncates towards zero, so small ripples
                    // die out completely instead of leaving a shimmer forever.
                    v = (v * keep) / 256;
                    prev_[i] = int8_t(v < -127 ? -127 : (v > 127 ? 127 : v));
                }
            // The new heights went into prev_; swap so cur_ is the newest and
            // prev_ the step before it, which is also what draw() blends from.
            for (uint16_t i = 0; i < kCells; ++i)
            {
                const int8_t n = prev_[i];
                prev_[i] = cur_[i];
                cur_[i] = n;
            }
        }

        // Height between the last two steps, so motion is smooth at 60 fps
        // although the water steps at 12.5 Hz.
        [[nodiscard]] int h(uint8_t x, uint8_t y, uint8_t frac) const
        {
            if (x >= kW) x = kW - 1;
            if (y >= kH) y = kH - 1;
            const uint16_t i = uint16_t(y * kW + x);
            return prev_[i] + (((cur_[i] - prev_[i]) * frac) >> 8);
        }

        void draw(core::Frame& f, uint8_t frac) const
        {
            const auto kind = uint8_t(floor);
            for (uint8_t y = 0; y < kH; ++y)
                for (uint8_t x = 0; x < kW; ++x)
                {
                    const int gx = h(x + 1, y, frac) - h(x > 0 ? x - 1 : 0, y, frac);
                    const int gy = h(x, y + 1, frac) - h(x, y > 0 ? y - 1 : 0, frac);
                    // Refraction: the floor seen through a tilted surface is
                    // displaced along the slope, gradient / 21 pixels.
                    const int32_t sx = int32_t(x) * 256 + gx * 12;
                    const int32_t sy = int32_t(y) * 256 + gy * 12;
                    CRGB c = floorAt(kind, sx, sy, gx + gy);
                    // Light from the upper right: slopes facing away darken
                    // well, slopes facing it catch a sky-tinted glint that
                    // stays short of white, so a ring reads as a circle of
                    // light and shade rather than a few white sparks.
                    const int slope = gx + gy;
                    if (slope < 0) c.nscale8_video(uint8_t(slope < -39 ? 60 : 255 + slope * 5));
                    const int spec = (slope - 16) * 2;
                    if (spec > 0)
                    {
                        const auto s = uint8_t(spec > 150 ? 150 : spec);
                        c += CRGB(scale8(s, 204), scale8(s, 230), s);
                    }
                    f.at(x, y) = c;
                }
        }

        static CRGB floorAt(uint8_t kind, int32_t sx, int32_t sy, int slope)
        {
            CRGB c;
            if (kind == 0)
            {
                // Bilinear between the four nearest pebble-map pixels.
                const auto x0 = uint8_t(sx >> 8), y0 = uint8_t(sy >> 8);
                const auto fx = uint8_t(sx), fy = uint8_t(sy);
                const CRGB a = blend(pebbleAt(x0, y0), pebbleAt(x0 + 1, y0), fx);
                const CRGB b = blend(pebbleAt(x0, y0 + 1), pebbleAt(x0 + 1, y0 + 1), fx);
                c = blend(a, b, fy);
            }
            else if (kind == 1)
            {
                // 4-px tiles, teal and sand in a checker, with soft grout.
                const int32_t u = sx & 1023, v = sy & 1023;
                const int32_t du = u < 512 ? u : 1024 - u;
                const int32_t dv = v < 512 ? v : 1024 - v;
                const int32_t d = du < dv ? du : dv;
                const bool teal = (((sx >> 10) + (sy >> 10)) & 1) != 0;
                c = teal ? CRGB(30, 130, 135) : CRGB(175, 155, 115);
                if (d < 80) c = blend(CRGB(35, 35, 30), c, uint8_t(d * 255 / 80));
            }
            else
            {
                // No floor: deep water, lighter where the surface tilts up.
                const int l = 60 + slope;
                const auto v = uint8_t(l < 10 ? 10 : (l > 160 ? 160 : l));
                return CRGB(0, scale8(v, 110), v);
            }
            // Tinted towards the water, then seen through a metre of it.
            c = blend(c, CRGB(20, 60, 70), 90);
            c.r = scale8(c.r, 150);
            c.g = scale8(c.g, 200);
            c.b = scale8(c.b, 210);
            c += CRGB(0, 6, 14);
            return c;
        }

        int8_t cur_[kCells] = {};
        int8_t prev_[kCells] = {};
        uint16_t untilDrop_ = 0;
        uint16_t acc_ = 0;
    };
}

REGISTER_EFFECT(Ripples, "Круги на воде", Water)
