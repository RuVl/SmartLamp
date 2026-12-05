// Burning bush: fire burning outward from the centre in every direction, a
// small sun of flame tongues. "Внутрь" turns it into a vortex of flame
// collapsing into the centre.
//
// The «Огонь» noise engine in polar coordinates. The noise is sampled on a
// circle (cos a, sin a) rather than at the angle itself, so there is no seam
// where the angle wraps from 255 to 0; the third noise axis carries the
// outward motion. Idea: FireLamp EffectRadialFire. Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Flash.h"
#include "core/Polar.h"
#include "core/Registry.h"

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
            flow_ += uint32_t(flowPerMs_) * dtMs;
            z_ += uint32_t(flowPerMs_ / 4) * dtMs;
            spin_ += dtMs;

            const bool in = inward.on();
            // Outward the noise flows from the centre to the edge; inward it
            // runs the other way, and the heat sits at the rim instead.
            const auto flow = uint16_t(flow_ >> 8);
            const auto t = uint16_t(in ? flow : uint16_t(0 - flow));
            const auto z = uint16_t(z_ >> 8);
            uint16_t k = uint16_t((uint32_t(150) * dtMs) >> 4);
            if (k > 255) k = 255;

            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const uint8_t r = core::polarRadius(x, y); // 16 per px
                    uint8_t a = core::polarAngle(x, y);
                    // Inward, the angle twists with the radius: a vortex.
                    if (in) a = uint8_t(a + (r >> 3) + uint8_t(spin_ >> 6));
                    // A point on a circle in the noise plane: continuous all
                    // the way round, unlike the angle itself.
                    const auto u = uint16_t((uint16_t(cos8(a)) * ring_) >> 8);
                    const auto v = uint16_t((uint16_t(sin8(a)) * ring_) >> 8);
                    const auto w = uint16_t(((uint16_t(r) * step_) >> 4) + t);
                    int16_t n = int16_t(inoise8(uint16_t(u + z), uint16_t(v + 7000), w));
                    n = int16_t(((n - 128) * 3) / 2 + 128);

                    // Distance from the fire's source: the centre, or the
                    // corners (170 is a corner's radius), so inward flames
                    // lick in from the edges rather than filling a ring.
                    const uint8_t d = in ? uint8_t(r < 170 ? 170 - r : 0) : r;
                    int16_t target = int16_t(n - ((int16_t(d) * loss_) >> 4));
                    // A solid white-hot heart under the tongues.
                    if (!in && d < 40) target = int16_t(target + (40 - d) * 3);
                    if (target < 0) target = 0;
                    if (target > 255) target = 255;

                    uint8_t& cell = heat_[uint16_t(y) * f.width() + x];
                    cell = uint8_t(cell + ((int16_t(target) - cell) * int16_t(k) >> 8));
                    f.at(x, y) = ColorFromPalette(pal_, cell, 255, LINEARBLEND_NOWRAP);
                }
        }

    private:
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

REGISTER_EFFECT(BurningBush, "Неопалимая купина", Nature)
