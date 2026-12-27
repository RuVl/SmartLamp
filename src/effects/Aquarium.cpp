// Aquarium: a dark round tank with slow shafts of light from the surface, a
// sand floor, swaying weed, now and then a string of bubbles, and a few plump
// fish that cruise, turn, hover and dart, drawn at subpixel positions so they
// glide rather than hop.
//
// The lamp is a cylinder: the tank is a round one with no side glass. The
// fish swim round it the short way to wherever they head, the shafts are
// noise on a ring, and food can fall anywhere round the lamp.
#include <FastLED.h>
#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Flash.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    constexpr uint8_t kMaxFish = 5;
    constexpr uint8_t kBubbles = 6;
    constexpr uint8_t kFlakes = 6;

    // Back, belly, tail per kind: neon tetra, goldfish, guppy (its tail takes
    // the fish's own hue instead).
    const uint8_t kKinds[3][3][3] CORE_PROGMEM = {
        {{0, 200, 230}, {230, 20, 30}, {60, 150, 200}},
        {{255, 84, 0}, {255, 140, 16}, {150, 44, 0}},
        {{170, 130, 70}, {120, 80, 40}, {0, 0, 0}},
    };

    enum Mood : uint8_t { Cruise, Hover, Dart, Feed };

    constexpr float kRound = float(MATRIX_WIDTH);

    // x folded round the lamp into 0..width.
    float wrapF(float x)
    {
        while (x < 0.0f) x += kRound;
        while (x >= kRound) x -= kRound;
        return x;
    }

    // dx the short way round the lamp.
    float dxF(float dx)
    {
        while (dx > kRound / 2) dx -= kRound;
        while (dx < -kRound / 2) dx += kRound;
        return dx;
    }

    struct Fish
    {
        float x, y, vx, vy;  // px, px/s
        int8_t tx, ty;       // where it is heading
        uint8_t kind, hue;
        uint8_t mood;
        uint16_t tail;       // tail beat phase
        int8_t facing;       // +1 right, -1 left
        float turn;          // facing, eased: a fish turns round, it does not flip
        uint16_t moodMs;     // time left in this mood
    };

    struct Bubble
    {
        int16_t x, y; // Q8.8
        uint8_t wobble;
        uint8_t speed; // px/s x16, grows as it rises
    };

    struct Flake
    {
        int16_t x, y; // Q8.8, y < 0 = none
    };

    CRGB kindColor(uint8_t kind, uint8_t part, uint8_t hue)
    {
        if (kind == 2 && part == 2) return CHSV(hue, 220, 230);
        const uint8_t* c = kKinds[kind][part];
        return CRGB(CORE_READ_BYTE(c), CORE_READ_BYTE(c + 1), CORE_READ_BYTE(c + 2));
    }

    struct Aquarium final : core::Effect
    {
        PARAM(fish, "Рыбки", 1, kMaxFish, 3);
        PARAM(speed, "Скорость", 1, 100, 30);
        PARAM(kind, "Рыбы", core::Select{FSTR("Неоны;Золотые;Гуппи;Смешанные"), 1});
        PARAM(bubbles, "Аэратор", core::Switch{true});
        PARAM(food, "Покормить", core::Button{});

        void begin(core::Frame& f) override
        {
            for (uint8_t i = 0; i < kMaxFish; ++i) spawn(fish_[i]);
            for (auto& b : bubbles_) b.y = -1;
            for (auto& fl : flakes_) fl.y = -1;
            untilFeed_ = 25000;
            weedX_[0] = random8(2, 5);
            weedX_[1] = random8(10, 14);
            light_ = uint32_t(random16()) << 8;
            for (uint8_t x = 0; x < MATRIX_WIDTH; ++x)
                dune_[x] = uint8_t(core::isin8(uint8_t(x * 16 + weedX_[0] * 40)) / 2 + core::isin8(uint8_t(x * 32 + 90)) / 4);
            (void)f;
        }

        // Sprinkles food on the surface; the fish go for it. The «Покормить»
        // button, and now and then on its own.
        void feed()
        {
            const uint8_t cx = random8(16);
            for (auto& fl : flakes_)
            {
                fl.x = int16_t(core::wrapQ8((cx + random8(5) - 2) * 256 + random8()));
                fl.y = int16_t((15 * 256) + random8());
            }
        }

        // A knock on the glass at (x, y): nearby fish dart away. For the
        // «Стук» joystick.
        void startle(float x, float y)
        {
            for (uint8_t i = 0; i < uint8_t(fish); ++i)
            {
                Fish& p = fish_[i];
                const float dx = dxF(p.x - x), dy = p.y - y;
                if (dx * dx + dy * dy > 36.0f) continue;
                setMood(p, Dart);
                p.tx = int8_t(wrapF(p.x + (dx > 0 ? 5.0f : -5.0f)));
                p.ty = int8_t(random8(4, 13));
            }
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (int16_t(speed) != speedSeen_)
            {
                speedSeen_ = speed;
                mult_ = uint16_t(core::sliderMapF(speedSeen_, 0.3f, 2.0f) * 256.0f + 0.5f);
            }
            clock_ += uint32_t(dtMs) * mult_;
            const auto dt = uint16_t(clock_ >> 8);
            clock_ &= 0xFF;
            const auto kindNow = uint8_t(kind);
            if (kindNow != kindSeen_)
            {
                kindSeen_ = kindNow;
                for (uint8_t i = 0; i < kMaxFish; ++i) fish_[i].kind = pickKind(kindNow, i);
            }

            if (food.pressed()) feed();
            // On the speed-scaled clock: at «Скорость» 100 the fish are fed
            // ~2 times as often, as everything else in the tank speeds up.
            if (untilFeed_ > dt) untilFeed_ = uint16_t(untilFeed_ - dt);
            else
            {
                feed();
                untilFeed_ = uint16_t(35000 + random16(30000)); // stays under 65 535
            }

            water(f, dt);
            weeds(f, dt);
            flakes(f, dt);
            const auto n = uint8_t(fish);
            for (uint8_t i = 0; i < n && i < kMaxFish; ++i) swim(i, n, dt);
            for (uint8_t i = 0; i < n && i < kMaxFish; ++i) drawFish(f, fish_[i]);
            if (bubbles.on()) bubble(f, dt);
            if (sparkle_ > 0)
            {
                // A glint where a flake was eaten.
                core::discWu(f, core::Q8(sparkX_ * 256.0f), core::Q8(sparkY_ * 256.0f), core::q8(0.7),
                             CRGB(sparkle_, sparkle_, sparkle_ / 2), core::Blend::Add);
                sparkle_ = sparkle_ > dt ? uint8_t(sparkle_ - dt) : 0;
            }
        }

    private:
        // «Смешанные» deals the kinds round in turn, so a mixed tank is
        // never three goldfish by chance.
        static uint8_t pickKind(uint8_t choice, uint8_t i) { return choice < 3 ? choice : uint8_t(i % 3); }

        void spawn(Fish& p) const
        {
            p.x = float(random8(16));
            p.y = float(random8(4, 13));
            p.vx = random8() < 128 ? 1.5f : -1.5f;
            p.vy = 0;
            p.kind = pickKind(uint8_t(kind), uint8_t(&p - fish_));
            p.hue = random8();
            p.facing = p.vx > 0 ? 1 : -1;
            p.turn = p.facing;
            p.tail = random16();
            setMood(p, Cruise);
        }

        // Each fish keeps to its own depth, give or take, so they pass each
        // other rather than merge into one blot of light.
        [[nodiscard]] int8_t depth(const Fish& p) const { return int8_t(4 + uint8_t(&p - fish_) * 4 % 10 + random8(3)); }

        void setMood(Fish& p, uint8_t mood) const
        {
            p.mood = mood;
            switch (mood)
            {
            case Hover: p.moodMs = uint16_t(1500 + random16(3000)); break;
            case Dart: p.moodMs = uint16_t(500 + random16(500)); break;
            case Feed: p.moodMs = 8000; break;
            default:
                p.moodMs = uint16_t(3000 + random16(6000));
                p.tx = int8_t(random8(16));
                p.ty = depth(p);
                break;
            }
        }

        // ---- the tank ---------------------------------------------------

        void water(core::Frame& f, uint16_t dt)
        {
            // Shafts of light slanting down from the surface: one ring of
            // noise a frame, read further along on every row. Webbed caustics
            // are finer than the shade can show - they came out as trembling.
            light_ += uint32_t(dt) * 10; // 40 noise units a second, a shaft lives ~6 s
            core::CylNoise ring;
            ring.setup(60, uint16_t(light_ >> 5));
            uint8_t shaft[MATRIX_WIDTH + 1];
            for (uint8_t x = 0; x < MATRIX_WIDTH; ++x)
            {
                const auto n = int32_t(inoise16(uint32_t(ring.u(x)) << 8, uint32_t(ring.v(x)) << 8, light_) >> 6);
                const int32_t v = ((n - 480) * 5) >> 3; // the brighter half of the noise
                shaft[x] = uint8_t(v < 0 ? 0 : (v > 255 ? 255 : v));
            }
            shaft[MATRIX_WIDTH] = shaft[0];
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                const CRGB base(0, uint8_t(2 + y / 2), uint8_t(12 + y));
                const auto reach = uint8_t(30 + y * 15); // fades with depth
                const uint16_t slant = uint16_t(y * 110);
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const uint16_t at = uint16_t(x * 256 + slant);
                    const uint8_t i = uint8_t(at >> 8) % MATRIX_WIDTH;
                    const uint8_t c = scale8(lerp8by8(shaft[i], shaft[i + 1], uint8_t(at)), reach);
                    CRGB px = base + CRGB(0, c / 4, c / 3);
                    if (y == 0) px = CRGB(80, 44, 12);
                    else if (y == 1) px = blend(px, CRGB(56, 30, 8), dune_[x]);
                    f.at(x, y) = px;
                }
            }
        }

        void weeds(core::Frame& f, uint16_t dt)
        {
            sway_ += uint32_t(dt) * 13; // a sway in 5 s
            const auto sway = uint16_t(sway_);
            for (uint8_t w = 0; w < 2; ++w)
            {
                const uint8_t h = w == 0 ? 7 : 10;
                core::Q8 px = core::q8(weedX_[w]), py = core::q8(1);
                for (uint8_t y = 2; y <= h; ++y)
                {
                    // Sideways offset grows with height: the root is planted, the
                    // tip swings most. Up to ~1.5 px at the top.
                    const int s = int(core::isin8(uint8_t((sway >> 8) + y * 24 + w * 90))) - 128;
                    const core::Q8 x = core::q8(weedX_[w]) + (s * 384 * y) / (128 * h);
                    const core::Q8 yy = core::q8(y);
                    const CRGB c = CRGB(2, uint8_t(30 + y * 5), uint8_t(8 + y));
                    core::lineWu(f, px, py, x, yy, c, core::Blend::Max);
                    // Two columns thick but for the tip.
                    if (y + 2 < h) core::lineWu(f, px + 256, py, x + 256, yy, c, core::Blend::Max);
                    px = x;
                    py = yy;
                }
            }
        }

        void bubble(core::Frame& f, uint16_t dt)
        {
            // A string of three, then the water rests.
            if (bubbleAcc_ > dt) bubbleAcc_ = uint16_t(bubbleAcc_ - dt);
            else
            {
                string_ = uint8_t(string_ == 0 ? 2 : string_ - 1);
                bubbleAcc_ = string_ != 0 ? uint16_t(350 + random16(300)) : uint16_t(5000 + random16(7000));
                for (auto& b : bubbles_)
                    if (b.y < 0)
                    {
                        b.x = int16_t(weedX_[1] * 256 + 300);
                        b.y = 256;
                        b.wobble = random8();
                        b.speed = 24; // 1.5 px/s
                        break;
                    }
            }
            for (auto& b : bubbles_)
            {
                if (b.y < 0) continue;
                // Buoyancy: bubbles speed up as they rise, and wobble.
                b.y = int16_t(b.y + (int32_t(b.speed) * dt * 16) / 1000);
                if (b.speed < 70) b.speed = uint8_t(qadd8(b.speed, uint8_t(dt > 2000 ? 250 : (dt + 7) >> 3)));
                b.wobble = uint8_t(b.wobble + (dt >> 3));
                if (b.y >= 15 * 256 + 128)
                {
                    b.y = -1;
                    continue;
                }
                const core::Q8 x = b.x + ((int(core::isin8(b.wobble)) - 128) * 3 / 4);
                core::pointWu(f, x, b.y, CRGB(50, 90, 110), core::Blend::Add);
            }
        }

        void flakes(core::Frame& f, uint16_t dt)
        {
            // 0.7 px/s; the remainder is kept, or a slow lamp's small dt
            // rounds to no step at all and the food hangs at the surface.
            sinkRest_ = uint16_t(sinkRest_ + uint32_t(dt) * 256 % 1400);
            const int32_t sink = int32_t(uint32_t(dt) * 256 / 1400) + sinkRest_ / 1400;
            sinkRest_ %= 1400;
            for (auto& fl : flakes_)
            {
                if (fl.y < 0) continue;
                fl.y = int16_t(fl.y - sink);
                if (fl.y < 256)
                {
                    fl.y = -1; // lost in the sand
                    continue;
                }
                core::pointWu(f, fl.x + ((int(core::isin8(uint8_t(fl.y >> 3))) - 128) / 2), fl.y, CRGB(160, 110, 50),
                              core::Blend::Over);
            }
        }

        // ---- fish -------------------------------------------------------

        void swim(uint8_t i, uint8_t n, uint16_t dt)
        {
            Fish& p = fish_[i];
            const float s = float(dt) / 1000.0f;
            p.moodMs = p.moodMs > dt ? uint16_t(p.moodMs - dt) : 0;

            // Food beats everything: head for the nearest flake.
            int8_t food = -1;
            float best = 1e9f;
            for (uint8_t k = 0; k < kFlakes; ++k)
            {
                if (flakes_[k].y < 0) continue;
                const float dx = dxF(flakes_[k].x / 256.0f - p.x), dy = flakes_[k].y / 256.0f - p.y;
                const float d = dx * dx + dy * dy;
                if (d < best)
                {
                    best = d;
                    food = int8_t(k);
                }
            }
            float tx = p.tx, ty = p.ty, cruise = 1.8f;
            if (food >= 0)
            {
                tx = flakes_[food].x / 256.0f;
                ty = flakes_[food].y / 256.0f;
                cruise = 3.5f;
                const float mouthX = wrapF(p.x + 1.5f * p.facing);
                const float mx = dxF(mouthX - tx), my = p.y - ty;
                if (mx * mx + my * my < 0.8f)
                {
                    flakes_[food].y = -1; // gulp
                    sparkle_ = 120;
                    sparkX_ = mouthX;
                    sparkY_ = p.y;
                }
            }
            else
            {
                if (p.moodMs == 0)
                {
                    const uint8_t r = random8();
                    setMood(p, r < 150 ? Cruise : (r < 240 ? Hover : Dart));
                    if (p.mood == Dart)
                    {
                        p.tx = int8_t(wrapF(p.x + float(random8(4, 8)) * (random8() < 128 ? 1.0f : -1.0f)));
                        p.ty = depth(p);
                    }
                }
                if (p.mood == Hover) cruise = 0.25f;
                if (p.mood == Dart) cruise = 4.5f;
                // Arrived: pick a new spot to cruise to.
                const float ax = dxF(tx - p.x), ay = ty - p.y;
                if (p.mood == Cruise && ax * ax + ay * ay < 1.5f)
                {
                    p.tx = int8_t(random8(16));
                    p.ty = depth(p);
                }
            }

            // Steering: the desired velocity points at the target; velocity
            // turns towards it at a limited rate, so fish swing round in arcs.
            // The short way round to the target; fish prefer level swimming.
            float dx = dxF(tx - p.x), dy = (ty - p.y) * 0.6f;
            const float len = sqrtf(dx * dx + dy * dy) + 0.01f;
            float wantX = dx / len * cruise, wantY = dy / len * cruise;
            // Keep a fish-length from each other. The distance is floored at
            // a pixel and the push capped, or two fish that overlap after a
            // stall would fling each other across the tank.
            float pushX = 0, pushY = 0;
            for (uint8_t k = 0; k < n; ++k)
            {
                if (k == i) continue;
                const float ox = dxF(p.x - fish_[k].x), oy = p.y - fish_[k].y;
                float d2 = ox * ox + oy * oy;
                if (d2 < 20.0f)
                {
                    if (d2 < 1.0f) d2 = 1.0f;
                    pushX += ox / d2 * 6.0f;
                    pushY += oy / d2 * 6.0f;
                }
            }
            const float push2 = pushX * pushX + pushY * pushY, cap = cruise * 2.0f;
            if (push2 > cap * cap)
            {
                const float k = cap / sqrtf(push2);
                pushX *= k;
                pushY *= k;
            }
            wantX += pushX;
            wantY += pushY;
            const float turn = (p.mood == Dart ? 4.0f : 1.6f) * s;
            p.vx += (wantX - p.vx) * (turn > 1 ? 1 : turn);
            p.vy += (wantY - p.vy) * (turn > 1 ? 1 : turn);
            p.x = wrapF(p.x + p.vx * s);
            p.y += p.vy * s;
            // Sand and surface; no glass at the sides of a round tank.
            if (p.y < 3.5f) { p.y = 3.5f; p.vy = 0.2f; }
            if (p.y > 14.0f) { p.y = 14.0f; p.vy = -0.2f; }
            // Turn round only past a small dead zone, or a hovering fish would
            // flip back and forth.
            if (p.vx > 0.15f) p.facing = 1;
            if (p.vx < -0.15f) p.facing = -1;
            const float ease = s * 4.0f;
            p.turn += (float(p.facing) - p.turn) * (ease > 1 ? 1 : ease);
            // The tail beats faster the faster it swims.
            const float sp = fabsf(p.vx) + fabsf(p.vy);
            p.tail = uint16_t(p.tail + uint32_t((0.5f + sp * 0.5f) * float(dt) * 65.536f));
        }

        // A plump body with a fan of a tail, some 5 x 3 px: anything smaller
        // is a blot behind the shade. The edges are a pixel soft, so it can
        // move a tenth of a pixel at a time.
        static void drawFish(core::Frame& f, const Fish& p)
        {
            constexpr core::Q8 kLong = core::q8(1.8), kHigh = core::q8(1.15), kFin = core::q8(1.9);
            const core::Q8 cx = core::Q8(p.x * 256.0f), cy = core::Q8(p.y * 256.0f);
            // Half way through a turn the fish is seen from the front: short.
            const int32_t dir = p.turn < 0 ? -1 : 1;
            auto slim = int32_t(p.turn * float(dir) * 256.0f);
            if (slim < 110) slim = 110;
            const CRGB back = kindColor(p.kind, 0, p.hue);
            const CRGB belly = kindColor(p.kind, 1, p.hue);
            const CRGB fin = kindColor(p.kind, 2, p.hue);
            const int32_t sway = (int32_t(core::isin16(p.tail)) * 90) >> 15; // px the tail end is off, Q8 per px
            const int32_t stretch = 65536 / slim;
            const int32_t x0 = core::q8Floor(cx);
            const int32_t y0 = core::q8Floor(cy);
            for (int32_t y = y0 - 2; y <= y0 + 3; ++y)
            {
                if (y < 0 || y >= f.height()) continue;
                const core::Q8 dy = core::q8(int(y)) - cy;
                const int32_t v = dy * 256 / kHigh;
                const CRGB body = blend(belly, back, uint8_t(v < -127 ? 0 : (v > 127 ? 255 : v + 128)));
                for (int32_t x = x0 - 5; x <= x0 + 5; ++x)
                {
                    const core::Q8 dx = (((core::q8(int(x)) - cx) * stretch) >> 8) * dir; // + is ahead
                    const int32_t u = dx * 256 / kLong;
                    const int32_t d2 = (u * u + v * v) >> 8;
                    int32_t cover = (256 - d2) * 3 / 4 + 128;
                    CRGB c = body;
                    if (cover < 256)
                    {
                        // The tail widens away from the body and swings.
                        const core::Q8 q = -dx - kLong * 3 / 4;
                        if (q > 0 && q < kFin + 128)
                        {
                            core::Q8 off = dy - ((sway * q) >> 8);
                            if (off < 0) off = -off;
                            int32_t t = 90 + q / 2 - off + 128;
                            const int32_t end = kFin + 128 - q;
                            t = t > end ? end : t;
                            if (t > cover)
                            {
                                cover = t;
                                c = fin;
                            }
                        }
                    }
                    if (cover > 0) core::plot(f, core::wrapX(x), y, c, core::Blend::Over, uint16_t(cover > 256 ? 256 : cover));
                }
            }
        }

        Fish fish_[kMaxFish] = {};
        Bubble bubbles_[kBubbles] = {};
        Flake flakes_[kFlakes] = {};
        float sparkX_ = 0, sparkY_ = 0;
        uint32_t clock_ = 0;
        uint32_t light_ = 0;
        uint16_t mult_ = 256;
        uint32_t sway_ = 0;
        uint16_t bubbleAcc_ = 3000; // until the next bubble
        uint16_t sinkRest_ = 0; // of the food's sinking step, 1/1400
        uint16_t untilFeed_ = 0;
        uint8_t sparkle_ = 0;
        uint8_t string_ = 0; // bubbles left in this string
        uint8_t dune_[MATRIX_WIDTH] = {}; // how much of row 1 is sand
        uint8_t weedX_[2] = {3, 12};
        uint8_t kindSeen_ = 255;
        int16_t speedSeen_ = -1;
    };
}

REGISTER_EFFECT(Aquarium, "Аквариум", Water)
