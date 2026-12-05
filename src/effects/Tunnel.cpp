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
        kChecker,
        kRings,
        kSpiral,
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
        PARAM(bend, "Изгиб", 1, 100, 50);
        PARAM(tex, "Текстура", core::Select{FSTR("Шахматка;Полосы;Спираль"), 0});
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});

        // Retrofit hook for a joystick (B9): an extra offset of the vanishing
        // point, -100..100 each way, added to the automatic snaking.
        void steer(int8_t x, int8_t y)
        {
            steerX_ = x;
            steerY_ = y;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const float rings = core::sliderMapF(speed, 0.3f, 5.0f);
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
            const core::Q8 cx = core::q8(7.5) + core::q8Sin(bx, amp) + steerX_ * core::q8(5) / 100;
            const core::Q8 cy = core::q8(7.5) + core::q8Sin(by, amp) + steerY_ * core::q8(5) / 100;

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
                    if (d < kFogClear) c.nscale8_video(uint8_t(d * 255 / kFogClear));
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
                case kSpiral:
                {
                    // Three arms: an integer number of turns of the angle
                    // per wrap, so there is no seam where it wraps.
                    const auto s = uint16_t(u * 3 + v * 4);
                    const uint8_t arm = core::wave8(s);
                    return p(uint8_t((v >> 8) + hue), scale8(arm, arm));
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
                    return blend(p(uint8_t(idx + 128), 48), p(idx), mix);
                }
            }
        }

        uint32_t fwd_ = 0; // v units x256
        core::Phase spin_;
        core::Phase bendX_;
        core::Phase bendY_;
        core::Phase hue_;
        int8_t steerX_ = 0;
        int8_t steerY_ = 0;
    };
}

REGISTER_EFFECT(Tunnel, "Тоннель", Patterns)
