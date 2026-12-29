// Sky lanterns: paper lanterns let go into a deep blue night. The near ones
// are big and bright and pass by, the far ones are embers that hardly move.
//
// Depth is a size, a speed and a brightness taken together: 1 : 0.55 : 0.25,
// which is all the parallax sixteen columns have room for. One breeze carries
// them all: the sideways push is one noise curve read at the lantern's height,
// so a gust climbs the lamp and every lantern leans into it in turn instead of
// each wobbling on its own.
//
// Own idea and implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Fixed.h"
#include "core/Flash.h"
#include "core/Noise.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    using core::Q8;

    constexpr uint8_t kNear = 4;
    constexpr uint8_t kMid = 4;
    constexpr uint8_t kFar = 8; // all three in fours, see launch()
    constexpr uint8_t kAll = kFar + kMid + kNear;   // drawn in this order, back to front

    // Half width and height of the paper bag, in 1/16 px, its light and its
    // speed as shares of the near one's.
    struct Depth
    {
        uint8_t half, tall, light, pace;
    };
    const Depth kDepth[3] CORE_PROGMEM = {
        {6, 16, 90, 64},     // far
        {15, 40, 170, 140},  // mid
        {28, 78, 255, 255},  // near
    };

    // Colours of a scene: the sky over the ground and at the top, the lantern
    // at its flame and at its crown, the ground.
    enum : uint8_t { kLow, kHigh, kFlame, kCrown, kGround, kLooks };
    constexpr uint8_t kScenes = 3;
    const uint8_t kLook[kScenes][kLooks][3] CORE_PROGMEM = {
        {{3, 6, 22}, {0, 1, 5}, {255, 138, 34}, {205, 42, 0}, {0, 1, 2}},   // Ночь
        {{38, 8, 4}, {2, 1, 9}, {255, 150, 40}, {225, 62, 2}, {2, 0, 1}}, // Закат
        {{3, 6, 22}, {0, 1, 5}, {255, 138, 34}, {205, 42, 0}, {0, 3, 12}},  // Над озером
    };

    constexpr uint8_t kWater = 3; // rows of the lake

    struct SkyLanterns final : core::Effect
    {
        PARAM(scene, "Сцена", core::Select{FSTR("Ночь;Закат;Над озером"), 0});
        PARAM(speed, "Скорость", 1, 100, 45);
        PARAM(count, "Сколько фонариков", 1, 100, 70);

        void begin(core::Frame& f) override
        {
            f.clear();
            air_ = uint32_t(random16()) << 8;
            // The evening is already under way: lanterns all the way up.
            for (uint8_t i = 0; i < kAll; ++i)
            {
                launch(i);
                lanterns_[i].wait = 0;
                const uint8_t d = depthOf(i);
                const uint8_t n = d == 0 ? kFar : (d == 1 ? kMid : kNear);
                const uint8_t k = d == 0 ? i : (d == 1 ? i - kFar : i - kFar - kMid);
                lanterns_[i].y = (int32_t(k) * (22 << 16)) / n - (3 << 16) + int32_t(random16());
            }
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const int16_t s = speed;
            if (s != speedSeen_)
            {
                speedSeen_ = s;
                rise_ = uint16_t(core::sliderMapF(s, 0.12f, 2.4f) * 65.536f + 0.5f);
            }
            air_ += uint32_t(dtMs) * 16;
            sky(f);
            const uint8_t want = uint8_t(3 + (uint16_t(int(count)) * (kAll - 3)) / 100);
            for (uint8_t i = 0; i < kAll; ++i)
            {
                // Fewer lanterns thins every depth in turn; the last three are
                // a near one on the front, a middle one and a far one.
                const bool on = uint8_t((i * 5 + 4) % kAll) < want;
                fly(f, i, dtMs, on);
            }
            if (int(scene) == 2) lake(f);
            else hill(f);
        }

    private:
        struct Lantern
        {
            int32_t y;      // Q16 px, the bottom of the bag
            int16_t x;      // Q8 px
            uint16_t wait;  // ms before it is let go
            uint8_t seed;
            bool live;
        };

        static uint8_t depthOf(uint8_t i) { return i < kFar ? 0 : (i < kFar + kMid ? 1 : 2); }

        CRGB look(uint8_t which) const
        {
            uint8_t s = uint8_t(int(scene));
            if (s >= kScenes) s = 0;
            const uint8_t* p = kLook[s][which];
            return CRGB(CORE_READ_BYTE(p), CORE_READ_BYTE(p + 1), CORE_READ_BYTE(p + 2));
        }

        void launch(uint8_t i)
        {
            Lantern& l = lanterns_[i];
            const uint8_t d = depthOf(i);
            l.live = true;
            l.seed = random8();
            l.y = -(int32_t(6) << 16);
            l.wait = uint16_t(random16(4000));
            // Every other one keeps to the front, taking its left and its right
            // in turn, so the side the lamp is looked at from is never left
            // empty; the rest go anywhere that is not on top of a neighbour.
            const bool front = (i & 1) == 0;
            const Q8 side = (i & 2) != 0 ? core::q8(4.3) : core::q8(8);
            for (uint8_t attempt = 0; attempt < 6; ++attempt)
            {
                l.x = front && (d == 2 || attempt < 3) ? int16_t(side + random16(core::q8(2.7))) : int16_t(random16(core::q8(16)));
                bool clear = true;
                for (uint8_t j = kFar; j < kAll; ++j)
                {
                    if (j == i || d == 0 || lanterns_[j].y > (8 << 16)) continue;
                    if (abs(core::dxWrapQ8(lanterns_[j].x - l.x)) < core::q8(4)) clear = false;
                }
                if (clear) break;
            }
        }

        void sky(core::Frame& f) const
        {
            const CRGB low = look(kLow);
            const CRGB high = look(kHigh);
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                const CRGB c = blend(low, high, qmul8(y, 24));
                for (uint8_t x = 0; x < f.width(); ++x) f.at(x, y) = c;
            }
        }

        // A low hill in front, its top row half sky: the lanterns come up from
        // behind something, not out of the lamp's rim. It catches a little of
        // their light.
        void hill(core::Frame& f) const
        {
            const CRGB ground = look(kGround);
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                CRGB lit = f.at(x, 2);
                lit.nscale8(26);
                CRGB& edge = f.at(x, 1);
                edge = blend(ground + lit, edge, 110);
                f.at(x, 0) = ground + lit;
            }
        }

        // Three rows of still water. A true mirror would show only the three
        // rows above it, so the reflection is squeezed: each row stands for
        // three rows of sky, and a lantern's streak follows it most of the way
        // up. Rows slide against each other a little, as ripples do.
        void lake(core::Frame& f) const
        {
            const CRGB water = look(kGround);
            for (uint8_t r = 0; r < kWater; ++r)
            {
                const Q8 slide = (int32_t(core::isin8(uint8_t((air_ >> 9) * (3 + r) / 3 + r * 90))) - 128) * (3 - r);
                const auto at = core::q8Floor(slide);
                const auto part = core::q8Frac(slide);
                const uint8_t dim = uint8_t(70 + r * 45);
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    uint16_t sum[3] = {0, 0, 0};
                    for (uint8_t k = 0; k < 3; ++k)
                    {
                        const auto y = uint8_t(kWater + (kWater - 1 - r) * 3 + k);
                        const CRGB c = blend(f.at(uint8_t(core::wrapX(x + at)), y),
                                             f.at(uint8_t(core::wrapX(x + at + 1)), y), part);
                        sum[0] += c.r;
                        sum[1] += c.g;
                        sum[2] += c.b;
                    }
                    CRGB c(uint8_t(sum[0] / 3), uint8_t(sum[1] / 3), uint8_t(sum[2] / 3));
                    c.nscale8(dim);
                    // Blue water under an orange streak would turn it mauve.
                    f.at(x, r) = c + CRGB(water).nscale8(uint8_t(255 - qadd8(c.r, qadd8(c.r, c.r))));
                }
            }
        }

        void fly(core::Frame& f, uint8_t i, uint16_t dtMs, bool on)
        {
            Lantern& l = lanterns_[i];
            const uint8_t d = depthOf(i);
            if (!l.live)
            {
                // The two that share a side of the lamp follow each other:
                // the next is let go when the last is half way up.
                const bool room = d == 0 || !lanterns_[i ^ 2].live || lanterns_[i ^ 2].y > (8 << 16);
                if (on && room) launch(i);
                return;
            }
            if (l.wait > dtMs)
            {
                l.wait = uint16_t(l.wait - dtMs);
                return;
            }
            l.wait = 0;
            const uint8_t pace = CORE_READ_BYTE(&kDepth[d].pace);
            // No two rise alike: 80..120 %.
            const uint32_t own = (uint32_t(pace) * (205 + (l.seed & 63) + ((l.seed >> 2) & 31))) >> 8;
            l.y += int32_t((uint32_t(rise_) * own * dtMs) >> 8);
            if (l.y > (int32_t(f.height()) << 16) + (1 << 16))
            {
                l.live = false;
                return;
            }

            const Q8 y = Q8(l.y >> 8);
            // The breeze: read lower down later, so a gust climbs.
            const auto gust = int16_t(int16_t(core::noise8(uint16_t(air_ >> 9), uint16_t(y / 8 + 4096))) - 128);
            const Q8 x = l.x + (int32_t(gust) * 5 * (64 + (pace >> 1))) / 192;

            // A candle: breathes deep and slow, trembles faint and fast.
            const auto t = uint16_t(air_ >> 6);
            const auto own8 = uint16_t(l.seed * 251);
            int16_t glow = int16_t(215 + (int16_t(core::noise8(own8, t)) - 128) * 3 / 4 +
                                   (int16_t(core::noise8(uint16_t(own8 + 9000), uint16_t(t * 5))) - 128) / 6);
            if (glow > 255) glow = 255;
            if (glow < 120) glow = 120;
            bag(f, x, y, d, scale8(uint8_t(glow), CORE_READ_BYTE(&kDepth[d].light)));
        }

        // One lantern: a paper bag open at the bottom, a little wider at the
        // shoulders and round on top, lit from below by its flame.
        void bag(core::Frame& f, Q8 cx, Q8 bottom, uint8_t d, uint8_t light) const
        {
            const Q8 half = Q8(CORE_READ_BYTE(&kDepth[d].half)) * 16;
            const Q8 tall = Q8(CORE_READ_BYTE(&kDepth[d].tall)) * 16;
            const CRGB flame = look(kFlame);
            const CRGB paper = look(kCrown);
            const auto x0 = core::q8Floor(cx - half - 128);
            const auto x1 = core::q8Floor(cx + half + 383);
            for (int32_t y = core::q8Floor(bottom); y <= core::q8Floor(bottom + tall + 255); ++y)
            {
                if (y < 0 || y >= f.height()) continue;
                const Q8 up = core::q8(int(y)) - bottom;  // of the pixel's centre
                Q8 v = up + 128;
                if (tall - up + 128 < v) v = tall - up + 128;
                if (v <= 0) continue;
                if (v > 256) v = 256;
                // Mouth narrower than the shoulders, and the dome closing in.
                const int32_t t = up <= 0 ? 0 : (up >= tall ? 255 : (up * 255) / tall);
                Q8 w = half - (half * (t < 128 ? 128 - t : 0)) / 512;
                if (t > 190) w -= (half * (t - 190)) / 130;
                CRGB c = blend(flame, paper, uint8_t(t));
                c.nscale8(scale8(light, uint8_t(255 - (t * 5) / 8)));
                for (int32_t x = x0; x <= x1; ++x)
                {
                    const Q8 dx = abs(core::q8(int(x)) - cx);
                    Q8 a = w + 128 - dx;
                    if (a <= 0) continue;
                    if (a > 256) a = 256;
                    core::plot(f, x, y, c, core::Blend::Over, uint16_t((a * v) >> 8));
                }
            }
        }

        Lantern lanterns_[kAll] = {};
        uint32_t air_ = 0;
        uint16_t rise_ = 30;
        int16_t speedSeen_ = -1;
    };
}

// store: Бумажные фонарики уплывают в синюю ночь: ближние большие и яркие, дальние едва тлеют, и ветерок покачивает их по очереди.
REGISTER_EFFECT(SkyLanterns, "Небесные фонарики", Scenes)
