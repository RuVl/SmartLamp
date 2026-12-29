// Seasons: one tree in a field through the year.
//
// The tree grows from the ground when the effect starts (and on Новое
// дерево), a branching sketch from a seed. Then the year: bare branches
// under snow and falling flakes; buds and a few blossoms that shed petals;
// a full green crown; leaves turning yellow, orange and red one by one and
// falling, each in its own time. By the date, the season is the real one;
// without the date, or with Круглый год, a year passes in minutes. The
// joystick is the wind: it bends the crown and carries what falls.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Env.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    using core::Q8;

    constexpr uint8_t kSegments = 15;      // trunk + 2 + 4 + 8
    constexpr uint8_t kLeaves = 40;
    constexpr uint8_t kFlakes = 16;
    constexpr uint16_t kGrowMs = 6000;
    constexpr uint16_t kLeafMs = 120;      // then the leaves open one after another
    constexpr uint16_t kGrownMs = kGrowMs + kLeaves * kLeafMs;
    constexpr uint8_t kDepth = 4;

    enum Season : uint8_t { Winter, Spring, Summer, Autumn };
    enum Kind : uint8_t { None, Snow, Petal, Leaf };

    // Q8 values kept in 16 bits: the tree lives inside 16x16 pixels, and
    // the arena is small.
    struct Segment
    {
        int16_t x0, y0, x1, y1;
    };

    struct LeafAt
    {
        int8_t x, y;    // pixel
        uint8_t h;      // its own character: when it buds, turns, falls
    };

    struct Flake
    {
        int16_t x, y;   // Q8
        CRGB c;
        uint8_t kind;
        uint16_t phase;   // Q8 of a 256-step swing cycle
        uint8_t speed;
    };

    // Season colours: sky top, sky low, ground. In flash.
    const uint8_t kSeasonRgb[4][9] CORE_PROGMEM = {
        {12, 16, 30, 40, 44, 56, 150, 160, 175},     // winter: grey sky, snow
        {14, 30, 60, 50, 70, 60, 40, 110, 20},       // spring: fresh grass
        {6, 22, 70, 30, 60, 90, 20, 75, 10},         // summer: deep sky, deep green
        {20, 18, 30, 70, 45, 25, 90, 55, 15},        // autumn: amber haze, brown field
    };

    CRGB seasonRgb(uint8_t s, uint8_t which)
    {
        const uint8_t* p = &kSeasonRgb[s & 3][which * 3];
        return CRGB(CORE_READ_BYTE(p), CORE_READ_BYTE(p + 1), CORE_READ_BYTE(p + 2));
    }

    uint8_t hash8(uint16_t v)
    {
        v ^= v << 7;
        v ^= v >> 9;
        v *= 0x2F5B;
        return uint8_t(v ^ (v >> 8));
    }

    struct Seasons final : core::Effect
    {
        PARAM(mode, "Время года", core::Select{FSTR("По дате;Круглый год;Зима;Весна;Лето;Осень"), 0});
        // Only a year that runs on its own uses it: «Круглый год», or «По
        // дате» before the clock is set. With the date, the real year sets
        // the season; the label says so rather than leave a dead slider.
        PARAM(year, "Скорость года (без даты)", 1, 100, 40);
        PARAM(reseed, "Новое дерево", core::Button{});
        PARAM(wind, "Ветер", core::Joystick{core::Joystick::Spring});

        void begin(core::Frame& f) override
        {
            f.clear();
            grow();
            for (Flake& k : flakes_) k.kind = None;
            yearPos_ = 0;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (reseed.pressed()) grow();
            if (growMs_ < kGrownMs) growMs_ = uint16_t(growMs_ + dtMs > kGrownMs ? kGrownMs : growMs_ + dtMs);

            const uint16_t t = yearPhase(dtMs);   // 0 = 1 December
            const auto season = uint8_t(t >> 14);
            const auto frac = uint8_t((t >> 6) & 0xFF);

            // Wind: the joystick plus a slow gust that never stops.
            const uint16_t g = gust_.advance(dtMs, 90);
            const int16_t windQ = int16_t(wind.x()) * 3 + (int16_t(core::osc8(g, 0, 120)) - 60);   // ~ -360..360

            sky(f, season, frac);
            tree(f, season, frac, windQ);
            weather(f, season, frac, windQ, dtMs);
        }

    private:
        // Where in the year we are, 0..65535 from 1 December.
        uint16_t yearPhase(uint16_t dtMs)
        {
            const core::Clock& c = core::env().clock;
            const uint8_t m = uint8_t(mode);
            if (m >= 2)
            {
                // Mid-season, but early in autumn, while the colours are on
                // the tree. A switch: a const array would sit in DRAM.
                uint8_t at = 128;
                if (m == 3) at = 150;
                else if (m == 5) at = 90;
                return uint16_t(((m - 2) << 14) | (at << 6));
            }
            if (m == 0 && c.valid)
            {
                // Day of the year from 1 December, near enough for seasons.
                const uint16_t day = uint16_t((c.month % 12) * 3044u / 100 + c.day - 1);
                return uint16_t(uint32_t(day) * 65536u / 366u);
            }
            // A year in 6 minutes (slider 1) .. 40 s (100).
            const uint32_t yearMs = uint32_t(core::sliderMap(year, 360, 40)) * 1000UL;
            // A phase that advances by the speed: moving the slider changes
            // how fast the year goes, never where in it we are.
            yearPos_ += uint32_t((uint64_t(dtMs) << 32) / yearMs);
            return uint16_t(yearPos_ >> 16);
        }

        // A fresh tree: a trunk splitting three times, each branch shorter
        // and turned a little; leaves cluster round the outer branches.
        void grow()
        {
            growMs_ = 0;
            // Angles are 65536 a turn, clockwise from straight up; lengths Q8.
            // Integer on purpose: libm's sinf drags 1 KB of tables into DRAM.
            uint16_t ang[kSegments];
            Q8 len[kSegments];
            ang[0] = 0;
            len[0] = core::q8(4) + Q8(random8(26)) * 10;
            for (uint8_t i = 0; i < kSegments; ++i)
            {
                Q8 x0 = core::q8(6.5) + Q8(random8(30)) * 26;   // trunk base, overwritten below
                Q8 y0 = core::q8(1);
                if (i > 0)
                {
                    const uint8_t parent = uint8_t((i - 1) / 2);
                    x0 = seg_[parent].x1;
                    y0 = seg_[parent].y1;
                    const uint16_t turn = uint16_t(2600 + uint16_t(random8(40)) * 80);   // 0.25..0.55 rad: a crown that stays on the front
                    ang[i] = (i & 1) ? uint16_t(ang[parent] - turn) : uint16_t(ang[parent] + turn);
                    len[i] = len[parent] * (158 + random8(52)) / 256;                     // x0.62..0.82
                }
                const Q8 ex = x0 + core::q8Sin(ang[i], len[i]);
                const Q8 ey = y0 + core::q8Cos(ang[i], len[i]);
                seg_[i] = Segment{int16_t(x0), int16_t(y0), int16_t(ex), int16_t(ey)};
            }
            // Leaves round the ends of the two outer levels.
            for (uint8_t i = 0; i < kLeaves; ++i)
            {
                const uint8_t sg = uint8_t(3 + random8(kSegments - 3));
                const Q8 r = Q8(random8(26)) * 26;   // up to 2.5 px
                const uint16_t a = random16();
                const Q8 lx = seg_[sg].x1 + core::q8Cos(a, r);
                const Q8 ly = seg_[sg].y1 + core::q8Sin(a, r * 4 / 5);
                leaves_[i] = LeafAt{int8_t(core::q8Round(lx)), int8_t(core::q8Round(ly)), random8()};
            }
            attached_ = 0;
        }

        void sky(const core::Frame& f, uint8_t season, uint8_t frac) const
        {
            // The last quarter of a season fades into the next.
            const uint8_t mix = frac > 192 ? uint8_t((frac - 192) * 4) : 0;
            const auto next = uint8_t((season + 1) & 3);
            const CRGB top = blend(seasonRgb(season, 0), seasonRgb(next, 0), mix);
            const CRGB low = blend(seasonRgb(season, 1), seasonRgb(next, 1), mix);
            const CRGB ground = blend(seasonRgb(season, 2), seasonRgb(next, 2), mix);
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                const CRGB row = y <= 1 ? ground : blend(low, top, uint8_t((y - 2) * 255 / (f.height() - 3))).nscale8_video(uint8_t(120 - y * 4));
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    CRGB c = row;
                    if (y <= 1)
                    {
                        // A little texture in the field.
                        const uint8_t n = hash8(uint16_t(x * 7 + y * 131));
                        c.nscale8_video(uint8_t(y == 0 ? 150 + n / 4 : 210 + n / 6));
                    }
                    f.at(x, y) = c;
                }
            }
        }

        // How far a point at height y bends, Q8 px.
        static Q8 bend(int16_t windQ, Q8 y)
        {
            const int32_t h = y > core::q8(1) ? y - core::q8(1) : 0;
            return Q8((int32_t(windQ) * h) / (14 * 256) * 256 / 220);
        }

        void tree(const core::Frame& f, uint8_t season, uint8_t frac, int16_t windQ)
        {
            const CRGB bark = core::rgb(88, 40, 9);
            // Growth: each level of branches appears in its turn.
            const uint32_t grown = uint32_t(growMs_) * kDepth * 256 / kGrowMs;   // Q8 levels
            for (uint8_t i = 0; i < kSegments; ++i)
            {
                const uint8_t level = i == 0 ? 0 : (i < 3 ? 1 : (i < 7 ? 2 : 3));
                if (grown <= uint32_t(level) * 256) continue;
                const uint32_t part = grown - uint32_t(level) * 256;
                const Segment& s = seg_[i];
                const Q8 k = Q8(part >= 256 ? 256 : part);
                const Q8 ex = s.x0 + Q8((int32_t(s.x1 - s.x0) * k) >> 8);
                const Q8 ey = s.y0 + Q8((int32_t(s.y1 - s.y0) * k) >> 8);
                const Q8 x0 = s.x0 + bend(windQ, s.y0);
                const Q8 x1 = ex + bend(windQ, ey);
                core::lineWu(f, x0, s.y0, x1, ey, bark, core::Blend::Over);
                if (level == 0)   // a trunk is thicker than a twig
                    core::lineWu(f, x0 + 200, s.y0, x1 + 140, ey, bark, core::Blend::Over);
                // Snow on the boughs, not on every twig: there it turned the
                // whole crown into grey mush.
                if (season == Winter && (level == 1 || level == 2))
                    core::lineWu(f, x0, s.y0 + 220, x1, ey + 220, CRGB(70, 78, 100), core::Blend::Max);
            }
            if (growMs_ < kGrowMs) return;

            const auto open = uint8_t((growMs_ - kGrowMs) / kLeafMs);
            for (uint8_t i = 0; i < open; ++i)
            {
                const LeafAt& l = leaves_[i];
                CRGB c;
                const bool on = leaf(l.h, season, frac, c);
                const uint64_t bit = uint64_t(1) << i;
                if (!on)
                {
                    // A leaf that was on the tree a moment ago falls, in the
                    // colour it had on its last day there.
                    if ((attached_ & bit) && season == Autumn)
                    {
                        CRGB last;
                        leaf(l.h, Autumn, uint8_t(109 + scale8(l.h, 140)), last);
                        spawn(Leaf, core::q8(l.x), core::q8(l.y), last);
                    }
                    attached_ &= ~bit;
                    continue;
                }
                attached_ |= bit;
                const Q8 y = core::q8(l.y);
                // Leaves flutter a little on their own.
                const int16_t flutter = int16_t(scale8(core::isin8(uint8_t(gust_.get() >> 6) + l.h), 90)) - 45;
                core::pointWu(f, core::q8(l.x) + bend(windQ, y) + flutter, y, c, core::Blend::Over);
            }
        }

        // The colour of a leaf of character h at this point of the year;
        // false when the branch is bare there.
        static CRGB summerLeaf(uint8_t h) { return CRGB(uint8_t(20 + (h & 31)), uint8_t(110 + (h & 63)), uint8_t(8 + (h & 7))); }

        static bool leaf(uint8_t h, uint8_t season, uint8_t frac, CRGB& c)
        {
            switch (season)
            {
            case Spring:
            {
                if (frac < h / 2) return false;   // budding, one by one
                const uint8_t age = qadd8(uint8_t(frac - h / 2), 0);
                if ((h & 3) == 0 && frac < 170)
                {
                    c = CRGB(255, 170, 200);   // blossom
                    return true;
                }
                c = blend(CRGB(140, 220, 40), CRGB(40, 150, 20), scale8(age, 200));
                c.nscale8_video(qadd8(110, age));
                // Darkens into summer's green over the last weeks.
                if (frac > 192) c = blend(c, summerLeaf(h), uint8_t((frac - 192) * 4));
                return true;
            }
            case Summer:
                c = summerLeaf(h);
                return true;
            case Autumn:
            {
                const uint8_t fall = uint8_t(110 + scale8(h, 140));
                if (frac >= fall) return false;
                const uint8_t turn = scale8(h, 90);
                const int16_t past = int16_t((int16_t(frac) - turn) * 2);
                const uint8_t a = past < 0 ? 0 : past > 255 ? 255 : uint8_t(past);
                const CRGB green = core::rgb(40, 120, 12);
                const CRGB gold = core::rgb(230, 170, 0);
                const CRGB red = (h & 1) ? CRGB(220, 60, 0) : CRGB(170, 20, 10);
                c = a < 128 ? blend(green, gold, uint8_t(a * 2)) : blend(gold, red, uint8_t((a - 128) * 2));
                return true;
            }
            default:
                return false;
            }
        }

        void spawn(uint8_t kind, Q8 x, Q8 y, CRGB c)
        {
            for (Flake& k : flakes_)
                if (k.kind == None)
                {
                    k = Flake{int16_t(x), int16_t(y), c, kind, uint16_t(random8() << 8), uint8_t(random8(60))};
                    return;
                }
        }

        void weather(const core::Frame& f, uint8_t season, uint8_t frac, int16_t windQ, uint16_t dtMs)
        {
            // What falls by itself in each season, per second x 10.
            spawnMs_ += dtMs;
            uint16_t every = 0;
            if (season == Winter) every = 160;
            else if (season == Spring && frac < 170) every = 900;
            else if (season == Autumn) every = 1400;
            else if (season == Summer) every = 7000;   // fluff drifting off the crown
            if (every != 0 && spawnMs_ >= every && growMs_ >= (season == Winter ? kGrowMs : kGrownMs))
            {
                spawnMs_ = 0;
                if (season == Winter)
                    spawn(Snow, Q8(random16(16 * 256)), core::q8(16), CRGB(150, 160, 175));
                else
                {
                    const LeafAt& l = leaves_[random8(kLeaves)];
                    CRGB c;
                    if (season == Summer)
                        spawn(Petal, core::q8(l.x), core::q8(l.y), CRGB(120, 110, 50));
                    else if (leaf(l.h, season, frac, c) && (season == Autumn || (l.h & 3) == 0))
                        spawn(season == Spring ? Petal : Leaf, core::q8(l.x), core::q8(l.y), c);
                }
            }
            else if (every == 0)
                spawnMs_ = 0;

            for (Flake& k : flakes_)
            {
                if (k.kind == None) continue;
                // Fall speed px/s: snow 1.6.., petals drift slow, leaves swing.
                const uint16_t fall = k.kind == Snow ? uint16_t(160 + k.speed) : (k.kind == Petal ? 90u : uint16_t(170 + k.speed));
                k.y = int16_t(k.y - int32_t(uint32_t(fall) * 256 / 100 * dtMs / 1000));
                // Q8 steps, so the swing keeps its speed at any frame rate.
                k.phase = uint16_t(k.phase + dtMs * 256u / (k.kind == Leaf ? 5u : 9u));
                const int16_t swing = int16_t(core::isin8(uint8_t(k.phase >> 8))) - 128;   // -128..127
                const int32_t drift = int32_t(windQ) * 2 + swing * (k.kind == Leaf ? 3 : 1);
                // The lamp is a cylinder: what the wind blows past the joint
                // comes round, it does not vanish at a side edge.
                k.x = int16_t(core::wrapQ8(k.x + drift * int32_t(dtMs) / 1000));
                if (k.y < core::q8(1))
                {
                    k.kind = None;
                    continue;
                }
                core::pointWu(f, k.x, k.y, k.c, k.kind == Snow ? core::Blend::Max : core::Blend::Over);
            }
        }

        Segment seg_[kSegments] = {};
        LeafAt leaves_[kLeaves] = {};
        Flake flakes_[kFlakes] = {};
        uint64_t attached_ = 0;
        uint32_t yearPos_ = 0;
        core::Phase gust_;
        uint16_t growMs_ = 0;
        uint16_t spawnMs_ = 0;
    };
}

// store: Одно дерево в поле живёт по календарю: зимой стоит в снегу, весной цветёт, летом зеленеет, осенью желтеет и роняет листья.
REGISTER_EFFECT(Seasons, "Времена года", Sky)
