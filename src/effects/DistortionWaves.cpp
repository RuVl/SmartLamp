// Distortion waves: three colour fields - red, green, blue - each rippling
// out of its own wandering centre and bent by a slow cosine distortion, so
// where they overlap the colours mix like an oil film. One more take on the
// same "sum of waves" idea: Синусоид (rings from three wandering centres,
// one per channel, moiré where they cross). Palette plasma is «Шум 3D»'s.
//
// On the cylinder the rings spread round the lamp: a pixel's distance to a
// centre goes the short way round, so the rings of a centre meet again on
// the far side of the lamp instead of being cut at the joint, and the
// distortion makes a whole number of waves round it.
//
// Idea: WLED "Distortion Waves" (ldirko), Stefan Petrick's Sinusoid. Own
// implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Fixed.h"
#include "core/Flash.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    enum Mode : uint8_t
    {
        kWaves,
        kSinusoid,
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
        kPhases,
    };

    // Base rates in millihertz at speed factor 1. The centres use pairwise
    // unrelated rates so the three of them never fall into step.
    // In flash: a const array indexed at run time would sit in DRAM.
    alignas(4) const uint8_t kRate[kPhases] CORE_PROGMEM = {120, 60, 40, 93, 71, 131, 167, 67, 113};

    struct DistortionWaves final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(scale, "Масштаб", 1, 100, 45);
        PARAM(mode, "Вариант", core::Select{FSTR("Волны;Синусоид"), 0});

        void begin(core::Frame&) override
        {
            // Start the centres apart; all at phase 0 would stack them.
            for (uint8_t i = 0; i < kPhases; ++i) ph_[i].set(uint16_t(i * 7919));
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (speed != speedSeen_)
            {
                speedSeen_ = speed;
                // Speed factor in Q8. Above ~2x the rings rush past (motion 4
                // at 4x) and the colour film boils instead of flowing.
                factor_ = uint16_t(core::sliderMapF(speedSeen_, 0.25f, 2.0f) * 256.0f + 0.5f);
            }
            // mHz x factor -> 2^32 units of a cycle per ms: 2^32 / 10^6 / 256
            // = 16.777, in Q16. Kept fractional, or the bottom of the slider
            // would move in steps.
            for (uint8_t i = 0; i < kPhases; ++i)
            {
                const uint64_t milliHzQ8 = uint64_t(CORE_READ_BYTE(&kRate[i])) * factor_;
                ph_[i].acc += uint32_t((milliHzQ8 * 1099512u) >> 16) * dtMs;
            }

            switch (uint8_t(mode))
            {
                case kSinusoid: sinusoid(f); break;
                default: waves(f); break;
            }
        }

    private:
        // A centre's height, wandering up and down the lamp, in Q8 pixels.
        [[nodiscard]] core::Q8 centre(uint8_t i, uint8_t extent) const
        {
            return core::oscQ8(ph_[i].get(), core::q8(-1), core::q8(int(extent)));
        }

        // A centre's column, going round the lamp. Swinging to and fro across
        // the front instead parked the far side, where the rings of a centre
        // meet, on the joint on average: a standing mirror line there.
        [[nodiscard]] core::Q8 around(uint8_t i, uint8_t width) const
        {
            return core::Q8((uint32_t(ph_[i].get()) * width) >> 8);
        }

        void waves(core::Frame& f) const
        {
            // Ring density: squared distance turns into phase, so rings crowd
            // together outwards - the "zone plate" that makes this effect.
            // s is Q4 pixels-per-pixel, 2.5..9.4: below ~2.5 the rings are
            // wider than the lamp and the term vanishes, above it is noise.
            const auto s = int32_t(core::sliderMapF(scale, 40.0f, 150.0f));
            const auto a = uint8_t(ph_[kA].get() >> 8);
            const auto a2 = uint8_t(ph_[kA2].get() >> 8);
            const auto a3 = uint8_t(ph_[kA3].get() >> 8);

            // Squared offsets from each centre in the Q4-scaled space, x the
            // short way round the lamp: a row of them and a column of them
            // serve every pixel.
            constexpr uint8_t kW = MATRIX_WIDTH;
            constexpr uint8_t kH = MATRIX_HEIGHT;
            const uint8_t w = f.width() < kW ? f.width() : kW;
            const uint8_t h = f.height() < kH ? f.height() : kH;
            uint32_t dx2[3][kW];
            uint32_t dy2[3][kH];
            for (uint8_t c = 0; c < 3; ++c)
            {
                const core::Q8 cx = around(uint8_t(kC0 + 2 * c), f.width());
                for (uint8_t x = 0; x < w; ++x)
                {
                    const int32_t dx = (core::dxWrapQ8(core::q8(x) - cx) * s) >> 8;
                    dx2[c][x] = uint32_t(dx * dx);
                }
                const int32_t cy = (centre(uint8_t(kC1 + 2 * c), f.height()) * s) >> 8;
                for (uint8_t y = 0; y < h; ++y)
                {
                    const int32_t dy = int32_t(y) * s - cy;
                    dy2[c][y] = uint32_t(dy * dy);
                }
            }
            // One wave of the distortion round the lamp: 256 / width a column.
            // The inner cosines of the distortion depend on x or on y alone.
            constexpr uint8_t kRound = 256 / kW;
            uint8_t colA[kW], colB[kW], colC[kW];
            for (uint8_t x = 0; x < w; ++x)
            {
                const auto x8 = uint8_t(x * kRound);
                colA[x] = core::icos8(uint8_t(x8 + a));
                colB[x] = core::icos8(uint8_t(x8 - a2));
                colC[x] = core::icos8(uint8_t(x8 + a3));
            }

            for (uint8_t y = 0; y < h; ++y)
            {
                const auto y8 = uint8_t(y * 8);
                const uint8_t rowA = core::icos8(uint8_t(y8 - a2));
                const uint8_t rowB = core::icos8(uint8_t(y8 + a3));
                const uint8_t rowC = core::icos8(uint8_t(y8 - a));
                for (uint8_t x = 0; x < w; ++x)
                {
                    // Each channel's own slowly folding distortion field; the
                    // signs and offsets differ so the three never coincide.
                    const uint8_t dist[3] = {
                        uint8_t(core::icos8(uint8_t(colA[x] + rowA + a3)) >> 1),
                        uint8_t(core::icos8(uint8_t(colB[x] + rowB + a + 32)) >> 1),
                        uint8_t(core::icos8(uint8_t(colC[x] + rowC + a2 + 64)) >> 1),
                    };
                    uint8_t out[3];
                    for (uint8_t c = 0; c < 3; ++c)
                    {
                        // (dx^2 + dy^2) in Q8 pixels^2 / 128, as in the 1:1 case.
                        const uint32_t d2 = (dx2[c][x] + dy2[c][y]) >> 15;
                        // A third of a turn between the channels: where the
                        // centres meet, the rings cannot all peak together
                        // and wash out to white. Squared, so every channel
                        // has dark troughs instead of a pastel middle.
                        const uint8_t v = core::icos8(uint8_t(dist[c] + ((a - d2) << 1) + c * 85));
                        // Troughs pulled down to black before squaring, so
                        // a dark room is not flooded with a full-frame wash.
                        const uint16_t lift = uint16_t(qsub8(v, 96)) * 8 / 5;
                        const auto w8 = uint8_t(lift > 255 ? 255 : lift);
                        out[c] = scale8(w8, w8);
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

            // Offsets in Q4 pixels, squared once per column and per row: the
            // sum stays under 2^17, so the root is a 9-step integer one. A
            // sixteenth of a pixel is 1/45 of the densest ring.
            constexpr uint8_t kW = MATRIX_WIDTH;
            constexpr uint8_t kH = MATRIX_HEIGHT;
            const uint8_t cw = w < kW ? w : kW;
            const uint8_t ch = h < kH ? h : kH;
            uint16_t dx2[3][kW];
            uint32_t dy2[3][kH];
            for (uint8_t c = 0; c < 3; ++c)
            {
                const core::Q8 cx = around(uint8_t(kC0 + 2 * c), w);
                const core::Q8 cy = centre(uint8_t(kC1 + 2 * c), h);
                for (uint8_t x = 0; x < cw; ++x)
                {
                    const int32_t dx = (core::dxWrapQ8(core::q8(x) - cx) + 8) >> 4;
                    dx2[c][x] = uint16_t(dx * dx);
                }
                for (uint8_t y = 0; y < ch; ++y)
                {
                    const int32_t dy = (core::q8(y) - cy + 8) >> 4;
                    dy2[c][y] = uint32_t(dy * dy);
                }
            }
            const auto perQ4 = uint32_t(density) << 4;

            for (uint8_t y = 0; y < ch; ++y)
                for (uint8_t x = 0; x < cw; ++x)
                {
                    // Ring phase around each centre; rings run outwards.
                    uint8_t ring[3];
                    for (uint8_t c = 0; c < 3; ++c)
                    {
                        const uint32_t d = isqrt17(dx2[c][x] + dy2[c][y]);
                        ring[c] = core::wave8(uint16_t(d * perQ4 - travel));
                    }
                    // Each channel is the interference of two ring sets: where
                    // they agree it lights, where they cancel it goes dark -
                    // the moiré that makes this variant.
                    uint8_t out[3];
                    for (uint8_t c = 0; c < 3; ++c) out[c] = scale8(ring[c], ring[(c + 1) % 3]);
                    // Where all three peak together the sum is white; take
                    // the common part out so only the colours of the moiré
                    // remain.
                    uint8_t m = out[0] < out[1] ? out[0] : out[1];
                    if (out[2] < m) m = out[2];
                    f.at(x, y) = CRGB(qsub8(out[0], m), qsub8(out[1], m), qsub8(out[2], m));
                }
        }

        // core::isqrt32 for v < 2^18: starts at the top bit that can be set
        // instead of walking down from 2^30.
        static uint16_t isqrt17(uint32_t v)
        {
            uint32_t res = 0;
            for (uint32_t bit = uint32_t(1) << 16; bit != 0; bit >>= 2)
            {
                if (v >= res + bit)
                {
                    v -= res + bit;
                    res = (res >> 1) + bit;
                }
                else
                {
                    res >>= 1;
                }
            }
            return uint16_t(res);
        }

        int16_t speedSeen_ = -1;
        uint16_t factor_ = 256;
        core::Phase ph_[kPhases];
    };
}

REGISTER_EFFECT(DistortionWaves, "Искажённые волны", Patterns)
