// Pendulum wave: sixteen pendulums, one per column. They start in a line,
// drift into travelling snakes, two and three interleaved waves, apparent
// chaos - and at the end of the cycle line up again, exactly.
//
// The lamp is a cylinder, so there is no "leftmost" pendulum: a row that gets
// faster from column 0 to 15 meets its slowest neighbour at the joint and the
// wave tears there. Instead the swing count rises by one per column both ways
// from the front to the back: every pair of neighbours, the joint's included,
// differs by exactly one swing a cycle, and the lamp shows two mirrored waves
// that meet seamlessly behind it.
// Idea: Aurora PatternPendulumWave (MIT). Own implementation, exact phase.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    struct Pendulums final : core::Effect
    {
        PARAM(period, "Период", 1, 100, 40);
        PARAM(swings, "Колебаний", 1, 100, 30);
        PARAM(trail, "След", 1, 100, 50);
        PARAM(color, "Цвет", core::Select{FSTR("Радуга;По скорости"), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            release();
        }

        // All bobs back to the start line. The future "Отпустить" button calls
        // this; until then the cycle itself brings them back.
        void release() { cycle_ = base_ = 0; }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (int16_t(period) != periodSeen_ || int16_t(trail) != trailSeen_) configure();

            // Linear, not exponential: it is a count of swings, and what the eye
            // follows is how many waves fit across the matrix.
            const auto n = uint32_t(10 + (int32_t(swings) - 1) * 50 / 99);

            // Column i makes n + k(i) swings per cycle: its phase is
            // base + k x cycle, where base turns n times a cycle. Both are
            // fractions of a turn in Q32, accumulated (and wrapping, which
            // is exactly "mod one turn"): a new period or swing count only
            // changes how fast they run from here, so no bob ever jumps. All
            // columns meet again whenever the cycle wraps, as k x cycle is
            // then a whole number of turns and base is common to all.
            const uint32_t step = perMs_ * dtMs;
            cycle_ += step;
            base_ += n * step;

            f.fade(core::dtFade(dtMs, fade_));

            const uint8_t w = f.width();
            const bool bySpeed = int(color) == 1;
            const uint8_t hueBase = hue_.advance(dtMs, 30) >> 8;
            const core::Q8 mid = core::q8(f.height() - 1) / 2;
            const core::Q8 amp = mid - core::q8(0.7);

            core::Q8 prevY = 0;
            CRGB prevC;
            core::Q8 firstY = 0;
            CRGB firstC;
            for (uint8_t i = 0; i < w; ++i)
            {
                const auto phase = uint16_t((base_ + uint32_t(extraSwings(i, w)) * cycle_) >> 16);
                // Start at the top of the swing (cos), where a released bob is.
                const int32_t s = core::sinFull(uint16_t(phase + 16384));
                const core::Q8 y = mid + core::Q8((int64_t(amp) * s) >> 15);

                CRGB c;
                if (bySpeed)
                {
                    // Fast through the middle, slow at the ends: deep blue at
                    // rest turning white-hot at full swing speed.
                    const int32_t v = core::sinFull(phase);
                    const auto sp = uint8_t((v < 0 ? -v : v) >> 7);
                    c = CHSV(uint8_t(165 - scale8(sp, 30)), uint8_t(255 - scale8(sp, 150)), uint8_t(90 + scale8(sp, 165)));
                }
                else
                {
                    // Once round the wheel per turn of the lamp: no step at the joint.
                    c = CHSV(uint8_t(hueBase + i * 256 / w), 230, 255);
                }

                if (i > 0) link(f, uint8_t(i - 1), prevY, prevC, y, c);
                else
                {
                    firstY = y;
                    firstC = c;
                }
                bob(f, i, y, c);
                prevY = y;
                prevC = c;
            }
            // The last pendulum's string goes on across the joint to the first.
            link(f, uint8_t(w - 1), prevY, prevC, firstY, firstC);
        }

    private:
        static constexpr core::Q8 kLinkReach = core::q8(3);

        // Extra swings per cycle of column i: none at the front (the middle
        // column), one more per column towards the back, w/2 by the joint.
        static uint8_t extraSwings(uint8_t i, uint8_t w)
        {
            const uint8_t half = w / 2;
            return i < half ? uint8_t(half - i) : uint8_t(i - half);
        }

        // A faint string between neighbours makes a wave readable as a shape,
        // not just sixteen dots. It fades with the step between them, so the
        // chaotic middle of the cycle stays a field of loose bobs rather than
        // a scribble. x + 1 past the last column lands on column 0 (Draw wraps).
        static void link(core::Frame& f, uint8_t x, core::Q8 y0, CRGB c0, core::Q8 y1, CRGB c1)
        {
            const core::Q8 dy = y1 > y0 ? y1 - y0 : y0 - y1;
            if (dy >= kLinkReach) return;
            const auto k = uint8_t(80 * (kLinkReach - dy) / kLinkReach);
            core::lineWu(f, core::q8(x), y0, core::q8(x + 1), y1, blend(c0, c1, 128).nscale8(k), core::Blend::Max);
        }

        // A bob is ~1.6 px tall and exactly one column wide: Wu in y only, so
        // neighbouring pendulums never bleed into each other.
        static void bob(core::Frame& f, uint8_t x, core::Q8 y, CRGB c)
        {
            constexpr core::Q8 kHalf = core::q8(0.8);
            const core::Q8 lo = y - kHalf;
            const core::Q8 hi = y + kHalf;
            for (int32_t py = core::q8Floor(lo + 128); py <= core::q8Floor(hi + 128); ++py)
            {
                // Pixel py spans [py - 0.5, py + 0.5] around its centre.
                const core::Q8 a = core::q8(int(py)) - 128;
                const core::Q8 b = a + 256;
                const core::Q8 cover = (hi < b ? hi : b) - (lo > a ? lo : a);
                if (cover > 0) core::plot(f, x, py, c, core::Blend::Max, uint16_t(cover > 256 ? 256 : cover));
            }
        }

        void configure()
        {
            periodSeen_ = period;
            trailSeen_ = trail;
            const float seconds = core::sliderMapF(periodSeen_, 20.0f, 180.0f);
            perMs_ = uint32_t(4294967296.0f / (seconds * 1000.0f));
            fade_ = uint8_t(core::sliderMap(trailSeen_, 160, 5));
        }

        uint32_t cycle_ = 0;
        uint32_t base_ = 0;
        uint32_t perMs_ = 0;
        core::Phase hue_;
        int16_t periodSeen_ = -1;
        int16_t trailSeen_ = -1;
        uint8_t fade_ = 0;
    };
}

REGISTER_EFFECT(Pendulums, "Волна маятников", Simulation)
