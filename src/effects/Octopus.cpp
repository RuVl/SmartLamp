// Octopus: a rainbow creature in the middle of the lamp, its tentacles
// curling as it turns, and three more radial patterns built the same way - a
// formula of angle and radius per pixel, both from the flash polar table.
//
// Idea: FireLamp EffectRadialNoise, WLED "Octopus". Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Polar.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    enum Mode : uint8_t
    {
        kOctopus,
        kFlower,
        kLotus,
        kWave,
    };

    struct Octopus final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(legs, "Щупальца", 1, 8, 4);
        PARAM(mode, "Узор", core::Select{FSTR("Осьминог;Цветок;Лотос;Волна"), 0});

        void render(core::Frame& f, uint16_t dtMs) override
        {
            // Phase units (256 per sin8 turn) per ms, x256. The fastest
            // pattern runs at 4x this; 100 keeps that under ~4 turns a second.
            t_ += uint32_t(float(dtMs) * core::sliderMapF(speed, 0.02f, 0.24f) * 256.0f);
            // Shifts of a wrapping accumulator stay continuous modulo 256, so
            // t/2, t, 2t and 4t never jump - not even when t_ overflows.
            const auto tHalf = uint8_t(t_ >> 9);
            const auto t = uint8_t(t_ >> 8);
            const auto t2 = uint8_t(t_ >> 7);
            const auto t4 = uint8_t(t_ >> 6);
            const auto n = uint8_t(legs);
            const auto m = uint8_t(mode);

            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const uint8_t a = core::polarAngle(x, y);
                    // 16 per pixel: one turn of r-driven terms is the whole
                    // way from the centre to an edge and on into the corner.
                    const uint8_t r = core::polarRadius(x, y);
                    const auto an = uint8_t(a * n);
                    CRGB& px = f.at(x, y);
                    switch (m)
                    {
                        case kFlower:
                        {
                            // Petals are bands of the angle; a wave running
                            // outwards bends them, so they sway open and shut.
                            const uint8_t sway = core::isin8(uint8_t(t2 - r)) >> 2;
                            const uint8_t v = core::isin8(uint8_t(an + sway + t));
                            // Brighter towards the tips, like a lit corolla.
                            px = CHSV(uint8_t(t - (r >> 1)), 230, scale8(v, uint8_t(140 + (r > 115 ? 115 : r))));
                            break;
                        }
                        case kLotus:
                        {
                            // Petals open outwards; the ripple across them
                            // turns with the angle.
                            // Under one ring across the lamp the tips never
                            // show: run r twice as fast, and fade from deep
                            // pink at the heart to pale tips.
                            const uint8_t v = core::isin8(uint8_t(t2 - r * 2 + core::isin8(uint8_t(t + an)) / 2));
                            const uint8_t sat = r > 180 ? 120 : uint8_t(255 - r * 3 / 4);
                            px = CHSV(uint8_t(240 + (r >> 4)), sat, v);
                            break;
                        }
                        case kWave:
                        {
                            // Rings running outwards, their fronts dented by
                            // the lobes so they ripple like a drumhead.
                            const uint8_t lobes = core::isin8(uint8_t(an + t)) >> 2;
                            px = CHSV(uint8_t(t + r), 255, core::isin8(uint8_t(r * 2 - t4 + lobes)));
                            break;
                        }
                        default:
                        {
                            // A tentacle is a band of the angle; the inner sine
                            // bends it with the radius, so it curls.
                            const uint8_t curl = core::isin8(uint8_t(a - (r >> 2) + t));
                            px = CHSV(uint8_t(tHalf - r), 255, core::isin8(uint8_t(curl + r - t2 + an)));
                            break;
                        }
                    }
                }
        }

    private:
        uint32_t t_ = 0; // phase units x256
    };
}

REGISTER_EFFECT(Octopus, "Осьминог", Geometry)
