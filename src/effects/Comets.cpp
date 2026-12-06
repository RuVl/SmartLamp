// Comets: one to three comets drifting across a faint, twinkling starfield.
// Each is a thin bright head with a long tail that fades exponentially with
// distance and cools from white at the head to the comet's colour.
//
// The tail is not a fading frame buffer: every comet remembers where it has
// been (a sample every few tenths of a pixel) and the tail is redrawn each
// frame from that path, its brightness a function of distance from the head.
// So its length is the same at any speed and frame rate, its faint end is a
// true exponential rather than a rounding staircase, and the stars under it
// are never smeared.
//
// Idea: FireLamp's EffectComet and SottNick's comets, as a calm sky scene.
// Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/Fixed.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    constexpr uint8_t kMaxComets = 3;
    constexpr uint8_t kSamples = 24; // path points per tail
    constexpr int32_t kFan = 230;    // the side strands' offset at the tail's end, Q8 px
    constexpr uint8_t kStrand = 170; // their brightness against the core, of 255
    // How far beyond the edge pixels' centres a comet starts and ends: past
    // the reach of a Wu-drawn dot.
    constexpr core::Q8 kOutside = 384;
    // The head's core: blue-white, like a comet's coma.
    CRGB headColour() { return CRGB(210, 225, 255); }

    // A cheap hash of a pixel: decides which pixels are stars, and their
    // brightness, colour and twinkle, without storing any of it.
    uint8_t hash8(uint16_t i)
    {
        uint32_t h = uint32_t(i + 1) * 2654435761u; // Knuth's golden-ratio multiplier
        h ^= h >> 15;
        h *= 2246822519u;
        h ^= h >> 13;
        return uint8_t(h >> 24);
    }

    // 255 * 2^(-d / half): exponential fall-off with distance, in integers.
    // d and half are Q8 pixels.
    uint8_t decay(int32_t d, int32_t half)
    {
        if (half <= 0) return 0;
        const int32_t whole = d / half;
        if (whole >= 8) return 0;
        const int32_t frac = ((d - whole * half) << 8) / half; // 0..255
        const int32_t a = 255 >> whole;
        const int32_t b = a >> 1;
        return uint8_t(a - (((a - b) * frac) >> 8));
    }

    struct Comet
    {
        int32_t x, y;      // head, Q16 px
        int32_t vx, vy;    // unit direction, Q15
        int16_t px[kSamples]; // path, newest first, Q8 px
        int16_t py[kSamples];
        uint32_t travelled; // since spawn, Q16 px
        uint16_t waitMs;    // dark pause before the next pass
        uint8_t n;          // samples in use
    };

    struct Comets final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(tail, "Хвост", 1, 100, 65);
        PARAM(count, "Количество", 1, kMaxComets, 3);
        PARAM(hue, "Оттенок", core::Hue{150});
        PARAM(rainbow, "Радуга", core::Switch{false});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t i = 0; i < kMaxComets; ++i)
            {
                spawn(comets_[i]);
                // Staggered, so two comets do not enter side by side.
                comets_[i].waitMs = uint16_t(i * 2500);
            }
            configured_ = false;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (!configured_ || speed != speedSeen_ || tail != tailSeen_)
            {
                speedSeen_ = speed;
                tailSeen_ = tail;
                configured_ = true;
                // Pixels a second: 1 crawls across in ~14 s, 100 in ~1.5 s.
                pxPerMs_ = int32_t(core::sliderMapF(speedSeen_, 1.2f, 12.0f) * 65.536f + 0.5f);
                // Visible tail length, 4..16 px; the sample spacing scales
                // with it so the samples always cover the whole tail.
                length_ = int32_t(core::sliderMapF(tailSeen_, 4.0f, 16.0f) * 256.0f);
                spacing_ = length_ / (kSamples - 2);
            }

            const uint16_t dt = dtMs > 100 ? 100 : dtMs; // after a stall, resume rather than leap
            const uint8_t drift = rainbow.on() ? uint8_t(hueDrift_.advance(dtMs, 40) >> 8) : 0;
            twinkle_ += uint32_t(dtMs) * 64; // star clock: x pace >> 12 = sine units

            f.clear();
            stars(f);
            const uint8_t n = uint8_t(count);
            for (uint8_t i = 0; i < n && i < kMaxComets; ++i)
            {
                Comet& c = comets_[i];
                if (c.waitMs > 0)
                {
                    c.waitMs = c.waitMs > dt ? uint16_t(c.waitMs - dt) : 0;
                    continue;
                }
                move(c, dt);
                // Neighbouring hues, not a rainbow: one sky, one kind of comet.
                draw(f, c, uint8_t(uint8_t(hue) + drift + i * 18));
                if (gone(c))
                {
                    spawn(c);
                    c.waitMs = uint16_t(200 + random16(1000));
                }
            }
        }

    private:
        // A faint starfield: about one pixel in ten, each twinkling slowly
        // at its own pace. Dim enough that a comet passing over reads as
        // the brightest thing in the sky.
        void stars(core::Frame& f) const
        {
            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const uint16_t i = uint16_t(y * 16 + x);
                    const uint8_t h = hash8(i);
                    if (h > 24) continue;
                    const uint8_t h2 = hash8(uint16_t(i + 777));
                    // Phase and pace per star: 0.25 to 0.6 twinkles a second.
                    const auto phase = uint8_t((twinkle_ * (4 + (h2 & 7)) >> 12) + h2);
                    const uint8_t tw = core::isin8(phase);
                    const uint8_t base = uint8_t(40 + (h2 >> 1) * 2 / 5);       // 40..90
                    const uint8_t v = scale8(base, uint8_t(64 + scale8(tw, 191))); // dips to a quarter
                    CRGB s;
                    switch (h % 3)
                    {
                    case 0: s = CRGB(v, v, v); break;
                    case 1: s = CRGB(scale8(v, 190), scale8(v, 215), v); break;     // blue
                    default: s = CRGB(v, scale8(v, 225), scale8(v, 170)); break;    // warm
                    }
                    f.at(x, y) = s;
                }
        }

        void spawn(Comet& c) const
        {
            // From a random point just outside one edge towards a random
            // point near the centre, so passes cross the lamp at every angle
            // and rarely through its exact middle, and none of the pass is
            // spent off screen.
            const auto along = core::Q8(random16(uint16_t(core::q8(15)))); // 0..15 px
            core::Q8 sx = along;
            core::Q8 sy = along;
            switch (random8(4))
            {
            case 0: sx = -kOutside; break;
            case 1: sx = core::q8(15) + kOutside; break;
            case 2: sy = -kOutside; break;
            default: sy = core::q8(15) + kOutside; break;
            }
            const core::Q8 tx = core::q8(4) + core::Q8(random16(uint16_t(core::q8(7))));
            const core::Q8 ty = core::q8(4) + core::Q8(random16(uint16_t(core::q8(7))));
            const uint16_t dir = core::angle16(tx - sx, ty - sy);
            c.x = sx << 8;
            c.y = sy << 8;
            // Unit direction in Q15; the speed multiplies it in move().
            c.vx = core::sinFull(uint16_t(dir + 16384));
            c.vy = core::sinFull(dir);
            c.n = 0;
            c.travelled = 0;
        }

        // Off the matrix with the whole tail: the head and the far end of
        // the path both outside. The comet flies straight out, so nothing in
        // between can still be on it.
        static bool outside(core::Q8 x, core::Q8 y)
        {
            return x < -kOutside || y < -kOutside || x > core::q8(15) + kOutside || y > core::q8(15) + kOutside;
        }

        bool gone(const Comet& c) const
        {
            if (c.travelled < (uint32_t(core::q8(3)) << 8)) return false; // still coming in
            if (!outside(c.x >> 8, c.y >> 8) || c.n == 0) return false;
            return outside(c.px[c.n - 1], c.py[c.n - 1]) && (c.n == kSamples || c.travelled > (uint32_t(core::q8(40)) << 8));
        }

        void move(Comet& c, uint16_t dt)
        {
            // Q15 direction x Q16 px/ms >> 15 = Q16 px/ms.
            const int32_t step = pxPerMs_ * dt; // Q16 px along the path
            c.x += int32_t((int64_t(c.vx) * step) >> 15);
            c.y += int32_t((int64_t(c.vy) * step) >> 15);
            c.travelled += uint32_t(step);

            // A new path sample once the head is a spacing past the last one.
            const auto hx = int16_t(c.x >> 8);
            const auto hy = int16_t(c.y >> 8);
            if (c.n == 0 || int32_t(core::hypot32(hx - c.px[0], hy - c.py[0])) >= spacing_)
            {
                for (uint8_t k = (c.n < kSamples ? c.n : kSamples - 1); k > 0; --k)
                {
                    c.px[k] = c.px[k - 1];
                    c.py[k] = c.py[k - 1];
                }
                c.px[0] = hx;
                c.py[0] = hy;
                if (c.n < kSamples) ++c.n;
            }
        }

        void draw(core::Frame& f, const Comet& c, uint8_t h) const
        {
            const core::Q8 hx = c.x >> 8;
            const core::Q8 hy = c.y >> 8;
            const CRGB tint = CHSV(h, 210, 255);
            // Brightness halves every half of the tail: a quarter is left at
            // its end, and the last stretch fades that to nothing.
            const int32_t half = length_ / 2;
            // Tail segments, head first. d is the distance along the path
            // from the head to the far end of the segment.
            int32_t d = 0;
            core::Q8 ax = hx;
            core::Q8 ay = hy;
            for (uint8_t k = 0; k < c.n; ++k)
            {
                const core::Q8 bx = c.px[k];
                const core::Q8 by = c.py[k];
                d += int32_t(core::hypot32(bx - ax, by - ay));
                if (d > length_) break;
                uint8_t b = decay(d, half);
                // The last fifth of the tail tapers to nothing, so it ends
                // without a visible cut.
                const int32_t taper = length_ - d;
                if (taper < length_ / 5) b = uint8_t(b * taper / (length_ / 5));
                // White at the head, the comet's colour a third of the way
                // down: hot gas cooling as it streams away.
                const int32_t cool = d * 3 * 255 / length_;
                CRGB col = blend(headColour(), tint, uint8_t(cool > 255 ? 255 : cool));
                col.nscale8_video(b);
                if (bx != ax || by != ay)
                {
                    // Add, not Max: a segment is a fraction of a pixel long
                    // and lights a pixel only in proportion, so the pixel's
                    // brightness is the sum of the segments that cross it.
                    core::lineWu(f, ax, ay, bx, by, col, core::Blend::Add);
                    // The tail fans out: two fainter strands beside the core,
                    // drifting apart with distance from the head, so the far
                    // tail is a haze rather than a hairline.
                    const int32_t spread = d * kFan / length_; // Q8 px
                    if (spread > 32)
                    {
                        const int32_t len = int32_t(core::hypot32(bx - ax, by - ay));
                        const core::Q8 ox = -(by - ay) * spread / len;
                        const core::Q8 oy = (bx - ax) * spread / len;
                        CRGB side = col;
                        side.nscale8_video(kStrand);
                        core::lineWu(f, ax + ox, ay + oy, bx + ox, by + oy, side, core::Blend::Add);
                        core::lineWu(f, ax - ox, ay - oy, bx - ox, by - oy, side, core::Blend::Add);
                    }
                }
                ax = bx;
                ay = by;
            }
            // A thin head: one pixel's worth of light, plus a faint coma so
            // it reads as a body and not just the brightest tail pixel.
            core::discWu(f, hx, hy, core::q8(0.9), CRGB(scale8(tint.r, 70), scale8(tint.g, 70), scale8(tint.b, 70)),
                         core::Blend::Max);
            core::pointWu(f, hx, hy, headColour(), core::Blend::Add);
        }

        Comet comets_[kMaxComets] = {};
        uint32_t twinkle_ = 0;
        core::Phase hueDrift_;
        int32_t pxPerMs_ = 0; // Q16 px per ms
        int32_t length_ = 0;  // tail, Q8 px
        int32_t spacing_ = 0; // between path samples, Q8 px
        int16_t speedSeen_ = -1;
        int16_t tailSeen_ = -1;
        bool configured_ = false;
    };
}

REGISTER_EFFECT(Comets, "Кометы", Space)
