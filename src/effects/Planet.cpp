// Planet: a 14-pixel globe turning against the stars. Continents and oceans
// from 3D noise on the rotating surface, ice caps, clouds that drift faster
// than the ground, a soft terminator, city lights on the night side and a
// thin atmosphere on the rim. Also Mars, a gas giant with a red storm, the
// Moon and a lava world.
//
// Each disc pixel has a unit surface normal in a flash table. Rotating the
// normal into the planet's own frame gives the point of the surface under
// that pixel; sampling 3D noise there has no seam and no pole pinch, which a
// texture wrapped around the sphere would have. Lighting uses the normal
// before the rotation, so the terminator stays put while the ground turns.
//
// Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Flash.h"
#include "core/Osc.h"
#include "core/Polar.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    constexpr uint8_t kSize = 16;
    static_assert(MATRIX_WIDTH == kSize && MATRIX_HEIGHT == kSize, "the sphere table is drawn for a 16x16 matrix");
    // Globe radius 7 px, in polar-table units (16 per pixel).
    constexpr uint8_t kRadius = 7 * core::kPolarRadiusPerPixel;

    // Unit normals (x, y, z in -127..127, z towards the viewer) of every
    // pixel of the 16x16 matrix seen as a sphere of radius 7 about its
    // centre. Pixels off the globe get the normal of the rim (z = 0).
    struct SphereTable
    {
        int8_t n[kSize * kSize][3];
    };

    constexpr SphereTable makeSphere()
    {
        SphereTable t{};
        for (uint8_t y = 0; y < kSize; ++y)
            for (uint8_t x = 0; x < kSize; ++x)
            {
                // Offsets in half pixels from the centre (7.5, 7.5); radius 14.
                const int32_t dx = 2 * x - (kSize - 1);
                const int32_t dy = 2 * y - (kSize - 1);
                int32_t nx = dx * 127 / 14;
                int32_t ny = dy * 127 / 14;
                int32_t r2 = nx * nx + ny * ny;
                if (r2 > 127 * 127)
                {
                    // Off the globe: pull back onto the rim.
                    const int32_t r = core::isqrt32(uint32_t(r2));
                    nx = nx * 127 / r;
                    ny = ny * 127 / r;
                    r2 = nx * nx + ny * ny;
                    if (r2 > 127 * 127) r2 = 127 * 127;
                }
                const auto i = uint16_t(y * kSize + x);
                t.n[i][0] = int8_t(nx);
                t.n[i][1] = int8_t(ny);
                t.n[i][2] = int8_t(core::isqrt32(uint32_t(127 * 127 - r2)));
            }
        return t;
    }

    alignas(4) const SphereTable kSphere CORE_PROGMEM = makeSphere();

    int8_t normal(uint16_t i, uint8_t axis)
    {
        return int8_t(CORE_READ_BYTE(&kSphere.n[i][axis]));
    }

    enum World : uint8_t
    {
        kEarth,
        kMars,
        kGiant,
        kMoon,
        kLava,
    };

    // The spin axis leans 23 degrees to the side, x127.
    constexpr int32_t kTiltCos = 117;
    constexpr int32_t kTiltSin = 50;

    // Background stars: the corners are the only sky the globe leaves.
    constexpr uint8_t kStarCount = 10;
    alignas(4) const uint8_t kStars[kStarCount][2] CORE_PROGMEM = {
        {0, 0}, {1, 14}, {14, 1}, {15, 13}, {2, 1}, {13, 15}, {0, 3}, {15, 0}, {3, 15}, {12, 0}};

    struct Planet final : core::Effect
    {
        PARAM(world, "Мир", core::Select{FSTR("Земля;Марс;Газовый гигант;Луна;Лава"), 0});
        PARAM(spin, "Вращение", 1, 100, 40);
        PARAM(sea, "Уровень моря", 1, 100, 50);
        PARAM(phase, "Фаза", 1, 100, 60);
        PARAM(cities, "Города", core::Switch{true});
        // Grab the globe: sideways spins it (either way), up and down moves
        // the sun. Springs back to the sliders' setting when let go.
        PARAM(hand, "Покрутить", core::Joystick{core::Joystick::Spring});

        void begin(core::Frame& f) override
        {
            f.clear();
            fresh_ = true;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (dtMs > 1000) dtMs = 1000; // keeps the float steps below in range
            // One turn in 120 s at 1, in 6 s at 100. Accumulated in float per
            // frame rather than whole millihertz, which would make the slow
            // end of the slider step. The joystick adds up to half a turn a
            // second either way, eased so that letting go does not jerk.
            hand_ += (float(hand.x()) / 200.0f - hand_) * (float(dtMs) / 250.0f > 1.0f ? 1.0f : float(dtMs) / 250.0f);
            const float turns = 1.0f / core::sliderMapF(spin, 120.0f, 6.0f) + hand_;
            const float perMs = turns * 4294967.296f; // of a 2^32 turn
            ground_ += uint32_t(int64_t(perMs * float(dtMs)));
            // Clouds overtake the ground, and they slowly change shape.
            clouds_ += uint32_t(int64_t(perMs * 1.6f * float(dtMs)));
            const auto theta = uint16_t(ground_ >> 16);
            const auto thetaC = uint16_t(clouds_ >> 16);
            // Noise is periodic over 65536 units, so a wrapping 16-bit
            // coordinate drifts forever without a seam: ~40 units a second.
            morph_ += uint32_t(dtMs) * 10;
            const auto morph = uint16_t(morph_ >> 8);
            twinkle_.advance(dtMs, 700);

            // Sun angle from the viewer: 155 degrees (a thin crescent) at 1,
            // 0 (full) at 100.
            sun_ += (float(hand.y()) - sun_) * (float(dtMs) / 250.0f > 1.0f ? 1.0f : float(dtMs) / 250.0f);
            int32_t sunDeg = 155 - (int32_t(phase) - 1) * 155 / 99 - int32_t(sun_ * 0.9f);
            if (sunDeg < 0) sunDeg = 0;
            if (sunDeg > 170) sunDeg = 170;
            const auto beta = uint16_t(sunDeg * 65536 / 360);
            const int32_t sx = core::isin16(beta) >> 8; // light comes from the right
            const int32_t sz = core::icos16(beta) >> 8;

            const int32_t cT = core::icos16(theta);
            const int32_t sT = core::isin16(theta);
            const int32_t cC = core::icos16(thetaC);
            const int32_t sC = core::isin16(thetaC);
            const auto w = uint8_t(world);
            const auto seaLevel = uint8_t(60 + (int32_t(sea) - 1) * 140 / 99);
            const bool lights = cities.on();
            // 3D noise is the expensive part (a thousand cycles a call, two
            // or three per pixel), so the globe is repainted in a
            // checkerboard: half its pixels one frame, half the next. The
            // surface moves well under a pixel a frame, and the eye cannot
            // tell. A new world or the first frame is painted whole.
            if (w != shown_) fresh_ = true;
            shown_ = w;
            parity_ ^= 1;

            for (uint8_t y = 0; y < kSize; ++y)
                for (uint8_t x = 0; x < kSize; ++x)
                {
                    const uint8_t r = core::polarRadius(x, y);
                    CRGB& px = f.at(x, y);
                    // Coverage of the pixel by the globe: a one-pixel soft
                    // edge, so the round outline does not stair-step.
                    const int16_t edge = int16_t(kRadius + 8) - r;
                    if (edge <= 0)
                    {
                        px = sky(x, y);
                        continue;
                    }
                    if (!fresh_ && ((x + y + parity_) & 1)) continue;
                    const uint8_t alpha = edge >= 16 ? 255 : uint8_t(edge * 16);

                    const auto i = uint16_t(y * kSize + x);
                    const int32_t nx = normal(i, 0);
                    const int32_t ny = normal(i, 1);
                    const int32_t nz = normal(i, 2);

                    // Into the planet's frame: undo the tilt, then the spin.
                    const int32_t x1 = (nx * kTiltCos + ny * kTiltSin) >> 7;
                    const int32_t y1 = (ny * kTiltCos - nx * kTiltSin) >> 7;
                    const int32_t x2 = (x1 * cT - nz * sT) >> 15;
                    const int32_t z2 = (x1 * sT + nz * cT) >> 15;

                    // Lambert with a soft terminator: full light from a
                    // third of the way round, a little light wrapping past
                    // the edge so the boundary is a gradient, not a line.
                    const int32_t l = (nx * sx + nz * sz) >> 7; // -127..127
                    const int32_t day = l < -24 ? 0 : (l > 56 ? 255 : (l + 24) * 255 / 80);

                    CRGB c;
                    bool emissive = false;
                    switch (w)
                    {
                        case kMars: c = mars(x2, y1, z2, seaLevel); break;
                        case kGiant: c = giant(x2, y1, z2, morph); break;
                        case kMoon: c = moon(x2, y1, z2, seaLevel); break;
                        case kLava: c = lava(x2, y1, z2, morph, emissive); break;
                        default:
                        {
                            bool land = false;
                            c = earth(x2, y1, z2, seaLevel, land);
                            const int32_t x3 = (x1 * cC - nz * sC) >> 15;
                            const int32_t z3 = (x1 * sC + nz * cC) >> 15;
                            // Clouds: stretched along the latitude, drifting
                            // and slowly changing shape.
                            const uint8_t cl = inoise8(uint16_t(x3 * 4 + 40000), uint16_t(y1 * 8 + 9000),
                                                       uint16_t(z3 * 4 + morph));
                            const uint8_t cover = qsub8(cl, 145);
                            if (cover) c = blend(c, CRGB(235, 240, 255), cover > 63 ? 255 : uint8_t(cover * 4));
                            if (lights && land && cover < 32 && day < 96)
                            {
                                // Cities: a fine-grained mask over land, lit
                                // where the sun is not; a faint flicker.
                                const uint8_t m = inoise8(uint16_t(x2 * 40 + 20000), uint16_t(y1 * 40),
                                                          uint16_t(z2 * 40 + 5000));
                                if (m > 170)
                                {
                                    const uint8_t glow = scale8(uint8_t(qsub8(m, 170) * 3), uint8_t(255 - day * 8 / 3));
                                    // Each city shimmers on its own slow phase.
                                    const uint8_t shimmer = core::osc8(uint16_t(twinkle_.get() * 3 + i * 2654), 190, 255);
                                    const CRGB city = CRGB(255, 150, 50).nscale8(scale8(glow, shimmer));
                                    c.nscale8(uint8_t(day));
                                    c += city;
                                    emissive = true; // already lit
                                }
                            }
                            break;
                        }
                    }
                    // A trace of earthshine keeps the night side's disc in view.
                    if (!emissive) c.nscale8(uint8_t(day < 14 ? 14 : day));

                    // Atmosphere: a thin glow on the lit part of the rim.
                    if (r > kRadius - 12)
                    {
                        const CRGB air = atmosphere(w);
                        // x12.75 = 255 over the 20 units of the rim.
                        const int32_t rim32 = ((r - (kRadius - 12)) * 51) >> 2;
                        const auto rim = uint8_t(rim32 > 255 ? 255 : rim32);
                        const uint8_t lit = w == kLava ? 160 : uint8_t(day);
                        c += air.scale8(scale8(rim, lit));
                    }
                    if (alpha < 255)
                    {
                        CRGB bg = sky(x, y);
                        px = blend(bg, c, alpha);
                    }
                    else
                    {
                        px = c;
                    }
                }
            fresh_ = false;
        }

    private:
        [[nodiscard]] CRGB sky(uint8_t x, uint8_t y) const
        {
            for (uint8_t s = 0; s < kStarCount; ++s)
                if (CORE_READ_BYTE(&kStars[s][0]) == x && CORE_READ_BYTE(&kStars[s][1]) == y)
                {
                    // Each star its own slow twinkle.
                    const uint8_t b = core::osc8(uint16_t(twinkle_.get() * (s % 3 + 1) + s * 9000), 20, 140);
                    return CRGB(b, b, uint8_t(b + 20 > 255 ? 255 : b + 20));
                }
            return CRGB::Black;
        }

        static CRGB atmosphere(uint8_t w)
        {
            switch (w)
            {
                case kMars: return CRGB(140, 60, 30);
                case kGiant: return CRGB(80, 70, 40);
                case kMoon: return CRGB::Black;
                case kLava: return CRGB(140, 30, 0);
                default: return CRGB(40, 100, 255);
            }
        }

        // Height on the surface point (x, y, z), -127..127 each.
        static uint8_t height(int32_t x, int32_t y, int32_t z, uint16_t seed, int32_t k = 3)
        {
            // About three noise cells across the globe: continents, not
            // confetti. Noise this smooth stays near its middle, so its
            // contrast is doubled to reach both oceans and mountains.
            const int16_t h = inoise8(uint16_t(x * k + 32768 + seed), uint16_t(y * k + 32768), uint16_t(z * k + 32768));
            const int16_t v = (h - 128) * 2 + 128;
            return uint8_t(v < 0 ? 0 : (v > 255 ? 255 : v));
        }

        static CRGB earth(int32_t x, int32_t y, int32_t z, uint8_t seaLevel, bool& land)
        {
            const uint8_t h = height(x, y, z, 0);
            // Ice caps, their edge broken up by the terrain.
            const int32_t lat = (y < 0 ? -y : y) + (int32_t(h) - 128) / 6;
            if (lat > 104) return CRGB(170, 180, 200); // not brighter than lit land
            if (h < seaLevel)
            {
                // Deep blue to shallow turquoise near the coast.
                const uint8_t depth = uint8_t(uint16_t(h) * 255 / seaLevel);
                return blend(CRGB(0, 8, 70), CRGB(0, 70, 150), scale8(depth, depth));
            }
            land = true;
            const uint8_t e = uint8_t((uint16_t(h - seaLevel) * 255) / (256 - seaLevel));
            if (e < 110) return blend(CRGB(30, 120, 20), CRGB(110, 110, 30), uint8_t(e * 255 / 110));
            if (e < 190) return blend(CRGB(110, 110, 30), CRGB(110, 70, 35), uint8_t((e - 110) * 255 / 80));
            return blend(CRGB(110, 70, 35), CRGB(230, 230, 230), uint8_t((e - 190) * 255 / 65));
        }

        static CRGB mars(int32_t x, int32_t y, int32_t z, uint8_t seaLevel)
        {
            const uint8_t h = height(x, y, z, 5000, 5);
            const int32_t lat = (y < 0 ? -y : y) + (int32_t(h) - 128) / 8;
            if (lat > 114) return CRGB(230, 220, 215);
            // Dark plains below "sea level", rust and ochre above.
            if (h < seaLevel) return blend(CRGB(50, 20, 12), CRGB(110, 40, 20), uint8_t(uint16_t(h) * 255 / seaLevel));
            return blend(CRGB(180, 70, 30), CRGB(235, 145, 85), uint8_t((uint16_t(h - seaLevel) * 255) / (256 - seaLevel)));
        }

        static CRGB giant(int32_t x, int32_t y, int32_t z, uint16_t morph)
        {
            // Bands of latitude, their edges stirred by noise.
            const uint8_t turb = inoise8(uint16_t(x * 4 + 32768), uint16_t(y * 12 + 32768), uint16_t(z * 4 + morph / 2));
            // Two pairs of wide bands, cream against rust.
            const auto lat = uint8_t(y * 2 + (turb >> 3));
            const uint8_t band = core::isin8(lat);
            CRGB c = blend(CRGB(150, 70, 30), CRGB(245, 225, 185), scale8(band, band));
            // Narrow dark belts at twice the frequency.
            const uint8_t belt = core::isin8(uint8_t(lat * 2 + 40));
            c = blend(c, CRGB(100, 45, 20), scale8(scale8(belt, belt), 170));
            // The great red storm: an oval in the southern hemisphere, on the
            // side that faces the viewer at the start of a turn.
            // Wider than tall: about 4 x 3 px when it faces the viewer.
            const int32_t dx = x * 3;
            const int32_t dy = (y + 45) * 5;
            if (z > 30)
            {
                const int32_t d2 = dx * dx + dy * dy;
                if (d2 < 120 * 120)
                {
                    const auto k = uint8_t(255 - d2 / 57); // 120^2 / 255
                    c = blend(c, CRGB(200, 40, 15), qadd8(k, k));
                }
            }
            return c;
        }

        static CRGB moon(int32_t x, int32_t y, int32_t z, uint8_t seaLevel)
        {
            const uint8_t h = height(x, y, z, 24000, 4);
            // Grey highlands, darker maria, pocked by small craters.
            const uint8_t base = h < seaLevel ? uint8_t(45 + h / 5) : uint8_t(140 + (h - seaLevel) / 3);
            const uint8_t pit = inoise8(uint16_t(x * 14 + 32768), uint16_t(y * 14 + 32768), uint16_t(z * 14 + 32768));
            const uint8_t g = pit > 170 ? qsub8(base, uint8_t(pit - 170)) : base;
            return CRGB(g, g, uint8_t(g + 6 > 255 ? 255 : g + 6));
        }

        static CRGB lava(int32_t x, int32_t y, int32_t z, uint16_t morph, bool& emissive)
        {
            // Cracks are where the noise crosses its middle: thin glowing
            // seams that slowly shift as the crust moves.
            const uint8_t h = inoise8(uint16_t(x * 3 + 32768), uint16_t(y * 3 + 32768), uint16_t(z * 3 + morph / 2));
            const uint8_t d = h > 128 ? uint8_t(h - 128) : uint8_t(128 - h);
            const CRGB crust(uint8_t(30 + h / 8), uint8_t(10 + h / 16), 6);
            if (d >= 28) return crust;
            // Hot in the middle of the seam, fading into the crust at its
            // edge: a hard edge would blink as a seam slides across a pixel.
            emissive = true;
            const auto k = uint8_t((28 - d) * 9);
            return blend(crust, HeatColor(uint8_t(95 + k / 3)), k);
        }

        uint32_t ground_ = 0; // spin, 2^32 per turn
        uint32_t clouds_ = 0;
        float hand_ = 0;      // joystick spin, eased, turns a second
        float sun_ = 0;       // joystick sun offset, eased, -100..100
        core::Phase twinkle_;
        uint32_t morph_ = 0; // noise units x256
        uint8_t shown_ = 0xFF; // the world last painted
        uint8_t parity_ = 0;
        bool fresh_ = true;
    };
}

REGISTER_EFFECT(Planet, "Планета", Space)
