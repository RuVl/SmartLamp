// Aquarium: a tiny tank with shimmering caustics, a sand floor, swaying
// weed, an aerator's bubbles and a few small fish that cruise, turn, hover
// and dart, drawn at subpixel positions so they glide rather than hop.
//
// The lamp is a cylinder: the tank is a round one with no side glass. The
// fish swim round it the short way to wherever they head, the caustics are
// noise that closes at the joint, and food can fall anywhere round the lamp.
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
        {{0, 140, 255}, {255, 0, 40}, {40, 110, 200}},
        {{255, 70, 0}, {255, 160, 0}, {255, 40, 0}},
        {{170, 170, 150}, {110, 110, 100}, {0, 0, 0}},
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

    // 2-D noise along a row that closes round the lamp: the last columns
    // fade into the noise that lies just before column 0, so column 15 and
    // column 0 are neighbours in the noise too. core::CylNoise does this
    // with 3-D noise, which here tripled the frame (512 samples a frame);
    // this costs a quarter more 2-D samples instead.
    // TODO(helpers): a cheap 2-D seamless row like this could live in
    // core/Cylinder.h next to CylNoise.
    constexpr uint8_t kBlendFrom = MATRIX_WIDTH - 4;

    uint8_t rowNoise(uint16_t x0, uint8_t x, uint16_t step, uint16_t y)
    {
        const uint8_t n = inoise8(uint16_t(x0 + x * step), y);
        if (x < kBlendFrom) return n;
        const uint8_t m = inoise8(uint16_t(x0 + (int32_t(x) - MATRIX_WIDTH) * step), y);
        return lerp8by8(n, m, uint8_t((x - kBlendFrom + 1) * 256 / (MATRIX_WIDTH - kBlendFrom + 1)));
    }

    struct Fish
    {
        float x, y, vx, vy;  // px, px/s
        int8_t tx, ty;       // where it is heading
        uint8_t kind, hue;
        uint8_t mood;
        uint8_t tail;        // tail beat phase
        int8_t facing;       // +1 right, -1 left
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
        if (kind == 2 && part == 2) return CHSV(hue, 230, 255);
        const uint8_t* c = kKinds[kind][part];
        return CRGB(CORE_READ_BYTE(c), CORE_READ_BYTE(c + 1), CORE_READ_BYTE(c + 2));
    }

    struct Aquarium final : core::Effect
    {
        PARAM(fish, "Рыбки", 1, kMaxFish, 3);
        PARAM(speed, "Скорость", 1, 100, 30);
        PARAM(kind, "Рыбы", core::Select{FSTR("Неоны;Золотые;Гуппи;Смешанные"), 3});
        PARAM(bubbles, "Аэратор", core::Switch{true});
        PARAM(food, "Покормить", core::Button{});

        void begin(core::Frame& f) override
        {
            for (uint8_t i = 0; i < kMaxFish; ++i) spawn(fish_[i]);
            for (auto& b : bubbles_) b.y = -1;
            for (auto& fl : flakes_) fl.y = -1;
            untilFeed_ = 25000;
            weedX_[0] = random8(1, 5);
            weedX_[1] = random8(10, 15);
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
                p.ty = int8_t(random8(3, 13));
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
            p.tail = random8();
            setMood(p, Cruise);
        }

        static void setMood(Fish& p, uint8_t mood)
        {
            p.mood = mood;
            switch (mood)
            {
            case Hover: p.moodMs = uint16_t(1500 + random16(3000)); break;
            case Dart: p.moodMs = uint16_t(400 + random16(400)); break;
            case Feed: p.moodMs = 8000; break;
            default:
                p.moodMs = uint16_t(3000 + random16(6000));
                p.tx = int8_t(random8(16));
                p.ty = int8_t(random8(4, 14));
                break;
            }
        }

        // ---- the tank ---------------------------------------------------

        void water(core::Frame& f, uint16_t dt)
        {
            // Caustics: where two drifting noise fields are nearly equal, the
            // light focuses into bright webbed lines, as under a real surface.
            c1_ += uint32_t(dt) * 9;
            c2_ += uint32_t(dt) * 13;
            const auto a = uint16_t(c1_ >> 4), b = uint16_t(c2_ >> 4);
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                // Deep blue below, lighter towards the surface.
                const CRGB base(0, uint8_t(3 + y), uint8_t(14 + y * 3));
                const uint8_t reach = uint8_t(70 + y * 12); // caustics fade with depth
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const uint8_t n1 = rowNoise(a, x, 70, uint16_t(y * 70));
                    const uint8_t n2 = rowNoise(uint16_t(5000 - b), x, 70, uint16_t(y * 70 + (a >> 1)));
                    const int diff = 255 - 4 * abs(int(n1) - int(n2));
                    uint8_t c = uint8_t(diff < 0 ? 0 : diff);
                    c = scale8(scale8(c, c), reach);
                    CRGB px = base + CRGB(0, c / 4, c / 3);
                    if (y == 0 || (y == 1 && rowNoise(0, x, 90, 777) > 150))
                    {
                        // Sand, caught by the same light.
                        px = CRGB(70, 50, 22) + CRGB(c / 4, c / 4, c / 6);
                    }
                    f.at(x, y) = px;
                }
            }
        }

        void weeds(core::Frame& f, uint16_t dt)
        {
            const uint16_t sway = sway_ += uint16_t(dt * 3 / 2); // ~0.4 sways a second
            for (uint8_t w = 0; w < 2; ++w)
            {
                const uint8_t h = w == 0 ? 8 : 10;
                core::Q8 px = core::q8(weedX_[w]), py = core::q8(1);
                for (uint8_t y = 2; y <= h; ++y)
                {
                    // Sideways offset grows with height: the root is planted, the
                    // tip swings most. Up to ~1.5 px at the top.
                    const int s = int(core::isin8(uint8_t((sway >> 8) + y * 24 + w * 90))) - 128;
                    const core::Q8 x = core::q8(weedX_[w]) + (s * 384 * y) / (128 * h);
                    const core::Q8 yy = core::q8(y);
                    const CRGB c = CRGB(10, uint8_t(60 + y * 9), uint8_t(15 + y * 2));
                    core::lineWu(f, px, py, x, yy, c, core::Blend::Over);
                    px = x;
                    py = yy;
                }
            }
        }

        void bubble(core::Frame& f, uint16_t dt)
        {
            bubbleAcc_ += dt;
            if (bubbleAcc_ > 450)
            {
                bubbleAcc_ = uint16_t(random8(0, 200));
                for (auto& b : bubbles_)
                    if (b.y < 0)
                    {
                        b.x = int16_t(13 * 256 + random8(128));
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
                if (b.speed < 120) b.speed = uint8_t(qadd8(b.speed, uint8_t(dt > 2000 ? 250 : (dt + 7) >> 3)));
                b.wobble = uint8_t(b.wobble + (dt >> 2));
                if (b.y >= 15 * 256 + 128)
                {
                    b.y = -1;
                    continue;
                }
                const core::Q8 x = b.x + ((int(core::isin8(b.wobble)) - 128) * 3 / 4);
                core::pointWu(f, x, b.y, CRGB(70, 110, 140), core::Blend::Add);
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
                const float mouthX = wrapF(p.x + 2.0f * p.facing);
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
                    setMood(p, r < 150 ? Cruise : (r < 220 ? Hover : Dart));
                    if (p.mood == Dart)
                    {
                        p.tx = int8_t(wrapF(p.x + float(random8(4, 8)) * (random8() < 128 ? 1.0f : -1.0f)));
                        p.ty = int8_t(random8(4, 14));
                    }
                }
                if (p.mood == Hover) cruise = 0.25f;
                if (p.mood == Dart) cruise = 7.0f;
                // Arrived: pick a new spot to cruise to.
                const float ax = dxF(tx - p.x), ay = ty - p.y;
                if (p.mood == Cruise && ax * ax + ay * ay < 1.5f)
                {
                    p.tx = int8_t(random8(16));
                    p.ty = int8_t(random8(4, 14));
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
                if (d2 < 9.0f)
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
            const float turn = (p.mood == Dart ? 6.0f : 1.6f) * s;
            p.vx += (wantX - p.vx) * (turn > 1 ? 1 : turn);
            p.vy += (wantY - p.vy) * (turn > 1 ? 1 : turn);
            p.x = wrapF(p.x + p.vx * s);
            p.y += p.vy * s;
            // Sand and surface; no glass at the sides of a round tank.
            if (p.y < 3.0f) { p.y = 3.0f; p.vy = 0.2f; }
            if (p.y > 14.0f) { p.y = 14.0f; p.vy = -0.2f; }
            // Turn round only past a small dead zone, or a hovering fish would
            // flip back and forth.
            if (p.vx > 0.15f) p.facing = 1;
            if (p.vx < -0.15f) p.facing = -1;
            // The tail beats faster the faster it swims.
            const float sp = fabsf(p.vx) + fabsf(p.vy);
            p.tail = uint8_t(p.tail + uint8_t((1.5f + sp * 1.2f) * float(dt) * 0.256f));
        }

        // A fish is two short Wu lines - back and belly - and a tail that
        // flicks between them. Lines rather than a bilinear sprite: along a
        // line Wu blurs only the ends, so a fish gliding sideways stays crisp
        // while still moving a tenth of a pixel at a time.
        static void drawFish(core::Frame& f, const Fish& p)
        {
            const core::Q8 x = core::Q8(p.x * 256.0f), y = core::Q8(p.y * 256.0f);
            const int32_t dir = p.facing;
            const CRGB back = kindColor(p.kind, 0, p.hue);
            const CRGB belly = kindColor(p.kind, 1, p.hue);
            const CRGB fin = kindColor(p.kind, 2, p.hue);
            core::lineWu(f, x - dir * 384, y + 128, x + dir * 384, y + 128, back, core::Blend::Over);
            core::lineWu(f, x - dir * 256, y - 128, x + dir * 320, y - 128, belly, core::Blend::Over);
            // The tail beats up and down behind the body.
            const core::Q8 tailY = y + (int32_t(core::isin8(p.tail)) - 128) * 3 / 2;
            core::pointWu(f, x - dir * 640, tailY, fin, core::Blend::Over);
            if (p.kind == 2) core::pointWu(f, x - dir * 896, tailY + (tailY - y), fin, core::Blend::Over); // guppy's fan
        }

        Fish fish_[kMaxFish] = {};
        Bubble bubbles_[kBubbles] = {};
        Flake flakes_[kFlakes] = {};
        float sparkX_ = 0, sparkY_ = 0;
        uint32_t clock_ = 0;
        uint32_t c1_ = 0, c2_ = 0;
        uint16_t mult_ = 256;
        uint16_t sway_ = 0;
        uint16_t bubbleAcc_ = 0;
        uint16_t sinkRest_ = 0; // of the food's sinking step, 1/1400
        uint16_t untilFeed_ = 0;
        uint8_t sparkle_ = 0;
        uint8_t weedX_[2] = {3, 12};
        uint8_t kindSeen_ = 255;
        int16_t speedSeen_ = -1;
    };
}

REGISTER_EFFECT(Aquarium, "Аквариум", Water)
