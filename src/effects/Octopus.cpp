// Octopus: a rainbow creature sitting on top of the lamp, its tentacles
// hanging down round it and curling as it turns, and two more radial patterns
// built the same way - a formula of angle and radius per pixel.
//
// The lamp is a tube, so the patterns are drawn as seen from above it: the
// angle is the way round the lamp (a column) and the radius is the distance
// down from the top. Drawn about the middle of a flat square, the figure was
// cut at the joint and only half of it ever faced anyone.
//
// Idea: FireLamp EffectRadialNoise, WLED "Octopus". Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    // Radius of the top row and its growth per row down, in the units the
    // patterns were tuned in (16 per pixel of a flat panel): the bottom row
    // sits about where the flat panel's edge was, so the rings and the curl
    // keep their size.
    constexpr uint8_t kTopRadius = 8;
    constexpr uint8_t kRowRadius = 9;
    static_assert(kTopRadius + (MATRIX_HEIGHT - 1) * kRowRadius <= 255, "the radius fits a byte");

    enum Mode : uint8_t
    {
        kOctopus,
        kFlower,
        kLotus,
    };

    struct Octopus final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(legs, "Щупальца", 1, 8, 4);
        PARAM(mode, "Узор", core::Select{FSTR("Осьминог;Цветок;Лотос"), 0});

        void render(core::Frame& f, uint16_t dtMs) override
        {
            // Phase units (256 per sin8 turn) per ms, x256. The fastest
            // pattern runs at 2x this; 100 keeps that at ~1.25 turns a second:
            // round a tube of 16 pixels the legs are thin, and faster they
            // flicker instead of swimming.
            t_ += uint32_t(float(dtMs) * core::sliderMapF(speed, 0.025f, 0.16f) * 256.0f);
            // Shifts of a wrapping accumulator stay continuous modulo 256, so
            // t/2, t and 2t never jump - not even when t_ overflows.
            const auto tHalf = uint8_t(t_ >> 9);
            const auto t = uint8_t(t_ >> 8);
            const auto t2 = uint8_t(t_ >> 7);
            const auto n = uint8_t(legs);
            const auto m = uint8_t(mode);

            // A sideways swing of about 1.5 px, whatever the number of legs
            // (16 * n phase units are one pixel round the lamp).
            const int16_t swing = int16_t(24 * n);

            for (uint8_t y = 0; y < f.height(); ++y)
            {
                // One turn of r-driven terms is the whole way down the lamp.
                const uint8_t down = uint8_t(f.height() - 1 - y);
                const auto r = uint8_t(kTopRadius + down * kRowRadius);
                // Only 16 pixels go round the lamp, so a plain sine band is
                // half of every leg's span and the legs merge into stripes.
                // Cutting it at a threshold shapes them: tentacles thin out
                // downwards, petals are widest halfway down and pointed at
                // both ends.
                const uint8_t belly = uint8_t(core::isin8(uint8_t(down * 8 + 4)) - 128); // 0..127..0 down the lamp
                const auto cut = uint8_t(m == kFlower ? 200 - belly * 3 / 2 : 40 + r / 2);
                const auto gain = uint16_t((255u << 8) / (255u - cut));
                // The mantle: the top rows glow all round, the body the
                // tentacles hang from.
                const uint8_t head = r < 30 ? uint8_t(255 - (r - kTopRadius) * 11) : 0;

                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    // Once round the lamp is a whole turn of the angle, and
                    // every term below takes a whole multiple of it, so the
                    // pattern closes at the joint for any number of legs.
                    const auto a = uint8_t(x * (256 / MATRIX_WIDTH));
                    const auto an = uint8_t(a * n);
                    CRGB& px = f.at(x, y);
                    switch (m)
                    {
                        case kFlower:
                        {
                            // Petals are bands of the angle; a wave running
                            // down them bends them, so they sway open and shut.
                            const uint8_t sway = core::isin8(uint8_t(t2 - r * 2)) >> 1;
                            const uint8_t v = shape(core::isin8(uint8_t(an + sway + t)), cut, gain);
                            // Lit most where a petal is widest, so it reads
                            // as a leaf and not as a stripe.
                            px = CHSV(uint8_t(t - (r >> 1)), 230, scale8(v, uint8_t(60 + belly * 3 / 2)));
                            break;
                        }
                        case kLotus:
                        {
                            // Rings of petals open downwards; the ripple
                            // across them turns with the angle. Around a
                            // tube of 16 pixels a full-depth ripple is a
                            // comb of stripes, so it is a quarter deep.
                            // Under one ring down the lamp the tips never
                            // show: run r twice as fast, and fade from deep
                            // pink at the heart to pale tips.
                            const uint8_t v = core::isin8(uint8_t(t2 - r * 2 + core::isin8(uint8_t(t + an)) / 4));
                            const uint8_t sat = r > 180 ? 120 : uint8_t(255 - r * 3 / 4);
                            px = CHSV(uint8_t(240 + (r >> 4)), sat, v);
                            break;
                        }
                        default:
                        {
                            // A tentacle is a band of the angle. A wave runs
                            // down it and swings it sideways, each leg a
                            // little out of step with the next, and the
                            // whole creature turns slowly.
                            const auto wave = int16_t(core::isin8(uint8_t(r * 2 - t2 + a)) - 128);
                            const auto phase = uint8_t(an + ((wave * swing) >> 7) - tHalf);
                            uint8_t v = shape(core::isin8(phase), cut, gain);
                            if (head > v) v = head;
                            px = CHSV(uint8_t(tHalf - r), 255, v);
                            break;
                        }
                    }
                }
            }
        }

    private:
        // The part of a sine band above `cut`, stretched back to 0..255.
        static uint8_t shape(uint8_t v, uint8_t cut, uint16_t gain)
        {
            if (v <= cut) return 0;
            const uint32_t s = (uint32_t(v - cut) * gain) >> 8;
            return uint8_t(s > 255 ? 255 : s);
        }

        uint32_t t_ = 0; // phase units x256
    };
}

REGISTER_EFFECT(Octopus, "Осьминог", Geometry)
