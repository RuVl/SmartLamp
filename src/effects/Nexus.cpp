// Nexus: bright dots run straight along the rows and columns of the lamp,
// each its own colour and pace, leaving fading trails behind - streams of
// data crossing a circuit board.
//
// Idea: «Nexus» (kostyamat, FireLamp; in SottNick's set). Own implementation
// on the effect's clock.
//
// The lamp is a tube. A dot running up or down enters at one end and leaves
// at the other, as on the flat panel; a dot running round the lamp has no
// edge to leave by, so it runs a random distance - through the joint - and
// then gives its place to a new one.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/FrameOps.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMax = 32;

    // Direction: 0 up, 1 right, 2 down, 3 left.
    struct Dot
    {
        int16_t pos;    // Q8.8 along its line: y for 0/2, x for 1/3
        int16_t left;   // Q8.8 still to run round the lamp (1/3 only)
        uint8_t line;   // its column (0/2) or row (1/3)
        uint8_t dir;
        uint8_t hue;
        uint8_t pace;   // its own speed, 96..255 of the slider's
        uint8_t carry;  // sub-unit remainder of the last step
    };

    struct Nexus final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(count, "Количество", 4, kMax, 14);
        PARAM(tail, "Шлейф", 1, 100, 50);
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            w_ = f.width();
            h_ = f.height();
            n_ = 0;
            grow();
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (uint8_t(count) != n_) grow();
            if (speed != speedSeen_)
            {
                speedSeen_ = speed;
                // Pixels a second for an average dot: 2.5 .. 30.
                rate_ = uint16_t(core::sliderMapF(speedSeen_, 2.5f, 30.0f) * 256.0f);
            }
            if (tail != tailSeen_)
            {
                tailSeen_ = tail;
                fade_ = uint8_t(core::sliderMap(tailSeen_, 60, 5));
            }

            f.fade(core::dtFade(dtMs, fade_));
            const uint16_t dt = dtMs > 100 ? 100 : dtMs;
            const core::PaletteRef pal = core::palette(uint8_t(palette));
            for (uint8_t i = 0; i < n_; ++i)
            {
                Dot& d = dots_[i];
                // rate (Q8.8 px/s) x pace/256 x dt/1000, in 1/256 of a Q8.8
                // unit; the remainder carries over, so a slow dot is not
                // rounded down to a crawl.
                const auto q = uint32_t(((uint64_t(rate_) * d.pace * dt * 1049u) >> 20) + d.carry);
                d.carry = uint8_t(q & 0xFF);
                if (!move(d, int16_t(q >> 8)))
                {
                    spawn(d);
                    continue;
                }
                draw(f, d, pal(uint8_t(24 + scale8(d.hue, 220))));
            }
        }

    private:
        void grow()
        {
            const uint8_t want = uint8_t(count);
            for (uint8_t i = n_; i < want; ++i)
            {
                spawn(dots_[i]);
                // The first ones start anywhere along their way, not all at an end.
                Dot& d = dots_[i];
                if ((d.dir & 1) == 0) d.pos = int16_t(random16(uint16_t(h_ * 256)));
            }
            n_ = want;
        }

        void spawn(Dot& d) const
        {
            d.dir = random8(4);
            d.hue = random8();
            d.pace = uint8_t(96 + random8(160));
            d.carry = 0;
            if ((d.dir & 1) == 0)
            {
                // Up from below the bottom, or down from above the top.
                d.line = random8(w_);
                d.pos = d.dir == 0 ? int16_t(-256) : int16_t(h_ * 256);
                d.left = 0;
            }
            else
            {
                d.line = random8(h_);
                d.pos = int16_t(random16(uint16_t(w_ * 256)));
                d.left = int16_t((6 + random8(19)) * 256); // 6..24 columns round
            }
        }

        // False when the dot has run its course.
        bool move(Dot& d, int16_t step) const
        {
            if (d.dir == 0)
            {
                d.pos = int16_t(d.pos + step);
                return d.pos < int16_t(h_ * 256);
            }
            if (d.dir == 2)
            {
                d.pos = int16_t(d.pos - step);
                return d.pos > -256;
            }
            d.pos = int16_t(core::wrapQ8(d.pos + (d.dir == 1 ? step : -step)));
            d.left = int16_t(d.left - step);
            return d.left > 0;
        }

        // The head is one bright pixel; between two pixels its light is split
        // along the line, scaled so the nearer one is at full brightness.
        static void draw(core::Frame& f, const Dot& d, CRGB c)
        {
            const int32_t p = core::q8Floor(d.pos);
            const uint16_t fr = core::q8Frac(d.pos);
            const uint16_t a = uint16_t(256 - fr);
            const uint16_t m = a > fr ? a : fr;
            const auto wa = uint16_t(uint32_t(a) * 256 / m);
            const auto wb = uint16_t(uint32_t(fr) * 256 / m);
            if ((d.dir & 1) == 0)
            {
                core::plot(f, d.line, p, c, core::Blend::Max, wa);
                if (fr != 0) core::plot(f, d.line, p + 1, c, core::Blend::Max, wb);
            }
            else
            {
                core::plot(f, p, d.line, c, core::Blend::Max, wa);
                if (fr != 0) core::plot(f, core::wrapX(p + 1), d.line, c, core::Blend::Max, wb);
            }
        }

        Dot dots_[kMax] = {};
        int16_t speedSeen_ = -1;
        int16_t tailSeen_ = -1;
        uint16_t rate_ = 2560;
        uint8_t fade_ = 20;
        uint8_t n_ = 0;
        uint8_t w_ = 16;
        uint8_t h_ = 16;
    };
}

REGISTER_EFFECT(Nexus, "Nexus", Particles)
