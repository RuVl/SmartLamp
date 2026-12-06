// Spirograph: pens on epicycles - each rides a small circle whose centre
// rides a big one, turning the other way - drawing looping rosettes with long
// fading trails. In "Авто" the number of pens goes up one at a time from four
// to eight and back down to two, stepping every few seconds or when the first
// pen passes through the middle, so the figure keeps changing character.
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
    // More pens than eight fill the disc with paint and the figure is gone.
    constexpr uint8_t kMaxPens = 8;
    constexpr uint8_t kMinAutoPens = 2;
    constexpr uint16_t kAutoStepMs = 6000;
    constexpr core::Q8 kCentre = core::q8(7.5);
    constexpr core::Q8 kOuter = core::q8(4.5); // radius of the big circle
    constexpr core::Q8 kInner = core::q8(3.0); // radius of each pen's own circle: together they reach the edge

    struct Spiro final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 50);
        PARAM(tail, "Шлейф", 1, 100, 80);
        PARAM(pens, "Перья", core::Select{FSTR("Авто;1;2;4;8"), 0});
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            autoPens_ = 4;
            autoMs_ = 0;
            rising_ = true;
            fresh_ = true;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (speed != speedSeen_ || tail != tailSeen_)
            {
                speedSeen_ = speed;
                tailSeen_ = tail;
                pace_ = core::sliderMapF(speedSeen_, 0.5f, 3.0f);
                // Fade per 16 ms in sixteenths of a level: at 100 a trail
                // lives ~15 s, long enough to keep the whole closed figure.
                fadeQ4_ = uint16_t(core::sliderMapF(int16_t(101 - tailSeen_), 4.0f, 384.0f));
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

            // The small circle turns 2.5 times as fast as the big one, the
            // other way round: the ratio sets the loops of the rosette, and a
            // counter-rotation makes them cusps rather than a ring of
            // ripples.
            const uint16_t a1 = big_.advance(dtMs, int32_t(220.0f * pace_));
            const uint16_t a2 = small_.advance(dtMs, -int32_t(550.0f * pace_));
            const uint8_t hue = uint8_t(hue_.advance(dtMs, int32_t(30.0f * pace_)) >> 8);

            // Every pen paints the same disc: with more of them each trail
            // must be shorter, or eight pens flood it.
            fadeAcc_ += uint32_t(fadeQ4_) * (n * n + 8) * dtMs / 192;
            if (fadeAcc_ >= 16)
            {
                const uint32_t whole = fadeAcc_ >> 4;
                f.fade(uint8_t(whole > 255 ? 255 : whole));
                fadeAcc_ &= 15;
            }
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

            if (choice == 0) autoStep(dtMs);
        }

    private:
        // One pen more (or fewer) when the first pen passes through the
        // middle - the change hides in the crossing - or after a few seconds
        // anyway, since some figures never come near the middle.
        void autoStep(uint16_t dtMs)
        {
            const int32_t dx = prevX_[0] - kCentre;
            const int32_t dy = prevY_[0] - kCentre;
            const bool inside = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy) < core::q8(1.0);
            autoMs_ = uint16_t(autoMs_ + dtMs);
            if ((inside && !wasInside_ && autoMs_ > kAutoStepMs / 3) || autoMs_ >= kAutoStepMs)
            {
                autoMs_ = 0;
                if (rising_)
                {
                    ++autoPens_;
                    if (autoPens_ >= kMaxPens) rising_ = false;
                }
                else
                {
                    --autoPens_;
                    if (autoPens_ <= kMinAutoPens) rising_ = true;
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
        uint32_t fadeAcc_ = 0;
        uint16_t fadeQ4_ = 64;
        uint16_t autoMs_ = 0;
        uint8_t autoPens_ = 4;
        uint8_t pensSeen_ = 0;
        bool rising_ = true;
        bool wasInside_ = false;
        bool fresh_ = true;
    };
}

REGISTER_EFFECT(Spiro, "Спирограф", Geometry)
