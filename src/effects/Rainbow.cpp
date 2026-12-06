// A rainbow over the matrix: straight bands, rings, a winding spiral, or
// Pride - soft rainbow waves with breathing brightness - or Shadows, its
// dusky cousin: dark bands drifting round the lamp over slowly turning hues.
//
// Pride mode: port of FastLED examples/Pride2015 (c) 2015 Mark Kriegsman. MIT.
// Its beatsin88 calls read millis(); here each is a Phase on the effect's own
// clock, and the strip runs up the lamp in bands that undulate round it.
//
// The lamp is a cylinder, so every pattern closes round it. Across the lamp a
// gradient goes a whole number of times round the hue wheel; the diagonal is
// a helix; the swirl is colour by the angle round the lamp, wrung into arcs
// that bend one way, then the other. Rings stay centred
// on the front: they are the same on both sides of the joint.
//
// Shadows: idea from vvip-68's «Тени» (GyverPanelWiFi) as SottNick's lamp
// effect, own implementation. The original walked the LEDs in strip order,
// which on a matrix depends on its wiring; here it is derived from (x, y):
// two shadows round the lamp (whole turns, so the joint closes) and a
// breathing twist up it.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Polar.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    struct Rainbow final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 30);
        PARAM(scale, "Масштаб", 1, 100, 40);
        // New directions are appended: the stored index of the old ones keeps its meaning.
        PARAM(dir, "Направление",
              core::Select{FSTR("Вертикально;Горизонтально;По диагонали;Кольца;Закрутка;Прайд;Тени"), 0});

        void render(core::Frame& f, uint16_t dtMs) override
        {
            configure();
            const int mode = int(dir);
            if (mode == Pride)
            {
                pride(f, dtMs);
                return;
            }
            if (mode == Shadows)
            {
                shadows(f, dtMs);
                return;
            }

            const uint16_t base = hue_.advance(dtMs, rate_);
            // The spiral winds one way, unwinds through a pinwheel and winds
            // the other way, once in ~40 s at the default speed.
            const int32_t wind = mode == Swirl ? core::sinFull(twist_.advance(dtMs, rate_ / 3 + 5)) : 0;
            const int32_t step = step_; // hue per pixel, 1/256 units
            const int32_t turnStep = stepRound_;

            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    int32_t h = 0;
                    switch (mode)
                    {
                    case Horizontal: h = x * turnStep; break;
                    // A helix: whole turns round the lamp, "Масштаб" up it.
                    case Diagonal: h = x * turnStep + y * step; break;
                    case Rings: // centre to edge is half the width: twice the step for the same colours
                        h = core::polarRadius(x, y) * step / (core::kPolarRadiusPerPixel / 2);
                        break;
                    case Swirl:
                    {
                        // Angle round the lamp, one turn of the wheel, and a
                        // twist that grows with the square of the distance
                        // from the middle row: the bands bend into arcs,
                        // like a cloth wrung from both ends. A twist linear
                        // in the height was just a steeper helix - the same
                        // straight slanted stripes as «По диагонали».
                        const int32_t dy2 = (2 * y - 15) * (2 * y - 15); // (y - 7.5)^2 x4
                        h = x * kOneTurn + ((((dy2 * step) >> 2) * (wind >> 4) >> 11) * 3 >> 3);
                        break;
                    }
                    default: h = y * step; break;
                    }
                    f.at(x, y) = CHSV(uint8_t((base + h) >> 8), 255, 255);
                }
        }

    private:
        enum Mode : int { Vertical, Horizontal, Diagonal, Rings, Swirl, Pride, Shadows };

        // Hue per column, 1/256 units, for one turn of the wheel round the lamp.
        static constexpr int32_t kOneTurn = 65536 / MATRIX_WIDTH;

        void configure()
        {
            const int16_t sp = speed;
            const int16_t sc = scale;
            if (sp == speedSeen_ && sc == scaleSeen_) return;
            speedSeen_ = sp;
            scaleSeen_ = sc;
            // Turns of the hue wheel per second, x1000: one turn in ~50 s at
            // 1, ~14 s at the default 30, under a second at 100.
            rate_ = int32_t(core::sliderMapF(sp, 20.0f, 600.0f) + 0.5f);
            // Hue across the 16 pixels: a sixth of the wheel at 1, the whole
            // wheel twice at 100; ~3/8 of it at the default 40.
            const uint16_t across = core::sliderMap(sc, 40, 512);
            step_ = uint16_t(across * 256u / MATRIX_WIDTH);
            // Across the lamp only whole turns of the wheel close at the joint:
            // once round up to a wheel's worth, then twice, then three times.
            stepRound_ = uint16_t(kOneTurn * (1 + across / 256u));
            // Pride's own clock: its waves are slower than a plain gradient
            // and would turn into a flicker at the gradient's top speed.
            prideTime_ = uint16_t(core::sliderMapF(sp, 0.25f, 2.5f) * 256.0f + 0.5f);
            prideSpace_ = uint16_t((uint32_t(across) * 256u) / 140u); // 1.0 at about the default scale
        }

        // Pride2015 along the matrix diagonals: hue and brightness waves whose
        // own parameters wander, so the pattern never repeats exactly.
        void pride(core::Frame& f, uint16_t dtMs)
        {
            // Keep the fraction: dropping it loses ~11 % of the time at speed 30.
            const uint32_t scaled = uint32_t(dtMs) * prideTime_ + prideCarry_;
            const auto t = uint16_t(scaled >> 8);
            prideCarry_ = uint8_t(scaled);
            // The original's beatsin88(bpm88, lo, hi), BPM/256 as millihertz.
            const auto osc = [&](core::Phase& p, int32_t milliHz, uint16_t lo, uint16_t hi) {
                const uint16_t w = core::wave16(p.advance(t, milliHz));
                return uint16_t(lo + ((uint32_t(hi - lo) * w) >> 16));
            };
            const auto sat8 = uint8_t(osc(sat_, 6, 220, 250));
            // The original dips to 31/255 between crests: on a strip that is
            // texture, on a lamp it is a dark room. Shallower troughs here.
            const auto depth = uint8_t(osc(depth_, 22, 64, 176));
            const uint32_t thetaInc = (uint32_t(osc(thetaInc_, 13, 25 * 256, 40 * 256)) * prideSpace_) >> 8;
            const uint16_t msMul = osc(msMul_, 10, 23, 60);
            const uint32_t hueInc = (uint32_t(osc(hueInc_, 7, 1, 3000)) * prideSpace_) >> 8;
            pseudo_ = uint16_t(pseudo_ + t * msMul);
            hue16_ = uint16_t(hue16_ + t * osc(hueRate_, 26, 5, 9));

            // The strip runs up the lamp. Each column reads it shifted by a
            // sine round the lamp, so the bands undulate - one wave a turn,
            // which closes at the joint - and the wave slowly turns.
            constexpr uint8_t kWave = 2; // px either way
            constexpr uint8_t kStrip = MATRIX_HEIGHT + 2 * kWave + 1;
            CRGB colours[kStrip];
            uint16_t hue = hue16_;
            uint16_t theta = pseudo_;
            for (CRGB& c : colours)
            {
                hue = uint16_t(hue + hueInc);
                theta = uint16_t(theta + thetaInc);
                const uint16_t b16 = uint16_t(core::isin16(theta) + 32768);
                const uint16_t bri16 = uint16_t((uint32_t(b16) * b16) >> 16);
                const auto bri8 = uint8_t(((uint32_t(bri16) * depth) >> 16) + (255 - depth));
                c = CHSV(uint8_t(hue >> 8), sat8, bri8);
            }

            // The original blends 64/256 towards the new colour each frame:
            // a little motion blur that hides the wave crests' steps.
            const uint8_t k = core::dtFade(dtMs, 64);
            const uint16_t turn = prideTurn_.advance(t, 40);
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                // Q8 rows, 0 .. 2 * kWave; the sine may overshoot by a hair
                // below zero, which would index before the strip.
                auto off = core::Q8(core::q8(kWave) + core::q8Cos(uint16_t(turn + x * kOneTurn), core::q8(kWave)));
                if (off < 0) off = 0;
                for (uint8_t y = 0; y < f.height(); ++y)
                {
                    const core::Q8 at = core::q8(y) + off;
                    const auto i = uint8_t(at >> 8);
                    const CRGB c = i + 1 < kStrip ? blend(colours[i], colours[i + 1], uint8_t(at)) : colours[i];
                    nblend(f.at(x, y), c, k);
                }
            }
        }

        // Shadows: the same family of wandering oscillators as Pride (it
        // shares Pride's state; only one of them runs), but the bands are
        // shadows over a dimmer lamp, and they run round the lamp, not up it.
        void shadows(core::Frame& f, uint16_t dtMs)
        {
            const uint32_t scaled = uint32_t(dtMs) * prideTime_ + prideCarry_;
            const auto t = uint16_t(scaled >> 8);
            prideCarry_ = uint8_t(scaled);
            const auto osc = [&](core::Phase& p, int32_t milliHz, uint16_t lo, uint16_t hi) {
                const uint16_t w = core::wave16(p.advance(t, milliHz));
                return uint16_t(lo + ((uint32_t(hi - lo) * w) >> 16));
            };
            const auto sat8 = uint8_t(osc(sat_, 6, 220, 250));
            const auto depth = uint8_t(osc(depth_, 22, 96, 224));
            // The twist up the lamp breathes; round it there are always two
            // shadows, which the original's 25..40/256 of a turn per LED
            // averaged to over 16 LEDs.
            const uint32_t rowB = (uint32_t(osc(thetaInc_, 13, 25 * 256, 40 * 256)) * prideSpace_) >> 9;
            constexpr uint16_t kColB = 2 * kOneTurn;
            const uint16_t msMul = osc(msMul_, 10, 32, 80);
            const uint32_t rowHue = (uint32_t(osc(hueInc_, 7, 1, 3000)) * prideSpace_) >> 7;
            pseudo_ = uint16_t(pseudo_ + t * msMul);
            hue16_ = uint16_t(hue16_ + t * osc(hueRate_, 26, 5, 9));

            const uint8_t k = core::dtFade(dtMs, 64);
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                const auto hue = uint8_t((hue16_ + y * rowHue) >> 8);
                const auto row = uint16_t(pseudo_ + y * rowB);
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const uint16_t b16 = uint16_t(core::isin16(uint16_t(row + x * kColB)) + 32768);
                    const uint16_t bri16 = uint16_t((uint32_t(b16) * b16) >> 16);
                    const auto bri8 = uint8_t(((uint32_t(bri16) * depth) >> 16) + (255 - depth));
                    // The shadows' lamp is dim: the light spans 20..210, not 0..255.
                    nblend(f.at(x, y), CHSV(hue, sat8, uint8_t(20 + scale8(bri8, 190))), k);
                }
            }
        }

        core::Phase hue_;
        core::Phase twist_;
        int32_t rate_ = 0;
        uint16_t step_ = 0;
        uint16_t stepRound_ = 0;
        int16_t speedSeen_ = -1;
        int16_t scaleSeen_ = -1;

        core::Phase sat_;
        core::Phase depth_;
        core::Phase thetaInc_;
        core::Phase msMul_;
        core::Phase hueInc_;
        core::Phase hueRate_;
        core::Phase prideTurn_;
        uint16_t pseudo_ = 0;
        uint16_t hue16_ = 0;
        uint16_t prideTime_ = 256; // Pride's time scale, Q8
        uint8_t prideCarry_ = 0;
        uint16_t prideSpace_ = 256; // and its spatial scale
    };
}

REGISTER_EFFECT(Rainbow, "Радуга", Light)
