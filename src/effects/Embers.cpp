// Embers: a stove at the end of the evening. No flame - a bed of coals, each
// glowing up and dying down on its own time, dark ash between them, their
// light on the wall above. Now and then a draught passes round the stove and
// the coals flare in its wake, one after another, then settle for a long
// while; a rare spark climbs and goes out.
//
// The coals are a dozen big soft lumps in fixed places, not a noise field:
// noise drifts, and glowing patches that slide read as lava. What moves is
// the heat: every coal has its own slow random walk, and a hotter spot that
// crawls over it. Once in a while a coal crumbles to ash and another
// takes its place, so an hour later the bed is a different one.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Flash.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    using core::Q8;

    constexpr uint8_t kCoals = 13;                 // rows of 5, 4 and 4 from the bottom
    constexpr uint8_t kTopRow = 9;                 // first coal of the top one
    constexpr uint8_t kNone = 0xFF;

    constexpr uint16_t kGustMs = 7000;             // a draught going once round
    constexpr uint16_t kCrumbleMs = 9000;          // one coal gone, another in its place
    constexpr uint16_t kSparkMs = 3600;

    // Heat across a coal by squared distance, 16 = its radius: a flat face
    // and a soft edge.
    const uint8_t kFace[24] CORE_PROGMEM = {255, 255, 252, 247, 240, 230, 218, 204, 188, 171, 153, 135,
                                            117, 100, 84, 69, 56, 44, 34, 25, 17, 11, 6, 2};

    // Coal colours, ash to white-hot; the top is orange, not yellow - yellow
    // is a flame.
    constexpr uint8_t kStops = 5;
    const uint8_t kStopAt[kStops] CORE_PROGMEM = {0, 60, 130, 200, 255};
    const uint8_t kRgb[kStops][3] CORE_PROGMEM = {{10, 1, 0}, {62, 5, 0}, {178, 30, 0}, {250, 82, 5}, {255, 134, 30}};

    struct Mood
    {
        uint8_t low, span;     // heat of a coal: from, and how much it may add
        uint8_t gustEvery;     // s between draughts, on average
        uint8_t wall;          // light on the wall, share
    };
    const uint8_t kMoods[3][4] CORE_PROGMEM = {
        {26, 205, 40, 120},    // Вечер
        {90, 165, 26, 170},   // Жаркая печь
        {8, 165, 60, 80},     // Под утро
    };

    struct Coal
    {
        core::Drift heat;
        int16_t x, y;          // Q8
        uint16_t flare;        // what the draught added, x256
        uint8_t size;          // radius, 1/16 px
        uint8_t spin;          // where its hot spot started
    };

    struct Embers final : core::Effect
    {
        PARAM(mood, "Печь", core::Select{FSTR("Вечер;Жаркая;Под утро"), 0});
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(blow, "Подуть", core::Button{});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t i = 0; i < kCoals; ++i)
            {
                place(i);
                coals_[i].heat.acc = uint32_t(random16()) << 16;
                coals_[i].heat.from = random16();
                coals_[i].heat.to = random16();
                coals_[i].flare = 0;
            }
            for (uint8_t e = 0; e < 16; ++e) pal_[e] = ramp(uint8_t(e * 17));
            gust_ = kGustMs;
            gustWait_ = 15000;
            sparkWait_ = 9000;
            crumbleWait_ = 25000;
            spark_ = kSparkMs;
            crumbling_ = kNone;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (dtMs > 100) dtMs = 100;
            const uint8_t* m = kMoods[uint8_t(mood) < 3 ? uint8_t(mood) : 0];
            const Mood now{CORE_READ_BYTE(m), CORE_READ_BYTE(m + 1), CORE_READ_BYTE(m + 2), CORE_READ_BYTE(m + 3)};

            draught(dtMs, now.gustEvery);
            crumble(dtMs);

            for (uint8_t& h : heat_) h = 0;
            const uint16_t crawl = crawl_.advance(dtMs, core::sliderMap(speed, 12, 160));
            const uint16_t rate = core::sliderMap(speed, 20, 320);
            uint16_t sum = 0;
            for (uint8_t i = 0; i < kCoals; ++i) sum = uint16_t(sum + burn(i, dtMs, rate, crawl, now));
            draw(f, uint8_t(sum / kCoals), now.wall);
            spark(f, dtMs);
        }

    private:
        static CRGB ramp(uint8_t at)
        {
            uint8_t i = 0;
            while (i + 2 < kStops && CORE_READ_BYTE(&kStopAt[i + 1]) < at) ++i;
            const uint8_t lo = CORE_READ_BYTE(&kStopAt[i]);
            const uint8_t hi = CORE_READ_BYTE(&kStopAt[i + 1]);
            const CRGB a(CORE_READ_BYTE(&kRgb[i][0]), CORE_READ_BYTE(&kRgb[i][1]), CORE_READ_BYTE(&kRgb[i][2]));
            const CRGB b(CORE_READ_BYTE(&kRgb[i + 1][0]), CORE_READ_BYTE(&kRgb[i + 1][1]), CORE_READ_BYTE(&kRgb[i + 1][2]));
            return blend(a, b, uint8_t(uint16_t(at - lo) * 255 / (hi - lo)));
        }

        // Coal i somewhere about its place in the heap, staggered like bricks.
        void place(uint8_t i)
        {
            Coal& c = coals_[i];
            const uint8_t row = i < 5 ? 0 : (i < kTopRow ? 1 : 2);
            const int32_t along = row == 0 ? i * 819 : (i - (row == 1 ? 5 : kTopRow)) * 1024;
            c.x = int16_t(core::wrapQ8(along + row * 400 + random8() * 3));
            // The heap is uneven and the layers follow it, or their joints
            // line up into shelves.
            c.y = int16_t(row * 740 + 60 + core::osc8(uint16_t(c.x * 32), 0, 255) * (row + 2) / 2 + random8() * (row + 1) / 2);
            c.size = random8(28, 46);
            c.spin = random8();
        }

        void draught(uint16_t dtMs, uint8_t every)
        {
            if (blow.pressed())
            {
                // Blown at from the front, so it shows there at once.
                startGust(80, false);
            }
            if (gust_ < kGustMs)
            {
                gust_ = uint16_t(gust_ + dtMs);
                return;
            }
            if (gustWait_ > dtMs)
            {
                gustWait_ -= dtMs;
                return;
            }
            // Not both in the call: their order would be the compiler's choice.
            const bool left = random8() < 128;
            startGust(random8(), left);
            gustWait_ = every * 600u + uint32_t(random8()) * every * 3u;
        }

        void startGust(uint8_t from, bool left)
        {
            gust_ = 0;
            gustFrom_ = from;
            gustLeft_ = left;
        }

        void crumble(uint16_t dtMs)
        {
            if (crumbling_ == kNone)
            {
                crumbleWait_ = crumbleWait_ > dtMs ? uint16_t(crumbleWait_ - dtMs) : 0;
                if (crumbleWait_ != 0) return;
                crumbling_ = random8(kCoals);
                crumble_ = 0;
                return;
            }
            const bool before = crumble_ < kCrumbleMs / 2;
            crumble_ = uint16_t(crumble_ + dtMs);
            if (before && crumble_ >= kCrumbleMs / 2) place(crumbling_);
            if (crumble_ >= kCrumbleMs)
            {
                crumbling_ = kNone;
                crumbleWait_ = uint16_t(20000 + random8() * 100u);
            }
        }

        // One coal's heat for this frame, spread over the pixels it covers.
        uint8_t burn(uint8_t i, uint16_t dtMs, uint16_t rate, uint16_t crawl, const Mood& now)
        {
            Coal& c = coals_[i];
            // No two coals keep the same time.
            uint8_t walk = uint8_t(c.heat.advance(dtMs, uint32_t(rate) * (12 + i * 5 % 11) / 16) >> 8);
            // Squared: most of the bed smoulders, one or two coals are alive.
            walk = uint8_t((uint16_t(walk) + scale8(walk, walk) * 2u) / 3);

            if (gust_ < kGustMs)
            {
                // The front of the draught: a hump three columns wide going round.
                auto at = uint8_t(uint32_t(gust_) * 256 / kGustMs);
                if (gustLeft_) at = uint8_t(-at);
                const auto off = int8_t(uint8_t(at + gustFrom_) - uint8_t(c.x >> 4));
                const uint8_t near = uint8_t(off < 0 ? -off : off);
                if (near < 40)
                {
                    const auto want = uint16_t(uint16_t(40 - near) * 5u * 256u);
                    if (want > c.flare) c.flare = uint16_t(c.flare + uint32_t(want - c.flare) * dtMs / 700);
                }
            }
            c.flare = uint16_t(c.flare - uint32_t(c.flare) * dtMs / 5000);

            uint16_t h = uint16_t(now.low + scale8(walk, now.span) + (c.flare >> 8));
            if (h > 255) h = 255;
            if (i == crumbling_)
            {
                const uint16_t t = crumble_ < kCrumbleMs / 2 ? uint16_t(kCrumbleMs / 2 - crumble_)
                                                             : uint16_t(crumble_ - kCrumbleMs / 2);
                h = scale8(uint8_t(h), ease8InOutCubic(uint8_t(uint32_t(t) * 255 / (kCrumbleMs / 2 + 1))));
            }

            const uint8_t heat = uint8_t(h);
            lump(c.x, c.y, c.size, scale8(heat, 190));
            // The hot spot goes round the coal, each at its own angle.
            const auto a = uint16_t(crawl * (i & 1 ? 1 : -1) + (uint16_t(c.spin) << 8));
            lump(c.x + core::q8Cos(a, c.size * 9), c.y + core::q8Sin(a, c.size * 6), uint8_t(c.size * 5 / 8),
                 scale8(heat, 60));
            return heat;
        }

        void lump(Q8 cx, Q8 cy, uint8_t r16, uint8_t heat)
        {
            const uint32_t inv = (16u << 16) / (uint32_t(r16) * r16);
            const int32_t reach = (r16 * 5) / 64 + 1;
            const int32_t x0 = core::q8Round(cx);
            const int32_t y0 = core::q8Round(cy);
            for (int32_t y = y0 - reach; y <= y0 + reach; ++y)
            {
                if (y < 0 || y >= MATRIX_HEIGHT) continue;
                const int32_t dy = (core::q8(int(y)) - cy) * 5 / 64;   // lying flat: wider than tall
                for (int32_t x = x0 - reach; x <= x0 + reach; ++x)
                {
                    const int32_t dx = (core::q8(int(x)) - cx) / 16;
                    const uint32_t d = (uint32_t(dx * dx + dy * dy) * inv) >> 16;
                    if (d >= sizeof(kFace)) continue;
                    uint8_t& px = heat_[uint16_t(y) * MATRIX_WIDTH + uint16_t(core::wrapX(x))];
                    px = qadd8(px, scale8(heat, CORE_READ_BYTE(&kFace[d])));
                }
            }
        }

        // Ash is dark red, not black; above the heap, the light of the coals
        // on the stove's wall, fading upwards.
        void draw(core::Frame& f, uint8_t mean, uint8_t wall)
        {
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                const uint8_t up = y < 6 ? 255 : uint8_t(255 - (y - 6) * 22);
                const uint8_t lit = scale8(scale8(mean, wall), scale8(up, up));
                const CRGB air(scale8(lit, 100), scale8(lit, 13), 0);
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const uint8_t h = heat_[uint16_t(y) * MATRIX_WIDTH + x];
                    CRGB c = h == 0 ? CRGB(CRGB::Black) : ColorFromPalette(pal_, h, 255, LINEARBLEND_NOWRAP);
                    c |= air;
                    f.at(x, y) = c;
                }
            }
        }

        void spark(core::Frame& f, uint16_t dtMs)
        {
            if (spark_ >= kSparkMs)
            {
                sparkWait_ = sparkWait_ > dtMs ? uint16_t(sparkWait_ - dtMs) : 0;
                if (sparkWait_ != 0) return;
                sparkWait_ = uint16_t(14000 + random8() * 130u);
                spark_ = 0;
                const Coal& c = coals_[random8(kTopRow, kCoals)];
                sparkX_ = c.x;
                sparkY_ = c.y;
                return;
            }
            spark_ = uint16_t(spark_ + dtMs);
            const auto t = uint8_t(uint32_t(spark_ < kSparkMs ? spark_ : kSparkMs) * 255 / kSparkMs);
            // Quick off the coal, slower as it cools; it sways, but on a curve.
            const uint8_t rise = ease8InOutQuad(uint8_t(128 + t / 2));
            const Q8 y = sparkY_ + Q8((rise - 128) * 2 * 9);
            const Q8 x = sparkX_ + core::q8Sin(uint16_t(t * 330u), Q8(t));
            const uint8_t life = t < 30 ? uint8_t(t * 8) : uint8_t(255 - (t - 30));
            CRGB c = core::rgb(255, 95, 12);
            c = blend(CRGB(150, 10, 0), c, life).nscale8(life);
            core::discWu(f, core::wrapQ8(x), y, core::q8(0.7), c, core::Blend::Max);
        }

        uint8_t heat_[MATRIX_WIDTH * MATRIX_HEIGHT] = {};
        CRGBPalette16 pal_;
        Coal coals_[kCoals];
        core::Phase crawl_;
        uint16_t gust_ = kGustMs;
        uint32_t gustWait_ = 0;
        uint16_t spark_ = kSparkMs;
        uint16_t sparkWait_ = 0;
        uint16_t crumble_ = 0;
        uint16_t crumbleWait_ = 0;
        int16_t sparkX_ = 0;
        int16_t sparkY_ = 0;
        uint8_t crumbling_ = kNone;
        uint8_t gustFrom_ = 0;
        bool gustLeft_ = false;
    };
}

// store: Печь в конце вечера: угли разгораются и гаснут каждый в своём ритме, а если на них подуть, жар обходит лампу по кругу.
// store-version: 1
REGISTER_EFFECT(Embers, "Угли", Flame)
