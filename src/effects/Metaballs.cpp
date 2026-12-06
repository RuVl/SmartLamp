// Metaballs: a few balls wander round the lamp, and the field they make
// together is painted in bands of the palette - contour lines of the field -
// bright where it is strong and dim where it fades out. Two balls that come
// close swell towards each other and fuse into one lump, then tear apart.
// Each ball's heart is marked with a white dot, as in the original.
//
// Idea: SottNick's «Метаболз» (Stefan Petrick's metaballs, mod by PalPalych).
// Own implementation: a smooth polynomial kernel instead of 1/distance, so
// there is no division per pixel, and the balls really merge.
//
// The lamp is a cylinder: the balls go round it through the joint, and their
// distances across the lamp go the short way (core::dxWrapQ8), so a ball
// straddling the joint is whole on both sides.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Fixed.h"
#include "core/Flash.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMaxBalls = 5;
    constexpr uint8_t kW = MATRIX_WIDTH;
    constexpr uint8_t kH = MATRIX_HEIGHT;
    // Field strength (65536 = one ball's centre) where a ball's body ends:
    // inside it is at full brightness, outside it dims into the background.
    constexpr uint32_t kBody = 20000;
    constexpr uint8_t kGround = 40; // background brightness, far from every ball
    constexpr core::Q8 kSway = core::q8(1.5);
    constexpr core::Q8 kLowest = core::q8(1.5);
    constexpr core::Q8 kHighest = core::q8(kH - 2.5);

    // Each ball's own pace round the lamp and up and down, mHz at pace 1,
    // signed: no two alike, so they meet, pass and merge in ever new ways.
    const int8_t kRound[kMaxBalls] CORE_PROGMEM = {23, -31, 17, -13, 37};
    const int8_t kBob[kMaxBalls] CORE_PROGMEM = {41, 29, 53, 35, 47};

    struct Metaballs final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(scale, "Масштаб", 1, 100, 50);
        PARAM(count, "Шары", 2, kMaxBalls, 3);
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t i = 0; i < kMaxBalls; ++i)
            {
                round_[i].set(uint16_t(i * 13107 + 6000 + random16(4000)));
                bob_[i].set(random16());
            }
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (speed != speedSeen_)
            {
                speedSeen_ = speed;
                pace_ = uint16_t(core::sliderMapF(speedSeen_, 0.1f, 2.0f) * 256.0f);
            }
            if (scale != scaleSeen_)
            {
                scaleSeen_ = scale;
                // Reach of a ball's field: from a tight ball to one that
                // fills half the lamp.
                const auto reach = uint32_t(core::sliderMapF(scaleSeen_, 3.5f, 9.0f) * 16.0f); // px x 16
                r2_ = (reach * reach); // px^2 x 256, the units of d2 below
                inv_ = (uint32_t(1) << 24) / r2_;
            }
            const auto t = uint16_t((uint32_t(dtMs) * pace_) >> 8);
            const auto hue = uint8_t(hue_.advance(t, 60) >> 8);
            const uint8_t n = uint8_t(count);

            core::Q8 bx[kMaxBalls];
            core::Q8 by[kMaxBalls];
            for (uint8_t i = 0; i < n; ++i)
            {
                const int32_t rr = int8_t(CORE_READ_BYTE(&kRound[i])) * 10;
                const int32_t rb = int32_t(CORE_READ_BYTE(&kBob[i])) * 10;
                // Round the lamp, one phase cycle = all 16 columns, with a
                // sway on top so the paths are not plain helices.
                const uint16_t b = bob_[i].advance(t, rb);
                bx[i] = core::wrapQ8(core::Q8(round_[i].advance(t, rr) >> 4) + core::q8Sin(uint16_t(b * 2 + i * 9000), kSway));
                by[i] = core::oscQ8(b, kLowest, kHighest);
            }

            const core::PaletteRef p = core::palette(uint8_t(palette));
            for (uint8_t x = 0; x < kW; ++x)
            {
                // A ball's distance across the lamp is the same down the whole
                // column: the short way round, once per column.
                int32_t dx2[kMaxBalls];
                for (uint8_t i = 0; i < n; ++i)
                {
                    const int32_t dx = core::dxWrapQ8(core::q8(int(x)) - bx[i]) >> 4; // px x 16
                    dx2[i] = dx * dx;
                }
                for (uint8_t y = 0; y < kH; ++y)
                {
                    uint32_t field = 0;
                    for (uint8_t i = 0; i < n; ++i)
                    {
                        const int32_t dy = (core::q8(int(y)) - by[i]) >> 4;
                        const auto d2 = uint32_t(dx2[i] + dy * dy);
                        if (d2 >= r2_) continue;
                        // (1 - d^2/R^2)^2: smooth, zero at the reach, and
                        // only multiplications per pixel.
                        const uint32_t s = ((r2_ - d2) * inv_) >> 16; // 0..256
                        field += s * s;
                    }
                    // Bands of the palette along the field's contours, half a
                    // round from a ball's edge to its heart: more, and the
                    // colour changes every pixel.
                    const auto idx = uint8_t(hue + (field >> 9));
                    const uint8_t bri = field >= kBody ? 255 : uint8_t(kGround + (field * (255 - kGround)) / kBody);
                    f.at(x, y) = p(idx, bri);
                }
            }
            for (uint8_t i = 0; i < n; ++i) core::pointWu(f, bx[i], by[i], CRGB(255, 255, 255), core::Blend::Max);
        }

    private:
        core::Phase round_[kMaxBalls];
        core::Phase bob_[kMaxBalls];
        core::Phase hue_;
        uint32_t r2_ = 1;
        uint32_t inv_ = 1;
        int16_t speedSeen_ = -1;
        int16_t scaleSeen_ = -1;
        uint16_t pace_ = 256;
    };
}

REGISTER_EFFECT(Metaballs, "Метаболз", Patterns)
