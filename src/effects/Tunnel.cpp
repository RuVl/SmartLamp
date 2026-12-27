// Tunnel: flying up an endless tube. Rings rush down out of the dark far
// end at the top of the lamp, the walls turn, the far end snakes about.
//
// The classic demo tunnel maps a pixel's angle round the vanishing point to
// the texture's u and 1/distance - depth - to its v. The lamp is a tube
// itself, so here the tunnel is the lamp: u is the way round it (a column)
// and the distance runs up its height to a vanishing point just above the
// top row. Drawn about the middle of a flat square, the tunnel was cut at
// the joint and only half of its mouth ever faced anyone. Every row has one
// depth, so it is a division a row, not an angle and a hypot a pixel.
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
    // depth = kDepth / distance(Q8): kRingsPx rings at a pixel from the
    // vanishing point, a ring about 3 px deep halfway down the lamp.
    constexpr uint32_t kRingsPx = 20;
    constexpr uint32_t kDepth = kRingsPx * kRing * 256;
    // The vanishing point sits this far above the top row (Q8) ...
    constexpr core::Q8 kFar = core::q8(2);
    // Nearer than kFogDark to it the rings are packed tighter than a pixel
    // and only alias, so the fog is total there; it has lifted at kFogClear.
    constexpr core::Q8 kFogDark = core::q8(3);
    constexpr core::Q8 kFogClear = core::q8(10);
    // Once round the lamp in u, per column.
    constexpr uint16_t kColumnU = 65536 / MATRIX_WIDTH;

    struct Tunnel final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(rot, "Вращение", 1, 100, 60);
        PARAM(bend, "Изгиб", 1, 100, 30);
        PARAM(tex, "Текстура", core::Select{FSTR("Полосы;Шахматка;Кирпичи"), 1});
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});
        // Steer the flight: the far end swings the way the stick points, and
        // drifts back when it is let go.
        PARAM(steer, "Руль", core::Joystick{core::Joystick::Spring});

        void render(core::Frame& f, uint16_t dtMs) override
        {
            // 0.15..3.5 rings a second: near the bottom a ring is 6 px deep, and
            // faster than this it jumps a pixel a frame there.
            const float rings = core::sliderMapF(speed, 0.15f, 3.5f);
            // Rings a second -> v units (x256) per ms.
            fwd_ += uint32_t(float(dtMs) * rings * float(kRing) * 0.256f);
            // -0.6..0.6 turns a second, 50 = still.
            spin_.advance(dtMs, (int32_t(rot) - 50) * 12);
            // The tube snakes faster when flying faster.
            const auto snake = int32_t(60 + rings * 25);
            const uint16_t bx = bendX_.advance(dtMs, snake);
            const uint16_t by = bendY_.advance(dtMs, snake * 13 / 8);

            // The stick swings the far end up to 3 columns round and 2 px up
            // or down, eased over a quarter second each way so a released
            // spring does not snap.
            const uint16_t ease = dtMs >= 250 ? 256 : uint16_t(dtMs * 256 / 250);
            steerX_ += ((int32_t(steer.x()) * core::q8(3) / 100 - steerX_) * ease) >> 8;
            steerY_ += ((int32_t(steer.y()) * core::q8(2) / 100 - steerY_) * ease) >> 8;
            // Snaking. A tube bending away is a tilted ring, and a tilted
            // ring round a cylinder is one wave round the lamp: the far rings
            // rise on one side and dip on the other, up to 2.5 px, and the
            // side they lean to goes round. The far end also turns up to 3
            // columns round and comes up to 2 px nearer or further.
            const int32_t b = int32_t(bend) - 1;
            const core::Q8 side = core::q8Sin(bx, b * core::q8(3) / 99) + steerX_;
            core::Q8 far = kFar + core::q8Sin(by, b * core::q8(2) / 99) + steerY_;
            if (far < core::q8(1)) far = core::q8(1);
            const core::Q8 lean = b * core::q8(2.5) / 99;
            int16_t tilt[MATRIX_WIDTH];
            for (uint8_t x = 0; x < f.width() && x < MATRIX_WIDTH; ++x)
                tilt[x] = int16_t(core::q8Cos(uint16_t(x * kColumnU - bx), lean));

            const auto v0 = uint16_t(fwd_ >> 8);
            const uint16_t u0 = spin_.get();
            const auto hue = uint8_t(hue_.advance(dtMs, 30) >> 8);
            const core::PaletteRef p = core::palette(uint8_t(palette));
            const auto t = uint8_t(tex);
            const uint8_t top = uint8_t(f.height() - 1);

            for (uint8_t y = 0; y < f.height(); ++y)
            {
                // Distance from the vanishing point, up the lamp.
                const auto down = int32_t(core::q8(top - y) + far);
                // The far end swings sideways, the near end stays: the shift
                // falls off as 1/distance, like the depth. Columns, Q8 ->
                // u units: x kColumnU / 256.
                const int32_t shift = side * int32_t(kFar) / down;
                const auto uRow = uint16_t(u0 - shift * int32_t(kColumnU) / 256);
                for (uint8_t x = 0; x < f.width() && x < MATRIX_WIDTH; ++x)
                {
                    // The lean grows from nothing at the bottom row to all
                    // of it at the top.
                    int32_t d = down + tilt[x] * y / top;
                    if (d < core::q8(0.75)) d = core::q8(0.75);
                    const auto v = uint16_t(kDepth / uint32_t(d) + v0);
                    // Once round the lamp is one turn of u, and the textures
                    // repeat a whole number of times round it.
                    const auto u = uint16_t(uRow + x * kColumnU);
                    CRGB c = shade(t, p, u, v, hue);
                    // The far end is dark: that is what makes it read as a
                    // hole rather than a pattern. The fog lifts steadily all
                    // the way down, so every ring gets brighter as it comes
                    // closer; squared, so the top rows are a hole and not
                    // just dimmer rings. 73/512 = 255/1792 (the fog's depth).
                    static_assert(kFogClear - kFogDark == 1792, "the fog factor is 255 / (kFogClear - kFogDark)");
                    if (d < kFogClear)
                    {
                        const auto lift = uint8_t(d <= kFogDark ? 0 : ((d - kFogDark) * 73) >> 9);
                        c.nscale8_video(scale8(lift, lift));
                    }
                    f.at(x, y) = c;
                }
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
                    // the step never shows), crossed by four faint rails along
                    // the walls - they are what shows the spin.
                    const uint8_t hoop = core::wave8(uint16_t(v * (65536 / kRing) + 49152));
                    const uint8_t rail = core::wave8(uint16_t(u * 4));
                    const uint8_t bri = scale8(scale8(hoop, hoop), uint8_t(90 + scale8(rail, 165)));
                    return p(uint8_t((v / kRing) * 48 + hue), bri); // x48: closes over v's 16 rings
                }
                case kBricks:
                {
                    // A brick-lined shaft: four bricks around, a course every
                    // two rings, alternate courses shifted half a brick.
                    // Mortar fades in over a quarter of a brick, so the edges
                    // slide through pixels softly instead of flickering.
                    const uint16_t course = v >> 13;
                    const uint16_t fv = v & 8191;
                    const uint32_t cu = uint32_t(u) * 4 + (uint32_t(course & 1) << 15);
                    const auto brick = uint8_t((cu >> 16) & 3); // the half-brick offset must not make a fifth
                    const auto fu = uint16_t(cu);
                    const uint16_t ev = fv < 4096 ? fv : uint16_t(8192 - fv);
                    const uint16_t eu = fu < 32768 ? fu : uint16_t(65535 - fu);
                    const uint8_t bv = ev >= 2040 ? 255 : uint8_t(ev >> 3);
                    const uint8_t bu = eu >= 16320 ? 255 : uint8_t(eu >> 6);
                    // Every brick a slightly different shade of one colour.
                    const auto shade8 = uint8_t(((course * 5 + brick * 3) & 7) * 4 + course * 32);
                    const uint8_t m = bv < bu ? bv : bu;
                    return p(uint8_t(hue + shade8), scale8(m, m));
                }
                default:
                {
                    // A soft checkerboard: the product of two sines changes
                    // sign at the tile edges, so the tiles blend across a
                    // pixel instead of flickering as they slide through it.
                    const int32_t su = core::sinFull(uint16_t(u * 2));         // 4 tiles around
                    const int32_t sv = core::sinFull(uint16_t(v * 8));         // ring tiles
                    const int32_t prod = (su * sv) >> 15;                      // -32767..32767
                    const int32_t m = 128 + (prod >> 5);
                    const auto mix = uint8_t(m < 0 ? 0 : (m > 255 ? 255 : m));
                    // Light and dark tiles of one colour: contrast in
                    // brightness reads as depth, two hues read as a pattern.
                    // The colour itself drifts slowly along the tube.
                    const auto idx = uint8_t((v >> 8) + hue); // a whole turn of the palette over v, no seam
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

REGISTER_EFFECT(Tunnel, "Тоннель", Geometry)
