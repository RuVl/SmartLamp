// Burning bush: fire burning outward from the centre in every direction, a
// small sun of flame tongues. "Внутрь" reverses the flow and twists it, so the
// same tongues swirl back into the heart like a vortex.
//
// The «Огонь» noise engine in polar coordinates. The noise is sampled on a
// circle (cos a, sin a) rather than at the angle itself, so there is no seam
// where the angle wraps from 255 to 0; the third noise axis carries the
// outward motion. Idea: FireLamp EffectRadialFire. Own implementation.
//
// On the cylinder the flower stays on the front: centred on the height it
// would turn into «Огонь» running up and down. The angle cannot wrap round
// the lamp, so the noise left and right of the joint is unrelated; the
// flame is faded out over the last two columns before it, and the back
// stays dark even when "Высота" sends the tongues all the way round.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Flash.h"
#include "core/Polar.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    // Flame colours, cold to hot, by metal salt. A copy of the «Огонь» family:
    // effects do not share code but through core/.
    // TODO(helpers): move the fire palette family to core/Palettes.
    constexpr uint8_t kStops = 5;
    constexpr uint8_t kStopAt[kStops] = {0, 50, 110, 175, 255};
    constexpr uint8_t kFlames = 7;
    const uint8_t kFlameRgb[kFlames][kStops][3] CORE_PROGMEM = {
        {{0, 0, 0}, {150, 6, 0}, {255, 70, 0}, {255, 170, 30}, {255, 240, 170}},    // Обычный
        {{0, 0, 0}, {90, 0, 4}, {230, 0, 24}, {255, 50, 60}, {255, 180, 170}},      // Литий
        {{0, 0, 0}, {0, 50, 20}, {0, 170, 70}, {40, 255, 150}, {190, 255, 230}},    // Медь
        {{0, 0, 0}, {40, 0, 70}, {130, 20, 200}, {200, 110, 255}, {245, 210, 255}}, // Калий
        {{0, 0, 0}, {0, 8, 80}, {0, 60, 230}, {60, 160, 255}, {200, 235, 255}},     // Спирт
        {{0, 0, 0}, {60, 0, 60}, {170, 0, 150}, {230, 60, 230}, {255, 190, 255}},   // Рубидий
        {{0, 0, 0}, {60, 0, 0}, {170, 10, 0}, {240, 70, 0}, {255, 160, 40}},        // Магма
    };

    // Within this radius (2.5 px, the hot heart) every pixel samples the
    // noise: there neighbouring pixels differ by a quarter turn, more than an
    // average of neighbours can follow.
    constexpr uint8_t kExactRadius = 40;

    // Extra heat lost per half pixel of |x - 7.5| beyond 5.5 px: 0 on the
    // front, 144 in the two columns at the joint.
    constexpr uint8_t kBackFade = 36;

    struct BurningBush final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(scale, "Масштаб", 1, 100, 40);
        PARAM(height, "Высота", 1, 100, 50);
        PARAM(palette, "Палитра", core::Select{FSTR("Обычный;Литий;Медь;Калий;Спирт;Рубидий;Магма"), 0});
        PARAM(inward, "Внутрь", core::Switch{false});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t& h : heat_) h = 0;
            z_ = uint32_t(random16()) << 8;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (dtMs > 50) dtMs = 50;
            configure();
            const bool in = inward.on();
            // Outward the noise flows from the centre to the edge; inward it
            // runs the other way. Only the increment changes sign, so flipping
            // the switch does not jump the picture.
            const uint32_t step = uint32_t(flowPerMs_) * dtMs;
            flow_ = in ? flow_ + step : flow_ - step;
            z_ += uint32_t(flowPerMs_ / 4) * dtMs;
            spin_ += dtMs;

            const auto t = uint16_t(flow_ >> 8);
            const auto z = uint16_t(z_ >> 8);
            uint16_t k = uint16_t((uint32_t(150) * dtMs) >> 4);
            if (k > 255) k = 255;

            // 3D noise is most of the effect's time. It is sampled on half
            // the pixels, a checkerboard, and each pixel of the other colour
            // takes the mean of its four sampled neighbours: tongues are a
            // few pixels wide, so that loses little, at half the samples.
            const NoiseAt noise{in, uint8_t(spin_ >> 5), ring_, step_, t, z};
            const uint8_t w = f.width(), h = f.height();
            uint8_t nb[MATRIX_WIDTH * MATRIX_HEIGHT];
            for (uint8_t y = 0; y < h; ++y)
                for (uint8_t x = 0; x < w; ++x)
                {
                    const uint8_t r = core::polarRadius(x, y);
                    if (((x ^ y) & 1) == 0 || r < kExactRadius)
                        nb[uint16_t(y) * w + x] = noise(core::polarAngle(x, y), r);
                }
            for (uint8_t y = 0; y < h; ++y)
                for (uint8_t x = uint8_t((y & 1) ^ 1); x < w; x = uint8_t(x + 2))
                {
                    if (core::polarRadius(x, y) < kExactRadius) continue;
                    const uint16_t i = uint16_t(y) * w + x;
                    // Across the joint, x wraps; off the top or bottom, the
                    // sample across reads as the one inside.
                    const uint8_t l = nb[x > 0 ? i - 1 : i + w - 1];
                    const uint8_t rr = nb[x + 1 < w ? i + 1 : i + 1 - w];
                    const uint8_t d = nb[y > 0 ? i - w : i + w];
                    const uint8_t u = nb[y + 1 < h ? i + w : i - w];
                    nb[i] = uint8_t((l + rr + d + u + 2) >> 2);
                }

            for (uint8_t y = 0; y < h; ++y)
            {
                for (uint8_t x = 0; x < w; ++x)
                {
                    const uint8_t r = core::polarRadius(x, y); // 16 per px
                    int16_t n = nb[uint16_t(y) * w + x];
                    n = int16_t((((n - 128) * 3) >> 1) + 128);

                    // The source stays the centre in both modes: a hot heart
                    // that the tongues leave or return to.
                    int16_t target = int16_t(n - ((int16_t(r) * loss_) >> 4));
                    if (r < 40) target = int16_t(target + (40 - r) * 3);
                    const int16_t ax2 = int16_t(2 * x + 1 - w); // 2 * (x - 7.5)
                    const int16_t back = int16_t((ax2 < 0 ? -ax2 : ax2) - 11);
                    if (back > 0) target = int16_t(target - back * kBackFade);
                    if (target < 0) target = 0;
                    if (target > 255) target = 255;

                    uint8_t& cell = heat_[uint16_t(y) * f.width() + x];
                    cell = uint8_t(cell + ((int16_t(target) - cell) * int16_t(k) >> 8));
                    f.at(x, y) = colour(cell);
                }
            }
        }

    private:
        // The flame noise at a polar point.
        struct NoiseAt
        {
            bool in;
            uint8_t spin;
            uint16_t ring;
            uint8_t step;
            uint16_t t, z;

            uint8_t operator()(uint8_t a, uint8_t r) const
            {
                // Inward, the angle twists with the radius and turns: the
                // tongues become spiral arms drawn into the heart.
                if (in) a = uint8_t(a + (r >> 2) + spin);
                // A point on a circle in the noise plane: continuous all
                // the way round, unlike the angle itself.
                const auto u = uint16_t((uint16_t(core::icos8(a)) * ring) >> 8);
                const auto v = uint16_t((uint16_t(core::isin8(a)) * ring) >> 8);
                const auto w = uint16_t(((uint16_t(r) * step) >> 4) + t);
                return inoise8(uint16_t(u + z), uint16_t(v + 7000), w);
            }
        };

        // ColorFromPalette(pal_, heat, 255, LINEARBLEND_NOWRAP), inline: the
        // library call was a third of the frame.
        CRGB colour(uint8_t heat) const
        {
            const uint8_t idx = scale8(heat, 239);
            const uint8_t hi = idx >> 4;
            const uint8_t f2 = uint8_t((idx & 15) << 4);
            const CRGB& a = pal_[hi];
            if (f2 == 0) return a;
            const CRGB& b = pal_[hi + 1];
            const uint8_t f1 = uint8_t(255 - f2);
            return {uint8_t(scale8(a.r, f1) + scale8(b.r, f2)), uint8_t(scale8(a.g, f1) + scale8(b.g, f2)),
                    uint8_t(scale8(a.b, f1) + scale8(b.b, f2))};
        }

        void configure()
        {
            const int16_t s = speed;
            const int16_t c = scale;
            const int16_t h = height;
            const int16_t p = palette;
            if (s == speedSeen_ && c == scaleSeen_ && h == heightSeen_ && p == paletteSeen_) return;
            speedSeen_ = s;
            scaleSeen_ = c;
            heightSeen_ = h;
            paletteSeen_ = p;

            // Radial noise units per pixel; the sampling circle's radius sets
            // how many tongues go round: bigger "Масштаб" = fewer, larger ones.
            step_ = uint8_t(core::expMap(c, 1, 100, 28, 12));
            ring_ = uint16_t(core::expMap(c, 1, 100, 1100, 420));
            // Outward flow in px a second, as noise units x256 per ms.
            const float pxPerS = core::sliderMapF(s, 4.0f, 40.0f);
            flowPerMs_ = uint32_t(pxPerS * float(step_) * 256.0f / 1000.0f + 0.5f);
            // Heat lost per pixel from the source: 100 lets flames reach the
            // corners.
            loss_ = uint8_t(30 - (18 * (h - 1)) / 99);

            const uint8_t which = uint8_t(p) < kFlames ? uint8_t(p) : 0;
            CRGB stop[kStops];
            for (uint8_t i = 0; i < kStops; ++i)
                stop[i] = CRGB(CORE_READ_BYTE(&kFlameRgb[which][i][0]), CORE_READ_BYTE(&kFlameRgb[which][i][1]),
                               CORE_READ_BYTE(&kFlameRgb[which][i][2]));
            for (uint8_t e = 0; e < 16; ++e)
            {
                const auto at = uint8_t(e * 17);
                uint8_t i = 0;
                while (i + 2 < kStops && kStopAt[i + 1] < at) ++i;
                const auto span = uint8_t(kStopAt[i + 1] - kStopAt[i]);
                const auto tt = uint8_t(((at - kStopAt[i]) * 255) / span);
                pal_[e] = blend(stop[i], stop[i + 1], tt);
            }
        }

        uint8_t heat_[MATRIX_WIDTH * MATRIX_HEIGHT] = {};
        CRGBPalette16 pal_;
        uint32_t flow_ = 0;
        uint32_t z_ = 0;
        uint32_t spin_ = 0;
        uint32_t flowPerMs_ = 0;
        uint16_t ring_ = 300;
        int16_t speedSeen_ = -1;
        int16_t scaleSeen_ = -1;
        int16_t heightSeen_ = -1;
        int16_t paletteSeen_ = -1;
        uint8_t step_ = 40;
        uint8_t loss_ = 20;
    };
}

REGISTER_EFFECT(BurningBush, "Огненный цветок", Flame)
