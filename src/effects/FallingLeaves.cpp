// Falling leaves: from a crown in autumn colours at the top of the lamp a few
// big leaves drift down in arcs through a warm haze and gather in a glowing
// heap; now and then a gust picks the heap up and carries it round the lamp.
//
// A leaf glides like a pendulum without a string: fast through the bottom of
// each swing, nearly still at its ends, tilted along its path. It also turns
// over on a slower clock of its own, and that is what makes it a leaf rather
// than a falling dot: edge on it is a thin dark sliver, face on it is wide
// and catches the light.
//
// The crown and the heap are there to say where the leaves come from and
// where they go: without them this is sparks over embers.
//
// The heap is sixteen column heights. What lands raises them, they slump
// sideways, and they smoulder down slowly, so the heap neither grows without
// end nor goes out.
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

    constexpr uint8_t kLeaves = 12;
    constexpr uint8_t kCols = MATRIX_WIDTH;

    // Per mood: haze at the foot, haze at the top, three leaf colours, bark.
    constexpr uint8_t kTones = 6;
    constexpr Q8 kTrunk = core::q8(6.5);
    const uint8_t kMoodRgb[3][kTones][3] CORE_PROGMEM = {
        {{8, 4, 4}, {3, 5, 15}, {230, 120, 8}, {200, 46, 2}, {120, 8, 2}, {30, 16, 5}},  // Сумерки
        {{12, 4, 1}, {7, 2, 1}, {255, 140, 8}, {230, 58, 2}, {150, 12, 2}, {30, 15, 1}},   // Закат
        {{9, 6, 3}, {4, 5, 9}, {255, 170, 12}, {225, 118, 2}, {170, 66, 0}, {70, 56, 28}},  // Берёзы
    };

    CRGB tone(uint8_t mood, uint8_t which)
    {
        const uint8_t* p = kMoodRgb[mood > 2 ? 0 : mood][which];
        return CRGB(CORE_READ_BYTE(p), CORE_READ_BYTE(p + 1), CORE_READ_BYTE(p + 2));
    }

    // h runs through the three leaf colours.
    CRGB leafColour(uint8_t mood, uint8_t h)
    {
        return h < 128 ? blend(tone(mood, 2), tone(mood, 3), uint8_t(h * 2))
                       : blend(tone(mood, 3), tone(mood, 4), uint8_t((h - 128) * 2));
    }

    struct FallingLeaves final : core::Effect
    {
        PARAM(mood, "Настроение", core::Select{FSTR("Сумерки;Закат;Берёзы"), 0});
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(count, "Листья", 1, 8, 6);
        PARAM(gusts, "Порывы ветра", core::Switch{true});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t x = 0; x < kCols; ++x) heap_[x] = uint16_t(450 + random16(300));
            for (uint8_t i = 0; i < kLeaves; ++i) leaves_[i].wait = uint16_t(i * 1700 + random16(900));
            gustWait_ = 35000;
            thin_.set(49152);   // full to begin with
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (dtMs > 200) dtMs = 200;   // a stall is lost time, not a leap
            const int16_t s = speed;
            if (s != speedSeen_)
            {
                speedSeen_ = s;
                rate_ = uint16_t(core::sliderMapF(s, 0.4f, 2.6f) * 256.0f);
            }
            acc_ += uint32_t(dtMs) * rate_;
            const auto dt = uint16_t(acc_ >> 8);
            acc_ &= 0xFF;

            haze(f, dtMs);
            trunk(f);
            weather(dt);
            sinceDrop_ = uint16_t(sinceDrop_ > 60000 ? sinceDrop_ : sinceDrop_ + dt);
            settle(dt);
            // Leaves first: they come out from under the crown and sink into
            // the heap instead of appearing and vanishing.
            for (uint8_t i = 0; i < kLeaves; ++i) fly(f, i, dt);
            foliage(f, dtMs);
        }

    private:
        struct Leaf
        {
            int16_t x = 0, y = 0;     // Q8 px
            int16_t lift = 0;         // Q8 px/s, the gust's push up
            int16_t carry = 0;        // Q8 px/s round the lamp
            uint16_t swing = 0;       // phase of the pendulum
            uint16_t flip = 0;        // phase of turning over
            uint16_t wait = 0;        // ms before it falls again
            uint8_t hue = 0;          // 0..255 through the three colours
            uint8_t own = 0;          // its own tempo
            bool up = false;          // in the air
        };

        void haze(const core::Frame& f, uint16_t dtMs)
        {
            const CRGB low = tone(uint8_t(mood), 0);
            const CRGB top = tone(uint8_t(mood), 1);
            const uint16_t a = haze_.advance(dtMs, 13);
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                const CRGB row = blend(low, top, uint8_t(y * 17));
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    CRGB c = row;
                    f.at(x, y) = c.nscale8_video(core::osc8(uint16_t(x * 4096 + a), 150, 255));
                }
            }
        }

        // The gust: 0 = still air. It swells and dies over its seven seconds.
        void weather(uint16_t dt)
        {
            if (gustAt_ == 0)
            {
                if (!gusts.on()) return;
                if (gustWait_ > dt)
                {
                    gustWait_ -= dt;
                    return;
                }
                gustDir_ = (random8() & 1) ? 1 : -1;
            }
            gustAt_ = uint16_t(gustAt_ + dt);
            if (gustAt_ >= kGustMs)
            {
                gustAt_ = 0;
                gust_ = 0;
                gustWait_ = uint32_t(random8(45, 100)) * 1000;
                return;
            }
            gust_ = core::wave8(uint16_t(uint32_t(gustAt_) * 65535 / kGustMs - 16384));
            // Tears leaves off the heap while it is rising.
            tear_ = uint16_t(tear_ + dt);
            if (gustAt_ < kGustMs / 2 && gust_ > 60 && tear_ > 260)
            {
                tear_ = 0;
                for (Leaf& l : leaves_)
                {
                    if (l.up) continue;
                    const uint8_t x = random8(kCols);
                    if (heap_[x] + due_[x] < 400) break;
                    due_[x] = int16_t(due_[x] - 200);
                    l = Leaf{};
                    l.x = int16_t(x * 256);
                    l.y = int16_t(heap_[x] - kSunk);
                    l.lift = int16_t(random16(700, 1300));
                    dress(l);
                    break;
                }
            }
        }

        static void dress(Leaf& l)
        {
            l.swing = random16();
            l.flip = random16();
            l.hue = random8();
            l.own = random8();
            l.up = true;
        }

        // The heap slumps towards level and smoulders down to a bed.
        void settle(uint16_t dt)
        {
            slump_ = uint16_t(slump_ + dt);
            while (slump_ >= 50)
            {
                slump_ = uint16_t(slump_ - 50);
                uint16_t prev = heap_[kCols - 1];
                const uint16_t first = heap_[0];
                for (uint8_t x = 0; x < kCols; ++x)
                {
                    const uint16_t here = heap_[x];
                    const uint16_t next = x + 1 < kCols ? heap_[x + 1] : first;
                    const int32_t pull = (int32_t(prev) + next - 2 * int32_t(here)) / 128;
                    int32_t h = int32_t(here) + pull;
                    if (h > 420 && random8() < 30) --h;
                    if (h < 380) ++h;
                    // What landed or was torn off, spread over a second or so.
                    const int16_t part = due_[x] > 5 ? 5 : (due_[x] < -5 ? -5 : due_[x]);
                    due_[x] = int16_t(due_[x] - part);
                    h += part;
                    if (h < 128) h = 128;
                    heap_[x] = uint16_t(h);
                    prev = here;
                }
            }
        }

        // The crown and the heap: one patchwork of leaf colours, seen
        // where there are leaves.
        void foliage(const core::Frame& f, uint16_t dtMs)
        {
            const uint8_t m = uint8_t(mood);
            const auto a = uint8_t(coals_.advance(dtMs, 50) >> 8);
            const auto b = uint8_t(rustle_.advance(dtMs, 31 + gust_ / 2) >> 8);
            // Over some four minutes the crown thins, sky showing between the
            // leaves, and fills again.
            const uint8_t bare = core::osc8(thin_.advance(dtMs, 4), 0, 72);
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                // The crown is deep round the trunk and a mere fringe on the
                // far side. Multipliers of 16 close round the lamp.
                Q8 off = core::dxWrapQ8(core::q8(x) - kTrunk);
                if (off < 0) off = -off;
                const Q8 fringe = 1420 - off * 5 / 9 + core::isin8(uint8_t(x * 48 + b)) + core::isin8(uint8_t(x * 80 - b)) * 3 / 4;
                for (uint8_t y = 0; y < f.height(); ++y)
                {
                    const bool low = y < f.height() / 2;
                    Q8 in = low ? Q8(heap_[x]) - core::q8(y) : fringe - bare * 4 - core::q8(f.height() - 1 - y);
                    if (in <= 0) continue;
                    if (in > 256) in = 256;
                    const uint8_t patch = uint8_t((core::isin8(uint8_t(x * 32 + y * 40)) + core::isin8(uint8_t(x * 48 - y * 50))) / 2);
                    CRGB c = leafColour(m, patch);
                    // Patches glow and dim, each at its own time.
                    const uint8_t glow = core::isin8(uint8_t(a + x * 48 + y * 37));
                    if (low)
                        c.nscale8(uint8_t(30 + scale8(glow, 60)));
                    else
                    {
                        // Two waves crossing in the crown: where they meet a
                        // bough lights up, and the gust hurries one of them.
                        const uint8_t stir = core::isin8(uint8_t(x * 32 - y * 29 - b * 2));
                        c.nscale8(uint8_t(40 + scale8(scale8(glow, stir), 150)));
                        const int32_t gap = (int32_t(core::isin8(uint8_t(x * 48 + y * 61 + b))) - bare) * 5 + 90;
                        if (gap < in) in = gap < 0 ? 0 : gap;
                    }
                    core::plot(f, x, y, c, core::Blend::Over, uint16_t(in));
                }
            }
        }

        void trunk(const core::Frame& f) const
        {
            const CRGB bark = tone(uint8_t(mood), 5);
            for (uint8_t y = 0; y < f.height() - 2; ++y)
            {
                // Flares at the root and where the boughs begin.
                Q8 half = 190;
                if (y < 4) half += (4 - y) * 40;
                if (y > 9) half += (y - 9) * 50;
                for (int8_t d = -2; d <= 3; ++d)
                {
                    const Q8 off = core::q8(core::q8Floor(kTrunk) + d) - kTrunk;
                    const Q8 cover = half + 128 - (off < 0 ? -off : off);
                    if (cover > 0) core::plot(f, core::q8Floor(kTrunk) + d, y, bark, core::Blend::Over, uint16_t(cover > 256 ? 256 : cover));
                }
            }
        }

        // Of a few random places along the crown, the one farthest from every
        // leaf still in the upper half.
        int16_t clearPlace() const
        {
            int16_t best = 0;
            Q8 bestGap = -1;
            for (uint8_t k = 0; k < 5; ++k)
            {
                const auto at = int16_t(random16(kCols * 256));
                Q8 gap = core::q8(kCols);
                for (const Leaf& l : leaves_)
                {
                    if (!l.up || l.y < int16_t(core::q8(7))) continue;
                    Q8 d = core::dxWrapQ8(at - l.x);
                    if (d < 0) d = -d;
                    if (d < gap) gap = d;
                }
                if (gap > bestGap)
                {
                    bestGap = gap;
                    best = at;
                }
            }
            return best;
        }

        void fly(const core::Frame& f, uint8_t i, uint16_t dt)
        {
            Leaf& l = leaves_[i];
            if (!l.up)
            {
                if (i >= uint8_t(count)) return;
                if (l.wait > dt)
                {
                    l.wait = uint16_t(l.wait - dt);
                    return;
                }
                // One at a time, and not over one that has just let go.
                if (sinceDrop_ < 1500) return;
                sinceDrop_ = 0;
                l = Leaf{};
                l.x = clearPlace();
                l.y = int16_t(core::q8(17));
                dress(l);
            }

            // One swing in 3.2..4.6 s, one turn over in 4..7 s.
            l.swing = uint16_t(l.swing + uint32_t(dt) * (14 + (l.own & 7)));
            l.flip = uint16_t(l.flip + uint32_t(dt) * (9 + (l.own >> 5)));
            const int32_t glide = core::sinFull(uint16_t(l.swing + 16384));   // speed along the arc
            const int32_t fast = (glide < 0 ? -glide : glide) >> 7;           // 0..255

            // What the gust does to it, eased in and out.
            const int32_t wantCarry = int32_t(gustDir_) * gust_ * (4 + (l.own & 3));
            l.carry = int16_t(l.carry + (wantCarry - l.carry) * int32_t(dt) / 900);
            // Rounded up: truncated, the last of the lift would never go, and
            // a leaf that is still lifted does not land.
            if (l.lift > 0) l.lift = int16_t(l.lift - (int32_t(l.lift) * dt + 1799) / 1800);

            const int32_t vx = ((glide * 760) >> 15) + l.carry;
            const int32_t vy = -(130 + fast) + l.lift + gust_;
            l.x = int16_t(core::wrapQ8(l.x + step(vx, dt)));
            l.y = int16_t(l.y + step(vy, dt));
            if (l.y > int16_t(core::q8(18))) l.y = int16_t(core::q8(18));

            const uint8_t col = uint8_t(core::wrapX(core::q8Round(l.x)));
            if (l.lift < 100 && l.y < int16_t(heap_[col]) - kSunk)
            {
                // Lands: the heap takes it over a few columns.
                bump(col, 110);
                bump(uint8_t((col + 1) & (kCols - 1)), 60);
                bump(uint8_t((col + kCols - 1) & (kCols - 1)), 60);
                l.up = false;
                l.wait = random16(300, 3000);
                return;
            }
            // Goes out as it sinks: the heap is lower next door, and there the
            // leaf would still show when it is let go.
            const Q8 sunk = Q8(heap_[col]) - l.y;
            draw(f, l, glide, uint16_t(sunk <= 0 ? 256 : sunk >= kSunk ? 0 : 256 - sunk * 256 / kSunk));
        }

        void bump(uint8_t x, uint16_t by)
        {
            if (heap_[x] + due_[x] < 1000) due_[x] = int16_t(due_[x] + by);
        }

        void draw(const core::Frame& f, const Leaf& l, int32_t glide, uint16_t cover) const
        {
            const uint8_t m = uint8_t(mood);
            CRGB c = leafColour(m, l.hue);
            // Face on: wide and lit. Edge on: a sliver, and darker.
            int32_t face = core::sinFull(l.flip) >> 7;   // -256..255
            if (face < 0) face = -face;
            c.nscale8(uint8_t(110 + (face * 145 >> 8)));
            const Q8 wid = 100 + (face * 220 >> 8);
            const Q8 len = 480;
            // Tilted along the path: up to 40 degrees either way.
            const auto angle = uint8_t(-(glide * 28 >> 15));
            core::leafWu(f, l.x, l.y, angle, len, wid, c, core::LeafTip::Pointed, core::Blend::Over, cover);
        }

        // Dithered, so a crawl of a fraction of a unit a frame still moves.
        static int32_t step(int32_t perSecond, uint16_t dt)
        {
            const int32_t n = perSecond * dt;
            const int32_t r = random16(1000);
            return n >= 0 ? (n + r) / 1000 : -((r - n) / 1000);
        }

        static constexpr uint16_t kGustMs = 7000;
        static constexpr int16_t kSunk = 400;   // Q8 px under the surface: out of sight

        Leaf leaves_[kLeaves] = {};
        uint16_t heap_[kCols] = {};   // Q8 px
        int16_t due_[kCols] = {};     // height on its way in (or out)
        core::Phase haze_;
        core::Phase coals_;
        core::Phase rustle_;
        core::Phase thin_;
        uint32_t acc_ = 0;
        uint32_t gustWait_ = 0;
        uint16_t gustAt_ = 0;
        uint16_t tear_ = 0;
        uint16_t slump_ = 0;
        uint16_t sinceDrop_ = 60000;
        uint16_t rate_ = 256;
        int16_t speedSeen_ = -1;
        uint8_t gust_ = 0;
        int8_t gustDir_ = 1;
    };
}

// store: Крупные осенние листья планируют с кроны сквозь тёплую дымку и складываются в тлеющую кучу, которую иногда подхватывает ветер.
// store-version: 1
REGISTER_EFFECT(FallingLeaves, "Листопад", Scenes)
