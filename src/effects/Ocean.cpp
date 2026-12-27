// Ocean: swells rolling past in three ranks, near ones big and quick, far ones
// low and slow, each with a lit crest and dark water under it; behind them a
// low sun or a moon and its glitter on the water.
//
// The sea is seen from the side, not from above: under the frosted shade the
// ripples of a surface seen from above blur into crossing beams of light,
// while a crest that heaves and rolls still reads as a wave.
//
// The lamp is a cylinder: every swell is a whole number of periods round it.
// Own implementation. The names of the first water choice and of the effect
// come from FastLED's Pacifica, which it used to be a port of.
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
    constexpr uint8_t kRanks = 3; // 0 is the nearest

    // Mean height of a rank's surface, and the size of its long and its short
    // wave, Q8 px. In flash, as bytes of 1/16 px.
    const uint8_t kRank[kRanks][3] CORE_PROGMEM = {{60, 30, 13}, {122, 20, 10}, {172, 5, 4}};
    // How bright a rank is: the far water is dimmer, for depth.
    const uint8_t kRankLight[kRanks] CORE_PROGMEM = {255, 170, 120};

    enum Part : uint8_t { kDeep, kCrest, kFoam, kGlow, kSky, kParts };
    const uint8_t kWaters[3][kParts][3] CORE_PROGMEM = {
        {{0, 7, 26}, {0, 84, 96}, {120, 190, 175}, {210, 72, 14}, {5, 5, 22}},   // Пацифика: dusk
        {{0, 20, 30}, {0, 130, 92}, {150, 210, 160}, {200, 110, 20}, {4, 13, 30}}, // Тропики: turquoise, golden evening
        {{0, 3, 18}, {10, 40, 96}, {110, 140, 190}, {90, 110, 150}, {2, 4, 20}},  // Ночь: the moon
    };

    CRGB part(uint8_t water, uint8_t p)
    {
        const uint8_t* c = kWaters[water][p];
        return CRGB(CORE_READ_BYTE(c), CORE_READ_BYTE(c + 1), CORE_READ_BYTE(c + 2));
    }

    struct Ocean final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(foam, "Пена", 1, 100, 50);
        PARAM(water, "Вода", core::Select{FSTR("Пацифика;Тропики;Ночь"), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t k = 0; k < kRanks; ++k)
            {
                long_[k].set(random16());
                short_[k].set(random16());
            }
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            // Every oscillator runs on one scaled clock, so the speed slider
            // slows the whole sea uniformly. The remainder carries over.
            if (int16_t(speed) != speedSeen_)
            {
                speedSeen_ = speed;
                mult_ = uint16_t(core::sliderMapF(speedSeen_, 0.25f, 4.0f) * 256.0f + 0.5f);
            }
            clock_ += uint32_t(dtMs) * mult_;
            const auto dt = uint16_t(clock_ >> 8);
            clock_ &= 0xFF;

            const uint8_t w = uint8_t(water) < 3 ? uint8_t(water) : 0;
            const CRGB deep = part(w, kDeep), crest = part(w, kCrest), foamC = part(w, kFoam);

            // The swell comes and goes: sets of big waves, then a lull.
            const int32_t swell = 150 + (swell_.advance(dt, 45) >> 9); // 0.6 .. 1.1

            // Heights of the ranks, Q8, and how far above the mean each is.
            // Periods round the lamp and rates are all different, and the
            // short wave runs the other way on the middle rank, so the shape
            // of a crest never repeats.
            core::Q8 top[kRanks][MATRIX_WIDTH];
            uint8_t caps[kRanks][MATRIX_WIDTH];
            for (uint8_t k = 0; k < kRanks; ++k)
            {
                const uint16_t a = long_[k].advance(dt, k == 0 ? 95 : (k == 1 ? -58 : 27));
                const uint16_t b = short_[k].advance(dt, k == 0 ? 131 : (k == 1 ? 83 : -44));
                const uint16_t heave = heave_[k].advance(dt, 61 + k * 22);
                const int32_t mean = CORE_READ_BYTE(&kRank[k][0]) * 16 + ((int32_t(core::isin16(heave)) * 120) >> 15);
                const int32_t la = CORE_READ_BYTE(&kRank[k][1]) * swell / 16; // Q8
                const int32_t sa = CORE_READ_BYTE(&kRank[k][2]) * swell / 16;
                for (uint8_t x = 0; x < MATRIX_WIDTH; ++x)
                {
                    const auto turn = uint16_t(x * (65536 / MATRIX_WIDTH));
                    const int32_t s1 = core::isin16(uint16_t(turn * (k == 2 ? 2 : 1) - a));
                    const int32_t s2 = core::isin16(uint16_t(turn * (k == 2 ? 3 : 2) - b));
                    const int32_t up = (la * s1 + sa * s2) >> 15;
                    top[k][x] = mean + up;
                    // Foam gathers on the highest part of a crest.
                    const int32_t c = up * 256 / (la + sa) - 60; // up to ~196
                    caps[k][x] = uint8_t(c <= 0 ? 0 : (c * int16_t(foam)) / 100);
                }
            }

            sky(f, w, dt);
            const uint16_t g = glitter_.advance(dt, 310);
            const CRGB glow = part(w, kGlow);

            for (uint8_t k = kRanks; k-- > 0;)
            {
                const uint8_t light = CORE_READ_BYTE(&kRankLight[k]);
                for (uint8_t x = 0; x < MATRIX_WIDTH; ++x)
                {
                    const core::Q8 t = top[k][x];
                    CRGB edge = blend(crest, foamC, caps[k][x]);
                    if (k != 0)
                    {
                        // The glitter path under the light: the middle columns
                        // of the far water, each shimmering on its own phase.
                        const int32_t off = x * 2 - 15; // half columns from the front
                        const int32_t near = 7 - (off < 0 ? -off : off);
                        if (near > 0)
                        {
                            // From water to glitter through the dark: teal and
                            // orange mixed half and half are grey.
                            const int32_t m = (near * core::osc8(uint16_t(g + x * 23000 + k * 9000), 0, 255)) >> 2; // 0..446
                            edge.nscale8(uint8_t(m > 200 ? 55 : 255 - m));
                            if (m > 100) edge += CRGB(glow).nscale8(uint8_t(m > 355 ? 255 : m - 100));
                        }
                    }
                    edge.nscale8(light);
                    CRGB low = deep;
                    low.nscale8(light);
                    // Down to the lowest this rank can be seen: the nearer one
                    // paints over the rest.
                    const int32_t from = core::q8Floor(t) + 1;
                    const int32_t to = k == 0 ? 0 : core::q8Floor(top[k - 1][x]);
                    for (int32_t y = from < f.height() ? from : f.height() - 1; y >= to && y >= 0; --y)
                    {
                        const core::Q8 under = t - core::q8(int(y)); // depth below the surface
                        if (under <= -256) continue;
                        CRGB c = edge;
                        if (under > 0)
                        {
                            // Light goes through the crest and is lost 3 px down.
                            const int32_t d = under > 768 ? 255 : under / 3;
                            c = blend(edge, low, ease8InOutQuad(uint8_t(d > 255 ? 255 : d)));
                            f.at(x, uint8_t(y)) = c;
                        }
                        else
                        {
                            CRGB& px = f.at(x, uint8_t(y));
                            px = blend(px, c, uint8_t(under + 255));
                        }
                    }
                }
            }
        }

    private:
        // The sky above the far water, warm around the low sun and dark away
        // from it, round to the back of the lamp.
        void sky(core::Frame& f, uint8_t w, uint16_t dt)
        {
            const CRGB glow = part(w, kGlow), dark = part(w, kSky);
            const uint8_t breath = core::osc8(breath_.advance(dt, 17), 190, 255);
            // The moon stands higher than the sun.
            const int32_t sunY = w == 2 ? core::q8(13.4) : core::q8(11.8);
            for (uint8_t y = 9; y < f.height(); ++y)
                for (uint8_t x = 0; x < MATRIX_WIDTH; ++x)
                {
                    const int32_t dx = (core::q8(int(x)) - core::q8(7.5)) >> 4; // 1/16 px
                    const int32_t dy = (core::q8(int(y)) - sunY) >> 4;
                    const int32_t d2 = dx * dx + dy * dy * 2;
                    // 1 / (1 + d2 / r2), r = 3 px; the disc on top of it.
                    const auto haze = uint8_t((uint32_t(breath) * 2304) / (2304 + uint32_t(d2)));
                    CRGB c = blend(dark, glow, scale8(haze, 150));
                    const int32_t disc = 900 - (dx * dx + dy * dy); // r ~ 1.5 px, soft
                    if (disc > 0) c = blend(c, w == 2 ? CRGB(180, 195, 230) : CRGB(255, 130, 40), uint8_t(disc > 510 ? 255 : disc / 2));
                    f.at(x, y) = c;
                }
        }

        core::Phase long_[kRanks], short_[kRanks], heave_[kRanks];
        core::Phase breath_, glitter_;
        core::Drift swell_;
        uint32_t clock_ = 0;
        uint16_t mult_ = 256;
        int16_t speedSeen_ = -1;
    };
}

REGISTER_EFFECT(Ocean, "Океан", Water)
