// Ivy: vines that climb the lamp while nobody is looking.
//
// A vine lives by one clock, its age, and everything on it is a function of
// that age: the tip creeps up, a leaf unfolds some seconds after the tip has
// passed its node, a bud swells and opens later still, then each leaf turns
// in its own time, lets go and drifts down, and the bare stem dims. So there
// is nothing to keep per leaf, and nothing can jump.
//
// Three vines are at different points of that life: somewhere on the lamp one
// is climbing, another is in flower, the third is turning gold. A new one
// comes up in the widest gap.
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

    constexpr uint8_t kVines = 3;
    constexpr uint8_t kNodes = 24;      // one every 0.9 px of stem

    // The life of a vine in ms of its own time.
    constexpr uint32_t kNodeMs = 2600;  // the tip passes one node
    constexpr uint32_t kUnfoldMs = 7000;
    constexpr uint32_t kBudMs = 14000;  // node passed -> bud
    constexpr uint32_t kOpenMs = 9000;
    constexpr uint32_t kTurnAt = 105000;
    constexpr uint32_t kTurnSpread = 45000;
    constexpr uint32_t kTurnMs = 16000; // green -> gold -> rust
    constexpr uint32_t kLifeMs = 200000;
    constexpr uint32_t kStemOutMs = 18000;
    constexpr uint32_t kHeadStartMs = 40000;

    // Per mood: wall at the foot, wall at the top, young leaf, grown leaf,
    // turning, about to fall, flower, its heart, stem.
    constexpr uint8_t kTones = 9;
    const uint8_t kMoodRgb[3][kTones][3] CORE_PROGMEM = {
        // Тёплый вечер
        {{14, 6, 1}, {8, 4, 1}, {90, 110, 6}, {22, 58, 2}, {160, 84, 0}, {110, 20, 0}, {255, 58, 6}, {255, 150, 40}, {46, 40, 4}},
        // Лунный сад
        {{4, 5, 9}, {2, 4, 12}, {80, 110, 26}, {14, 52, 9}, {110, 86, 16}, {66, 28, 6}, {255, 140, 60}, {255, 210, 130}, {24, 40, 10}},
        // Красный плющ
        {{14, 6, 1}, {8, 4, 1}, {76, 74, 4}, {88, 9, 1}, {150, 44, 0}, {80, 14, 0}, {255, 140, 14}, {255, 200, 80}, {40, 30, 3}},
    };

    CRGB tone(uint8_t mood, uint8_t which)
    {
        const uint8_t* p = kMoodRgb[mood > 2 ? 0 : mood][which];
        return CRGB(CORE_READ_BYTE(p), CORE_READ_BYTE(p + 1), CORE_READ_BYTE(p + 2));
    }

    uint8_t hash8(uint16_t v)
    {
        v ^= uint16_t(v << 7);
        v ^= uint16_t(v >> 9);
        v = uint16_t(v * 0x2F5B);
        return uint8_t(v ^ (v >> 8));
    }

    // 0..255 eased, how far `t` has got through `span`; t may be negative.
    uint8_t part(int32_t t, uint32_t span)
    {
        if (t <= 0) return 0;
        if (uint32_t(t) >= span) return 255;
        return ease8InOutCubic(uint8_t(uint32_t(t) * 255 / span));
    }

    struct Ivy final : core::Effect
    {
        PARAM(mood, "Настроение", core::Select{FSTR("Тёплый вечер;Лунный сад;Красный плющ"), 0});
        PARAM(speed, "Скорость роста", 1, 100, 40);
        PARAM(bloom, "Цветы", 0, 100, 60);

        void begin(core::Frame& f) override
        {
            f.clear();
            // A third of a life apart from the start, or they would turn and
            // fall together and leave the lamp bare; the first is already on
            // its way up, so there is something to see at once.
            for (uint8_t i = 0; i < kVines; ++i)
            {
                sprout(vines_[i]);
                vines_[i].age = i == 0 ? kHeadStartMs : 0;
                vines_[i].wait = i == 0 ? 0 : i * (kLifeMs / kVines) - kHeadStartMs;
            }
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const int16_t s = speed;
            if (s != speedSeen_)
            {
                speedSeen_ = s;
                rate_ = uint16_t(core::sliderMapF(s, 0.35f, 5.0f) * 256.0f);
            }
            acc_ += uint32_t(dtMs) * rate_;
            const uint32_t dt = acc_ >> 8;
            acc_ &= 0xFF;

            wall(f, dtMs);
            const uint16_t air = air_.advance(dtMs, 90);
            for (Vine& v : vines_)
            {
                if (v.wait > dt)
                {
                    v.wait -= dt;
                    continue;
                }
                v.wait = 0;
                v.age += dt;
                if (v.age >= kLifeMs)
                {
                    sprout(v);
                    v.age = 0;
                }
                stem(f, v);
            }
            for (const Vine& v : vines_)
                if (v.wait == 0) leaves(f, v, air);
            for (const Vine& v : vines_)
                if (v.wait == 0) flowers(f, v, air);
        }

    private:
        struct Vine
        {
            uint32_t age = 0;
            uint32_t wait = 0;
            uint16_t seed = 0;
            uint8_t n = 0;
            uint8_t x[kNodes] = {};   // Q4 px: a byte is exactly once round
            uint8_t y[kNodes] = {};
        };

        void sprout(Vine& v)
        {
            v.seed = random16();
            // The best of a few places: farthest from the others half way up.
            uint8_t best = 0;
            uint8_t bestGap = 0;
            for (uint8_t k = 0; k < 6; ++k)
            {
                const uint8_t at = random8();
                uint8_t gap = 255;
                for (const Vine& o : vines_)
                {
                    if (&o == &v || o.n == 0) continue;
                    const auto d = int8_t(at - o.x[0]);
                    const auto far = uint8_t(d < 0 ? -d : d);
                    if (far < gap) gap = far;
                }
                if (gap >= bestGap)
                {
                    bestGap = gap;
                    best = at;
                }
            }
            // All vines wind the same way, as one species does; that also
            // keeps them from running into each other.
            Q8 x = Q8(best) * 16;
            Q8 y = 0;
            core::Drift lean;
            lean.from = random16();
            lean.to = random16();
            v.n = 0;
            while (v.n < kNodes && y < core::q8(14.6))
            {
                v.x[v.n] = uint8_t(x >> 4);
                v.y[v.n] = uint8_t(y >> 4);
                ++v.n;
                // 5..45 degrees off the vertical, wandering as it climbs.
                const uint16_t a = uint16_t(900 + (uint32_t(lean.advance(100, 2200)) * 7300 >> 16));
                x += core::q8Sin(a, 230);
                y += core::q8Cos(a, 230);
            }
        }

        void wall(const core::Frame& f, uint16_t dtMs)
        {
            const CRGB low = tone(uint8_t(mood), 0);
            const CRGB top = tone(uint8_t(mood), 1);
            const uint16_t a = wall_.advance(dtMs, 11);
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                const CRGB row = blend(low, top, uint8_t(y * 17));
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    CRGB c = row;
                    f.at(x, y) = c.nscale8_video(core::osc8(uint16_t(x * 4096 + y * 1500 + a), 130, 255));
                }
            }
        }

        // When the tip reached node i.
        static int32_t passed(const Vine& v, uint8_t i) { return int32_t(v.age) - int32_t(i * kNodeMs); }

        void stem(const core::Frame& f, const Vine& v) const
        {
            CRGB c = tone(uint8_t(mood), 8);
            const uint8_t gone = part(int32_t(v.age) - int32_t(kLifeMs - kStemOutMs), kStemOutMs);
            for (uint8_t i = 0; i + 1 < v.n; ++i)
            {
                const int32_t t = passed(v, i);
                if (t <= 0) break;
                const Q8 k = t >= int32_t(kNodeMs) ? 256 : Q8(t * 256 / int32_t(kNodeMs));
                const Q8 x0 = Q8(v.x[i]) * 16;
                const Q8 y0 = Q8(v.y[i]) * 16;
                const Q8 x1 = x0 + Q8(int8_t(v.x[i + 1] - v.x[i])) * 16 * k / 256;
                const Q8 y1 = y0 + Q8(v.y[i + 1] - v.y[i]) * 16 * k / 256;
                // Two dots a node instead of a line: a line this short has
                // uneven ends.
                CRGB d = c;
                d.nscale8(uint8_t(255 - gone));
                core::pointWu(f, x0, y0, d, core::Blend::Max);
                core::pointWu(f, (x0 + x1) / 2, (y0 + y1) / 2, d, core::Blend::Max);
                if (k < 256) core::pointWu(f, x1, y1, tone(uint8_t(mood), 2), core::Blend::Max);
            }
        }

        void leaves(const core::Frame& f, const Vine& v, uint16_t air) const
        {
            const uint8_t m = uint8_t(mood);
            for (uint8_t i = 1; i < v.n; i = uint8_t(i + 3))
            {
                const int32_t t = passed(v, i) - int32_t(kNodeMs);
                if (t <= 0) break;
                const uint8_t h = hash8(uint16_t(v.seed + i * 257));
                const bool right = i & 1;
                const uint8_t grown = part(t, kUnfoldMs);
                const int32_t turned = int32_t(v.age) - int32_t(kTurnAt + h * kTurnSpread / 256);
                CRGB c = blend(tone(m, 2), tone(m, 3), part(t - 4000, 14000));
                c.nscale8(uint8_t(190 + (h & 63)));
                if (turned > 0)
                {
                    const uint8_t a = part(turned, kTurnMs);
                    c = a < 128 ? blend(c, tone(m, 4), uint8_t(a * 2)) : blend(tone(m, 4), tone(m, 5), uint8_t((a - 128) * 2));
                }
                const auto sway = int8_t((int32_t(core::isin8(uint8_t((air >> 8) + v.y[i] + h / 4))) - 128) / 12);
                // Off to its own side and a little up.
                auto angle = uint8_t((right ? 18 : 110) + sway + (h & 15) - 8);
                Q8 x = Q8(v.x[i]) * 16 + (int32_t(core::icos8(angle)) - 128) * 330 / 128;
                Q8 y = Q8(v.y[i]) * 16 + (int32_t(core::isin8(angle)) - 128) * 330 / 128;
                Q8 len = 40 + grown * 350 / 255;
                Q8 wid = 30 + grown * 200 / 255;
                const int32_t falling = turned - int32_t(kTurnMs) - h * 20;
                if (falling > 0)
                {
                    // Lets go: from a crawl to 1.2 px/s, rocking as it goes.
                    const uint32_t ft = uint32_t(falling);
                    y -= ft < 2000 ? Q8(ft * ft / 13000) : Q8(307 + (ft - 2000) * 307 / 1000);
                    if (y < -core::q8(1.5)) continue;
                    const auto rock = uint8_t(ft / 14);
                    x += (int32_t(core::isin8(rock)) - 128) * 2;
                    angle = uint8_t(angle + (int32_t(core::isin8(rock)) - 128) / 4);
                }
                leaf(f, x, y, angle, len, wid, c, uint16_t(grown < 128 ? grown * 2 : 256));
            }
        }

        void flowers(const core::Frame& f, const Vine& v, uint16_t air) const
        {
            const uint8_t m = uint8_t(mood);
            const auto share = uint8_t(int(bloom) * 255 / 100);
            for (uint8_t i = 5; i + 1 < v.n; i = uint8_t(i + 6))
            {
                const uint8_t h = hash8(uint16_t(v.seed + i * 991));
                if (h >= share || share == 0) continue;
                const int32_t t = passed(v, i) - int32_t(kBudMs) - h * 40;
                if (t <= 0) continue;
                const uint8_t bud = part(t, 5000);
                const uint8_t open = part(t - 6000, kOpenMs);
                const uint8_t gone = part(int32_t(v.age) - int32_t(kTurnAt + h * 100), 12000);
                const uint8_t breath = core::osc8(uint16_t(air * 2 + h * 256), 215, 255);
                CRGB c = tone(m, 6);
                CRGB heart = tone(m, 7);
                const auto lit = scale8(scale8(bud, uint8_t(255 - gone)), breath);
                c.nscale8(scale8(lit, uint8_t(120 + open / 2)));
                heart.nscale8(scale8(lit, open));
                const Q8 x = Q8(v.x[i]) * 16;
                const Q8 y = Q8(v.y[i]) * 16;
                const uint16_t alpha = uint16_t(scale8(bud, uint8_t(255 - gone))) + 1;
                leaf(f, x, y, 0, 130 + open * 170 / 255, 130 + open * 170 / 255, c, alpha);
                if (open > 0) core::pointWu(f, x, y, heart, core::Blend::Max);
            }
        }

        // A soft ellipse of half-axes len x wid, turned by angle.
        static void leaf(const core::Frame& f, Q8 x, Q8 y, uint8_t angle, Q8 len, Q8 wid, CRGB c, uint16_t alpha)
        {
            const int32_t ca = int32_t(core::icos8(angle)) - 128;
            const int32_t sa = int32_t(core::isin8(angle)) - 128;
            const int32_t rl = 65536 / len;
            const int32_t rw = 65536 / wid;
            const int32_t ix = core::q8Round(x);
            const int32_t iy = core::q8Round(y);
            for (int8_t oy = -2; oy <= 2; ++oy)
                for (int8_t ox = -2; ox <= 2; ++ox)
                {
                    const int32_t dx = core::q8(ix + ox) - x;
                    const int32_t dy = core::q8(iy + oy) - y;
                    const int32_t u = (((dx * ca + dy * sa) >> 7) * rl) >> 8;
                    const int32_t w = (((dy * ca - dx * sa) >> 7) * rw) >> 8;
                    int32_t cover = 420 - ((u * u + w * w) >> 8);
                    if (cover <= 0) continue;
                    if (cover > 256) cover = 256;
                    core::plot(f, ix + ox, iy + oy, c, core::Blend::Over, uint16_t((cover * alpha) >> 8));
                }
        }

        Vine vines_[kVines] = {};
        core::Phase wall_;
        core::Phase air_;
        uint32_t acc_ = 0;
        uint16_t rate_ = 256;
        int16_t speedSeen_ = -1;
    };
}

REGISTER_EFFECT(Ivy, "Плющ", Scenes)
