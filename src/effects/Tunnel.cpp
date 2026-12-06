// Tunnel: flying down an endless tube. Rings rush out of the vanishing
// point, the walls turn, the far end snakes about and is lost in the dark.
//
// The classic demo tunnel: every pixel's angle around the vanishing point is
// the texture's u, and 1/distance - depth - is its v. Moving v is flying
// forward, moving u is spinning. The vanishing point moves, so angle and
// distance are computed per pixel (angle16 + hypot32, a few hundred cycles
// each) instead of read from the fixed polar table.
//
// Own implementation (after the lodev.org tunnel tutorial).

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Fixed.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    enum Texture : uint8_t
    {
        kRings,
        kChecker,
        kBricks,
    };

    // Texture v units per ring: 16 rings per wrap of a uint16_t.
    constexpr uint32_t kRing = 4096;
    // depth = kDepth / distance(Q8). Chosen so a ring near the edge of the
    // matrix (6 px out) is about 2.5 px deep.
    constexpr uint32_t kDepth = uint32_t(1) << 24;
    // Distance (Q8) at which the fog has fully lifted.
    constexpr uint32_t kFogClear = core::q8(7.5);

    struct Tunnel final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(rot, "Вращение", 1, 100, 60);
        PARAM(bend, "Изгиб", 1, 100, 30);
        PARAM(tex, "Текстура", core::Select{FSTR("Полосы;Шахматка;Кирпичи"), 0});
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});
        // Steer the flight: the far end swings the way the stick points, and
        // drifts back to the middle when it is let go.
        PARAM(steer, "Руль", core::Joystick{core::Joystick::Spring});

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const float rings = core::sliderMapF(speed, 0.15f, 5.0f);
            // Rings a second -> v units (x256) per ms.
            fwd_ += uint32_t(float(dtMs) * rings * float(kRing) * 0.256f);
            // -0.6..0.6 turns a second, 50 = still.
            spin_.advance(dtMs, (int32_t(rot) - 50) * 12);
            // The tube snakes faster when flying faster.
            const auto snake = int32_t(60 + rings * 25);
            const uint16_t bx = bendX_.advance(dtMs, snake);
            const uint16_t by = bendY_.advance(dtMs, snake * 13 / 8);

            // 0..5 px off centre at the extremes of the snaking.
            const core::Q8 amp = (int32_t(bend) - 1) * core::q8(5) / 99;
            // The stick moves the vanishing point up to 5 px, eased over a
            // quarter second each way so a released spring does not snap.
            const uint16_t ease = dtMs >= 250 ? 256 : uint16_t(dtMs * 256 / 250);
            steerX_ += ((int32_t(steer.x()) * core::q8(5) / 100 - steerX_) * ease) >> 8;
            steerY_ += ((int32_t(steer.y()) * core::q8(5) / 100 - steerY_) * ease) >> 8;
            const core::Q8 cx = core::q8(7.5) + core::q8Sin(bx, amp) + steerX_;
            const core::Q8 cy = core::q8(7.5) + core::q8Sin(by, amp) + steerY_;

            const auto v0 = uint16_t(fwd_ >> 8);
            const uint16_t u0 = spin_.get();
            const auto hue = uint8_t(hue_.advance(dtMs, 30) >> 8);
            const core::PaletteRef p = core::palette(uint8_t(palette));
            const auto t = uint8_t(tex);

            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const core::Q8 dx = core::q8(x) - cx;
                    const core::Q8 dy = core::q8(y) - cy;
                    uint32_t d = core::hypot32(dx, dy);
                    if (d < 16) d = 16;
                    const auto u = uint16_t(core::angle16(dx, dy) + u0);
                    const auto v = uint16_t(kDepth / d + v0);

                    CRGB c = shade(t, p, u, v, hue);
                    // The far end is dark: that is what makes it read as a
                    // hole rather than a pattern. The fog lifts steadily all
                    // the way to the walls, so every ring gets brighter as
                    // it comes closer.
                    // 34/256 = 255/1920 (kFogClear): a multiply, not a
                    // division, on a core without a divider.
                    static_assert(kFogClear == 1920, "the fog factor is 255 / kFogClear");
                    if (d < kFogClear) c.nscale8_video(uint8_t((d * 34) >> 8));
                    f.at(x, y) = c;
                }
        }

    private:
        [[nodiscard]] static CRGB shade(uint8_t t, const core::PaletteRef& p, uint16_t u, uint16_t v, uint8_t hue)
        {
            switch (t)
            {
                case kRings:
                {
                    // Hoops of different colours flying past, dark between
                    // them (the colour changes where the hoop is darkest, so
                    // the step never shows), crossed by six faint rails along
                    // the walls - they are what shows the spin.
                    const uint8_t hoop = core::wave8(uint16_t(v * (65536 / kRing) + 49152));
                    const uint8_t rail = core::wave8(uint16_t(u * 6));
                    const uint8_t bri = scale8(scale8(hoop, hoop), uint8_t(160 + scale8(rail, 95)));
                    return p(uint8_t((v / kRing) * 40 + hue), bri);
                }
                case kBricks:
                {
                    // A brick-lined shaft: six bricks around, a course every
                    // two rings, alternate courses shifted half a brick.
                    // Mortar fades in over a quarter of a brick, so the edges
                    // slide through pixels softly instead of flickering.
                    const uint16_t course = v >> 13;
                    const uint16_t fv = v & 8191;
                    const uint32_t cu = uint32_t(u) * 6 + (uint32_t(course & 1) << 15);
                    const auto brick = uint8_t(cu >> 16);
                    const auto fu = uint16_t(cu);
                    const uint16_t ev = fv < 4096 ? fv : uint16_t(8192 - fv);
                    const uint16_t eu = fu < 32768 ? fu : uint16_t(65535 - fu);
                    const uint8_t bv = ev >= 2040 ? 255 : uint8_t(ev >> 3);
                    const uint8_t bu = eu >= 16320 ? 255 : uint8_t(eu >> 6);
                    // Every brick a slightly different shade of one colour.
                    const auto shade8 = uint8_t(((course * 5 + brick * 3) & 7) * 4 + course * 8);
                    const uint8_t m = bv < bu ? bv : bu;
                    return p(uint8_t(hue + shade8), scale8(m, m));
                }
                default:
                {
                    // A soft checkerboard: the product of two sines changes
                    // sign at the tile edges, so the tiles blend across a
                    // pixel instead of flickering as they slide through it.
                    const int32_t su = core::sinFull(uint16_t(u * 4));         // 8 tiles around
                    const int32_t sv = core::sinFull(uint16_t(v * 8));         // ring tiles
                    const int32_t prod = (su * sv) >> 15;                      // -32767..32767
                    const int32_t m = 128 + (prod >> 5);
                    const auto mix = uint8_t(m < 0 ? 0 : (m > 255 ? 255 : m));
                    // Light and dark tiles of one colour: contrast in
                    // brightness reads as depth, two hues read as a pattern.
                    // The colour itself drifts slowly along the tube.
                    const auto idx = uint8_t((v >> 9) + hue);
                    return p(idx, uint8_t(48 + scale8(mix, 207)));
                }
            }
        }

        uint32_t fwd_ = 0; // v units x256
        core::Phase spin_;
        core::Phase bendX_;
        core::Phase bendY_;
        core::Phase hue_;
        core::Q8 steerX_ = 0; // eased joystick offset of the vanishing point
        core::Q8 steerY_ = 0;
    };
}

REGISTER_EFFECT(Tunnel, "Тоннель", Patterns)
