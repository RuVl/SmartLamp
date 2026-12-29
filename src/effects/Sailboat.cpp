// A small sailing boat on a night sea, with a lantern at its stern.
//
// The boat stays at the front and the sea goes by under it: it rides over each
// swell, bow first, and the sail leans with it. The lantern is the one warm
// thing; it lights the foot of the sail and lays a broken path on the water.
// Every few minutes land goes past on the horizon, with one light on it.
// Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Flash.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    using core::Q8;

    constexpr uint8_t kStars = 9;
    constexpr Q8 kMast = core::q8(7.4);
    constexpr uint8_t kSea = 4;       // the level of still water
    constexpr uint8_t kSailRows = 9;

    // Sail to the right of the mast and jib to the left, from the boom up, Q4 px.
    const uint8_t kMain[kSailRows] CORE_PROGMEM = {46, 43, 38, 33, 27, 21, 15, 9, 4};
    const uint8_t kJib[kSailRows] CORE_PROGMEM = {42, 36, 30, 23, 16, 8, 0, 0, 0};

    // Sky at the top and at the horizon, water, crest, sail, sail in shadow.
    constexpr uint8_t kMoods = 3;
    const uint8_t kRgb[kMoods][6][3] CORE_PROGMEM = {
        {{1, 2, 12}, {4, 9, 30}, {0, 7, 24}, {10, 46, 74}, {210, 96, 26}, {74, 36, 26}},   // Ночь
        {{6, 4, 24}, {52, 14, 8}, {5, 5, 22}, {90, 34, 22}, {255, 140, 50}, {120, 40, 14}}, // Закат
        {{3, 8, 24}, {40, 26, 34}, {2, 14, 26}, {40, 66, 74}, {220, 130, 70}, {96, 54, 40}}, // Рассвет
    };

    struct Sailboat final : core::Effect
    {
        PARAM(mood, "Время", core::Select{FSTR("Ночь;Закат;Рассвет"), 0});
        PARAM(waves, "Волны", 0, 100, 45);
        PARAM(speed, "Скорость", 1, 100, 40);

        void begin(core::Frame& f) override
        {
            f.clear();
            coast_.set(20000);
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const int16_t sp = speed;
            if (sp != speedSeen_)
            {
                speedSeen_ = sp;
                rate_ = core::sliderMap(sp, 96, 1150);   // 256: the speeds named below
            }
            const uint32_t moved = uint32_t(rate_) * dtMs + rest_;
            rest_ = uint8_t(moved);
            const auto ms = uint16_t(moved >> 8);

            mood_ = uint8_t(mood) < kMoods ? uint8_t(mood) : 0;
            swell_.advance(ms, 130);
            chop_.advance(ms, 211);
            sky(f, ms);
            sea(f, false);
            boat(f);
            sea(f, true);
        }

    private:
        [[nodiscard]] CRGB tone(uint8_t which) const
        {
            const uint8_t* p = kRgb[mood_][which];
            return core::rgb(CORE_READ_BYTE(p), CORE_READ_BYTE(p + 1), CORE_READ_BYTE(p + 2));
        }

        // The surface at column x (Q8), px in Q8 about still water. Two swells
        // that both close round the lamp and share no period.
        [[nodiscard]] Q8 level(Q8 x) const
        {
            const auto a = uint16_t(x * 32);                       // two crests round the lamp
            const auto b = uint16_t(x * 48);                       // three
            const Q8 big = 40 + int16_t(waves) * 9 / 2;
            return core::q8Sin(uint16_t(a + swell_.get()), big) + core::q8Sin(uint16_t(b + chop_.get()), big / 2);
        }

        void sky(const core::Frame& f, uint16_t ms)
        {
            const CRGB top = tone(0);
            const CRGB low = tone(1);
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                const uint8_t up = y <= 4 ? 0 : uint8_t(y > 12 ? 255 : (y - 4) * 31);
                const CRGB c = blend(low, top, up);
                for (uint8_t x = 0; x < f.width(); ++x) f.at(x, y) = c;
            }
            const uint16_t tw = twinkle_.advance(ms, 25);
            for (uint8_t i = 0; i < (mood_ == 0 ? kStars : 0); ++i)
            {
                const int32_t x = core::wrapX(i * 7 + 3);
                const int32_t y = 15 - i * 5 % 7;
                if (x > 3 && x < 12 && y < 14) continue;      // beside the sail it is only a speck
                const uint8_t b = core::osc8(uint16_t(tw * (i + 2) + i * 13007), 30, 95);
                core::plot(f, x, y, CRGB(b, b, scale8(b, 225)), core::Blend::Max);
            }
            // The moon keeps to one side: the boat does not turn.
            if (mood_ == 0) core::discWu(f, core::q8(13), core::q8(12.5), core::q8(1.5), core::rgb(170, 160, 120), core::Blend::Max);

            // Land goes round once in three minutes and is not there half the
            // time: its height is a hump in the phase.
            const uint16_t at = coast_.advance(ms, 5);
            const CRGB rock = core::rgb(2, 6, 9);
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                const uint8_t hump = core::isin8(uint8_t(x * 16 + (at >> 8)));
                if (hump < 150) continue;
                const Q8 h = core::q8(kSea) + (hump - 150) * 5 + core::isin8(uint8_t(x * 80 + (at >> 6))) / 3;
                for (uint8_t y = kSea; core::q8(y) < h; ++y)
                {
                    const Q8 in = h - core::q8(y);
                    core::plot(f, x, y, rock, core::Blend::Over, uint16_t(in > 256 ? 256 : in));
                }
            }
            const Q8 home = Q8(uint16_t(16384 + 3000 - at) >> 4);
            core::pointWu(f, home, core::q8(5.2), core::rgb(190, 92, 14), core::Blend::Max);
        }

        // The far water behind the boat, or the near wave that its hull sits in.
        void sea(const core::Frame& f, bool near) const
        {
            const CRGB deep = tone(2);
            const CRGB crest = tone(3);
            const CRGB gold = core::rgb(255, 104, 10);
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                const Q8 h = near ? core::q8(kSea) - 200 + level(core::q8(x)) : core::q8(kSea) + 40 + level(core::q8(x) + 1100) / 2;
                Q8 off = core::dxWrapQ8(core::q8(x) - core::q8(9.4));
                if (off < 0) off = -off;
                for (uint8_t y = 0; core::q8(y) < h + 128; ++y)
                {
                    const Q8 in = h + 128 - core::q8(y);
                    // Light sits on the crest and is gone two rows down.
                    const uint8_t up = in > 640 ? 0 : uint8_t(255 - in * 255 / 640);
                    CRGB c = blend(deep, crest, near ? scale8(up, 170) : scale8(up, 70));
                    if (near && off < 460)
                    {
                        // The lantern's path: glints that come and go with the chop.
                        const uint8_t glint = core::isin8(uint8_t((chop_.get() >> 7) + y * 90 + x * 30));
                        CRGB g = gold;
                        c += g.nscale8(scale8(scale8(glint, glint), uint8_t((460 - off) / 3)));
                    }
                    core::plot(f, x, y, c, core::Blend::Over, uint16_t(in > 256 ? 256 : in));
                }
            }
        }

        void boat(const core::Frame& f) const
        {
            // It floats on the swell under it, a little late, and leans with
            // its slope.
            const Q8 fore = level(kMast - 700);
            const Q8 aft = level(kMast + 700);
            const Q8 rise = (fore + aft) * 3 / 8;
            const Q8 lean = (fore - aft) / 2;         // Q8 px per 5 rows
            const Q8 foot = core::q8(kSea) + rise;

            const CRGB lit = tone(4);
            const CRGB dim = tone(5);
            for (uint8_t y = kSea; y < f.height(); ++y)
            {
                const Q8 v = core::q8(y) - foot - 460;   // rows above the boom
                // The first and the last row come and go by degrees as it bobs.
                const Q8 end = v < 0 ? 256 + v : (v > (kSailRows - 1) * 256 ? kSailRows * 256 - v : 256);
                if (end <= 0) continue;
                const int32_t row = v < 0 ? 0 : v >> 8;
                const int32_t part = v < 0 ? 0 : v & 255;
                const Q8 mast = kMast + lean * (core::q8(y) - foot) / 1280;
                const Q8 right = width(kMain, row, part);
                const Q8 left = width(kJib, row, part);
                // The lantern lights the foot of the sail.
                const CRGB c = blend(lit, dim, uint8_t(v < 0 ? 0 : v / 10));
                const CRGB jib = blend(c, dim, 110);
                for (uint8_t x = 2; x < 14; ++x)
                {
                    const Q8 off = core::q8(x) - mast;
                    // Half a pixel of night between the jib and the mast.
                    Q8 cover = right + 128 - off;
                    if (off < 0) cover = off > -240 ? 128 + off : (left + 128 + off < -off - 240 ? left + 128 + off : -off - 240);
                    if (cover <= 0) continue;
                    core::plot(f, x, y, off > -240 ? c : jib, core::Blend::Over, uint16_t((cover > 256 ? 256 : cover) * end >> 8));
                }
            }
            // The hull: two rows and a bit, wider at the deck.
            const CRGB wood = core::rgb(120, 34, 6);
            for (uint8_t y = 0; y < 9; ++y)
            {
                const Q8 v = core::q8(y) - foot + 200;
                const Q8 half = 560 + v * 3 / 5;
                const Q8 tall = v < 0 ? 256 + v : (v > 256 ? 256 - (v - 256) : 256);
                if (tall <= 0) continue;
                for (uint8_t x = 2; x < 14; ++x)
                {
                    // Bow up, stern down.
                    const Q8 off = core::q8(x) - kMast - 30;
                    const Q8 cover = half + 128 - (off < 0 ? -off : off);
                    if (cover > 0) core::plot(f, x, y, wood, core::Blend::Over, uint16_t((cover > 256 ? 256 : cover) * tall >> 8));
                }
            }
            const uint8_t b = core::osc8(uint16_t(twinkle_.get() * 9), 215, 255);
            CRGB halo = core::rgb(80, 30, 3);
            CRGB flame = core::rgb(255, 140, 30);
            const Q8 lx = kMast + core::q8(2.6);
            const Q8 ly = foot + core::q8(1.6) - lean / 2;
            core::discWu(f, lx, ly, core::q8(1.8), halo.nscale8(b), core::Blend::Max);
            core::discWu(f, lx, ly, core::q8(0.7), flame.nscale8(b), core::Blend::Max);
        }

        static Q8 width(const uint8_t* table, int32_t row, int32_t part)
        {
            const int32_t a = CORE_READ_BYTE(&table[row]);
            const int32_t b = row + 1 < kSailRows ? CORE_READ_BYTE(&table[row + 1]) : 0;
            return (a * 256 + (b - a) * part) >> 4;
        }

        core::Phase swell_;
        core::Phase chop_;
        core::Phase coast_;
        core::Phase twinkle_;
        int16_t speedSeen_ = -1;
        uint16_t rate_ = 256;
        uint8_t rest_ = 0;
        uint8_t mood_ = 0;
    };
}

// store: Маленький парусник с фонарём на корме переваливается по ночным волнам, мимо изредка проходит берег с огоньком.
// store-version: 1
REGISTER_EFFECT(Sailboat, "Парусник", Water)
