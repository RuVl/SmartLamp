// Animated Julia set: the constant c travels along the edge of the Mandelbrot
// set, so the fractal keeps morphing between dust, spirals and filaments,
// while the view slowly breathes and turns. On 16x16 it reads as glowing,
// organic shapes that never repeat exactly.
// Own implementation; the maths is public, the "animated Julia" idea is WLED's.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    // z and c are fixed point with 12 fractional bits: plenty for a 16-pixel
    // view, and a square still fits in 32 bits while |z| < 11.
    constexpr int kFrac = 12;
    constexpr int32_t kOne = int32_t(1) << kFrac;
    constexpr int32_t kBail = 16 * kOne; // |z|^2 > 16 escapes
    constexpr int32_t kSafe = 45000; // |component| at which squaring would overflow

    // log2(v) in Q8 for v > 0, with a linear mantissa: off by at most 0.09,
    // but continuous and monotonic, which is all smooth colouring needs.
    inline int32_t log2q8(uint32_t v)
    {
        const int m = 31 - __builtin_clz(v);
        const uint32_t mant = m >= 8 ? (v >> (m - 8)) : (v << (8 - m));
        return m * 256 + int32_t(mant & 0xFF);
    }

    // A 4x4 ordered-dither sequence: consecutive frames land far apart, and
    // every 16 frames cover the pixel evenly. Low 2 bits x, high 2 bits y.
    // 0, 10, 2, 8, 5, 15, 7, 13, 1, 11, 3, 9, 4, 14, 6, 12: each bit of the
    // frame number flips a fixed set of bits, so it is computed - a table
    // indexed at run time would sit in DRAM.
    constexpr uint8_t jitterAt(uint8_t i)
    {
        return uint8_t(((i & 1) ? 10 : 0) ^ ((i & 2) ? 2 : 0) ^ ((i & 4) ? 5 : 0) ^ ((i & 8) ? 1 : 0));
    }
    static_assert(jitterAt(0) == 0 && jitterAt(1) == 10 && jitterAt(5) == 15 && jitterAt(11) == 9 && jitterAt(15) == 12,
                  "jitter sequence");

    struct Julia final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 30);
        PARAM(iter, "Детали", 1, 100, 50);
        PARAM(zoom, "Масштаб", 1, 100, 40);
        PARAM(path, "Путь", core::Select{FSTR("Круг;Кардиоида"), 0});
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 10});

        void begin(core::Frame& f) override
        {
            f.clear();
            // Start somewhere interesting rather than always at angle 0.
            walk_.set(random16());
        }

        // Where the constant c is, Q12. The future joystick "Константа" sets
        // this directly; for now the path drives it.
        void setC(int32_t cx, int32_t cy)
        {
            cx_ = cx;
            cy_ = cy;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (int16_t(speed) != speedSeen_)
            {
                speedSeen_ = speed;
                rate_ = int32_t(core::sliderMapF(speedSeen_, 5.0f, 200.0f) + 0.5f); // mHz = 0.005..0.2 rev/s
            }
            const uint16_t a = walk_.advance(dtMs, rate_);
            followPath(a);

            // Breathing zoom and a slow turn of the view, both on their own
            // clocks so the speed slider does not make them jump.
            const uint16_t breath = breath_.advance(dtMs, 37);
            const uint16_t turn = turn_.advance(dtMs, 13);
            if (int16_t(zoom) != zoomSeen_)
            {
                zoomSeen_ = zoom;
                base_ = int32_t(core::sliderMapF(zoomSeen_, 2.2f, 0.6f) * kOne); // half the view's width
            }
            const int32_t base = base_;
            const int32_t half = base + int32_t((int64_t(base) * 13 * core::sinFull(breath)) >> 21); // +-20 %
            // One pixel's step in z, rotated by `turn`: per pixel only adds.
            const int32_t step = half * 2 / 15;
            const int32_t ux = int32_t((int64_t(step) * core::sinFull(uint16_t(turn + 16384))) >> 15);
            const int32_t uy = int32_t((int64_t(step) * core::sinFull(turn)) >> 15);

            const int32_t maxIter = 8 + (int32_t(iter) - 1) * 24 / 99;
            const core::PaletteRef pal = core::palette(uint8_t(palette));
            const uint8_t hue = uint8_t(hue_.advance(dtMs, 20) >> 8);
            const uint8_t blendAmt = core::dtFade(dtMs, 36);

            const uint8_t w = f.width();
            const uint8_t h = f.height();
            // Top-left of the view relative to the centre, in pixel steps.
            const int32_t hx = (w - 1) * 128; // Q8 of half the width minus half a pixel
            const int32_t hy = (h - 1) * 128;
            // Temporal supersampling: each frame samples the pixels at a
            // different subpixel offset (a 4x4 ordered pattern) and blends in
            // a fraction of the result, so the picture converges to the
            // average over the pixel's area. Without it a fractal at 16x16 is
            // speckle - single samples of detail far finer than a pixel.
            ++jitter_;
            const uint8_t j = jitterAt(uint8_t(jitter_ & 15));
            const int32_t jx = int32_t((j & 3) * 64) - 96; // -3/8 .. 3/8 px, Q8
            const int32_t jy = int32_t((j >> 2) * 64) - 96;
            const int32_t x0 = -int32_t((int64_t(ux) * (hx - jx) - int64_t(uy) * (hy - jy)) >> 8);
            const int32_t y0 = -int32_t((int64_t(uy) * (hx - jx) + int64_t(ux) * (hy - jy)) >> 8);

            for (uint8_t y = 0; y < h; ++y)
            {
                int32_t zx0 = x0 - uy * y;
                int32_t zy0 = y0 + ux * y;
                for (uint8_t x = 0; x < w; ++x, zx0 += ux, zy0 += uy)
                {
                    const int32_t nu = escape(zx0, zy0, maxIter);
                    CRGB c = CRGB::Black;
                    if (nu >= 0)
                    {
                        // nu is the escape count in Q8. Far outside the set it
                        // is near 0: dark background; close to the set it
                        // grows, and so do brightness and the palette shift.
                        // Absolute, not relative to maxIter, so "Детали" adds
                        // filaments without recolouring the whole picture.
                        // Quadratic: the far field stays dark and the glow
                        // gathers in the last few pixels around the set.
                        const int32_t n = nu >> 4; // iterations, Q4
                        const int32_t b = (n * n * 7) >> 8; // 7 x iterations^2
                        const uint8_t bri = uint8_t(b > 255 ? 255 : b);
                        // The hue moves only a little with nu: neighbouring
                        // samples near the set differ by many iterations, and
                        // averaging far-apart palette colours gives mud.
                        c = pal(uint8_t(hue + ((nu * 10) >> 8)), bri);
                        // The last iterations before the set burn white-hot:
                        // filaments read as glowing threads.
                        const int32_t hot = (n - 8 * 16) * 2;
                        if (hot > 0) c = blend(c, CRGB(bri, bri, bri), uint8_t(hot > 120 ? 120 : hot));
                    }
                    // c moves continuously, but iteration counts still step:
                    // easing towards the new colour turns steps into flow.
                    nblend(f.at(x, y), c, blendAmt);
                }
            }
        }

    private:
        // Smooth escape count in Q8, or -1 for a point inside the set.
        int32_t escape(int32_t zx, int32_t zy, int32_t maxIter) const
        {
            for (int32_t it = 0; it < maxIter; ++it)
            {
                int32_t mag;
                if (zx > kSafe || zx < -kSafe || zy > kSafe || zy < -kSafe)
                {
                    // Too big to square in 32 bits; a coarser square is plenty
                    // for the colouring.
                    const int32_t sx = zx >> 4;
                    const int32_t sy = zy >> 4;
                    mag = (sx * sx + sy * sy) >> (kFrac - 8);
                }
                else
                {
                    const int32_t zx2 = (zx * zx) >> kFrac;
                    const int32_t zy2 = (zy * zy) >> kFrac;
                    mag = zx2 + zy2;
                    if (mag <= kBail)
                    {
                        zy = ((zx * zy) >> (kFrac - 1)) + cy_;
                        zx = zx2 - zy2 + cx_;
                        continue;
                    }
                }
                // nu = it + 1 - log2(log2 |z|): the fractional count that
                // makes bands blend into a gradient.
                const int32_t l1 = (log2q8(uint32_t(mag)) - kFrac * 256) / 2; // log2|z|, Q8
                const int32_t l2 = log2q8(uint32_t(l1 > 1 ? l1 : 1)) - 8 * 256; // log2 log2|z|, Q8
                const int32_t nu = (it + 1) * 256 - l2;
                return nu < 0 ? 0 : nu;
            }
            return -1;
        }

        void followPath(uint16_t a)
        {
            const int32_t ca = core::sinFull(uint16_t(a + 16384)); // Q15
            const int32_t sa = core::sinFull(a);
            if (int(path) == 0)
            {
                // |c| = 0.7885: the classic circle whose Julia sets are all
                // just disconnected - spirals and dust, never a dull blob.
                constexpr int32_t r = int32_t(0.7885 * kOne);
                setC((r * ca) >> 15, (r * sa) >> 15);
            }
            else
            {
                // Just outside the main cardioid of the Mandelbrot set,
                // c = 1.02 (e^ia / 2 - e^2ia / 4): its whole boundary, with
                // seahorses, rabbits and dendrites along the way.
                const int32_t c2 = core::sinFull(uint16_t(2 * a + 16384));
                const int32_t s2 = core::sinFull(uint16_t(2 * a));
                const int32_t px = ca / 2 - c2 / 4; // Q15
                const int32_t py = sa / 2 - s2 / 4;
                setC((px * 1044) >> 13, (py * 1044) >> 13); // x1.02 and Q15 -> Q12: 1.02 / 8 = 1044 / 8192
            }
        }

        core::Phase walk_;
        core::Phase breath_;
        core::Phase turn_;
        core::Phase hue_;
        int32_t cx_ = 0;
        int32_t cy_ = 0;
        int32_t rate_ = 0;
        int32_t base_ = 0;
        int16_t speedSeen_ = -1;
        int16_t zoomSeen_ = -1;
        uint8_t jitter_ = 0;
    };
}

REGISTER_EFFECT(Julia, "Фрактал Жюлиа", Patterns)
