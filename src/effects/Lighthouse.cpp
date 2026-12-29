// A lighthouse at night: a slim striped tower on a dark rock, to the left of the
// front so that there is open sky for its beam, and the beam going slowly round
// the whole tube, a soft wedge that washes the faint stars out as it passes.
//
// The beam is what a viewer of a turning light sees, unrolled: a lobe that
// circles the lamp at an even pace, and behind it the length of the beam back
// to the tower, longest when the light points sideways and nothing when it
// points at the viewer or straight away. Coming towards the viewer it passes
// overhead and going away it sinks to the horizon, so the wedge swings as well
// as grows.
//
// Own idea and implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Fixed.h"
#include "core/Flash.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    using core::Q8;

    constexpr uint8_t kSea = 3;                    // rows of water
    constexpr Q8 kTowerX = core::q8(5.5);
    constexpr Q8 kLampY = core::q8(11.5);          // the middle of the lamp room
    constexpr Q8 kLobe = core::q8(4.0);            // half width of the circling light

    // Sky at the horizon and at the top, water, the beam; how thick the mist is.
    enum : uint8_t { kLow, kHigh, kWater, kBeam, kLooks };
    constexpr uint8_t kMoods = 3;
    const uint8_t kLook[kMoods][kLooks][3] CORE_PROGMEM = {
        {{1, 3, 10}, {0, 0, 3}, {1, 5, 12}, {255, 146, 46}},      // Ясная ночь
        {{6, 8, 12}, {2, 3, 6}, {3, 7, 11}, {255, 146, 46}},    // Туман
        {{40, 9, 2}, {2, 1, 9}, {8, 4, 10}, {255, 142, 42}},   // Сумерки
    };
    const uint8_t kMist[kMoods] CORE_PROGMEM = {215, 235, 215};

    // The rock and the tower from the water up: half the width of each row in
    // 1/16 px and what it is made of. A dark gallery parts the lamp room from
    // the shaft; without it the whole reads as a floor lamp.
    constexpr uint8_t kFoot = 1;
    constexpr uint8_t kRows = 13;
    enum : uint8_t { kRock, kWhite, kRed, kRoom, kRoof };
    const uint8_t kShape[kRows][2] CORE_PROGMEM = {
        {52, kRock},  {44, kRock}, {32, kRock}, {25, kWhite}, {23, kWhite}, {21, kRed},  {20, kRed},
        {18, kWhite}, {16, kWhite}, {19, kRock}, {17, kRoom},  {17, kRoom},  {10, kRoof}};

    // Fixed stars, x and y, none behind the tower.
    constexpr uint8_t kStars = 9;
    const uint8_t kStarAt[kStars][2] CORE_PROGMEM = {{8, 14}, {11, 11}, {9, 7}, {12, 15}, {14, 9},
                                                     {15, 13}, {1, 11}, {2, 15}, {3, 8}};

    struct Lighthouse final : core::Effect
    {
        PARAM(mood, "Настроение", core::Select{FSTR("Ясная ночь;Туман;Сумерки"), 0});
        PARAM(speed, "Скорость луча", 1, 100, 45);

        void begin(core::Frame& f) override
        {
            f.clear();
            turn_.set(random16());
            for (core::Phase& p : swell_) p.set(random16());
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const int16_t s = speed;
            if (s != speedSeen_)
            {
                speedSeen_ = s;
                turnMilliHz_ = core::sliderMap(s, 25, 260);
            }
            const uint16_t beam = turn_.advance(dtMs, turnMilliHz_);
            swell_[0].advance(dtMs, 83);
            swell_[1].advance(dtMs, -57);
            swell_[2].advance(dtMs, 31);
            shine(beam);

            sky(f);
            stars(f);
            if (moodIndex() != 1) star(f, dtMs); // nobody sees one through fog
            ship(f, dtMs);
            sea(f);
            tower(f, beam);
        }

    private:
        CRGB look(uint8_t which) const
        {
            const uint8_t* p = kLook[moodIndex()][which];
            return CRGB(CORE_READ_BYTE(p), CORE_READ_BYTE(p + 1), CORE_READ_BYTE(p + 2));
        }

        uint8_t moodIndex() const
        {
            const auto m = uint8_t(int(mood));
            return m < kMoods ? m : 0;
        }

        // The night under the beam gives way to it: warm light simply added to
        // blue comes out a dusty pink.
        static CRGB light(CRGB under, CRGB beam, uint8_t v)
        {
            under.nscale8(uint8_t(255 - v));
            return under + beam.nscale8(v);
        }

        // Light of the beam over each column, and the lamp room's flare.
        void shine(uint16_t beam)
        {
            // Where the beam points, in columns from the tower: -8..8, front 0.
            const Q8 at = int16_t(beam) >> 4;
            const int32_t sine = core::isin16(beam);
            const auto length = uint8_t(((sine * sine) >> 16) * 200 >> 14);
            const Q8 open = moodIndex() == 1 ? core::q8(1.7) : core::q8(0.8); // fog spreads the light
            const int32_t facing = core::icos16(beam);
            for (uint8_t x = 0; x < MATRIX_WIDTH; ++x)
            {
                const Q8 off = core::dxWrapQ8(core::q8(int(x)) - kTowerX);
                const Q8 gap = abs(core::dxWrapQ8(off - at));
                uint8_t v = gap < kLobe ? ease8InOutQuad(uint8_t(255 - (gap * 255) / kLobe)) : 0;
                // The beam's own length, on the side it points to.
                const bool side = (off > 0) == (at > 0);
                if (side && abs(off) < abs(at)) v = qadd8(v, scale8(length, uint8_t(255 - v)));
                light_[x] = scale8(v, uint8_t(255 - abs(off) / 16)); // fainter far out
                fall_[x] = uint16_t(65280 / (open + (abs(off) * 7) / 16));
                axis_[x] = int16_t(kLampY + ((facing * (abs(off) / 3)) >> 15));
            }
        }

        void sky(core::Frame& f) const
        {
            const CRGB low = look(kLow);
            const CRGB high = look(kHigh);
            const CRGB beam = look(kBeam);
            const uint8_t mist = CORE_READ_BYTE(&kMist[moodIndex()]);
            const uint8_t d0 = uint8_t(swell_[2].get() >> 8);
            const uint8_t d1 = uint8_t(swell_[1].get() >> 8);
            for (uint8_t y = kSea; y < f.height(); ++y)
            {
                const CRGB base = blend(low, high, qmul8(uint8_t(y - kSea), 26));
                                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    CRGB c = base;
                    if (light_[x] != 0)
                    {
                        const Q8 dy = abs(core::q8(int(y)) - axis_[x]);
                        const uint32_t q = (uint32_t(dy) * fall_[x]) >> 8;
                        if (q < 255)
                        {
                            // Mist in slow banks, so the beam is not a slab.
                            const uint8_t bank = uint8_t((core::isin8(uint8_t(x * 16 + y * 23 + d0)) >> 1) +
                                                         (core::isin8(uint8_t(x * 32 - y * 17 + d1)) >> 1));
                            // A flat core and a soft edge: a wedge, not a glow.
                            const uint8_t edge = uint8_t(255 - q);
                            uint8_t v = scale8(light_[x], ease8InOutQuad(qadd8(edge, edge)));
                            v = scale8(v, uint8_t(165 + scale8(bank, 90)));
                            v = scale8(v, mist);
                            c = light(c, beam, v);
                        }
                    }
                    f.at(x, y) = c;
                }
            }
        }

        // Faint, slow, and washed out by whatever light is over them.
        void stars(core::Frame& f) const
        {
            const uint8_t t = uint8_t(swell_[0].get() >> 8);
            const uint8_t most = moodIndex() == 1 ? 12 : 36;
            for (uint8_t i = 0; i < kStars; ++i)
            {
                CRGB& px = f.at(CORE_READ_BYTE(&kStarAt[i][0]), CORE_READ_BYTE(&kStarAt[i][1]));
                uint8_t v = scale8(most, uint8_t(150 + scale8(core::isin8(uint8_t(t + i * 71)), 105)));
                v = scale8(v, uint8_t(255 - qadd8(px.r, qadd8(px.r, px.r))));
                px += CRGB(scale8(v, 190), scale8(v, 205), v);
            }
        }

        // Soft at both ends of a passage: 0 at the start and the end, full
        // after `edge` of 65536.
        static uint8_t fadeEnds(uint32_t at, uint32_t edge)
        {
            const uint32_t left = at < 65536 - at ? at : 65536 - at;
            return left >= edge ? 255 : ease8InOutCubic(uint8_t((left * 255) / edge));
        }

        // A ship far out: its light creeps half way round the horizon, passes
        // behind the tower and is gone for half a minute or so.
        void ship(core::Frame& f, uint16_t dtMs)
        {
            if (shipWait_ > dtMs)
            {
                shipWait_ -= dtMs;
                return;
            }
            shipWait_ = 0;
            shipAt_ += dtMs;
            if (shipAt_ >= kShipMs)
            {
                shipAt_ = 0;
                shipWait_ = 20000u + random16(50000);
                shipLeft_ = random8() & 1;
                return;
            }
            const uint32_t at = shipAt_;
            const Q8 way = Q8((at * uint32_t(core::q8(13))) >> 16) - core::q8(6.5);
            const Q8 x = kTowerX + (shipLeft_ ? -way : way);
            const uint8_t v = fadeEnds(at, 9000);
            core::pointWu(f, x, core::q8(int(kSea)), CRGB(150, 54, 6).nscale8(v), core::Blend::Max);
            core::pointWu(f, x + (shipLeft_ ? 330 : -330), core::q8(int(kSea)), CRGB(60, 20, 2).nscale8(v), core::Blend::Max);
        }

        // A star falls: a second and a half, once in a minute or so.
        void star(core::Frame& f, uint16_t dtMs)
        {
            if (starWait_ > dtMs)
            {
                starWait_ -= dtMs;
                return;
            }
            starWait_ = 0;
            if (starAt_ == 0) starX_ = uint8_t(random8(16));
            starAt_ = uint16_t(starAt_ + dtMs);
            if (starAt_ >= kStarMs)
            {
                starAt_ = 0;
                starWait_ = 25000u + random16(60000);
                return;
            }
            const uint32_t at = (uint32_t(starAt_) << 16) / kStarMs;
            const uint8_t v = fadeEnds(at, 26000);
            const Q8 way = Q8((at * uint32_t(core::q8(6))) >> 16);
            const Q8 x = core::q8(int(starX_)) + way;
            const Q8 y = core::q8(15.5) - way / 2;
            core::lineWu(f, x - core::q8(2.5), y + core::q8(1.25), x, y, CRGB(60, 70, 95).nscale8(v), core::Blend::Add);
            core::pointWu(f, x, y, CRGB(190, 200, 235).nscale8(v), core::Blend::Add);
        }

        // A dark band with thin cool glints, broken differently in every row;
        // only the beam makes them bright.
        void sea(core::Frame& f) const
        {
            const CRGB water = look(kWater);
            const uint8_t a = uint8_t(swell_[0].get() >> 8);
            const uint8_t b = uint8_t(swell_[1].get() >> 8);
            for (uint8_t y = 0; y < kSea; ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    // Two swells crossing, whole waves round the lamp.
                    const uint8_t w = uint8_t((core::isin8(uint8_t(x * 48 + y * 110 + a)) >> 1) +
                                              (core::isin8(uint8_t(x * 32 - y * 75 + b)) >> 1));
                    const uint8_t glint = w > 140 ? qmul8(uint8_t(w - 140), 3) : 0;
                    const uint8_t v = scale8(glint, uint8_t(18 + scale8(light_[x], 175)));
                    f.at(x, y) = water + CRGB(scale8(v, 150), scale8(v, 185), scale8(v, 190));
                }
        }

        void tower(core::Frame& f, uint16_t beam) const
        {
            // How much the lamp looks at the viewer: a soft flare once a turn.
            const int32_t facing = core::icos16(beam);
            const uint8_t flare = facing > 0 ? ease8InOutQuad(uint8_t(facing >> 7)) : 0;
            for (uint8_t r = 0; r < kRows; ++r)
            {
                CRGB c;
                switch (CORE_READ_BYTE(&kShape[r][1]))
                {
                case kRock: c = CRGB(2, 2, 3); break;
                case kWhite: c = CRGB(70, 44, 22); break;
                case kRed: c = CRGB(80, 4, 0); break;
                case kRoom: c = blend(CRGB(215, 96, 15), CRGB(255, 180, 84), flare); break;
                default: c = CRGB(30, 3, 1); break;
                }
                const Q8 half = Q8(CORE_READ_BYTE(&kShape[r][0])) * 16;
                for (int32_t x = core::q8Floor(kTowerX - half); x <= core::q8Floor(kTowerX + half) + 1; ++x)
                {
                    const Q8 a = half + 128 - abs(core::q8(int(x)) - kTowerX);
                    if (a > 0) core::plot(f, x, kFoot + r, c, core::Blend::Over, uint16_t(a > 256 ? 256 : a));
                }
            }
        }

        static constexpr uint32_t kShipMs = 65536; // a round 2^16, so its clock is its phase
        static constexpr uint16_t kStarMs = 1600;

        core::Phase turn_;
        core::Phase swell_[3];
        uint16_t fall_[MATRIX_WIDTH] = {};   // 1 / half thickness of the beam there
        int16_t axis_[MATRIX_WIDTH] = {};    // height of the beam's middle there
        uint8_t light_[MATRIX_WIDTH] = {};
        uint32_t shipAt_ = 0;
        uint32_t shipWait_ = 12000;
        uint32_t starWait_ = 30000;
        uint16_t starAt_ = 0;
        uint16_t turnMilliHz_ = 80;
        int16_t speedSeen_ = -1;
        uint8_t starX_ = 0;
        bool shipLeft_ = false;
    };
}

// store: Полосатая башня на тёмной скале и мягкий луч, который неторопливо обходит всю лампу и на миг прячет звёзды.
REGISTER_EFFECT(Lighthouse, "Маяк", Scenes)
