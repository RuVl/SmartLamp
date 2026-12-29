// A dandelion in the evening grass, and what the wind does with it.
//
// One long story that takes about four minutes: a yellow flower, a green bud,
// a white ball that opens - and then a seed lets go, and another, and they
// sail off round the lamp until the head is bare and a new flower comes. The
// ball is made of its seeds, so every one that flies away leaves a gap.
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

    constexpr uint8_t kOuter = 10;     // seeds on the rim of the ball
    constexpr uint8_t kSeeds = 15;
    constexpr Q8 kHeadY = core::q8(9.6);

    // When each chapter starts, ms of the story.
    constexpr uint32_t kFlower = 0;
    constexpr uint32_t kBud = 38000;
    constexpr uint32_t kBall = 50000;
    constexpr uint32_t kWind = 95000;    // the first seed may go
    constexpr uint32_t kBare = 215000;   // and by now they all have
    constexpr uint32_t kEnd = 235000;

    // Sky at the top, at the horizon; the grass, its tips.
    constexpr uint8_t kMoods = 3;
    const uint8_t kRgb[kMoods][4][3] CORE_PROGMEM = {
        {{4, 5, 24}, {88, 28, 6}, {2, 14, 1}, {24, 44, 2}},      // Закат
        {{1, 2, 12}, {4, 12, 30}, {1, 9, 4}, {5, 30, 14}},       // Лунная ночь
        {{8, 16, 36}, {54, 40, 18}, {3, 22, 2}, {40, 70, 4}},    // Утро
    };

    struct Dandelion final : core::Effect
    {
        PARAM(mood, "Время", core::Select{FSTR("Закат;Лунная ночь;Утро"), 0});
        PARAM(wind, "Ветер", 1, 100, 40);
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(blow, "Подуть", core::Button{});

        void begin(core::Frame& f) override
        {
            f.clear();
            age_ = kBall + 6000;      // open with the ball: that is what the name promises
            plan();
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

            age_ += ms;
            // The last seed is let fly to its end first.
            if (age_ >= kEnd && !flying_)
            {
                age_ = 0;
                plan();
            }
            // Blown at: everything that is left goes within three seconds, or
            // as soon as the ball has opened. A flower hurries to shut.
            if (blow.pressed())
            {
                const uint32_t from = age_ < kBall + 11000 ? kBall + 11000 : age_;
                for (Seed& s : seeds_)
                    if (s.leave > from) s.leave = from + random16(3000);
                if (age_ > 14000 && age_ < kBud) age_ = kBud;
            }

            air_ = int32_t(gust_.advance(ms, 90) >> 8);
            lean_ = core::q8Sin(sway_.advance(ms, 110), 60) + air_ * int16_t(wind) / 70;
            meadow(f);
            plant(f);
            sail(f, ms);
        }

    private:
        struct Seed
        {
            uint32_t leave;     // the age at which it lets go
            int32_t x, y;       // Q16 px, once it flies; y = 0 on the ground or not yet
        };

        [[nodiscard]] CRGB tone(uint8_t which) const
        {
            const uint8_t m = uint8_t(mood) < kMoods ? uint8_t(mood) : 0;
            const uint8_t* p = kRgb[m][which];
            return core::rgb(CORE_READ_BYTE(p), CORE_READ_BYTE(p + 1), CORE_READ_BYTE(p + 2));
        }

        void plan()
        {
            // Spread over the two minutes of wind, not all in one gust.
            for (uint8_t i = 0; i < kSeeds; ++i)
            {
                seeds_[i].leave = kWind + uint32_t(i * 7 % kSeeds) * ((kBare - kWind) / kSeeds) + random16(6000);
                seeds_[i].y = 0;
            }
        }

        // 0..255 along a stretch of the story.
        [[nodiscard]] uint8_t since(uint32_t from, uint32_t length) const
        {
            if (age_ <= from) return 0;
            const uint32_t t = age_ - from;
            return t >= length ? 255 : ease8InOutCubic(uint8_t(t * 255 / length));
        }

        void meadow(const core::Frame& f) const
        {
            const CRGB top = tone(0);
            const CRGB low = tone(1);
            const CRGB grass = tone(2);
            const CRGB tip = tone(3);
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                const uint8_t g = core::wave8(uint16_t(x * 4096 - sway_.get() * 2));
                const Q8 h = 560 + core::isin8(uint8_t(x * 80)) + core::isin8(uint8_t(x * 112)) / 2 - g / 2;
                for (uint8_t y = 0; y < f.height(); ++y)
                {
                    CRGB c = blend(low, top, uint8_t(y > 11 ? 255 : y * 23));
                    const Q8 in = h - core::q8(y);
                    if (in > 0)
                    {
                        const CRGB blade = in > 700 ? grass : blend(tip, grass, uint8_t(in * 255 / 700));
                        nblend(c, blade, uint8_t(in > 255 ? 255 : in));
                    }
                    f.at(x, y) = c;
                }
            }
        }

        // Where the head is: the stem bows from the ground.
        [[nodiscard]] Q8 headX() const { return core::q8(7.5) + lean_; }

        void plant(const core::Frame& f) const
        {
            const CRGB green = core::rgb(26, 74, 6);
            const Q8 hx = headX();
            const Q8 hy = kHeadY;
            for (uint8_t y = 0; core::q8(y) < hy; ++y)
            {
                const Q8 t = core::q8(y) * 256 / hy;
                core::pointWu(f, core::q8(7.5) + ((lean_ * ((t * t) >> 8)) >> 8), core::q8(y), green, core::Blend::Over);
            }
            // The yellow flower, open and then shut into a bud.
            const uint8_t flower = age_ < kBud ? since(kFlower, 14000) : uint8_t(255 - since(kBud, 7000));
            const uint8_t bud = age_ < kBall ? since(kFlower, 5000) : uint8_t(255 - since(kBall, 6000));
            if (age_ < kBall + 6000)
                core::leafWu(f, hx, hy, 64, core::q8(1.5), core::q8(1.1), core::rgb(40, 92, 10), core::LeafTip::Round, core::Blend::Over, bud);
            if (flower > 0)
            {
                CRGB petals = core::rgb(255, 118, 4);
                CRGB heart = core::rgb(255, 170, 30);
                core::leafWu(f, hx, hy + 120, 0, core::q8(0.9) + flower * 2, core::q8(0.8) + flower * 5 / 4, petals, core::LeafTip::Round, core::Blend::Over, flower);
                core::leafWu(f, hx, hy + 150, 0, 200 + flower, 160 + flower / 2, heart, core::LeafTip::Round, core::Blend::Over, flower);
            }
            // The head they sat on goes as the next bud comes.
            CRGB head = core::rgb(90, 50, 12);
            if (age_ < 5000) core::discWu(f, hx, hy, core::q8(0.8), head.nscale8(uint8_t(255 - since(kFlower, 5000))), core::Blend::Max);
            if (age_ < kBall) return;

            // The ball: a faint haze, the seeds, and the head they sit on.
            const uint8_t open = since(kBall, 11000);
            uint8_t left = 0;
            for (const Seed& s : seeds_) left += s.leave > age_;
            CRGB haze = tone(1);
            haze += core::rgb(46, 34, 22);
            core::discWu(f, hx, hy, core::q8(0.8) + open * 9 / 4, haze.nscale8(scale8(open, uint8_t(left * 12))), core::Blend::Max);
            for (uint8_t i = 0; i < kSeeds; ++i)
            {
                if (seeds_[i].leave <= age_) continue;
                Q8 dx, dy;
                place(i, open, dx, dy);
                tuft(f, hx + dx, hy + dy, scale8(open, 235));
            }
            core::leafWu(f, hx, hy, 0, core::q8(1.0), core::q8(1.0), head, core::LeafTip::Round, core::Blend::Over, since(kBall, 6000));
        }

        // A seed's place in the ball, from its centre.
        static void place(uint8_t i, uint8_t open, Q8& dx, Q8& dy)
        {
            const bool rim = i < kOuter;
            const auto a = uint16_t(rim ? uint32_t(i) * 65536 / kOuter + 3000 : uint32_t(i - kOuter) * 65536 / (kSeeds - kOuter) + 16384);
            const Q8 r = (rim ? core::q8(2.75) : core::q8(1.45)) * (60 + open * 195 / 255) / 255;
            dx = core::q8Cos(a, r);
            dy = core::q8Sin(a, r);
        }

        static void tuft(const core::Frame& f, Q8 x, Q8 y, uint8_t b)
        {
            CRGB c = core::rgb(220, 160, 104);
            core::discWu(f, x, y, core::q8(0.75), c.nscale8(b), core::Blend::Max);
        }

        void sail(const core::Frame& f, uint16_t ms)
        {
            bool any = false;
            for (uint8_t i = 0; i < kSeeds; ++i)
            {
                Seed& s = seeds_[i];
                if (s.leave > age_)
                {
                    any = true;
                    continue;
                }
                if (s.y == 0)
                {
                    if (age_ > s.leave + 1000) continue;     // it has landed
                    Q8 dx, dy;
                    place(i, 255, dx, dy);
                    s.x = core::wrapQ8(headX() + dx) * 256;
                    s.y = (kHeadY + dy) * 256;
                }
                // Up at first, then along with the wind, never straight. It
                // takes a second to get going.
                const uint32_t t = age_ - s.leave;
                const int32_t go = t > 1500 ? 256 : int32_t(t * 256 / 1500);
                const int32_t vx = 60 + air_ * int16_t(wind) / 45 + (core::isin16(uint16_t(t * 11 + i * 9000)) >> 9);
                const int32_t vy = 70 - int32_t(t / 180) + (core::isin16(uint16_t(t * 17 + i * 5000)) >> 9);
                s.x += vx * go / 256 * ms * 32 / 125;
                s.y += vy * go / 256 * ms * 32 / 125;
                if (s.x >= 16 * 65536) s.x -= 16 * 65536;
                if (s.x < 0) s.x += 16 * 65536;
                if (s.y > 17 * 65536 || s.y < 2 * 65536)
                {
                    s.y = 0;
                    s.leave = age_ > 5000 ? age_ - 5000 : 0;
                    continue;
                }
                any = true;
                // It goes out as it settles into the grass.
                const int32_t over = (s.y >> 8) - core::q8(2);
                tuft(f, s.x >> 8, s.y >> 8, uint8_t(over >= 512 ? 235 : over * 235 / 512));
            }
            // Nothing left to watch: go on to the next flower.
            if (!any && age_ > kWind && age_ < kBare) age_ = kBare;
            flying_ = any;
        }

        Seed seeds_[kSeeds] = {};
        core::Drift gust_;
        core::Phase sway_;
        uint32_t age_ = 0;
        int32_t air_ = 0;
        Q8 lean_ = 0;
        int16_t speedSeen_ = -1;
        uint16_t rate_ = 256;
        uint8_t rest_ = 0;
        bool flying_ = false;
    };
}

// store: Одуванчик в вечерней траве: ветер по одному уносит пушинки вокруг лампы, потом вырастает новый.
// store-version: 1
REGISTER_EFFECT(Dandelion, "Одуванчик", Scenes)
