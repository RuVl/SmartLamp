// The window of a night train. The front of the lamp is the glass: a still
// moon, far hills, a nearer wood and a field sliding by, now and then a village
// with warm windows, now and then a platform lamp. The rest of the tube is the
// compartment: a sill, curtains, a wall in the half dark - and when a platform
// lamp goes past outside, its light walks round that wall the other way, which
// is the thing one remembers of a night on a train.
//
// The land is straight noise, not a ring: the wall hides the joint, so the
// view can scroll for ever and never has to come back to where it started.
//
// Own idea and implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Env.h"
#include "core/Fixed.h"
#include "core/Flash.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    using core::Q8;

    // The columns of the glass: what the front of the lamp shows.
    constexpr uint8_t kLeft = 4;
    constexpr uint8_t kRight = 11;
    constexpr uint8_t kSill = 2;
    constexpr Q8 kEnter = core::q8(15); // things outside come and go behind the curtains
    constexpr Q8 kLeave = core::q8(0);

    enum : uint8_t { kLow, kHigh, kHills, kWood, kField, kLooks };
    constexpr uint8_t kMoods = 3;
    const uint8_t kLook[kMoods][kLooks][3] CORE_PROGMEM = {
        {{13, 21, 40}, {0, 1, 4}, {2, 5, 14}, {0, 1, 2}, {20, 26, 38}},   // Зима
        {{11, 18, 32}, {0, 1, 5}, {2, 5, 12}, {0, 2, 1}, {5, 11, 4}},       // Лето
        {{96, 28, 4}, {5, 3, 16}, {30, 8, 10}, {4, 1, 3}, {15, 7, 8}},     // Сумерки
    };

    constexpr uint8_t kHouses = 3;

    // How much of the outer and the next column of the glass the curtains
    // cover, from the sill up: tied back half way, meeting the pelmet on top.
    const uint8_t kDrape[2][MATRIX_HEIGHT] CORE_PROGMEM = {
        {0, 0, 120, 90, 60, 40, 20, 0, 0, 20, 50, 90, 140, 200, 255, 255},
        {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 20, 60, 130, 230},
    };

    struct NightTrain final : core::Effect
    {
        PARAM(mood, "Настроение", core::Select{FSTR("Зима;Лето;Сумерки"), 0});
        PARAM(speed, "Скорость", 1, 100, 45);
        PARAM(cabin, "Свет в купе", 0, 100, 45);

        void begin(core::Frame& f) override
        {
            f.clear();
            way_ = uint32_t(random16()) << 12;
            seed_ = random8();
            lit_ = windowsLit();
            houseWait_ = uint32_t(random8(2, 9)) << 16;
            lampWait_ = 5000u + random16(15000);
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const int16_t s = speed;
            if (s != speedSeen_)
            {
                speedSeen_ = s;
                // What stands next to the track, px a second; the wood goes at
                // a quarter of it, the hills at a sixteenth.
                pace_ = uint16_t(core::sliderMapF(s, 0.6f, 8.0f) * 65.536f + 0.5f);
            }
            const uint32_t step = uint32_t(pace_) * dtMs; // Q16 px
            way_ += step;
            rock_ += dtMs;
            land(f);
            village(f, step / 4);
            const Q8 at = lamp(f, step, dtMs);
            compartment(f, at);
        }

    private:
        CRGB look(uint8_t which) const
        {
            uint8_t m = uint8_t(int(mood));
            if (m >= kMoods) m = 0;
            const uint8_t* p = kLook[m][which];
            return CRGB(CORE_READ_BYTE(p), CORE_READ_BYTE(p + 1), CORE_READ_BYTE(p + 2));
        }

        // A ridge's height at screen column x: noise read along the way.
        static int16_t ridge(uint32_t way, uint8_t x, uint8_t grain, uint16_t lane)
        {
            const uint32_t at = (way >> 8) + uint32_t(x) * 256;   // Q8 px
            return int16_t(int16_t(inoise8(uint16_t((at * grain) >> 8), lane)) - 128);
        }

        static CRGB cover(CRGB under, CRGB c, Q8 top, uint8_t y)
        {
            const Q8 a = top - core::q8(int(y)) + 128;
            if (a <= 0) return under;
            return a >= 256 ? c : blend(under, c, uint8_t(a));
        }

        void land(core::Frame& f) const
        {
            const CRGB low = look(kLow), high = look(kHigh);
            const CRGB hills = look(kHills), wood = look(kWood), field = look(kField);
            // The carriage rocks: a fifth of a pixel, on two beats that never meet.
            const Q8 rock = (int32_t(core::isin16(uint16_t(rock_ * 21))) + core::isin16(uint16_t(rock_ * 13))) >> 10;
            for (uint8_t x = kLeft; x <= kRight; ++x)
            {
                const Q8 hillTop = core::q8(8.6) + ridge(way_ / 16, x, 50, 1000) * 10;
                // Tree tops on top of a much longer wave: a minute of forest,
                // a minute of open field with the hills in sight.
                const Q8 woodTop = rock + core::q8(6.0) + ridge(way_ / 4, x, 9, 40000) * 11 +
                                   ridge(way_ / 4, x, 76, 9000) * 12;
                const Q8 fieldTop = rock + core::q8(3.4) + ridge(way_ / 4 + (way_ / 8), x, 30, 20000) * 4;
                for (uint8_t y = kSill; y < f.height(); ++y)
                {
                    CRGB c = blend(low, high, y > 5 ? qmul8(uint8_t(y - 5), 34) : 0);
                    c = cover(c, hills, hillTop, y);
                    c = cover(c, wood, woodTop, y);
                    c = cover(c, field, fieldTop, y);
                    f.at(x, y) = c;
                }
            }
            core::discWu(f, core::q8(9.5), core::q8(11.5), core::q8(1.15), CRGB(120, 128, 140), core::Blend::Max);
        }

        void village(core::Frame& f, uint32_t step)
        {
            if (houseWait_ > step)
            {
                houseWait_ -= step;
                return;
            }
            houseWait_ = 0;
            houseX_ += int32_t(step);
            const Q8 first = kEnter - (houseX_ >> 8);
            const Q8 last = first + kHouses * core::q8(4);
            if (last < kLeave)
            {
                houseX_ = 0;
                houseWait_ = uint32_t(random8(6, 26)) << 16; // px of wood
                seed_ = random8();
                lit_ = windowsLit();
                return;
            }
            for (uint8_t i = 0; i < kHouses; ++i)
            {
                const uint8_t r = uint8_t(seed_ * (i * 2 + 1) + i * 83);
                if (i >= lit_) break;
                const Q8 x = first + i * core::q8(3.4) + (r & 127);
                if (x < kLeave || x > kEnter) continue;
                const Q8 y = core::q8(3.2) + (r >> 5) * 40;
                core::discWu(f, x, y, core::q8(0.75), CRGB(255, 112, 14), core::Blend::Over);
            }
        }

        // A village sleeps at night: one window is left on.
        uint8_t windowsLit() const
        {
            const core::Clock& c = core::env().clock;
            if (!c.valid || (c.hour >= 6 && c.hour < 23)) return kHouses;
            return 1;
        }

        // Returns where the platform lamp is, or a place out of sight.
        Q8 lamp(core::Frame& f, uint32_t step, uint16_t dtMs)
        {
            if (lampWait_ > dtMs)
            {
                lampWait_ -= dtMs;
                return core::q8(40);
            }
            lampWait_ = 0;
            lampX_ += int32_t(step);
            const Q8 x = core::q8(17) - (lampX_ >> 8);
            if (x < -core::q8(2))
            {
                lampX_ = 0;
                // Mostly alone; sometimes a platform with two or three.
                lampWait_ = random8() < 80 ? 1 : 14000u + random16(40000);
                return core::q8(40);
            }
            for (uint8_t y = kSill; y < 9; ++y)
                core::pointWu(f, x, core::q8(int(y)), CRGB(22, 9, 2), core::Blend::Over);
            core::discWu(f, x, core::q8(9.6), core::q8(1.4), CRGB(255, 140, 34), core::Blend::Over);
            return x;
        }

        void compartment(core::Frame& f, Q8 lampAt) const
        {
            const auto level = uint8_t(20 + (int(cabin) * 235) / 100);
            // The lamp's light on the wall goes round the other way, and is
            // strongest when the lamp is right before the window.
            const Q8 off = lampAt - core::q8(7.5);
            const Q8 patch = core::q8(15.5) - (off * 3) / 4;
            const uint8_t bright = abs(off) < core::q8(8) ? ease8InOutQuad(uint8_t(255 - abs(off) / 8)) : 0;
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                uint8_t shine = 0;
                const Q8 d = abs(core::dxWrapQ8(core::q8(int(x)) - patch));
                if (bright != 0 && d < core::q8(5))
                    shine = scale8(bright, ease8InOutQuad(uint8_t(255 - (d * 51) / 256)));
                // Columns from the edge of the glass; 0 and 1 are its own.
                const uint8_t in = x < kLeft || x > kRight ? 255 : uint8_t(x < 8 ? x - kLeft : kRight - x);
                const auto wall = uint8_t(abs(core::dxWrapQ8(core::q8(int(x)) - core::q8(15.5))) >> 6); // 1/4 px
                for (uint8_t y = 0; y < f.height(); ++y)
                {
                    uint8_t cover = 255;
                    if (y >= kSill && in != 255)
                    {
                        if (in > 1) continue;
                        cover = CORE_READ_BYTE(&kDrape[in][y]);
                        if (cover == 0) continue;
                    }
                    CRGB c;
                    if (y < kSill) c = CRGB(104, 40, 6);                                       // sill
                    else if (x >= 2 && x <= 13) c = (x & 1) ? CRGB(86, 9, 1) : CRGB(52, 5, 1); // curtain, in folds
                    else
                    {
                        // The wall, round its own small lamp.
                        const auto r = uint8_t(wall * 6 + abs(int(y) - 10) * 22);
                        c = CRGB(150, 62, 12).nscale8(uint8_t(255 - r));
                    }
                    c.nscale8(level);
                    if (shine != 0) c += CRGB(150, 74, 18).nscale8(scale8(shine, uint8_t(255 - abs(int(y) - 9) * 20)));
                    CRGB& px = f.at(x, y);
                    px = cover == 255 ? c : blend(px, c, cover);
                }
            }
        }

        uint32_t way_ = 0;
        uint32_t rock_ = 0;
        uint32_t houseWait_ = 0; // Q16 px of wood
        uint32_t lampWait_ = 0;
        int32_t lampX_ = 0;
        int32_t houseX_ = 0;
        uint16_t pace_ = 100;
        int16_t speedSeen_ = -1;
        uint8_t seed_ = 0;
        uint8_t lit_ = kHouses; // decided out of sight, so none snaps off in view
    };
}

REGISTER_EFFECT(NightTrain, "Ночной поезд", Scenes)
