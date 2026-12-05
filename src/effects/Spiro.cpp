// Spirograph: pens on epicycles - each rides a small circle whose centre
// rides a big one - drawing looping rosettes with long fading trails. In
// "Авто" the number of pens doubles each time the first pen passes through
// the middle, up to sixteen, then halves back down, so the figure keeps
// changing character.
//
// After Aurora's PatternSpiro (MIT), rewritten with subpixel pens.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/Flash.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMaxPens = 16;
    constexpr core::Q8 kCentre = core::q8(7.5);
    constexpr core::Q8 kOuter = core::q8(4.0); // radius of the big circle
    constexpr core::Q8 kInner = core::q8(3.5); // radius of each pen's own circle

    struct Spiro final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 50);
        PARAM(tail, "Шлейф", 1, 100, 80);
        PARAM(pens, "Перья", core::Select{FSTR("Авто;1;2;4;8;16"), 0});
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            autoPens_ = 1;
            rising_ = true;
            fresh_ = true;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (speed != speedSeen_ || tail != tailSeen_)
            {
                speedSeen_ = speed;
                tailSeen_ = tail;
                pace_ = core::sliderMapF(speedSeen_, 0.3f, 3.0f);
                fade_ = uint8_t(core::sliderMapF(int16_t(101 - tailSeen_), 1.0f, 24.0f) + 0.5f);
            }

            const uint8_t choice = uint8_t(pens);
            const uint8_t n = choice == 0 ? autoPens_ : uint8_t(1 << (choice - 1));
            if (n != pensSeen_)
            {
                // Pens move to new places on the circle: no lines from where
                // the old ones were.
                pensSeen_ = n;
                fresh_ = true;
            }

            // The small circle turns ~1.5x as fast as the big one: the ratio
            // sets the number of loops in the rosette.
            const uint16_t a1 = big_.advance(dtMs, int32_t(220.0f * pace_));
            const uint16_t a2 = small_.advance(dtMs, int32_t(345.0f * pace_));
            const uint8_t hue = uint8_t(hue_.advance(dtMs, int32_t(30.0f * pace_)) >> 8);

            f.fade(core::dtFade(dtMs, fade_));
            const core::PaletteRef p = core::palette(uint8_t(palette));
            const auto off = uint16_t(65536 / n);
            for (uint8_t i = 0; i < n; ++i)
            {
                const auto lag = uint16_t(off * i);
                const core::Q8 cx = kCentre + core::q8Sin(uint16_t(a1 + lag), kOuter);
                const core::Q8 cy = kCentre + core::q8Cos(uint16_t(a1 + lag), kOuter);
                const core::Q8 x = cx + core::q8Sin(uint16_t(a2 + lag), kInner);
                const core::Q8 y = cy + core::q8Cos(uint16_t(a2 + lag), kInner);
                // Ping-pong through the palette and skip its darkest end, so a
                // linear palette (lava, ice) never draws an invisible pen.
                const uint8_t idx = uint8_t(48 + scale8(core::tri8(uint16_t((hue << 8) + lag)), 207));
                const CRGB c = p(idx);
                if (!fresh_) core::lineWu(f, prevX_[i], prevY_[i], x, y, c, core::Blend::Max);
                core::discWu(f, x, y, core::q8(0.6), c, core::Blend::Max);
                prevX_[i] = int16_t(x);
                prevY_[i] = int16_t(y);
            }
            fresh_ = false;

            if (choice == 0) autoStep();
        }

    private:
        // The first pen passing close to the middle doubles (or halves) the
        // number of pens; it has to leave the middle before the next change.
        void autoStep()
        {
            const int32_t dx = prevX_[0] - kCentre;
            const int32_t dy = prevY_[0] - kCentre;
            const bool inside = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy) < core::q8(1.0);
            if (inside && !wasInside_)
            {
                if (rising_)
                {
                    autoPens_ = uint8_t(autoPens_ * 2);
                    if (autoPens_ >= kMaxPens) rising_ = false;
                }
                else
                {
                    autoPens_ = uint8_t(autoPens_ / 2);
                    if (autoPens_ <= 1) rising_ = true;
                }
            }
            wasInside_ = inside;
        }

        int16_t prevX_[kMaxPens] = {};
        int16_t prevY_[kMaxPens] = {};
        core::Phase big_;
        core::Phase small_;
        core::Phase hue_;
        float pace_ = 1.0f;
        int16_t speedSeen_ = -1;
        int16_t tailSeen_ = -1;
        uint8_t fade_ = 4;
        uint8_t autoPens_ = 1;
        uint8_t pensSeen_ = 0;
        bool rising_ = true;
        bool wasInside_ = false;
        bool fresh_ = true;
    };
}

REGISTER_EFFECT(Spiro, "Спирограф", Patterns)
