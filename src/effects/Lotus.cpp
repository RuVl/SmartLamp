// A lotus on a dark pond that opens and closes as slowly as one breathes in
// sleep.
//
// Five petals fan out from one point: opening is their angle and nothing
// else. The heart is lit from inside and shows only when the petals part, so
// the flower grows brighter as it opens; when it is wide open a few golden
// motes leave it and float up. Below lies the water with the flower upside
// down in it.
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

    constexpr uint8_t kPond = 4;       // rows of water
    constexpr uint8_t kMotes = 4;
    constexpr Q8 kAxis = core::q8(7.5);

    // Outer petals, inner ones, the one behind, the heart, the night over it.
    // Neighbours differ in brightness: in one tone the flower is a ball.
    constexpr uint8_t kMoods = 3;
    const uint8_t kRgb[kMoods][5][3] CORE_PROGMEM = {
        {{104, 6, 26}, {235, 62, 62}, {150, 14, 40}, {255, 150, 30}, {4, 4, 16}},    // Розовый
        {{70, 38, 24}, {220, 140, 74}, {104, 54, 30}, {255, 140, 20}, {2, 7, 16}},   // Белый
        {{16, 14, 100}, {104, 84, 220}, {40, 32, 150}, {255, 150, 40}, {2, 4, 14}},   // Синий
    };

    struct Lotus final : core::Effect
    {
        PARAM(mood, "Цветок", core::Select{FSTR("Розовый;Белый;Синий"), 0});
        PARAM(speed, "Скорость", 1, 100, 40);

        void begin(core::Frame& f) override
        {
            f.clear();
            breath_.set(50000);   // on its way open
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
            // 48 s in and out, and how far it opens wanders.
            const uint8_t deep = uint8_t(180 + (depth_.advance(ms, 30) >> 8) * 75 / 255);
            // Never quite shut: a bud is an egg.
            const uint8_t open = uint8_t(80 + scale8(core::wave8(breath_.advance(ms, 21)), uint8_t(deep - 80)));
            night(f, open);
            flower(f, open);
            motes(f, open, ms);
            pond(f, ms);
        }

    private:
        struct Mote
        {
            int32_t y;     // Q16 px, 0 = not there
            int16_t x;     // Q8 px
        };

        [[nodiscard]] CRGB tone(uint8_t which) const
        {
            const uint8_t* p = kRgb[mood_][which];
            return core::rgb(CORE_READ_BYTE(p), CORE_READ_BYTE(p + 1), CORE_READ_BYTE(p + 2));
        }

        void night(const core::Frame& f, uint8_t open) const
        {
            const CRGB air = tone(4);
            const CRGB heart = tone(3);
            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    CRGB c = air;
                    c.nscale8(uint8_t(255 - y * 9));
                    // The light of the heart in the air round the flower.
                    const Q8 dx = core::dxWrapQ8(core::q8(x) - kAxis);
                    const Q8 dy = core::q8(y) - core::q8(6);
                    const int32_t d2 = (dx * dx + dy * dy) >> 8;    // Q8 px^2
                    if (d2 < 12000)
                    {
                        const auto near = uint8_t((12000 - d2) / 47);
                        CRGB g = heart;
                        // Multiplied out before it is cut to 8 bits, so that
                        // the pixels take their steps at different moments.
                        c += g.nscale8(uint8_t(uint32_t(scale8(near, near)) * (72 + open) / (9 * 256)));
                    }
                    f.at(x, y) = c;
                }
        }

        // One petal, `tilt` from the vertical, 65536 to the turn. It is
        // core::leafWu with the angle in 16 bits: these turn so slowly that
        // the 256 steps of an 8-bit one are seen as ticks.
        static void petal(const core::Frame& f, int16_t tilt, Q8 len, Q8 wid, CRGB c)
        {
            const auto a = uint16_t(16384 + tilt);
            const int32_t ca = core::icos16(a) >> 3;
            const int32_t sa = core::isin16(a) >> 3;
            const Q8 cx = kAxis + ((len * ca) >> 12);
            const Q8 cy = core::q8(kPond) + 90 + ((len * sa) >> 12);
            const int32_t rl = 65536 / len;
            const int32_t rw = 65536 / wid;
            for (uint8_t y = kPond - 1; y < f.height(); ++y)
            {
                const Q8 dy = core::q8(y) - cy;
                if (dy > len * 21 / 16 || dy < -len * 21 / 16) continue;
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const Q8 dx = core::q8(x) - cx;
                    // Along and across, 256 = one half-axis.
                    const int32_t u = (((dx * ca + dy * sa) >> 12) * rl) >> 8;
                    const int32_t v = (((dy * ca - dx * sa) >> 12) * rw) >> 8;
                    if (u > 336 || u < -336 || v > 336 || v < -336) continue;
                    const int32_t in = (300 - ((u * u) >> 8) - (v < 0 ? -v : v)) * 2;
                    if (in > 0) core::plot(f, x, y, c, core::Blend::Over, uint16_t(in > 256 ? 256 : in));
                }
            }
        }

        void flower(const core::Frame& f, uint8_t open) const
        {
            const CRGB outer = tone(0);
            const CRGB inner = tone(1);
            const CRGB behind = tone(2);
            // Closed, it is a bud of petals side by side.
            const int16_t t1 = int16_t(2816 + open * 36);
            const int16_t t2 = int16_t(1280 + open * 24);
            for (int8_t s = -1; s <= 1; s += 2) petal(f, int16_t(s * t1), core::q8(2.8), core::q8(0.95), outer);
            petal(f, 0, core::q8(4.3), core::q8(1.1), behind);
            for (int8_t s = -1; s <= 1; s += 2) petal(f, int16_t(s * t2), core::q8(3.7), core::q8(0.85), inner);
            // The heart, seen when they part.
            CRGB heart = tone(3);
            core::leafWu(f, kAxis, core::q8(kPond) + 420, 64, core::q8(1.8), core::q8(1.0), heart.nscale8(open), core::LeafTip::Round, core::Blend::Max);
        }

        void motes(const core::Frame& f, uint8_t open, uint16_t ms)
        {
            wait_ = wait_ > ms ? uint16_t(wait_ - ms) : 0;
            for (uint8_t i = 0; i < kMotes; ++i)
            {
                Mote& m = mote_[i];
                if (m.y == 0)
                {
                    if (wait_ != 0 || open < 165) continue;
                    wait_ = random16(2200, 5200);
                    m.y = int32_t(core::q8(9)) * 256;
                    m.x = int16_t(kAxis + random16(512) - 256);
                }
                m.y += 130 * ms * 32 / 125;             // half a pixel a second
                const Q8 y = m.y >> 8;
                if (y > core::q8(16)) { m.y = 0; continue; }
                const Q8 x = m.x + core::q8Sin(uint16_t(m.y / 14 + i * 17000), core::q8(1.1));
                const Q8 left = core::q8(16) - y;
                const Q8 up = y - core::q8(9);
                CRGB c = core::rgb(255, 176, 52);
                if (up < 512) c.nscale8(uint8_t(up / 2));
                core::discWu(f, x, y, core::q8(0.7), c.nscale8(uint8_t(left > 1400 ? 230 : left * 230 / 1400)), core::Blend::Max);
            }
        }

        // The water shows what stands over it, squashed, dimmer and wavering.
        void pond(const core::Frame& f, uint16_t ms)
        {
            const uint16_t w = ripple_.advance(ms, 170);
            const CRGB water = core::rgb(0, 10, 18);
            const CRGB pad = core::rgb(2, 40, 10);
            for (uint8_t y = 0; y < kPond; ++y)
            {
                const uint8_t deep = uint8_t(kPond - 1 - y);      // 0 at the shore
                const Q8 from = core::q8(kPond) + deep * 440;
                const Q8 sway = core::q8Sin(uint16_t(w + y * 15000), 60 + deep * 70);
                CRGB row[MATRIX_WIDTH];
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const Q8 sx = core::wrapQ8(core::q8(x) + sway);
                    const auto ix = uint8_t(core::q8Floor(sx));
                    const auto iy = uint8_t(core::q8Floor(from));
                    const CRGB a = f.at(ix, iy);
                    const CRGB b = f.at(uint8_t(core::wrapX(ix + 1)), iy);
                    row[x] = blend(a, b, core::q8Frac(sx));
                }
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    CRGB c = row[x].nscale8(uint8_t(120 - deep * 22));
                    c += water;
                    f.at(x, y) = c;
                }
            }
            // Leaves on the water: two at the flower's feet, two round the back.
            core::leafWu(f, core::q8(3.4), core::q8(3.1), 0, core::q8(2.3), core::q8(0.75), pad, core::LeafTip::Round);
            core::leafWu(f, core::q8(11.8), core::q8(2.8), 0, core::q8(2.5), core::q8(0.75), pad, core::LeafTip::Round);
            core::leafWu(f, core::q8(15.6), core::q8(1.4), 0, core::q8(2.0), core::q8(0.7), pad, core::LeafTip::Round);
        }

        Mote mote_[kMotes] = {};
        core::Phase breath_;
        core::Phase ripple_;
        core::Drift depth_;
        uint16_t wait_ = 0;
        int16_t speedSeen_ = -1;
        uint16_t rate_ = 256;
        uint8_t rest_ = 0;
        uint8_t mood_ = 0;
    };
}

// store: Лотос на тёмном пруду медленно раскрывается и закрывается; когда он открыт, из него поднимаются золотые огоньки.
// store-version: 1
REGISTER_EFFECT(Lotus, "Лотос", Water)
