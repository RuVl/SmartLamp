// Waves: a glowing sine line runs round the lamp in the colours of a palette,
// leaving long soft trails, so its sweep paints the lamp in slowly shifting
// sheets of colour. Doubled, a mirror image runs against it and the two braid.
//
// Idea: SottNick's «Волны» (after Aurora's PatternWave). Own implementation.
//
// The original's wave had a period of 128 columns: on 16 it was a gently
// bent line bobbing up and down. The lamp is a cylinder, so here the period
// is a whole fraction of its circumference - one, two or four waves round it -
// and the wave runs round through the joint. The vertical kind is a wavy
// upright line travelling round the lamp; its mirror image travels the other
// way.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kW = MATRIX_WIDTH;
    constexpr uint8_t kH = MATRIX_HEIGHT;
    constexpr core::Q8 kStep = 128; // the line is drawn in half-pixel segments
    constexpr core::Q8 kMidY = core::q8((kH - 1) / 2.0);
    constexpr core::Q8 kAmpY = core::q8(6.5); // across the height: rows 1..14
    constexpr core::Q8 kAmpX = core::q8(3.0); // the upright line's sway

    struct Waves final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(mode, "Режим", core::Select{FSTR("Горизонтальные;Вертикальные"), 0});
        PARAM(count, "Волн на круг", core::Select{FSTR("1;2;4"), 0});
        PARAM(twin, "Двойные", core::Switch{false});
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});

        void begin(core::Frame& f) override { f.clear(); }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (speed != speedSeen_)
            {
                speedSeen_ = speed;
                // A wave's cycle: from one every 10 s to two a second.
                rate_ = int32_t(core::sliderMapF(speedSeen_, 100.0f, 2000.0f));
            }
            const uint16_t th = wave_.advance(dtMs, rate_);
            const uint16_t go = travel_.advance(dtMs, rate_ / 2); // the upright line round the lamp
            const auto hue = uint8_t(hue_.advance(dtMs, 30 + rate_ / 20) >> 8);

            // The originals' dimAll(254) and blur(20) per tick: long trails
            // with a soft glow. The blur on a 33 ms tick - it is most of the
            // frame's cost.
            f.fade(core::dtFade(dtMs, 3));
            blurMs_ = uint16_t(blurMs_ + dtMs);
            if (blurMs_ >= 33)
            {
                blurMs_ = blurMs_ >= 99 ? 0 : uint16_t(blurMs_ - 33);
                core::blur2d(f, 32);
            }

            const core::PaletteRef p = core::palette(uint8_t(palette));
            const uint8_t k = uint8_t(1 << uint8_t(count)); // 1, 2, 4 waves
            const bool two = twin.on();
            if (int(mode) == 1)
                upright(f, p, hue, th, go, k, two);
            else
                across(f, p, hue, th, k, two);
        }

    private:
        // Colour at position i of 16 round the lamp or up it: a cyclic palette
        // goes round once; a linear one there and back, or its two ends would
        // meet at the joint.
        static CRGB tint(const core::PaletteRef& p, uint8_t hue, core::Q8 pos)
        {
            const auto idx = uint16_t((uint32_t(hue) << 8) + uint32_t(pos) * 16);
            return p.cyclic ? p(uint8_t(idx >> 8)) : p(core::tri8(idx));
        }

        // A sine across the lamp: row = mid + A sin(th + k x / 16 turns).
        static void across(core::Frame& f, const core::PaletteRef& p, uint8_t hue, uint16_t th, uint8_t k, bool two)
        {
            core::Q8 px = 0;
            core::Q8 py = kMidY + core::q8Sin(th, kAmpY);
            for (core::Q8 x = kStep; x <= core::q8(kW); x += kStep)
            {
                // k waves in 16 columns: 65536 * k / 16 phase per column.
                const auto ph = uint16_t(th + ((uint32_t(x) * k * 4096u) >> 8));
                const core::Q8 y = kMidY + core::q8Sin(ph, kAmpY);
                const CRGB c = tint(p, hue, x);
                core::lineWu(f, px, py, x, y, c, core::Blend::Max);
                if (two) core::lineWu(f, px, 2 * kMidY - py, x, 2 * kMidY - y, c, core::Blend::Max);
                px = x;
                py = y;
            }
        }

        // An upright wavy line going round the lamp; its twin goes the other way.
        static void upright(core::Frame& f, const core::PaletteRef& p, uint8_t hue, uint16_t th, uint16_t go, uint8_t k,
                            bool two)
        {
            const core::Q8 base = core::Q8((uint32_t(go) * kW) >> 8);
            core::Q8 py = 0;
            core::Q8 px = core::q8Sin(th, kAmpX);
            for (core::Q8 y = kStep; y <= core::q8(kH - 1); y += kStep)
            {
                const auto ph = uint16_t(th + ((uint32_t(y) * k * 4096u) >> 8));
                const core::Q8 x = core::q8Sin(ph, kAmpX);
                const CRGB c = tint(p, hue, y);
                core::lineWu(f, base + px, py, base + x, y, c, core::Blend::Max);
                if (two) core::lineWu(f, -base - px, py, -base - x, y, c, core::Blend::Max);
                px = x;
                py = y;
            }
        }

        core::Phase wave_;
        core::Phase travel_;
        core::Phase hue_;
        int32_t rate_ = 400;
        int16_t speedSeen_ = -1;
        uint16_t blurMs_ = 0;
    };
}

REGISTER_EFFECT(Waves, "Волны", Patterns)
