// A lighthouse at night: a striped tower with a warm lamp room on the front of
// the lamp, and its beam going slowly round the whole tube, lighting the mist
// it passes through and the crests of a slow swell below.
//
// The beam is what a viewer of a turning light sees, unrolled: a soft lobe that
// circles the lamp at an even pace, and behind it the length of the beam back
// to the tower, longest when the light points sideways and nothing when it
// points at the viewer or straight away. So on the front it grows out of the
// lamp room, swings past and is gone, and the back sees it arrive and leave.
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

    constexpr uint8_t kSea = 4;                    // rows of water
    constexpr Q8 kTowerX = core::q8(7.5);
    constexpr Q8 kLampY = core::q8(11.5);          // the middle of the lamp room
    constexpr Q8 kLobe = core::q8(4.5);            // half width of the circling light

    // Sky at the horizon and at the top, water, the beam; how thick the mist is.
    enum : uint8_t { kLow, kHigh, kWater, kBeam, kLooks };
    constexpr uint8_t kMoods = 3;
    const uint8_t kLook[kMoods][kLooks][3] CORE_PROGMEM = {
        {{3, 6, 18}, {0, 1, 4}, {0, 9, 22}, {255, 158, 62}},      // Ясная ночь
        {{9, 11, 16}, {3, 4, 8}, {4, 10, 16}, {255, 158, 62}},    // Туман
        {{58, 14, 4}, {5, 3, 16}, {14, 7, 18}, {255, 150, 55}},   // Сумерки
    };
    const uint8_t kMist[kMoods] CORE_PROGMEM = {165, 235, 175};

    // The tower from the rock up, rows 3..13: how much of columns 7|8 and of
    // 6|9 it covers, and whether the band is red.
    constexpr uint8_t kFoot = 3;
    constexpr uint8_t kRows = 11;
    const uint8_t kSide[kRows] CORE_PROGMEM = {255, 220, 150, 120, 90, 60, 35, 20, 80, 80, 10};
    enum : uint8_t { kRock, kWhite, kRed, kRoom, kRoof };
    const uint8_t kPart[kRows] CORE_PROGMEM = {kRock, kRock,  kWhite, kWhite, kRed, kRed,
                                               kWhite, kWhite, kRoom,  kRoom,  kRoof};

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
            const Q8 open = moodIndex() == 1 ? core::q8(2.4) : core::q8(1.3); // fog spreads the light
            for (uint8_t x = 0; x < MATRIX_WIDTH; ++x)
            {
                const Q8 off = core::dxWrapQ8(core::q8(int(x)) - kTowerX);
                const Q8 gap = abs(core::dxWrapQ8(off - at));
                uint8_t v = 0;
                if (gap < kLobe)
                {
                    const auto t = uint8_t(255 - (gap * 255) / kLobe);
                    v = ease8InOutQuad(t);
                }
                // The beam's own length, on the side it points to.
                const bool side = (off > 0) == (at > 0);
                if (side && abs(off) < abs(at)) v = qadd8(v, scale8(length, uint8_t(255 - v)));
                light_[x] = v;
                const Q8 half = open + abs(off) / 2;
                fall_[x] = uint16_t(65280 / half);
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
                const Q8 dy = abs(core::q8(int(y)) - kLampY);
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    CRGB c = base;
                    if (light_[x] != 0)
                    {
                        const uint32_t q = (uint32_t(dy) * fall_[x]) >> 8;
                        if (q < 255)
                        {
                            // Mist in slow banks, so the beam is not a slab.
                            const uint8_t bank = uint8_t((core::isin8(uint8_t(x * 16 + y * 23 + d0)) >> 1) +
                                                         (core::isin8(uint8_t(x * 32 - y * 17 + d1)) >> 1));
                            uint8_t v = scale8(light_[x], ease8InOutQuad(uint8_t(255 - q)));
                            v = scale8(v, uint8_t(150 + scale8(bank, 105)));
                            v = scale8(v, mist);
                            c = light(c, beam, v);
                        }
                    }
                    f.at(x, y) = c;
                }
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
        // behind the tower and is gone for a minute or two.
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
            core::pointWu(f, x, core::q8(int(kSea)), CRGB(230, 84, 10).nscale8(v), core::Blend::Max);
            core::pointWu(f, x + (shipLeft_ ? 330 : -330), core::q8(int(kSea)), CRGB(120, 40, 4).nscale8(v), core::Blend::Max);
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

        void sea(core::Frame& f) const
        {
            const CRGB water = look(kWater);
            const CRGB beam = look(kBeam);
            const uint8_t a = uint8_t(swell_[0].get() >> 8);
            const uint8_t b = uint8_t(swell_[1].get() >> 8);
            for (uint8_t y = 0; y < kSea; ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    // Two swells crossing, whole waves round the lamp.
                    const uint8_t w = uint8_t((core::isin8(uint8_t(x * 32 + y * 60 + a)) >> 1) +
                                              (core::isin8(uint8_t(x * 48 - y * 45 + b)) >> 1));
                    const uint8_t crest = scale8(w, w);
                    CRGB c = water;
                    c.nscale8(uint8_t(90 + scale8(crest, 165)));
                    const uint8_t v = scale8(scale8(light_[x], crest), 170);
                    c = light(c, beam, v);
                    // The lamp room's own warm streak under the tower.
                    if (x >= 6 && x <= 9)
                    {
                        const uint8_t g = scale8(crest, x == 7 || x == 8 ? 90 : 34);
                        c += CRGB(g, scale8(g, 110), scale8(g, 24));
                    }
                    f.at(x, y) = c;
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
                switch (CORE_READ_BYTE(&kPart[r]))
                {
                case kRock: c = CRGB(5, 5, 7); break;
                case kWhite: c = CRGB(74, 46, 22); break;
                case kRed: c = CRGB(84, 4, 0); break;
                case kRoom: c = blend(CRGB(225, 100, 16), CRGB(255, 180, 84), flare); break;
                default: c = CRGB(36, 3, 1); break;
                }
                const auto y = uint8_t(kFoot + r);
                const uint8_t side = CORE_READ_BYTE(&kSide[r]);
                f.at(7, y) = c;
                f.at(8, y) = c;
                nblend(f.at(6, y), c, side);
                nblend(f.at(9, y), c, side);
                if (r == 0)
                {
                    nblend(f.at(5, y), c, 200);
                    nblend(f.at(10, y), c, 200);
                }
            }
        }

        static constexpr uint32_t kShipMs = 65536; // a round 2^16, so its clock is its phase
        static constexpr uint16_t kStarMs = 1600;

        core::Phase turn_;
        core::Phase swell_[3];
        uint16_t fall_[MATRIX_WIDTH] = {};   // 1 / half thickness of the beam there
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

REGISTER_EFFECT(Lighthouse, "Маяк", Scenes)
