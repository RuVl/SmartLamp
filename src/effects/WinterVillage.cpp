// Winter village: a house under a cap of snow, its neighbour, a fir between
// them, smoke from the chimney, and the evening going by.
//
// It lives by the lamp's clock. Windows come on at dusk, go out one by one
// late at night - at slightly different minutes every day - and wake before
// a pink dawn. What stays is the stove: a red glow in the big window, so the
// lamp is never quite asleep. Without the clock a slow day passes by itself,
// lingering in the evening.
//
// Everything is drawn big for the shade: the house is eight columns under its
// roof and stands on the front, the windows are 2x2 and the only warm things
// in a blue picture. Snow makes the shapes: a light roof over a dark wall
// survives the diffuser, a drawn outline would not.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Env.h"
#include "core/Flash.h"
#include "core/Noise.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    using core::Q8;

    constexpr uint8_t kGround = 2;      // rows of snow at the bottom
    constexpr uint8_t kFlakes = 11;
    constexpr uint8_t kPuffs = 4;
    constexpr uint8_t kChimneyX = 9;    // beside the ridge, not on it, and on the front
    constexpr uint8_t kChimneyY = 10;
    // Few and faint, and none where the smoke goes: one or two on the front.
    constexpr uint8_t kStars = 5;
    const uint8_t kStarAt[kStars][2] CORE_PROGMEM = {{6, 14}, {4, 12}, {14, 12}, {0, 14}, {12, 14}};
    constexpr uint32_t kDayS = 86400UL;

    constexpr uint32_t at(uint8_t h, uint8_t m) { return (uint32_t(h) * 60 + m) * 60; }

    // The day by keyframes: time in tenths of an hour, then the sky at the top,
    // the sky over the roofs, and the snow. Late December: a short pale day.
    constexpr uint8_t kKeys = 10;
    const uint8_t kSkyKeys[kKeys][10] CORE_PROGMEM = {
        {0, 0, 0, 5, 1, 2, 9, 28, 33, 48},             // night
        {74, 0, 0, 5, 1, 2, 9, 28, 33, 48},
        {85, 14, 14, 52, 120, 42, 34, 84, 66, 84},       // dawn: pink behind the roofs
        {95, 34, 48, 88, 110, 84, 66, 124, 116, 120},
        {120, 34, 58, 104, 74, 90, 112, 130, 138, 150},  // noon
        {150, 34, 52, 96, 100, 82, 74, 124, 122, 130},
        {161, 22, 16, 56, 140, 44, 20, 96, 66, 78},      // sunset
        {172, 3, 4, 22, 28, 11, 32, 34, 34, 54},         // the blue hour
        {186, 0, 0, 5, 1, 2, 9, 28, 33, 48},
        {240, 0, 0, 5, 1, 2, 9, 28, 33, 48},
    };

    CRGB key(uint8_t i, uint8_t part)
    {
        const uint8_t* k = &kSkyKeys[i][1 + part * 3];
        return CRGB(CORE_READ_BYTE(k), CORE_READ_BYTE(k + 1), CORE_READ_BYTE(k + 2));
    }

    uint8_t hash8(uint16_t v)
    {
        v ^= v << 7;
        v ^= v >> 9;
        v *= 0x2F5B;
        return uint8_t(v ^ (v >> 8));
    }

    enum Light : uint8_t { Big, Small, Tree, kLights };

    struct WinterVillage final : core::Effect
    {
        PARAM(when, "Время", core::Select{FSTR("По часам;Всегда вечер;Быстрый день"), 0});
        PARAM(weather, "Погода", core::Select{FSTR("Сама меняется;Ясно;Снегопад"), 0});
        PARAM(speed, "Скорость", 1, 100, 40);

        void begin(core::Frame& f) override
        {
            f.clear();
            for (Flake& k : flakes_)
                k = Flake{int16_t(random16(16 * 256)), int16_t(random16(16 * 256)), 0, random8(), random8()};
            dayMs_ = at(16, 0) * 1000UL;
            settled_ = false;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const int16_t sp = speed;
            if (sp != speedSeen_)
            {
                speedSeen_ = sp;
                rate_ = core::sliderMap(sp, 60, 700);   // 256: the speeds named below
            }
            const uint32_t now = timeOfDay(dtMs);
            const uint32_t moved = uint32_t(rate_) * dtMs;   // Q8 ms
            clock_ += moved;

            colours(now, dtMs);
            lights(now, dtMs);
            storm(dtMs);

            sky(f);
            moon(f, now);
            stars(f);
            smoke(f, moved);
            fir(f);
            house(f, 5, 6, 4);
            eaves(f);
            for (uint8_t y = kChimneyY - 1; y <= kChimneyY; ++y) f.at(kChimneyX, y) = CRGB(40, 12, 4);
            house(f, 13, 4, 3);
            snow(f, moved);
            // The warm lights last: a flake in front of one turns it pink.
            firLights(f);
            window(f, 7, Big);
            window(f, 14, Small);
            settled_ = true;
        }

    private:
        struct Flake
        {
            int16_t x, y;   // Q8
            uint8_t sub;    // the part of y below 1/256 px: a slow flake needs it
            uint8_t depth;  // 0 far .. 255 near
            uint8_t phase;
        };

        // Seconds since midnight.
        uint32_t timeOfDay(uint16_t dtMs)
        {
            const core::Clock& c = core::env().clock;
            const auto w = uint8_t(when);
            day_ = c.valid && w == 0 ? c.day : ownDay_;
            if (w == 1) return at(20, 0);
            if (w == 0 && c.valid) return at(c.hour, c.minute) + c.second;
            // A day in about twelve minutes. The evening is what one looks
            // at: the small hours and the noon pass three times as fast.
            const uint32_t s = dayMs_ / 1000;
            const bool dull = (s > at(1, 30) && s < at(6, 30)) || (s > at(10, 0) && s < at(15, 0));
            dayMs_ += uint32_t(dtMs) * (dull ? 240 : 80);
            if (dayMs_ >= kDayS * 1000UL)
            {
                dayMs_ %= kDayS * 1000UL;
                ++ownDay_;
            }
            return dayMs_ / 1000;
        }

        static void toward(CRGB& c, CRGB want, uint8_t by)
        {
            for (uint8_t k = 0; k < 3; ++k)
                c.raw[k] = c.raw[k] < want.raw[k] ? (want.raw[k] - c.raw[k] > by ? uint8_t(c.raw[k] + by) : want.raw[k])
                                                  : (c.raw[k] - want.raw[k] > by ? uint8_t(c.raw[k] - by) : want.raw[k]);
        }

        void colours(uint32_t now, uint16_t dtMs)
        {
            uint8_t i = 0;
            while (i + 2 < kKeys && now >= CORE_READ_BYTE(&kSkyKeys[i + 1][0]) * 360UL) ++i;
            const uint32_t t0 = CORE_READ_BYTE(&kSkyKeys[i][0]) * 360UL;
            const uint32_t t1 = CORE_READ_BYTE(&kSkyKeys[i + 1][0]) * 360UL;
            const auto t = uint8_t((now - t0) * 255 / (t1 - t0));
            // The time itself may jump - the clock syncs, the setting changes -
            // and the sky then takes a few seconds to get there.
            slew_ += dtMs;
            const auto by = uint8_t(settled_ ? (slew_ / 25 > 255 ? 255 : slew_ / 25) : 255);
            slew_ %= 25;
            CRGB* const now3[3] = {&top_, &low_, &snow_};
            for (uint8_t k = 0; k < 3; ++k) toward(*now3[k], blend(key(i, k), key(uint8_t(i + 1), k), t), by);
            // Stars and the moon need a dark sky; its blue tells how dark.
            night_ = top_.b >= 41 ? 0 : (top_.b <= 9 ? 255 : uint8_t((41 - top_.b) * 8 - 1));
        }

        // Which lights are on. Bedtimes move by up to twenty minutes either
        // way from day to day, or by the third evening one knows them.
        void lights(uint32_t now, uint16_t dtMs)
        {
            for (uint8_t i = 0; i < kLights; ++i)
            {
                const uint32_t j = uint32_t(hash8(uint16_t(day_ * 13 + i * 71))) * 9;   // 0..38 min
                bool on;
                if (i == Big) on = now >= at(16, 10) + j || now < at(0, 20) + j || (now >= at(6, 20) + j && now < at(8, 50));
                else if (i == Small) on = (now >= at(16, 30) + j && now < at(22, 20) + j) || (now >= at(7, 0) + j && now < at(9, 0));
                else on = now >= at(16, 20) + j && now < at(23, 15) + j;
                // The bulb warms up and cools down; nothing switches.
                const uint32_t step = settled_ ? uint32_t(dtMs) * 22 : 65535;            // 3 s
                const uint32_t v = lit_[i];
                lit_[i] = uint16_t(on ? (v + step > 65535 ? 65535 : v + step) : (v > step ? v - step : 0));
            }

            // Somebody walks past the big window now and then.
            if (walkMs_ > dtMs) walkMs_ = uint16_t(walkMs_ - dtMs);
            else if (walkMs_ > 0) walkMs_ = 0;
            else if (waitMs_ > dtMs) waitMs_ -= dtMs;
            else
            {
                waitMs_ = random16(25000, 60000);
                walkMs_ = kWalkMs;
                walkLeft_ = random8(2) != 0;
            }
        }

        void storm(uint16_t dtMs)
        {
            const uint16_t d = change_.advance(dtMs, 7);   // a turn of weather every 140 s
            const auto w = uint8_t(weather);
            int32_t want = (int32_t(d) - 22000) * 2;
            if (w == 1) want = 0;
            if (w == 2) want = 65535;
            want = want < 0 ? 0 : (want > 65535 ? 65535 : want);
            // Follow over ~8 s, so a change of the setting is weather too.
            const int32_t step = settled_ ? int32_t(dtMs) * 8 : 65535;
            const int32_t v = storm_;
            storm_ = uint16_t(v < want ? (v + step > want ? want : v + step) : (v - step < want ? want : v - step));
        }

        void sky(const core::Frame& f) const
        {
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                CRGB c;
                if (y < kGround) c = y == 0 ? CRGB(snow_).nscale8_video(130) : CRGB(snow_).nscale8_video(200);
                else
                {
                    const auto up = uint8_t((y - kGround) * 255 / (f.height() - 1 - kGround));
                    c = blend(low_, top_, ease8InOutQuad(up));
                }
                for (uint8_t x = 0; x < f.width(); ++x) f.at(x, y) = c;
            }
        }

        void stars(const core::Frame& f) const
        {
            const uint8_t clear = scale8(night_, uint8_t(255 - (storm_ >> 8)));
            if (clear == 0) return;
            for (uint8_t i = 0; i < kStars; ++i)
            {
                const uint8_t h = hash8(uint16_t(i * 53 + 5));
                const uint8_t x = CORE_READ_BYTE(&kStarAt[i][0]);
                const uint8_t y = CORE_READ_BYTE(&kStarAt[i][1]);
                // Fading where the moon outshines them.
                const int32_t off = core::dxWrapQ8(core::q8(x) - moonX_);
                const int32_t away = (off < 0 ? -off : off) - core::q8(2);
                if (away <= 0) continue;
                // Each on its own slow breath, 6..14 s.
                const uint8_t tw = core::wave8(uint16_t((clock_ >> 8) * (5 + (h & 7)) + h * 256));
                const uint8_t b = scale8(scale8(clear, away > 255 ? 255 : uint8_t(away)), uint8_t(24 + scale8(tw, 40)));
                f.at(x, y) += CRGB(b, b, scale8(b, 220));
            }
        }

        void moon(const core::Frame& f, uint32_t now)
        {
            moonX_ = -core::q8(8);
            const uint8_t clear = scale8(night_, uint8_t(255 - (storm_ >> 9)));
            if (clear == 0) return;
            // Up before the sky is dark enough to show it, down after dawn.
            const uint32_t since = (now + kDayS - at(16, 0)) % kDayS;
            if (since > at(17, 0)) return;
            const auto p = uint16_t(since / 120 * 32768UL / (at(17, 0) / 120));   // half a sine
            // It comes up at the back, over the small house, crosses above
            // the fir and only reaches the front in the small hours, when the
            // windows are out. The smoke leans the other way: next to each
            // other the two are one shapeless cloud.
            moonX_ = core::q8(-3) + Q8(p) * 8 / 128;
            const Q8 y = core::q8(10.5) + core::q8Sin(p, core::q8(2.4));
            core::discWu(f, moonX_, y, core::q8(2.6), CRGB(7, 9, 16).nscale8_video(clear), core::Blend::Add);
            core::discWu(f, moonX_, y, core::q8(1.3), CRGB(170, 175, 170).nscale8_video(clear), core::Blend::Max);
        }

        // Puffs leave the chimney, widen, thin out and lean with the wind.
        void smoke(const core::Frame& f, uint32_t moved)
        {
            const int32_t wind = wind_.advance(uint16_t(moved >> 8), 50);   // always away from the moon
            // Greyer than the snow, or it is lost in the blue.
            const CRGB grey = CRGB(uint8_t(44 + snow_.r), uint8_t(34 + snow_.r), uint8_t(33 + snow_.r));
            for (uint8_t i = 0; i < kPuffs; ++i)
            {
                const auto age = uint8_t(uint16_t((clock_ >> 8) * 6 + i * (65536u / kPuffs)) >> 8);   // 11 s
                // The column bends more the higher it gets: up to 4 px at the top.
                const Q8 x = core::q8(kChimneyX) + (wind * (int32_t(age) * age >> 8) >> 12) +
                             core::q8Sin(uint16_t(age * 200u + i * 21000u), age / 2);
                const Q8 y = core::q8(kChimneyY + 0.8) + Q8(age) * 9;
                const uint8_t in = age < 16 ? uint8_t(age * 16) : 255;
                const uint8_t out = age > 150 ? 0 : uint8_t(255 - age * 17 / 10);   // thinned to nothing by the top
                puff(f, x, y, 420 + age * 2, CRGB(grey).nscale8_video(scale8(out, in)));
            }
        }

        // A soft lump, densest in the middle; r2 is its radius squared, 256
        // being one pixel. A disc with an edge reads as a box up there.
        static void puff(const core::Frame& f, Q8 x, Q8 y, int32_t r2, CRGB c)
        {
            const int32_t px = core::q8Round(x);
            const int32_t py = core::q8Round(y);
            const int32_t inv = 65536 / r2;
            for (int8_t dy = -2; dy <= 2; ++dy)
                for (int8_t dx = -2; dx <= 2; ++dx)
                {
                    const int32_t ex = core::q8(px + dx) - x;
                    const int32_t ey = core::q8(py + dy) - y;
                    const int32_t d2 = (ex * ex + ey * ey) >> 8;
                    if (d2 >= r2) continue;
                    const int32_t w = (r2 - d2) * inv >> 8;   // 0..256
                    core::plot(f, px + dx, py + dy, c, core::Blend::Max, uint16_t(w * w >> 8));
                }
        }

        // Walls dark, roof white; `x` and `w` are the walls, the eaves
        // hang over by a column.
        void house(const core::Frame& f, uint8_t x, uint8_t w, uint8_t h) const
        {
            const CRGB wall = CRGB(uint8_t(8 + snow_.r / 6), uint8_t(2 + snow_.g / 20), uint8_t(1 + snow_.b / 40));
            for (uint8_t r = 0; r < h; ++r)
                for (uint8_t i = 0; i < w; ++i) f.at(uint8_t(core::wrapX(x + i)), uint8_t(kGround + r)) = wall;
            const uint8_t rows = uint8_t(w / 2 + 1);
            for (uint8_t r = 0; r < rows; ++r)
                for (uint8_t i = r; i < w + 2 - r; ++i)
                    f.at(uint8_t(core::wrapX(x - 1 + i)), uint8_t(kGround + h + r)) = snow_;
        }

        // The window lights the snow that hangs over it.
        void eaves(const core::Frame& f) const
        {
            const uint8_t on = ease8InOutCubic(uint8_t(lit_[Big] >> 8));
            for (uint8_t x = 5; x < 11; ++x)
                core::plot(f, x, kGround + 4, CRGB(100, 42, 8), core::Blend::Over, uint16_t(x > 5 && x < 10 ? on * 5 / 8 : on / 6));
        }

        void fir(const core::Frame& f) const
        {
            const CRGB c = CRGB(uint8_t(snow_.r / 12), uint8_t(6 + snow_.g / 6), uint8_t(snow_.b / 20));
            for (uint8_t r = 0; r < 6; ++r)
            {
                const bool wide = r < 2;
                for (uint8_t x = wide ? 1 : 2; x <= (wide ? 4 : 3); ++x) f.at(x, uint8_t(kGround + r)) = c;
            }
        }

        // Three small lights on the fir, seen from the side of the lamp.
        void firLights(const core::Frame& f) const
        {
            const uint8_t on = ease8InOutCubic(uint8_t(lit_[Tree] >> 8));
            for (uint8_t i = 0; i < 3; ++i)
            {
                const uint8_t b = uint8_t(120 + scale8(core::wave8(uint16_t((clock_ >> 8) * (6 + i * 2) + i * 20000)), 135));
                core::plot(f, i == 1 ? 3 : 2 - i / 2, uint8_t(kGround + 5 - i * 2), CRGB(230, 90, 10).nscale8_video(b),
                           core::Blend::Over, on);
            }
        }

        void window(const core::Frame& f, uint8_t x, uint8_t which) const
        {
            const uint8_t on = ease8InOutCubic(uint8_t(lit_[which] >> 8));
            // A lamp and a stove behind the curtain: the light breathes.
            const uint8_t n = core::noise8(uint16_t(clock_ >> 10), uint16_t(which * 1000));
            const uint8_t live = uint8_t(200 + scale8(n, 55));
            const CRGB glass = CRGB(low_).nscale8_video(90);
            // The stove shows once the sky is dark: by day the pane is a pane.
            const CRGB dark = which == Big ? blend(glass, CRGB(uint8_t(60 + n / 3), uint8_t(18 + n / 12), 0), night_) : glass;
            const CRGB warm = CRGB(255, 122, 22).nscale8_video(live);
            for (uint8_t i = 0; i < 2; ++i)
            {
                uint8_t shade = 255;
                if (which == Big && walkMs_ > 0)
                {
                    // The shadow covers one half, then the other.
                    const int32_t t = kWalkMs - walkMs_ - ((i == 0) == walkLeft_ ? 0 : kWalkMs / 3);
                    if (t > 0 && t < kWalkMs * 2 / 3)
                        shade = uint8_t(255 - (core::isin16(uint16_t(t * 32768 / (kWalkMs * 2 / 3))) * 170L >> 15));
                }
                const CRGB c = blend(dark, CRGB(warm).nscale8_video(shade), on);
                for (uint8_t y = 3; y < 5; ++y) f.at(uint8_t(x + i), y) = c;
                // Its light on the snow outside.
                core::plot(f, x + i, 1, CRGB(120, 52, 10), core::Blend::Over, uint16_t(on * 3 / 4));
                core::plot(f, x + i, 0, CRGB(70, 28, 6), core::Blend::Over, uint16_t(on / 2));
            }
            for (int8_t side = -1; side <= 2; side += 3)
                core::plot(f, x + side, 1, CRGB(80, 34, 8), core::Blend::Over, uint16_t(on / 3));
        }

        void snow(const core::Frame& f, uint32_t moved)
        {
            for (uint8_t i = 0; i < kFlakes; ++i)
            {
                Flake& k = flakes_[i];
                // 1..2 px/s, near ones faster, in 1/65536 px.
                const uint32_t fall = k.sub + moved * (256u + k.depth) / 1000u;
                k.sub = uint8_t(fall);
                k.y = int16_t(k.y - int32_t(fall >> 8));
                // A whole pixel below the ground: at 0 it is still in full view.
                if (k.y < -256)
                {
                    k.y = int16_t(k.y + 17 * 256);
                    k.x = int16_t(random16(16 * 256));
                    k.depth = random8();
                }
                // The flakes come one by one as the weather turns.
                const int32_t share = int32_t(storm_) * kFlakes - int32_t(i) * 65536;
                if (share <= 0) continue;
                const uint8_t a = share > 65535 ? 255 : uint8_t(share >> 8);
                // Lit by the sky, like the snow they come to: dim at night, and
                // still paler than the sky at noon.
                CRGB flake(uint8_t(102 + snow_.r / 2 + snow_.r / 8), uint8_t(106 + snow_.g / 2), uint8_t(116 + snow_.b / 2));
                const Q8 x = k.x + core::q8Sin(uint16_t((clock_ >> 8) * 11 + k.phase * 256), 110);
                const uint8_t b = scale8(a, uint8_t(120 + k.depth / 2));
                core::pointWu(f, x, k.y, flake.nscale8_video(b), core::Blend::Max);
            }
        }

        static constexpr uint16_t kWalkMs = 4200;

        uint32_t dayMs_ = 0;
        uint32_t clock_ = 0;       // Q8 ms at the chosen speed
        Flake flakes_[kFlakes] = {};
        core::Drift wind_;
        core::Drift change_;
        Q8 moonX_ = 0;
        CRGB top_, low_, snow_;
        uint16_t lit_[kLights] = {};
        uint16_t storm_ = 0;
        uint16_t rate_ = 256;
        uint16_t walkMs_ = 0;
        uint16_t waitMs_ = 20000;
        int16_t speedSeen_ = -1;
        uint8_t night_ = 0;
        uint8_t day_ = 0;
        bool walkLeft_ = false;
        bool settled_ = false;
        uint8_t ownDay_ = 0;       // counts the days of its own, for the bedtimes
        uint32_t slew_ = 0;
    };
}

// store: Заснеженные домики живут по вашим часам: в сумерках загораются окна, ночью гаснут одно за другим, и до утра краснеет только печка.
REGISTER_EFFECT(WinterVillage, "Зимняя деревня", Scenes)
