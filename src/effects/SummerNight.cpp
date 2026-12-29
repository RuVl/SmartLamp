// A summer night in tall grass: the meadow stands at the foot of the lamp, a
// slow wind runs round it, and over it hangs the last of the dusk, with
// fireflies.
//
// Three layers, each on its own clock. The sky hardly moves: only the
// afterglow creeps round the lamp. The grass is what one looks at: one gust
// at a time travels round, and the blades it reaches bow and catch the light,
// so it is the wind that is seen, not blades swaying each on its own. The
// fireflies are the events: one glows up and fades, and sometimes another
// answers it.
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

    constexpr uint8_t kBlades = 8;
    constexpr uint8_t kFlies = 8;
    constexpr uint8_t kStars = 5;

    // Per mood: deep sky, sky over the glow, the glow, the grass, its edge
    // against the sky, a tip in the gust. The grass is one dark mass and the
    // glow behind it is lighter: that edge is what says "meadow".
    constexpr uint8_t kTones = 6;
    const uint8_t kMoodRgb[3][kTones][3] CORE_PROGMEM = {
        {{2, 4, 16}, {4, 4, 8}, {60, 19, 1}, {2, 10, 0}, {5, 26, 0}, {110, 130, 8}},     // Сумерки
        {{1, 3, 13}, {2, 4, 9}, {8, 15, 28}, {1, 8, 0}, {3, 22, 2}, {70, 104, 24}},     // Полночь
        {{5, 6, 20}, {9, 5, 8}, {96, 36, 5}, {3, 10, 0}, {8, 28, 0}, {150, 130, 12}},  // Перед рассветом
    };

    CRGB tone(uint8_t mood, uint8_t which)
    {
        const uint8_t* p = kMoodRgb[mood > 2 ? 0 : mood][which];
        return CRGB(CORE_READ_BYTE(p), CORE_READ_BYTE(p + 1), CORE_READ_BYTE(p + 2));
    }

    struct SummerNight final : core::Effect
    {
        PARAM(mood, "Настроение", core::Select{FSTR("Сумерки;Полночь;Перед рассветом"), 0});
        PARAM(wind, "Ветер", 1, 100, 40);
        PARAM(flies, "Светлячки", 0, kFlies, 5);

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t i = 0; i < kBlades; ++i)
            {
                // Spread evenly, then pushed about: chance alone leaves bald
                // patches.
                blades_[i].x = uint8_t(i * 256 / kBlades + random8(12));
                blades_[i].h = uint8_t((i & 1 ? 162 : 124) + random8(26));
                blades_[i].phase = random8();
            }
            for (Fly& y : fly_)
            {
                y.x = int16_t(random16(16 * 256));
                y.y = int16_t(random16(6 * 256, 11 * 256));
                y.heading.from = y.heading.to = random16();
                y.wait = random16(500, 14000);
                y.glow = 0;
            }
            for (uint8_t i = 0; i < kStars; ++i) star_[i] = uint8_t((i * 16 / kStars + random8(3)) << 4 | (13 + random8(3)));
            gust_.set(random16());
            meteorWait_ = 20000;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            sky(f, dtMs);
            meteor(f, dtMs);
            grass(f, dtMs);
            fireflies(f, dtMs);
        }

    private:
        struct Blade
        {
            uint8_t x;     // Q4 px
            uint8_t h;     // Q4 px
            uint8_t phase;
        };

        struct Fly
        {
            int16_t x, y;       // Q8 px
            core::Drift heading;
            uint16_t wait;      // ms to the next glow
            uint16_t glow;      // ms into the glow, 0 = dark
        };

        static constexpr uint16_t kGlowMs = 3800;
        static constexpr uint16_t kMeteorMs = 1400;

        void sky(const core::Frame& f, uint16_t dtMs)
        {
            const uint8_t m = uint8_t(mood);
            const CRGB top = tone(m, 0);
            const CRGB mid = tone(m, 1);
            const CRGB low = tone(m, 2);
            const uint16_t side = side_.advance(dtMs, 5);
            // The sun went down on one side of the lamp.
            uint8_t there[MATRIX_WIDTH];
            for (uint8_t x = 0; x < MATRIX_WIDTH; ++x) there[x] = core::osc8(uint16_t(x * 4096 + side), 90, 255);
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                // A thin band among the tips: gone two rows higher, and dark
                // again lower down, where light between the blades would read
                // as a fire behind them.
                const uint8_t away = uint8_t(y > 7 ? y - 7 : 7 - y);
                const uint8_t glow = away == 0 ? 255 : (away == 1 ? 170 : (away == 2 ? 60 : 0));
                const CRGB cold = y < 7 ? tone(m, 3) : blend(mid, top, uint8_t((y - 7) * 31));
                for (uint8_t x = 0; x < f.width(); ++x)
                    f.at(x, y) = glow == 0 ? cold : blend(cold, low, scale8(glow, there[x]));
            }
            const uint16_t tw = twinkle_.advance(dtMs, 20);
            for (uint8_t i = 0; i < kStars; ++i)
            {
                const uint8_t b = core::osc8(uint16_t(tw * (i + 2) + i * 13007), 40, 70);
                core::plot(f, star_[i] >> 4, star_[i] & 15, CRGB(b, b, uint8_t(b + b / 4)).nscale8(uint8_t(255 - i * 32)), core::Blend::Max);
            }
        }

        void meteor(const core::Frame& f, uint16_t dtMs)
        {
            if (meteorWait_ > dtMs)
            {
                meteorWait_ -= dtMs;
                return;
            }
            meteorWait_ = 0;
            if (meteorAt_ == 0)
            {
                meteorX_ = random8();
                meteorLeft_ = random8() & 1;
            }
            meteorAt_ = uint16_t(meteorAt_ + dtMs);
            if (meteorAt_ >= kMeteorMs)
            {
                meteorAt_ = 0;
                meteorWait_ = uint32_t(random8(40, 110)) * 1000;
                return;
            }
            const Q8 run = Q8(uint32_t(meteorAt_) * core::q8(8) / kMeteorMs);
            const uint8_t life = core::wave8(uint16_t(uint32_t(meteorAt_) * 65535 / kMeteorMs - 16384));
            const Q8 dir = meteorLeft_ ? -1 : 1;
            for (uint8_t i = 0; i < 6; ++i)
            {
                const Q8 r = run - i * 150;
                if (r < 0) break;
                CRGB c = core::rgb(230, 220, 200);
                c.nscale8(scale8(life, uint8_t(255 - i * 42)));
                core::pointWu(f, Q8(meteorX_) * 16 + dir * r, core::q8(15) - r * 5 / 8, c, core::Blend::Max);
            }
        }

        // The wind at a point of the ring, 0..255: one gust that goes round,
        // and dies down now and then.
        uint8_t windAt(uint16_t turn) const
        {
            const uint8_t w = core::wave8(uint16_t(turn - gust_.get()));
            return scale8(scale8(scale8(w, w), w), strength_);
        }

        // Dark at the foot, a little lighter at the edge; only what stands
        // tall takes the light, and only in the gust.
        static CRGB grassAt(uint8_t y, uint8_t gust, CRGB foot, CRGB tip, CRGB lit)
        {
            const uint8_t up = y >= 7 ? 255 : uint8_t(y * 36);
            const CRGB c = up == 255 ? tip : blend(foot, tip, up);
            const uint8_t light = scale8(scale8(up, up), gust);
            return light == 0 ? c : blend(c, lit, light);
        }

        void grass(const core::Frame& f, uint16_t dtMs)
        {
            const int16_t s = wind;
            if (s != windSeen_)
            {
                windSeen_ = s;
                rate_ = core::sliderMap(s, 30, 330);
                reach_ = core::sliderMap(s, 400, 1100);
            }
            const auto lull = uint8_t(lull_.advance(dtMs, 70) >> 8);
            strength_ = uint8_t(90 + scale8(lull, 165));
            // A strong gust runs faster than a weak one: at an even pace it
            // comes round like the beam of a lighthouse.
            gust_.advance(dtMs, int32_t(rate_) * (128 + lull) / 256);
            const uint16_t rustle = rustle_.advance(dtMs, rate_ * 2);

            const uint8_t m = uint8_t(mood);
            const CRGB foot = tone(m, 3);
            const CRGB tip = tone(m, 4);
            const CRGB lit = tone(m, 5);
            // The mass of the field: solid, with an uneven top that bows as
            // the gust passes and catches the light along its upper rows.
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                const uint8_t g = windAt(uint16_t(x * 4096));
                const Q8 h = 1020 + core::isin8(uint8_t(x * 48)) + core::isin8(uint8_t(x * 112)) / 2 - g;
                for (uint8_t y = 0; core::q8(y) < h; ++y)
                {
                    const Q8 in = h - core::q8(y);
                    core::plot(f, x, y, grassAt(y, g, foot, tip, lit), core::Blend::Over, uint16_t(in > 256 ? 256 : in));
                }
            }
            for (const Blade& b : blades_)
            {
                const uint8_t g = windAt(uint16_t(b.x << 8));
                const int32_t own = int32_t(core::isin8(uint8_t((rustle >> 8) + b.phase))) - 128;
                // They all lean the same way even at rest, some a little
                // more: a field, not a fence.
                const Q8 lean = 230 + b.phase + ((int32_t(reach_) * g) >> 8) + ((own * int32_t(reach_)) >> 11);
                const Q8 h = Q8(b.h) * 16 - lean / 3;   // it bows
                for (uint8_t y = 2; core::q8(y) < h + 256; ++y)
                {
                    const Q8 t = core::q8(y) >= h ? 256 : core::q8(y) * 256 / h;
                    const Q8 t2 = (t * t) >> 8;
                    const Q8 cx = Q8(b.x) * 16 + ((lean * t2) >> 8);
                    const Q8 half = 330 - t * 7 / 8;   // 1.3 px at the foot, 0.4 at the tip
                    const Q8 part = h + 256 - core::q8(y);
                    const CRGB c = grassAt(y, g, foot, tip, lit);
                    const int32_t ix = core::q8Round(cx);
                    for (int8_t d = -2; d <= 2; ++d)
                    {
                        Q8 off = core::q8(ix + d) - cx;
                        if (off < 0) off = -off;
                        Q8 cover = half + 128 - off;
                        if (cover <= 0) continue;
                        if (cover > 256) cover = 256;
                        if (part < 256) cover = (cover * part) >> 8;
                        core::plot(f, ix + d, y, c, core::Blend::Over, uint16_t(cover));
                    }
                }
            }
        }

        void fireflies(const core::Frame& f, uint16_t dtMs)
        {
            const auto n = uint8_t(flies);
            for (uint8_t i = 0; i < n && i < kFlies; ++i)
            {
                Fly& y = fly_[i];
                const uint16_t a = y.heading.advance(dtMs, 220);
                y.x = int16_t(core::wrapQ8(y.x + step(core::q8Cos(a, 250), dtMs)));
                y.y = int16_t(y.y + step(core::q8Sin(a, 150), dtMs));
                if (y.y < 6 * 256) y.y = 6 * 256;
                if (y.y > 11 * 256) y.y = 11 * 256;
                if (y.glow == 0)
                {
                    if (y.wait > dtMs)
                    {
                        y.wait = uint16_t(y.wait - dtMs);
                        continue;
                    }
                    if (random8() < 110) answer(i, n);
                }
                y.glow = uint16_t(y.glow + dtMs);
                if (y.glow >= kGlowMs)
                {
                    y.glow = 0;
                    y.wait = random16(5000, 16000);
                    continue;
                }
                const uint8_t b = core::wave8(uint16_t(uint32_t(y.glow) * 65535 / kGlowMs - 16384));
                lantern(f, y.x, y.y, b);
            }
        }

        // The nearest thing to a conversation: a dark one is told to glow a
        // second after this one has started.
        void answer(uint8_t who, uint8_t n)
        {
            const uint8_t j = random8(n);
            if (j == who || fly_[j].glow != 0) return;
            fly_[j].wait = random16(900, 1500);
        }

        // A core of one pixel's worth of light in a faint halo.
        static void lantern(const core::Frame& f, Q8 x, Q8 y, uint8_t b)
        {
            core::leafWu(f, x, y, 0, 300, 300, CRGB(scale8(b, 80), scale8(b, 46), 0), core::LeafTip::Round,
                         core::Blend::Max);
            core::pointWu(f, x, y, CRGB(b, scale8(b, 175), scale8(b, 12)), core::Blend::Max);
        }

        // Dithered, so a crawl of a fraction of a unit a frame still moves.
        static int32_t step(int32_t perSecond, uint16_t dtMs)
        {
            const int32_t n = perSecond * dtMs;
            const int32_t r = random16(1000);
            return n >= 0 ? (n + r) / 1000 : -((r - n) / 1000);
        }

        Blade blades_[kBlades] = {};
        Fly fly_[kFlies] = {};
        uint8_t star_[kStars] = {};   // column << 4 | row
        core::Phase side_;
        core::Phase twinkle_;
        core::Phase gust_;
        core::Phase rustle_;
        core::Drift lull_;
        uint32_t meteorWait_ = 0;
        uint16_t meteorAt_ = 0;
        int16_t windSeen_ = -1;
        uint16_t rate_ = 100;
        uint16_t reach_ = 400;
        uint8_t strength_ = 160;
        uint8_t meteorX_ = 0;
        bool meteorLeft_ = false;
    };
}

// store: Последний свет заката над высокой травой: ветер обходит луг и клонит стебли, загораются светлячки и иногда отвечают друг другу.
// store-version: 1
REGISTER_EFFECT(SummerNight, "Летняя ночь", Scenes)
