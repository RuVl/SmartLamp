// Plasma lamp: a star of glowing rainbow lines through one point, every line
// swinging and turning at the same pace but each on its own ellipse, so the
// star keeps folding and opening like a spider's legs. Short trails and a
// light blur make the lines read as discharges.
//
// Idea: SottNick's «Плазменная лампа» (Stepko's «Паук»). Not the Tesla-globe
// «Плазменный шар»: this one is lines, not filaments from a core. Own
// implementation.
//
// The original drew its star through the middle of a flat panel. The lamp is
// a tube, so there are two stars on opposite sides, lines dealt to them in
// turn, and the pair slowly revolves; a line is drawn in lamp coordinates and
// the drawing carries it through the joint, so a long one wraps round the
// back rather than ending at an edge.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMaxLines = 11;
    constexpr uint8_t kW = MATRIX_WIDTH;
    constexpr core::Q8 kMidY = core::q8((MATRIX_HEIGHT - 1) / 2.0);
    // Half a line, across and up: across reaches nearly to the other star,
    // up goes past the top and the bottom, as the original's lines did.
    constexpr core::Q8 kReachX = core::q8(6.5);
    constexpr core::Q8 kReachY = core::q8(10.0);

    struct PlasmaLamp final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 35);
        PARAM(lines, "Линии", 1, kMaxLines, 5);
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            turn_.set(16384); // the stars a quarter round from the joint, both in view
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (speed != speedSeen_)
            {
                speedSeen_ = speed;
                // Turns of the star a second: the original's legs swung at
                // 0.2..2 Hz; a lamp is happier at the slow end.
                rate_ = int32_t(core::sliderMapF(speedSeen_, 40.0f, 1200.0f));
            }
            const uint16_t a = swing_.advance(dtMs, rate_);
            const uint16_t turn = turn_.advance(dtMs, rate_ / 12); // the pair revolving
            const auto hue = uint8_t(hue_.advance(dtMs, rate_ / 4 + 20) >> 8);

            f.fade(core::dtFade(dtMs, 64));
            // A soft glow round the lines, on a 33 ms tick: blur2d is most
            // of this effect's frame, and at 30 a second it looks the same.
            blurMs_ = uint16_t(blurMs_ + dtMs);
            if (blurMs_ >= 33)
            {
                blurMs_ = blurMs_ >= 99 ? 0 : uint16_t(blurMs_ - 33);
                core::blur2d(f, 20);
            }

            const uint8_t n = uint8_t(lines);
            const auto spread = uint8_t(255 / n); // the palette shared out among the lines
            const core::PaletteRef p = core::palette(uint8_t(palette));
            const core::Q8 base = core::Q8((uint32_t(turn) * kW) >> 8); // Q8 column
            for (uint8_t c = 0; c < n; ++c)
            {
                // Each line has its own pair of phase offsets across and up:
                // equal ones swing it along a diagonal, a quarter apart turn
                // it like a propeller, anything between draws an ellipse.
                // The offsets step by odd amounts so no two lines share one.
                const auto ox = uint16_t(c * 28672u);
                const auto oy = uint16_t(c * 10240u + 16384u);
                const core::Q8 ex = core::q8Sin(uint16_t(a + ox), kReachX);
                const core::Q8 ey = core::q8Sin(uint16_t(a + oy), kReachY);
                const core::Q8 cx = base + ((c & 1) ? core::q8(kW / 2) : 0);
                const CRGB col = p(uint8_t(hue + c * spread));
                // Max, not Add: at the hub every line crosses every other, and
                // added up they burn a white blot into the middle.
                core::lineWu(f, cx - ex, kMidY - ey, cx + ex, kMidY + ey, col, core::Blend::Max);
            }
        }

    private:
        core::Phase swing_;
        core::Phase turn_;
        core::Phase hue_;
        int32_t rate_ = 300;
        int16_t speedSeen_ = -1;
        uint16_t blurMs_ = 0;
    };
}

REGISTER_EFFECT(PlasmaLamp, "Плазменная лампа", Geometry)
