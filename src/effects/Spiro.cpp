// Spirograph: pens on epicycles - each rides a small circle whose centre
// rides a big one, turning the other way - drawing looping rosettes with long
// fading trails. In "Авто" the number of pens goes up one at a time from four
// to five and back down to two, stepping every few seconds or when the first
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
    // Авто stops at five: six and more are a full-screen tangle on 16x16, a
    // choice for whoever picks 8 by hand, not a stage the figure passes.
    constexpr uint8_t kMaxAutoPens = 5;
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
                // Q8. Up to x6: at x3 the top of the slider barely moved
                // (motion 0.43).
                pace_ = int32_t(core::sliderMapF(speedSeen_, 0.5f, 6.0f) * 256.0f + 0.5f);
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
            const uint16_t a1 = big_.advance(dtMs, (220 * pace_) >> 8);
            const uint16_t a2 = small_.advance(dtMs, -((550 * pace_) >> 8));
            const uint8_t hue = uint8_t(hue_.advance(dtMs, (30 * pace_) >> 8) >> 8);

            // Every pen paints the same disc: with more of them each trail
            // must be shorter, or eight pens flood it. And faster pens must
            // fade faster, so a trail is as long on the paper at any speed:
            // with a fixed fade time the top of the slider filled the disc.
            // pace / 300: x1.46 at the default, so the trail there is as long
            // on the paper as it was before the slider went to x6.
            fadeAcc_ += uint32_t(uint64_t(fadeQ4_) * (n * n + 8) * dtMs * uint32_t(pace_) / (192u * 300u));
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
                    if (autoPens_ >= kMaxAutoPens) rising_ = false;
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
        int32_t pace_ = 256;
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
