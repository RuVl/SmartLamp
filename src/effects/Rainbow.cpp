// A rainbow over the matrix: straight bands, rings, a winding spiral, or
// Pride - soft rainbow waves with breathing brightness.
//
// Pride mode: port of FastLED examples/Pride2015 (c) 2015 Mark Kriegsman. MIT.
// Its beatsin88 calls read millis(); here each is a Phase on the effect's own
// clock, and the strip becomes the matrix's diagonals.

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
              core::Select{FSTR("Вертикально;Горизонтально;По диагонали;Кольца;Закрутка;Прайд"), 0});

        void render(core::Frame& f, uint16_t dtMs) override
        {
            configure();
            const int mode = int(dir);
            if (mode == Pride)
            {
                pride(f, dtMs);
                return;
            }

            const uint16_t base = hue_.advance(dtMs, rate_);
            // The spiral winds one way, unwinds through a pinwheel and winds
            // the other way, once in ~40 s at the default speed.
            const int32_t wind = mode == Swirl ? core::sinFull(twist_.advance(dtMs, rate_ / 3 + 5)) : 0;
            const int32_t step = step_; // hue per pixel, 1/256 units

            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    int32_t h = 0;
                    switch (mode)
                    {
                    case Horizontal: h = x * step; break;
                    case Diagonal: h = (x + y) * step; break;
                    case Rings: // centre to edge is half the width: twice the step for the same colours
                        h = core::polarRadius(x, y) * step / (core::kPolarRadiusPerPixel / 2);
                        break;
                    case Swirl:
                        h = (int32_t(core::polarAngle(x, y)) << 8) +
                            ((core::polarRadius(x, y) * step / core::kPolarRadiusPerPixel) * (wind >> 4) >> 11);
                        break;
                    default: h = y * step; break;
                    }
                    f.at(x, y) = CHSV(uint8_t((base + h) >> 8), 255, 255);
                }
        }

    private:
        enum Mode : int { Vertical, Horizontal, Diagonal, Rings, Swirl, Pride };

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

            constexpr uint8_t kDiagonals = MATRIX_WIDTH + MATRIX_HEIGHT - 1;
            CRGB colours[kDiagonals];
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
            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                    nblend(f.at(x, y), colours[x + y], k);
        }

        core::Phase hue_;
        core::Phase twist_;
        int32_t rate_ = 0;
        uint16_t step_ = 0;
        int16_t speedSeen_ = -1;
        int16_t scaleSeen_ = -1;

        core::Phase sat_;
        core::Phase depth_;
        core::Phase thetaInc_;
        core::Phase msMul_;
        core::Phase hueInc_;
        core::Phase hueRate_;
        uint16_t pseudo_ = 0;
        uint16_t hue16_ = 0;
        uint16_t prideTime_ = 256; // Pride's time scale, Q8
        uint8_t prideCarry_ = 0;
        uint16_t prideSpace_ = 256; // and its spatial scale
    };
}

REGISTER_EFFECT(Rainbow, "Радуга", Light)
