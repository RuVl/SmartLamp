// Planet: the view from orbit. A globe fills the lower half of the lamp and
// turns slowly in the sun; its air glows along the curved edge, cities light
// up where it is night, and above it there are only stars. Also Mars, a gas
// giant with a red storm, the Moon and a lava world.
//
// The globe is a ball of seven pixels' radius sunk into the bottom of the
// lamp's front: big enough for continents to be seen through the shade, small
// enough for its edge to curve across the front. The back is space. (Wrapped round the
// whole tube, as it used to be, it had no edge and read as coloured stains.)
// Each pixel is a point on the ball, turned into the planet's own frame and
// looked up in 3D noise there, so nothing stretches or repeats. The sun stays
// on one side; «Фаза» is how much of the day side faces the viewer.
//
// Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Fixed.h"
#include "core/Flash.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    constexpr uint8_t kCols = MATRIX_WIDTH;
    constexpr uint8_t kRows = MATRIX_HEIGHT;
    // The ball, Q4 px: its radius, and its centre under the front.
    constexpr int32_t kR = 112;
    constexpr int32_t kCx = 120; // 7.5 px
    constexpr int32_t kCy = 32;
    constexpr int32_t kAir = 44; // how far the glow of the air reaches

    // The geometry never changes, and it is two square roots and two
    // divisions a pixel: worked out at compile time. The left half of the
    // lamp; the right one is its mirror image.
    struct Point
    {
        int8_t nx, ny, nz; // the point of the ball, or of its edge outside it
        int8_t off;        // distance to the edge, Q4 px, + is outside; capped
    };
    struct Globe
    {
        Point p[kRows][kCols / 2];
    };
    constexpr Globe makeGlobe()
    {
        Globe g{};
        for (int32_t y = 0; y < kRows; ++y)
            for (int32_t x = 0; x < kCols / 2; ++x)
            {
                const int32_t px = x * 16 - kCx, py = y * 16 - kCy;
                const int32_t rad = core::isqrt32(uint32_t(px * px + py * py));
                const int32_t on = rad > kR ? rad : kR;
                const int32_t nx = px * 127 / on, ny = py * 127 / on;
                const int32_t nz = rad >= kR ? 0 : int32_t(core::isqrt32(uint32_t(127 * 127 - nx * nx - ny * ny)));
                const int32_t off = rad - kR;
                g.p[y][x] = {int8_t(nx), int8_t(ny), int8_t(nz), int8_t(off > 127 ? 127 : off)};
            }
        return g;
    }
    constexpr Globe kGlobe CORE_PROGMEM = makeGlobe();

    enum World : uint8_t
    {
        kEarth,
        kMars,
        kGiant,
        kMoon,
        kLava,
    };

    // The colour of the air at the edge, per world; next to none on the Moon.
    const uint8_t kAirRgb[5][3] CORE_PROGMEM = {{20, 90, 220}, {150, 50, 16}, {150, 84, 30}, {10, 8, 5}, {150, 24, 0}};

    struct Planet final : core::Effect
    {
        PARAM(world, "Мир", core::Select{FSTR("Земля;Марс;Газовый гигант;Луна;Лава"), 0});
        PARAM(spin, "Вращение", 1, 100, 40);
        PARAM(sea, "Уровень моря", 1, 100, 50);
        PARAM(phase, "Фаза", 1, 100, 45);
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
            // One turn in 240 s at 1, in 12 s at 100. Accumulated in float per
            // frame rather than whole millihertz, which would make the slow
            // end of the slider step. The joystick adds up to half a turn a
            // second either way, eased so that letting go does not jerk.
            hand_ += (float(hand.x()) / 200.0f - hand_) * (float(dtMs) / 250.0f > 1.0f ? 1.0f : float(dtMs) / 250.0f);
            const float turns = 1.0f / core::sliderMapF(spin, 240.0f, 12.0f) + hand_;
            const float perMs = turns * 4294967.296f; // of a 2^32 turn
            ground_ += uint32_t(int64_t(perMs * float(dtMs)));
            // Clouds overtake the ground, and they slowly change shape.
            clouds_ += uint32_t(int64_t(perMs * 1.3f * float(dtMs)));
            const auto theta = uint16_t(ground_ >> 16);
            const auto thetaC = uint16_t(clouds_ >> 16);
            // Noise is periodic over 65536 units, so a wrapping 16-bit
            // coordinate drifts forever without a seam: ~40 units a second.
            morph_ += uint32_t(dtMs) * 10;
            const auto morph = uint16_t(morph_ >> 8);
            twinkle_.advance(dtMs, 700);

            // The sun's longitude from the front: 155 degrees (night but for
            // a sliver of dawn at the edge) at 1, 0 (noon) at 100. It wanders
            // 20 degrees either way over five minutes.
            sun_ += (float(hand.y()) - sun_) * (float(dtMs) / 250.0f > 1.0f ? 1.0f : float(dtMs) / 250.0f);
            int32_t sunDeg = 155 - (int32_t(phase) - 1) * 155 / 99 - int32_t(sun_ * 0.9f) +
                             ((int32_t(core::isin16(sunDrift_.advance(dtMs, 3))) * 20) >> 15);
            if (sunDeg < 0) sunDeg = 0;
            if (sunDeg > 170) sunDeg = 170;
            const auto beta = uint16_t(sunDeg * 65536 / 360);

            const auto w = uint8_t(world);
            const auto seaLevel = uint8_t(60 + (int32_t(sea) - 1) * 140 / 99);
            const bool lights = cities.on();
            // 3D noise is the expensive part (a thousand cycles a call, two
            // or three per pixel of the globe): each pixel is repainted every
            // third frame, a third of them a frame. The ground moves well
            // under a pixel in three frames, and the eye cannot tell. A new
            // world or the first frame is painted whole.
            if (w != shown_) fresh_ = true;
            shown_ = w;
            third_ = uint8_t(third_ == 2 ? 0 : third_ + 1);

            const int32_t gS = core::isin16(theta), gC = core::icos16(theta);
            const int32_t cS = core::isin16(thetaC), cC = core::icos16(thetaC);
            const int32_t sS = core::isin16(beta), sC = core::icos16(beta);
            const uint8_t* ap = kAirRgb[w < 5 ? w : 0];
            const CRGB air(CORE_READ_BYTE(ap), CORE_READ_BYTE(ap + 1), CORE_READ_BYTE(ap + 2));

            for (uint8_t y = 0; y < kRows; ++y)
            {
                // This frame's third: every third pixel along the row, offset by
                // row and frame, so the three thirds tile the lamp diagonally.
                const uint8_t first = fresh_ ? 0 : uint8_t((3 - (y + third_) % 3) % 3);
                const uint8_t stride = fresh_ ? 1 : 3;
                for (uint8_t x = first; x < kCols; x = uint8_t(x + stride))
                {
                    const auto i = uint16_t(y * kCols + x);
                    const bool right = x >= kCols / 2;
                    const auto* gp = reinterpret_cast<const uint8_t*>(&kGlobe.p[y][right ? kCols - 1 - x : x]);
                    const int32_t left = int8_t(CORE_READ_BYTE(gp));
                    const int32_t nx = right ? -left : left;
                    const int32_t ny = int8_t(CORE_READ_BYTE(gp + 1));
                    const int32_t nz = int8_t(CORE_READ_BYTE(gp + 2));
                    const int32_t off = int8_t(CORE_READ_BYTE(gp + 3));

                    CRGB c = CRGB::Black;
                    if (off >= -8)
                    {
                        // Out in space: stars, and the air near the edge.
                        const uint8_t star = hash8(x, y);
                        if (star < 22)
                        {
                            const uint8_t v = core::osc8(uint16_t(twinkle_.get() + star * 5000), 12, uint8_t(30 + star * 5));
                            c = CRGB(v, v, v);
                        }
                    }
                    // Sunlight on it, with a soft terminator; the sun stands a
                    // little above the equator, so the top edge catches it.
                    const int32_t l = ((nx * sS + nz * sC) >> 15) + ny / 4;
                    const int32_t day = l < -20 ? 0 : (l > 70 ? 255 : (l + 20) * 255 / 90);

                    if (off < 8)
                    {
                        bool emissive = false;
                        const int32_t x2 = (nx * gC - nz * gS) >> 15, z2 = (nz * gC + nx * gS) >> 15;
                        CRGB g;
                        switch (w)
                        {
                            case kMars: g = mars(x2, ny, z2, seaLevel); break;
                            case kGiant: g = giant(x2, ny, z2, morph); break;
                            case kMoon: g = moon(x2, ny, z2, seaLevel); break;
                            case kLava: g = lava(x2, ny, z2, morph, emissive); break;
                            default:
                                g = earth(x2, ny, z2, (nx * cC - nz * cS) >> 15, (nz * cC + nx * cS) >> 15, seaLevel, morph,
                                          lights, uint8_t(day), i, emissive);
                                break;
                        }
                        // A trace of earthshine keeps the night side in view.
                        if (!emissive) g.nscale8(uint8_t(day < 16 ? 16 : day));
                        const int32_t cover = (8 - off) * 16;
                        c = cover >= 255 ? g : blend(c, g, uint8_t(cover));
                    }
                    // The air: brightest on the edge, fading outwards into
                    // space and, quicker, inwards over the ground.
                    const int32_t thick = off >= 0 ? kAir - off : kAir + off * 2;
                    if (thick > 0)
                    {
                        auto a = uint8_t(thick * 255 / kAir);
                        // Gone by the back, where the day side's air would
                        // meet the night side's.
                        const uint8_t back = right ? uint8_t(kCols - 1 - x) : x;
                        if (back < 3) a = scale8(a, uint8_t(40 + back * 70));
                        c += CRGB(air).nscale8(scale8(scale8(a, a), uint8_t(day < 40 ? 40 : day)));
                    }
                    f.at(x, y) = c;
                }
            }
            fresh_ = false;
        }

    private:
        static uint8_t hash8(uint8_t x, uint8_t y)
        {
            uint16_t v = uint16_t(x * 131 + y * 251 + 7);
            v ^= v >> 5;
            v *= 2053;
            return uint8_t(v >> 7);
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

        // The ground at (x, y, z) under the clouds at (cx, y, cz).
        CRGB earth(int32_t x, int32_t y, int32_t z, int32_t cx, int32_t cz, uint8_t seaLevel, uint16_t morph, bool lights,
                   uint8_t day, uint16_t i, bool& emissive) const
        {
            const uint8_t h = height(x, y, z, 0);
            CRGB c;
            const bool land = h >= seaLevel;
            if (!land)
            {
                // Deep blue to shallow turquoise near the coast.
                const auto depth = uint8_t(uint16_t(h) * 255 / seaLevel);
                c = blend(CRGB(0, 10, 70), CRGB(0, 60, 110), scale8(depth, depth));
            }
            else
            {
                const auto e = uint8_t((uint16_t(h - seaLevel) * 255) / (256 - seaLevel));
                c = e < 110 ? blend(CRGB(8, 90, 10), CRGB(80, 90, 8), uint8_t(e * 255 / 110))
                            : blend(CRGB(80, 90, 8), CRGB(140, 60, 14), uint8_t((e - 110) * 255 / 145));
            }
            // Clouds: stretched along the latitude, drifting and slowly
            // changing shape.
            const uint8_t cl = inoise8(uint16_t(cx * 3 + 40000), uint16_t(y * 7 + 9000), uint16_t(cz * 3 + morph));
            const uint8_t cover = qsub8(cl, 145);
            if (cover) c = blend(c, CRGB(130, 145, 170), cover > 63 ? 255 : uint8_t(cover * 4));
            if (lights && land && day < 96)
            {
                // Cities: lit on the land where the sun is not, each
                // shimmering on its own slow phase.
                const uint8_t m = inoise8(uint16_t(x * 11 + 20000), uint16_t(y * 11), uint16_t(z * 11 + 5000));
                if (m > 146)
                {
                    const uint8_t glow = scale8(uint8_t(qsub8(m, 146) * 5 > 255 ? 255 : qsub8(m, 146) * 5), uint8_t(255 - day * 8 / 3));
                    const uint8_t shimmer = core::osc8(uint16_t(twinkle_.get() * 3 + i * 2654), 190, 255);
                    c.nscale8(uint8_t(day < 16 ? 16 : day));
                    c += CRGB(255, 130, 30).nscale8(scale8(scale8(glow, shimmer), uint8_t(255 - cover)));
                    emissive = true; // already lit
                }
            }
            return c;
        }

        static CRGB mars(int32_t x, int32_t y, int32_t z, uint8_t seaLevel)
        {
            const uint8_t h = height(x, y, z, 5000, 5);
            const int32_t lat = (y < 0 ? -y : y) + (int32_t(h) - 128) / 8;
            if (lat > 118) return CRGB(170, 150, 130);
            // Dark plains below "sea level", rust and ochre above.
            if (h < seaLevel) return blend(CRGB(60, 12, 2), CRGB(120, 28, 4), uint8_t(uint16_t(h) * 255 / seaLevel));
            return blend(CRGB(170, 48, 6), CRGB(230, 96, 24), uint8_t((uint16_t(h - seaLevel) * 255) / (256 - seaLevel)));
        }

        static CRGB giant(int32_t x, int32_t y, int32_t z, uint16_t morph)
        {
            // Bands of latitude, their edges stirred by noise.
            const uint8_t turb = inoise8(uint16_t(x * 4 + 32768), uint16_t(y * 12 + 32768), uint16_t(z * 4 + morph / 2));
            // Two pairs of wide bands, cream against rust.
            const auto lat = uint8_t(y * 2 + (turb >> 3));
            const uint8_t band = core::isin8(lat);
            CRGB c = blend(CRGB(150, 50, 8), CRGB(240, 160, 70), scale8(band, band));
            // Narrow dark belts at twice the frequency.
            const uint8_t belt = core::isin8(uint8_t(lat * 2 + 40));
            c = blend(c, CRGB(90, 26, 4), scale8(scale8(belt, belt), 170));
            // The great red storm: an oval north of the equator, where the
            // lamp shows it (the south is out of sight below), wider than
            // tall: about 6 x 4 px when it faces the viewer.
            const int32_t dx = x * 3;
            const int32_t dy = (y - 55) * 5;
            if (z > 10)
            {
                const int32_t d2 = dx * dx + dy * dy;
                if (d2 < 120 * 120)
                {
                    const auto k = uint8_t(255 - d2 / 57); // 120^2 / 255
                    c = blend(c, CRGB(210, 24, 4), qadd8(k, k));
                }
            }
            return c;
        }

        static CRGB moon(int32_t x, int32_t y, int32_t z, uint8_t seaLevel)
        {
            const uint8_t h = height(x, y, z, 24000, 4);
            // Grey highlands, darker maria, pocked by small craters.
            const uint8_t base = h < seaLevel ? uint8_t(45 + h / 5) : uint8_t(120 + (h - seaLevel) / 3);
            const uint8_t pit = inoise8(uint16_t(x * 14 + 32768), uint16_t(y * 14 + 32768), uint16_t(z * 14 + 32768));
            const uint8_t g = pit > 150 ? qsub8(base, uint8_t(pit - 150)) : base;
            return CRGB(g, scale8(g, 205), scale8(g, 140)) /* warm: bare white LEDs are blue */;
        }

        static CRGB lava(int32_t x, int32_t y, int32_t z, uint16_t morph, bool& emissive)
        {
            // Cracks are where the noise crosses its middle: thin glowing
            // seams that slowly shift as the crust moves.
            const uint8_t h = inoise8(uint16_t(x * 3 + 32768), uint16_t(y * 3 + 32768), uint16_t(z * 3 + morph / 2));
            const uint8_t d = h > 128 ? uint8_t(h - 128) : uint8_t(128 - h);
            const CRGB crust(uint8_t(24 + h / 10), uint8_t(4 + h / 40), 2);
            if (d >= 28) return crust;
            // Hot in the middle of the seam, fading into the crust at its
            // edge: a hard edge would blink as a seam slides across a pixel.
            emissive = true;
            const auto k = uint8_t((28 - d) * 9);
            return blend(crust, HeatColor(uint8_t(70 + k / 5)), k);
        }

        uint32_t ground_ = 0; // spin, 2^32 per turn
        uint32_t clouds_ = 0;
        float hand_ = 0;      // joystick spin, eased, turns a second
        float sun_ = 0;       // joystick sun offset, eased, -100..100
        core::Phase twinkle_, sunDrift_;
        uint32_t morph_ = 0; // noise units x256
        uint8_t shown_ = 0xFF; // the world last painted
        uint8_t third_ = 0;
        bool fresh_ = true;
    };
}

REGISTER_EFFECT(Planet, "Планета", Sky)
