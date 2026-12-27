// Kaleidoscope: a slowly turning mandala of coloured glass. One wedge of
// noise is computed and reflected into eight (or four) - the mirrors of a
// real kaleidoscope - while the picture in the wedge drifts, morphs and
// turns, so the whole mandala keeps reassembling itself.
//
// Idea: Aurora "Electric Mandala" (Stefan Petrick), four-way mirror. The
// eight-way wedge and the glass shading are ours.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Fixed.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kHalf = 8; // the matrix is 2 x kHalf on each side
    static_assert(MATRIX_WIDTH == 2 * kHalf && MATRIX_HEIGHT == 2 * kHalf, "the mirrors are laid out for 16x16");

    struct Kaleidoscope final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 35);
        PARAM(scale, "Масштаб", 1, 100, 60);
        PARAM(sym, "Симметрия", core::Select{FSTR("8;4"), 0});
        PARAM(rot, "Вращение", 1, 100, 55);
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 9}); // Закат: glass, not another rainbow wash

        void render(core::Frame& f, uint16_t dtMs) override
        {
            // Noise units (256 per cell) per ms, x256.
            z_ += uint32_t(float(dtMs) * core::sliderMapF(speed, 0.03f, 0.8f) * 256.0f);
            const auto z = uint16_t(z_ >> 8);
            // -0.2..0.2 turns a second; 50 = the picture in the wedge holds
            // still and only morphs.
            const uint16_t theta = turn_.advance(dtMs, (int32_t(rot) - 50) * 4);
            // The view also slides across the noise, slower than it morphs,
            // so new shapes keep entering the wedge. Noise repeats every
            // 65536 units; a power-of-two shift of the 32-bit clock wraps on
            // a multiple of that, so these never jump.
            const auto ox = uint16_t(z_ >> 10);
            const auto oy = uint16_t(z_ >> 11);
            const auto hue = uint8_t(hue_.advance(dtMs, 20) >> 8);
            // Noise units per pixel: pieces of glass several LEDs across.
            const auto sc = int32_t(12 + (int32_t(scale) - 1) * 36 / 99);
            const int32_t c = core::sinFull(uint16_t(theta + 16384));
            const int32_t s = core::sinFull(theta);
            const core::PaletteRef p = core::palette(uint8_t(palette));
            // Temporal smoothing: noise steps are tiny, but one LED changing
            // colour at the mirror seams of eight copies at once is noticed.
            const uint8_t keep = dtMs >= 48 ? 0 : uint8_t(255 - dtMs * 5);
            const bool eight = uint8_t(sym) == 0;

            for (uint8_t i = 0; i < kHalf; ++i)
                for (uint8_t j = 0; j < kHalf; ++j)
                {
                    if (eight && j > i) continue; // the other half of the wedge is a mirror
                    // Cell centre relative to the matrix centre, Q8, turned.
                    const int32_t px = core::q8(i) + 128;
                    const int32_t py = core::q8(j) + 128;
                    const int32_t rx = (px * c - py * s) >> 15;
                    const int32_t ry = (px * s + py * c) >> 15;
                    const auto u = uint16_t(((rx * sc) >> 8) + ox);
                    const auto v = uint16_t(((ry * sc) >> 8) + oy);

                    // Colour from one noise field, light from another: the
                    // dark lanes between the bright pieces are what make it
                    // read as cut glass rather than a smooth gradient.
                    const uint8_t idx = inoise8(u, v, z);
                    const uint8_t lum = inoise8(uint16_t(u + 20000), uint16_t(v - 9000), uint16_t(z + 30000));
                    const uint8_t over = qsub8(lum, 80);
                    const uint8_t lit = over > 63 ? 255 : uint8_t(over * 4); // dark below 80, full by 144
                    // A colour step per ring of cells adds the concentric
                    // banding of a mandala to the free-form noise.
                    auto at = uint8_t(idx + (i + j) * 4 + hue);
                    // A linear palette (fire: black to white) must not wrap
                    // its ends together: fold the index back instead.
                    if (!p.cyclic) at = uint8_t(at < 128 ? at * 2 : (255 - at) * 2);
                    const CRGB col = p(at, lit);

                    put(f, uint8_t(kHalf - 1 - i), uint8_t(kHalf - 1 - j), col, keep);
                    put(f, uint8_t(kHalf + i), uint8_t(kHalf - 1 - j), col, keep);
                    put(f, uint8_t(kHalf - 1 - i), uint8_t(kHalf + j), col, keep);
                    put(f, uint8_t(kHalf + i), uint8_t(kHalf + j), col, keep);
                    if (eight && i != j)
                    {
                        put(f, uint8_t(kHalf - 1 - j), uint8_t(kHalf - 1 - i), col, keep);
                        put(f, uint8_t(kHalf + j), uint8_t(kHalf - 1 - i), col, keep);
                        put(f, uint8_t(kHalf - 1 - j), uint8_t(kHalf + i), col, keep);
                        put(f, uint8_t(kHalf + j), uint8_t(kHalf + i), col, keep);
                    }
                }
        }

    private:
        static void put(core::Frame& f, uint8_t x, uint8_t y, CRGB c, uint8_t keep)
        {
            CRGB& px = f.at(x, y);
            px = blend(c, px, keep);
        }

        uint32_t z_ = 0; // noise units x256
        core::Phase turn_;
        core::Phase hue_;
    };
}

REGISTER_EFFECT(Kaleidoscope, "Калейдоскоп", Patterns)
