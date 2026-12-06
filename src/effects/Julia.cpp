// Animated Julia set: the constant c travels along the edge of the Mandelbrot
// set, so the fractal keeps morphing between dust, spirals and filaments,
// while the view slowly breathes and turns. On 16x16 it reads as glowing,
// organic shapes that never repeat exactly.
//
// The lamp is a cylinder, and a picture of the set centred on the front was
// cut at the back as soon as it was zoomed in. So the set is unrolled round
// the lamp instead (polar: the way round is the angle, the height the
// distance from the middle): seamless at every zoom, and every side of the
// lamp has fractal on it.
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
    constexpr uint8_t kW = MATRIX_WIDTH;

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
                rate_ = int32_t(core::sliderMapF(speedSeen_, 5.0f, 300.0f) + 0.5f); // mHz = 0.005..0.3 rev/s
                // The breathing and the turn of the view go with the slider
                // too, x0.4..x4 (x0.9 at the default): with them fixed the
                // slider only changed the morph, which the eye barely sees.
                pace_ = int32_t(core::sliderMapF(speedSeen_, 0.4f, 4.0f) * 256.0f + 0.5f);
                // How much of each new sample is blended in. The sub-pixel
                // jitter below flickers through unless the blend is slow, but
                // a slow blend also drags fast motion into a smear: slow at
                // the slow end, where the flicker would be all there is to
                // see, quicker as the picture itself starts to move.
                blend_ = uint8_t(core::sliderMap(speedSeen_, 8, 28));
            }
            const uint16_t a = walk_.advance(dtMs, rate_);
            followPath(a);

            // Breathing zoom and a slow turn of the view, both on their own
            // clocks so the speed slider does not make them jump.
            const uint16_t breath = breath_.advance(dtMs, (37 * pace_) >> 8);
            const uint16_t turn = turn_.advance(dtMs, (13 * pace_) >> 8);
            if (int16_t(zoom) != zoomSeen_)
            {
                zoomSeen_ = zoom;
                base_ = int32_t(core::sliderMapF(zoomSeen_, 2.2f, 0.6f) * kOne); // half the view's width
            }
            const int32_t base = base_;
            const int32_t half = base + int32_t((int64_t(base) * 13 * core::sinFull(breath)) >> 21); // +-20 %

            const int32_t maxIter = 8 + (int32_t(iter) - 1) * 24 / 99;
            const core::PaletteRef pal = core::palette(uint8_t(palette));
            const uint8_t hue = uint8_t(hue_.advance(dtMs, 20) >> 8);
            // The first frame is taken whole: a slow blend would otherwise
            // fade the picture in from black for a second and a half.
            const uint8_t blendAmt = primed_ ? core::dtFade(dtMs, blend_) : 255;
            primed_ = true;

            const uint8_t w = f.width() < kW ? f.width() : kW;
            const uint8_t h = f.height();
            // Temporal supersampling: each frame samples the pixels at a
            // different subpixel offset (a 4x4 ordered pattern) and blends in
            // a fraction of the result, so the picture converges to the
            // average over the pixel's area. Without it a fractal at 16x16 is
            // speckle - single samples of detail far finer than a pixel.
            ++jitter_;
            const uint8_t j = jitterAt(uint8_t(jitter_ & 15));
            const int32_t jx = int32_t((j & 3) * 64) - 96; // -3/8 .. 3/8 px, Q8
            const int32_t jy = int32_t((j >> 2) * 64) - 96;

            // The set unrolled round the lamp: the way round is the angle
            // about z = 0, the height is the distance from it. A Julia set is
            // the same turned by half a turn (z and -z escape alike), so half
            // a turn round the plane makes one round the lamp and the picture
            // closes on itself at the joint. The bottom row is the middle of
            // the set, the top reaches out towards the dim far field; the slow
            // turn of the view becomes a drift round the lamp, the breathing
            // zoom a rise and fall.
            constexpr int32_t kHalfTurnPerCol = 32768 / kW;
            int32_t cosA[kW];
            int32_t sinA[kW];
            for (uint8_t x = 0; x < w; ++x)
            {
                const auto a = uint16_t(turn + ((int32_t(x) * 256 + jx) * kHalfTurnPerCol >> 8));
                cosA[x] = core::sinFull(uint16_t(a + 16384));
                sinA[x] = core::sinFull(a);
            }
            // Radius from near 0 at the bottom to 1.25 x `half` at the top:
            // out towards where the corners of the flat view were, so the top
            // rows are the dim far field (and cheap: it escapes at once).
            const int32_t r0 = half / 8;
            const int32_t dr = (half * 5 / 4 - r0) / (h - 1);

            for (uint8_t y = 0; y < h; ++y)
            {
                const int32_t r = r0 + ((dr * (int32_t(y) * 256 + jy)) >> 8);
                for (uint8_t x = 0; x < w; ++x)
                {
                    const int32_t zx0 = (r * cosA[x]) >> 15;
                    const int32_t zy0 = (r * sinA[x]) >> 15;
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
        int32_t pace_ = 256;
        uint8_t blend_ = 8;
        int32_t base_ = 0;
        int16_t speedSeen_ = -1;
        int16_t zoomSeen_ = -1;
        uint8_t jitter_ = 0;
        bool primed_ = false;
    };
}

REGISTER_EFFECT(Julia, "Фрактал Жюлиа", Patterns)
