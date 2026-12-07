// DNA: a double helix turning about its axis - two coloured strands winding
// round each other, with rungs between them.
//
// The lamp is a tube, and so is a helix: standing upright, the two strands
// wind round the lamp itself, half a turn apart, and the lamp's own shape
// shows which part is in front. Lying down, the helix's axis is a ring round
// the lamp and it twists a whole number of half turns on the way, so the
// strands meet themselves (or each other) at the joint; there the one
// behind is dimmer than the one in front. Drawn as a flat picture, the
// standing helix swung across the whole width of the lamp, round to the
// back and out again, rather than winding round it.
//
// Idea: WLED "DNA", FireLamp EffectDNA. Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Fixed.h"
#include "core/Flash.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    // Radius of a strand: just under a pixel, so it reads as a rope.
    constexpr core::Q8 kRope = core::q8(0.75);
    // core::discWu's coverage for that radius: a pixel whose centre is within
    // kSolid of the rope's centre is fully covered, beyond kOuter not at all,
    // and in between it is covered by kOuter - distance.
    constexpr core::Q8 kOuter = kRope + core::kQ8One / 2;
    constexpr core::Q8 kSolid = kRope - core::kQ8One / 2;
    constexpr uint32_t kOuter2 = uint32_t(kOuter) * uint32_t(kOuter);
    constexpr uint32_t kSolid2 = uint32_t(kSolid) * uint32_t(kSolid);
    constexpr uint16_t kCoverSteps = uint16_t(kOuter2 >> 8);

    // The coverage by squared distance in steps of 256 (Q16), taken at the
    // middle of each step: a table instead of discWu's square root per
    // pixel, off by at most one level in 256.
    struct CoverTable
    {
        uint8_t c[kCoverSteps];
    };
    constexpr CoverTable makeCover()
    {
        CoverTable t{};
        for (uint16_t i = 0; i < kCoverSteps; ++i)
        {
            const int32_t cover = kOuter - int32_t(core::isqrt32((uint32_t(i) << 8) + 128));
            t.c[i] = uint8_t(cover < 0 ? 0 : (cover > 255 ? 255 : cover));
        }
        return t;
    }
    alignas(4) const CoverTable kCover CORE_PROGMEM = makeCover();

    // core::discWu(f, cx, cy, kRope, c, Blend::Max), with the coverage from
    // the table above. Like discWu it goes on round the lamp across the joint.
    void rope(const core::Frame& f, core::Q8 cx, core::Q8 cy, CRGB c)
    {
        // Folded once here, so the columns below are at most a rope's width
        // outside the matrix and come back with an add, not a modulo each.
        cx = core::wrapQ8(cx);
        const int32_t w = f.width();
        int32_t x0 = core::q8Floor(cx - kOuter), x1 = core::q8Floor(cx + kOuter) + 1;
        int32_t y0 = core::q8Floor(cy - kOuter), y1 = core::q8Floor(cy + kOuter) + 1;
        if (!core::kWrapX)
        {
            if (x0 < 0) x0 = 0;
            if (x1 > f.width() - 1) x1 = f.width() - 1;
        }
        if (y0 < 0) y0 = 0;
        if (y1 > f.height() - 1) y1 = f.height() - 1;
        for (int32_t y = y0; y <= y1; ++y)
        {
            const int32_t ddy = core::q8(y) - cy;
            for (int32_t x = x0; x <= x1; ++x)
            {
                const int32_t ddx = core::q8(x) - cx;
                const uint32_t d2 = uint32_t(ddx * ddx) + uint32_t(ddy * ddy);
                if (d2 >= kOuter2) continue;
                CRGB s = c;
                if (d2 > kSolid2)
                {
                    const uint16_t cover = CORE_READ_BYTE(&kCover.c[d2 >> 8]);
                    if (cover == 0) continue;
                    s = CRGB(uint8_t((c.r * cover) >> 8), uint8_t((c.g * cover) >> 8), uint8_t((c.b * cover) >> 8));
                }
                const int32_t col = x < 0 ? x + w : (x >= w ? x - w : x);
                CRGB& px = f.at(uint8_t(col), uint8_t(y));
                if (s.r > px.r) px.r = s.r;
                if (s.g > px.g) px.g = s.g;
                if (s.b > px.b) px.b = s.b;
            }
        }
    }

    // FastLED's blur1d (what core::blur2d does to each line): a pixel keeps
    // 255 - amount and seeps amount/2 into each neighbour, in place. A ring
    // (a row round the lamp) also seeps across the joint.
    void blurLine(CRGB* px, const uint16_t* idx, uint8_t n, uint8_t keep, uint8_t seep, bool ring)
    {
        uint8_t cr = 0, cg = 0, cb = 0; // what the previous pixel seeps on
        CRGB first; // the first pixel as it was, for the last one's neighbour
        if (ring)
        {
            first = px[idx[0]];
            const CRGB& last = px[idx[n - 1]];
            cr = scale8(last.r, seep);
            cg = scale8(last.g, seep);
            cb = scale8(last.b, seep);
        }
        for (uint8_t i = 0; i < n; ++i)
        {
            CRGB& p = px[idx[i]];
            const uint8_t sr = scale8(p.r, seep), sg = scale8(p.g, seep), sb = scale8(p.b, seep);
            if (i > 0)
            {
                CRGB& q = px[idx[i - 1]];
                q.r = qadd8(q.r, sr);
                q.g = qadd8(q.g, sg);
                q.b = qadd8(q.b, sb);
            }
            p.r = qadd8(scale8(p.r, keep), cr);
            p.g = qadd8(scale8(p.g, keep), cg);
            p.b = qadd8(scale8(p.b, keep), cb);
            cr = sr;
            cg = sg;
            cb = sb;
        }
        if (ring)
        {
            CRGB& last = px[idx[n - 1]];
            last.r = qadd8(last.r, scale8(first.r, seep));
            last.g = qadd8(last.g, scale8(first.g, seep));
            last.b = qadd8(last.b, scale8(first.b, seep));
        }
    }

    // core::blur2d with the same arithmetic: each line's strip indices are
    // looked up once instead of three at() calls per pixel, and the colour
    // maths is inline. It was 40 % of this effect's frame.
    // TODO(helpers): core::blur2d could do the same for every effect.
    void blurFrame(const core::Frame& f, fract8 amount)
    {
        constexpr uint8_t kLine = MATRIX_WIDTH > MATRIX_HEIGHT ? MATRIX_WIDTH : MATRIX_HEIGHT;
        const uint8_t keep = uint8_t(255 - amount);
        const uint8_t seep = uint8_t(amount >> 1);
        const uint8_t w = f.width() < kLine ? f.width() : kLine;
        const uint8_t h = f.height() < kLine ? f.height() : kLine;
        CRGB* px = f.raw();
        uint16_t idx[kLine];
        for (uint8_t y = 0; y < h; ++y)
        {
            for (uint8_t x = 0; x < w; ++x) idx[x] = f.xy(x, y);
            blurLine(px, idx, w, keep, seep, core::kWrapX);
        }
        for (uint8_t x = 0; x < w; ++x)
        {
            for (uint8_t y = 0; y < h; ++y) idx[y] = f.xy(x, y);
            blurLine(px, idx, h, keep, seep, false);
        }
    }

    struct Dna final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(twist, "Витки", 1, 100, 40);
        PARAM(rungs, "Перемычки", core::Switch{true});
        PARAM(orient, "Ориентация", core::Select{FSTR("Вертикально;Горизонтально"), 0});
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});

        void render(core::Frame& f, uint16_t dtMs) override
        {
            // Turns a second: 0.1 at 1, 1 at 100. Upright, a turn is once round
            // the lamp: faster, the strands jump half a column a frame.
            const uint16_t spin = spin_.advance(dtMs, int32_t(core::sliderMapF(speed, 100.0f, 1000.0f)));
            const auto hue = uint8_t(hue_.advance(dtMs, 60) >> 8);
            // Twist per step along the axis: from a lazy half turn over the
            // whole length to one and a quarter; with more, a half turn is
            // under four rows and the strands merge into stripes.
            auto perStep = uint16_t(2048 + (int32_t(twist) - 1) * 3072 / 99);
            const bool across = uint8_t(orient) == 1;
            const core::PaletteRef p = core::palette(uint8_t(palette));
            const bool withRungs = rungs.on();

            // A little motion blur keeps fast turns smooth; most of the old
            // frame goes at once, so there is no smeared trail.
            f.fade(core::dtFade(dtMs, 140));

            if (across)
            {
                // Round the lamp the helix must come back to itself: a whole
                // number of half turns, one or two (at a half turn the
                // strands swap, and do so at the joint).
                const uint16_t halfTurns = perStep < 3072 ? 1 : 2;
                perStep = uint16_t(halfTurns * 32768u / f.width());
                lying(f, p, spin, perStep, hue, withRungs);
            }
            else
            {
                standing(f, p, spin, perStep, hue, withRungs);
            }
            // Per frame on purpose: a slight softening of the discs, not a
            // time-based smear (the fade above is the time-based part).
            blurFrame(f, 12);
        }

    private:
        // Upright: the strands wind round the lamp, half a turn apart; a
        // turn of the helix is once round the lamp. Strands are soft dots
        // every half row: a continuous rope of even thickness, which a
        // one-pixel line is not where it runs nearly across the lamp.
        static void standing(core::Frame& f, const core::PaletteRef& p, uint16_t spin, uint16_t perStep, uint8_t hue,
                             bool withRungs)
        {
            const auto steps = uint8_t(2 * f.height() - 1);
            // 65536 of phase is once round: 16 columns, 4096 in Q8, >> 4.
            static_assert(MATRIX_WIDTH == 16, "phase >> 4 is the column in Q8 on 16 columns");
            const core::Q8 half = core::q8(f.width()) / 2;
            if (withRungs)
            {
                // A rung every third row, between the two strands: along the
                // surface, half way round the lamp. Dim, in a colour between
                // the strands' (mixing the two themselves would give grey).
                for (uint8_t h = 2; h < steps; h = uint8_t(h + 6))
                {
                    const uint8_t s = h >> 1;
                    const auto phi = uint16_t(spin + ((uint32_t(h) * perStep) >> 1));
                    const core::Q8 xa = phi >> 4;
                    const core::Q8 along = core::q8(s) + ((h & 1) << 7);
                    const CRGB c = p(fold(p, uint8_t(s * 3 + hue + 64)), 55);
                    core::lineWu(f, xa, along, xa + half, along, c, core::Blend::Max);
                }
            }
            for (uint8_t h = 0; h < steps; ++h)
            {
                const uint8_t s = h >> 1;
                const auto phi = uint16_t(spin + ((uint32_t(h) * perStep) >> 1));
                const core::Q8 xa = phi >> 4;
                const core::Q8 along = core::q8(s) + ((h & 1) << 7);
                rope(f, xa, along, p(fold(p, uint8_t(s * 3 + hue)), 230));
                rope(f, xa + half, along, p(fold(p, uint8_t(s * 3 + hue + 128)), 230));
            }
        }

        // Lying down: the axis runs round the lamp and the strands swing up
        // and down across it; the one in front is brighter. The colour is
        // painted on the strand by its phase, so where a strand comes back
        // round as the other one the colour carries on too.
        static void lying(core::Frame& f, const core::PaletteRef& p, uint16_t spin, uint16_t perStep, uint8_t hue,
                          bool withRungs)
        {
            const core::Q8 mid = core::q8(f.height() - 1) / 2;
            const core::Q8 amp = mid - core::q8(1);
            // Half steps all the way round, the one across the joint too.
            constexpr uint8_t kSteps = 2 * MATRIX_WIDTH;
            const uint8_t steps = uint8_t(2 * f.width()) < kSteps ? uint8_t(2 * f.width()) : kSteps;
            int16_t offs[kSteps];
            int32_t depths[kSteps]; // sinFull reaches 32769
            for (uint8_t h = 0; h < steps; ++h)
            {
                const auto phi = uint16_t(spin + ((uint32_t(h) * perStep) >> 1));
                offs[h] = int16_t((int32_t(amp) * core::sinFull(phi)) >> 15);
                depths[h] = core::sinFull(uint16_t(phi + 16384));
            }
            // The back strand first, then the rungs, then the front one, so
            // the front one wins where they cross.
            for (uint8_t pass = 0; pass < 3; ++pass)
            {
                for (uint8_t h = 0; h < steps; ++h)
                {
                    const core::Q8 off = offs[h];
                    const core::Q8 along = core::q8(h >> 1) + ((h & 1) << 7);
                    const auto phi = uint16_t(spin + ((uint32_t(h) * perStep) >> 1));
                    if (pass == 1)
                    {
                        // A rung every four columns, across the axis: four
                        // round the lamp, evenly spaced across the joint.
                        if ((h & 7) != 2 || !withRungs) continue;
                        const CRGB c = p(fold(p, uint8_t((phi >> 8) + hue + 64)), 55);
                        core::lineWu(f, along, mid + off, along, mid - off, c, core::Blend::Max);
                        continue;
                    }
                    // Strand A is at +off, strand B at -off; whichever has
                    // positive depth is in front.
                    const int32_t depth = depths[h];
                    const bool drawA = (pass == 2) == (depth > 0);
                    const int32_t d = drawA ? depth : -depth; // -32767..32767
                    const auto bri = uint8_t(150 + (d >> 8) * 105 / 128);
                    const CRGB c = p(fold(p, uint8_t((phi >> 8) + hue + (drawA ? 0 : 128))), bri);
                    rope(f, along, drawA ? mid + off : mid - off, c);
                }
            }
        }

        // A cyclic palette runs round; a linear one (fire: black to white)
        // is walked there and back, so the strand never turns black, then
        // jumps to white.
        static uint8_t fold(const core::PaletteRef& p, uint8_t i)
        {
            if (p.cyclic) return i;
            return uint8_t(48 + scale8(uint8_t(i < 128 ? i * 2 : (255 - i) * 2), 207));
        }

        core::Phase spin_;
        core::Phase hue_;
    };
}

REGISTER_EFFECT(Dna, "ДНК", Geometry)
