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

    constexpr uint8_t kBlades = 9;
    constexpr uint8_t kFlies = 8;
    constexpr uint8_t kStars = 3;
    constexpr uint8_t kGlowRow = 8;

    // Per mood: sky at the top, sky half way, sky at the grass, the foot of
    // the grass, its tips, its tips in a gust.
    constexpr uint8_t kTones = 6;
    const uint8_t kMoodRgb[3][kTones][3] CORE_PROGMEM = {
        {{2, 4, 15}, {7, 4, 4}, {40, 11, 1}, {4, 8, 0}, {30, 60, 3}, {150, 140, 14}},      // Сумерки
        {{2, 4, 16}, {1, 4, 7}, {3, 10, 22}, {2, 7, 1}, {14, 42, 4}, {90, 116, 26}},         // Полночь
        {{5, 6, 18}, {10, 5, 4}, {66, 22, 3}, {5, 9, 0}, {46, 66, 4}, {190, 140, 20}},  // Перед рассветом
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
                blades_[i].h = uint8_t((i & 1 ? 122 : 80) + random8(34));
                blades_[i].phase = random8();
            }
            for (Fly& y : fly_)
            {
                y.x = int16_t(random16(16 * 256));
                y.y = int16_t(random16(5 * 256, 11 * 256));
                y.heading.from = y.heading.to = random16();
                y.wait = random16(500, 14000);
                y.glow = 0;
            }
            for (uint8_t i = 0; i < kStars; ++i) starX_[i] = uint8_t(i * 16 / kStars + random8(3));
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

        static constexpr uint16_t kGlowMs = 2600;
        static constexpr uint16_t kMeteorMs = 1400;

        void sky(const core::Frame& f, uint16_t dtMs)
        {
            const uint8_t m = uint8_t(mood);
            const CRGB top = tone(m, 0);
            const CRGB mid = tone(m, 1);
            const CRGB low = tone(m, 2);
            const uint16_t side = side_.advance(dtMs, 5);
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                // A narrow band over the tips. Behind the blades it is dark:
                // a lit blade shows only against darkness.
                const uint8_t away = y > kGlowRow ? uint8_t(y - kGlowRow) : uint8_t(kGlowRow - y);
                const uint8_t glow = away >= 5 ? 0 : uint8_t(255 - away * 51);
                const CRGB cold = y < kGlowRow ? mid : blend(mid, top, uint8_t((y - kGlowRow) * 255 / (15 - kGlowRow)));
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    // The sun went down on one side of the lamp.
                    const uint8_t there = core::osc8(uint16_t(x * 4096 + side), 0, 255);
                    f.at(x, y) = blend(cold, low, scale8(glow, there));
                }
            }
            const uint16_t tw = twinkle_.advance(dtMs, 60);
            for (uint8_t i = 0; i < kStars; ++i)
            {
                const uint8_t b = core::osc8(uint16_t(tw * (i + 2) + i * 13007), 16, 60);
                core::plot(f, starX_[i], 15 - (i * 5 & 3), CRGB(b, b, uint8_t(b + b / 4)), core::Blend::Max);
            }
        }

        void meteor(const core::Frame& f, uint16_t dtMs)
        {
            if (meteorWait_ > dtMs)
            {
                meteorWait_ -= dtMs;
                return;
            }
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
                CRGB c(230, 220, 200);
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

        void grass(const core::Frame& f, uint16_t dtMs)
        {
            const int16_t s = wind;
            if (s != windSeen_)
            {
                windSeen_ = s;
                rate_ = core::sliderMap(s, 30, 330);
                reach_ = core::sliderMap(s, 400, 1100);
            }
            gust_.advance(dtMs, rate_);
            strength_ = uint8_t(90 + scale8(uint8_t(lull_.advance(dtMs, 70) >> 8), 165));
            const uint16_t rustle = rustle_.advance(dtMs, rate_ * 2);

            const uint8_t m = uint8_t(mood);
            const CRGB foot = tone(m, 3);
            const CRGB tip = tone(m, 4);
            const CRGB lit = tone(m, 5);
            // The meadow behind the blades.
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                f.at(x, 0) = foot;
                f.at(x, 1) = foot;
                nblend(f.at(x, 2), foot, 150);
            }
            for (const Blade& b : blades_)
            {
                const uint8_t g = windAt(uint16_t(b.x << 8));
                const int32_t own = int32_t(core::isin8(uint8_t((rustle >> 8) + b.phase))) - 128;
                // At rest every blade droops its own way; straight ones look
                // like a fence.
                const Q8 droop = (int32_t(b.phase) - 128) * 3;
                const Q8 lean = droop + ((int32_t(reach_) * g) >> 8) + ((own * int32_t(reach_)) >> 11);
                const CRGB head = blend(tip, lit, g);
                const Q8 h = Q8(b.h) * 16 - (lean < 0 ? -lean : lean) / 3;   // it bows
                for (uint8_t y = 0; core::q8(y) < h + 256; ++y)
                {
                    const Q8 t = core::q8(y) >= h ? 256 : core::q8(y) * 256 / h;
                    const Q8 cx = Q8(b.x) * 16 + ((lean * ((t * t) >> 8)) >> 8);
                    const Q8 half = 250 - t * 3 / 4;   // 1 px at the foot, 0.2 at the tip
                    const Q8 part = h + 256 - core::q8(y);
                    const CRGB c = blend(foot, head, uint8_t(t > 255 ? 255 : t));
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
                y.x = int16_t(core::wrapQ8(y.x + step(core::q8Cos(a, 150), dtMs)));
                y.y = int16_t(y.y + step(core::q8Sin(a, 90), dtMs));
                if (y.y < 5 * 256) y.y = 5 * 256;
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

        static void lantern(const core::Frame& f, Q8 x, Q8 y, uint8_t b)
        {
            // 1.9 px of soft light; the middle is paler than the rim.
            constexpr int32_t kR2 = 231;   // (1.9 px)^2, Q6
            const int32_t ix = core::q8Round(x);
            const int32_t iy = core::q8Round(y);
            for (int8_t dy = -2; dy <= 2; ++dy)
                for (int8_t dx = -2; dx <= 2; ++dx)
                {
                    const int32_t ox = (core::q8(ix + dx) - x) >> 4;
                    const int32_t oy = (core::q8(iy + dy) - y) >> 4;
                    const int32_t d2 = (ox * ox + oy * oy) >> 2;
                    if (d2 >= kR2) continue;
                    const auto k = uint8_t(255 - d2 * 255 / kR2);
                    const uint8_t v = scale8(scale8(k, k), b);
                    const uint8_t core2 = scale8(v, v);
                    core::plot(f, ix + dx, iy + dy, CRGB(scale8(v, 215), scale8(v, 165), scale8(core2, 14)));
                }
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
        uint8_t starX_[kStars] = {};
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

REGISTER_EFFECT(SummerNight, "Летняя ночь", Scenes)
