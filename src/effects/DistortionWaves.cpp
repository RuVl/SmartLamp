// Distortion waves: three colour fields - red, green, blue - each rippling
// out of its own wandering centre and bent by a slow cosine distortion, so
// where they overlap the colours mix like an oil film. Two more takes on the
// same "sum of waves" idea: Синусоид (rings from three wandering centres,
// one per channel, moiré where they cross) and Плазма (the demoscene
// sum-of-sines through a palette).
//
// Idea: WLED "Distortion Waves" (ldirko), Stefan Petrick's Sinusoid, the
// demoscene plasma. Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Fixed.h"
#include "core/Flash.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    enum Mode : uint8_t
    {
        kWaves,
        kSinusoid,
        kPlasma,
    };

    // Phase indices. Every moving quantity has its own accumulator, so the
    // speed slider only changes how fast each one goes from now on, and no
    // ratio between them ever wraps into a jump.
    enum : uint8_t
    {
        kA,  // the distortion clock (and ring travel)
        kA2, // the same at 1/2
        kA3, // and 1/3
        kC0, // six centre coordinates: x/y for red, green, blue
        kC1,
        kC2,
        kC3,
        kC4,
        kC5,
        kHue,
        kPhases,
    };

    // Base rates in millihertz at speed factor 1. The centres use pairwise
    // unrelated rates so the three of them never fall into step.
    // In flash: a const array indexed at run time would sit in DRAM.
    alignas(4) const uint8_t kRate[kPhases] CORE_PROGMEM = {120, 60, 40, 93, 71, 131, 167, 67, 113, 9};

    struct DistortionWaves final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(scale, "Масштаб", 1, 100, 30);
        PARAM(mode, "Вариант", core::Select{FSTR("Волны;Синусоид;Плазма"), 0});
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});

        void begin(core::Frame&) override
        {
            // Start the centres apart; all at phase 0 would stack them.
            for (uint8_t i = 0; i < kPhases; ++i) ph_[i].set(uint16_t(i * 7919));
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const float k = core::sliderMapF(speed, 0.25f, 4.0f);
            for (uint8_t i = 0; i < kPhases; ++i) ph_[i].advance(dtMs, int32_t(float(CORE_READ_BYTE(&kRate[i])) * k));

            switch (uint8_t(mode))
            {
                case kSinusoid: sinusoid(f); break;
                case kPlasma: plasma(f); break;
                default: waves(f); break;
            }
        }

    private:
        // A centre coordinate wandering over the matrix, in Q8 pixels.
        [[nodiscard]] core::Q8 centre(uint8_t i, uint8_t extent) const
        {
            return core::oscQ8(ph_[i].get(), core::q8(-1), core::q8(int(extent)));
        }

        void waves(core::Frame& f) const
        {
            // Ring density: squared distance turns into phase, so rings crowd
            // together outwards - the "zone plate" that makes this effect.
            // s is Q4 pixels-per-pixel, 0.75..10.
            const auto s = int32_t(core::sliderMapF(scale, 12.0f, 160.0f));
            const auto a = uint8_t(ph_[kA].get() >> 8);
            const auto a2 = uint8_t(ph_[kA2].get() >> 8);
            const auto a3 = uint8_t(ph_[kA3].get() >> 8);

            int32_t cx[3];
            int32_t cy[3];
            for (uint8_t c = 0; c < 3; ++c)
            {
                // Q8 pixels -> the same Q4-scaled space as the pixel offsets.
                cx[c] = (centre(uint8_t(kC0 + 2 * c), f.width()) * s) >> 8;
                cy[c] = (centre(uint8_t(kC1 + 2 * c), f.height()) * s) >> 8;
            }

            for (uint8_t y = 0; y < f.height(); ++y)
            {
                const int32_t yo = int32_t(y) * s;
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const int32_t xo = int32_t(x) * s;
                    const auto x8 = uint8_t(x * 8);
                    const auto y8 = uint8_t(y * 8);
                    // Each channel's own slowly folding distortion field; the
                    // signs and offsets differ so the three never coincide.
                    const uint8_t dist[3] = {
                        uint8_t(cos8(uint8_t(cos8(uint8_t(x8 + a)) + cos8(uint8_t(y8 - a2)) + a3)) >> 1),
                        uint8_t(cos8(uint8_t(cos8(uint8_t(x8 - a2)) + cos8(uint8_t(y8 + a3)) + a + 32)) >> 1),
                        uint8_t(cos8(uint8_t(cos8(uint8_t(x8 + a3)) + cos8(uint8_t(y8 - a)) + a2 + 64)) >> 1),
                    };
                    uint8_t out[3];
                    for (uint8_t c = 0; c < 3; ++c)
                    {
                        const int32_t dx = xo - cx[c];
                        const int32_t dy = yo - cy[c];
                        // (dx^2 + dy^2) in Q8 pixels^2 / 128, as in the 1:1 case.
                        const auto d2 = uint32_t((dx * dx + dy * dy) >> 15);
                        // A third of a turn between the channels: where the
                        // centres meet, the rings cannot all peak together
                        // and wash out to white. Squared, so every channel
                        // has dark troughs instead of a pastel middle.
                        const uint8_t v = cos8(uint8_t(dist[c] + ((a - d2) << 1) + c * 85));
                        out[c] = scale8(v, v);
                    }
                    f.at(x, y) = CRGB(out[0], out[1], out[2]);
                }
            }
        }

        void sinusoid(core::Frame& f) const
        {
            // One ring per 65536 phase units; density is phase units per Q8 pixel.
            const auto density = int32_t(core::sliderMapF(scale, 22.0f, 90.0f));
            const uint16_t travel = ph_[kA].get();
            const uint8_t w = f.width();
            const uint8_t h = f.height();

            core::Q8 cx[3];
            core::Q8 cy[3];
            for (uint8_t c = 0; c < 3; ++c)
            {
                cx[c] = centre(uint8_t(kC0 + 2 * c), w);
                cy[c] = centre(uint8_t(kC1 + 2 * c), h);
            }

            for (uint8_t y = 0; y < h; ++y)
                for (uint8_t x = 0; x < w; ++x)
                {
                    // Ring phase around each centre; rings run outwards.
                    uint8_t ring[3];
                    for (uint8_t c = 0; c < 3; ++c)
                    {
                        const uint32_t d = core::hypot32(core::q8(x) - cx[c], core::q8(y) - cy[c]);
                        ring[c] = core::wave8(uint16_t(d * uint32_t(density) - travel));
                    }
                    // Each channel is the interference of two ring sets: where
                    // they agree it lights, where they cancel it goes dark -
                    // the moiré that makes this variant.
                    uint8_t out[3];
                    for (uint8_t c = 0; c < 3; ++c)
                    {
                        out[c] = scale8(ring[c], ring[(c + 1) % 3]);
                    }
                    f.at(x, y) = CRGB(out[0], out[1], out[2]);
                }
        }

        void plasma(core::Frame& f) const
        {
            // Spatial frequency, phase units per pixel.
            const auto s = uint8_t(core::sliderMapF(scale, 8.0f, 40.0f));
            const auto p1 = uint8_t(ph_[kA].get() >> 8);
            const auto p2 = uint8_t(ph_[kC2].get() >> 7);
            const auto p3 = uint8_t(ph_[kC4].get() >> 7);
            const auto p4 = uint8_t(ph_[kA2].get() >> 6);
            const core::Q8 cx = centre(kC0, f.width());
            const core::Q8 cy = centre(kC1, f.height());
            const core::PaletteRef p = core::palette(uint8_t(palette));
            // Drift through a cyclic palette; a linear one (fire: black to
            // white) would wrap its ends into each other.
            const auto hue = uint8_t(p.cyclic ? ph_[kHue].get() >> 8 : 0);

            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const uint32_t d = core::hypot32(core::q8(x) - cx, core::q8(y) - cy); // Q8
                    const uint16_t sum = sin8(uint8_t(x * s + p1)) + sin8(uint8_t(y * s - p2)) +
                                         sin8(uint8_t(((x + y) * s >> 1) + p3)) +
                                         sin8(uint8_t(((d * s) >> 8) - p4));
                    // The sum of four sines bunches up around the middle.
                    // Doubling it and folding the overflow back (a triangle)
                    // spreads it over the whole palette with no seam, for
                    // linear palettes as well as cyclic ones.
                    const uint16_t v = uint16_t((sum >> 2) * 2);
                    const auto idx = uint8_t(v > 255 ? 511 - v : v);
                    f.at(x, y) = p(uint8_t(idx + hue));
                }
        }

        core::Phase ph_[kPhases];
    };
}

REGISTER_EFFECT(DistortionWaves, "Искажённые волны", Patterns)
