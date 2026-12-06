// DNA: a double helix turning about its axis - two coloured strands winding
// round each other, the one behind dimmer than the one in front, with rungs
// between them.
//
// Idea: WLED "DNA", FireLamp EffectDNA. Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    struct Dna final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(twist, "Витки", 1, 100, 40);
        PARAM(rungs, "Перемычки", core::Switch{true});
        PARAM(orient, "Ориентация", core::Select{FSTR("Вертикально;Горизонтально"), 0});
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});

        void render(core::Frame& f, uint16_t dtMs) override
        {
            // Turns a second: 0.1 at 1, 1.6 at 100.
            const uint16_t spin = spin_.advance(dtMs, int32_t(core::sliderMapF(speed, 100.0f, 1600.0f)));
            const auto hue = uint8_t(hue_.advance(dtMs, 60) >> 8);
            // Twist per step along the axis: from a lazy half turn over the
            // whole length to one and a quarter; with more, a half turn is
            // under four rows and the strands merge into stripes.
            const auto perStep = uint16_t(2048 + (int32_t(twist) - 1) * 3072 / 99);
            const bool across = uint8_t(orient) == 1;
            const uint8_t len = across ? f.width() : f.height();
            const uint8_t span = across ? f.height() : f.width();
            const core::Q8 mid = core::q8(span - 1) / 2;
            const core::Q8 amp = mid - core::q8(1);
            const core::PaletteRef p = core::palette(uint8_t(palette));
            const bool withRungs = rungs.on();

            // A little motion blur keeps fast turns smooth; most of the old
            // frame goes at once, so there is no smeared trail.
            f.fade(core::dtFade(dtMs, 140));

            // The back strand first, then the rungs, then the front one, so
            // the front one wins where they cross. Strands are soft dots
            // every half step along the axis: a continuous rope of even
            // thickness, which a one-pixel line is not where it runs nearly
            // across the axis.
            for (uint8_t pass = 0; pass < 3; ++pass)
                for (uint8_t h = 0; h < 2 * len - 1; ++h)
                {
                    const uint8_t s = h >> 1;
                    const auto phi = uint16_t(spin + ((uint32_t(h) * perStep) >> 1));
                    const core::Q8 off = core::q8Sin(phi, amp);
                    const core::Q8 along = core::q8(s) + ((h & 1) << 7);
                    if (pass == 1)
                    {
                        // A rung every third step, between the two strands.
                        if (!withRungs || (h & 1) || (s % 3) != 1) continue;
                        // Dim, in a colour between the strands' (mixing the two
                        // themselves would give grey).
                        const CRGB c = p(fold(p, uint8_t(s * 3 + hue + 64)), 55);
                        line(f, across, along, mid + off, mid - off, c);
                        continue;
                    }
                    // Strand A is at +off, strand B at -off; whichever has
                    // positive depth is in front.
                    const int32_t depth = core::sinFull(uint16_t(phi + 16384));
                    const bool drawA = (pass == 2) == (depth > 0);
                    const int32_t d = drawA ? depth : -depth; // -32767..32767
                    const auto bri = uint8_t(150 + (d >> 8) * 105 / 128);
                    const CRGB c = p(fold(p, uint8_t(s * 3 + hue + (drawA ? 0 : 128))), bri);
                    const core::Q8 o = drawA ? mid + off : mid - off;
                    if (across)
                        core::discWu(f, along, o, kRope, c, core::Blend::Max);
                    else
                        core::discWu(f, o, along, kRope, c, core::Blend::Max);
                }
            // Per frame on purpose: a slight softening of the discs, not a
            // time-based smear (the fade above is the time-based part).
            core::blur2d(f, 12);
        }

    private:
        // A cyclic palette runs round; a linear one (fire: black to white)
        // is walked there and back, so the strand never turns black, then
        // jumps to white.
        static uint8_t fold(const core::PaletteRef& p, uint8_t i)
        {
            if (p.cyclic) return i;
            return uint8_t(48 + scale8(uint8_t(i < 128 ? i * 2 : (255 - i) * 2), 207));
        }

        // Radius of a strand: just under a pixel, so it reads as a rope.
        static constexpr core::Q8 kRope = core::q8(0.75);

        // A rung across the axis at `along`, from o0 to o1; in the horizontal
        // orientation the axes swap.
        static void line(core::Frame& f, bool across, core::Q8 along, core::Q8 o0, core::Q8 o1, CRGB c)
        {
            if (across)
                core::lineWu(f, along, o0, along, o1, c, core::Blend::Max);
            else
                core::lineWu(f, o0, along, o1, along, c, core::Blend::Max);
        }

        core::Phase spin_;
        core::Phase hue_;
    };
}

REGISTER_EFFECT(Dna, "ДНК", Patterns)
