// Night city: three apartment blocks whose windows live by the real clock.
//
// Every window has a household behind it, hashed from its position: when it
// comes home, when it goes to bed, whether it gets up early, whether it
// watches TV (a flickering blue window) or reads under a cold lamp. At 19:00
// most of the block is lit; after midnight a few windows; at three in the
// morning one insomniac; at six the early risers. Now and then someone
// switches a light off or on for a while, so the block is never frozen. A
// car drives by with its headlights; the antenna on the roof blinks.
//
// Without the clock, or with По часам off, it is always a quarter past nine
// in the evening.
//
// The lamp is a cylinder, so the street goes all the way round: three blocks
// with an alley after each, the last one at the joint, so the skyline closes
// on itself. The car drives round the lamp and comes and goes with its
// lights, since there is no edge for it to drive in from.

#include <FastLED.h>

#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Env.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    using core::Q8;

    // Blocks: left column, width, top row, each followed by a 1-px alley -
    // column 15 is the third, between the last block and the first round the
    // lamp. Rows 1..top are the building, row 0 is the street. Functions, not
    // arrays: a const array would sit in DRAM.
    constexpr uint8_t kBlocks = 3;
    constexpr uint8_t blockX(uint8_t b) { return b == 0 ? 0 : (b == 1 ? 5 : 11); }
    constexpr uint8_t blockW(uint8_t b) { return b == 1 ? 5 : 4; }
    constexpr uint8_t blockTop(uint8_t b) { return b == 0 ? 9 : (b == 1 ? 13 : 10); }
    constexpr uint8_t kMaxWindows = 64;
    constexpr uint8_t kOverrides = 4;
    constexpr uint8_t kDrops = 10;

    uint8_t hash8(uint16_t v)
    {
        v ^= v << 7;
        v ^= v >> 9;
        v *= 0x2F5B;
        return uint8_t(v ^ (v >> 8));
    }

    // Is minute-of-day t within [a, b), the span allowed to cross midnight?
    bool within(uint16_t t, uint16_t a, uint16_t b)
    {
        a %= 1440;
        b %= 1440;
        return a <= b ? (t >= a && t < b) : (t >= a || t < b);
    }

    struct NightCity final : core::Effect
    {
        PARAM(real, "По часам", core::Switch{true});
        PARAM(lit, "Окон горит", 1, 100, 50);
        PARAM(rain, "Дождь", core::Switch{false});
        PARAM(color, "Окна", core::Color{0xFFB040});

        void begin(core::Frame& f) override
        {
            f.clear();
            fresh_ = true;
            for (auto& o : over_) o.ms = 0;
            for (auto& d : drops_) d = Drop{Q8(random16(16 * 256)), core::q8(int(random8(16))), random8(16)};
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const core::Clock& c = core::env().clock;
            const uint16_t minute = (real.on() && c.valid) ? uint16_t(c.hour * 60 + c.minute) : uint16_t(21 * 60 + 15);
            blink_.advance(dtMs, 700);
            tvMs_ += dtMs;
            life(dtMs);

            sky(f);
            blocks(f, minute, dtMs);
            street(f, dtMs);
            if (rain.on()) weather(f, dtMs);
            fresh_ = false;
        }

    private:
        struct Override
        {
            uint8_t window;
            uint16_t ms;     // how much longer, 0 = free
        };
        struct Drop
        {
            Q8 y;
            Q8 x;
            uint8_t speed;
        };

        // Someone switches a light for a while: a random window is inverted
        // for 20-60 s, one every few seconds.
        void life(uint16_t dtMs)
        {
            for (auto& o : over_) o.ms = o.ms > dtMs ? uint16_t(o.ms - dtMs) : 0;
            nextLife_ = nextLife_ > dtMs ? uint16_t(nextLife_ - dtMs) : 0;
            if (nextLife_ != 0 || windows_ == 0) return;
            nextLife_ = uint16_t(2500 + random16(4000));
            for (auto& o : over_)
                if (o.ms == 0)
                {
                    o.window = random8(windows_);
                    o.ms = uint16_t(20000 + random16(40000));
                    return;
                }
        }

        bool overridden(uint8_t i) const
        {
            for (const auto& o : over_)
                if (o.ms != 0 && o.window == i) return true;
            return false;
        }

        // The household behind window i: is the light on at minute t?
        // `occupied` (of 255) is how many flats have anyone in them at all.
        static bool home(uint8_t i, uint16_t t, uint8_t occupied)
        {
            const uint8_t h1 = hash8(uint16_t(i * 3 + 1));
            const uint8_t h2 = hash8(uint16_t(i * 5 + 2));
            const uint8_t h3 = hash8(uint16_t(i * 7 + 3));
            if (h1 >= occupied) return false;
            // By day a quarter of the flats have someone in with a lamp on -
            // a city lamp at noon should not be a black panel.
            if ((h3 & 3) == 0 && within(t, 8 * 60, 17 * 60)) return true;
            const uint16_t evening = uint16_t(17 * 60 + (h2 % 180));        // home 17:00..20:00
            const uint16_t bed = uint16_t(22 * 60 + (h3 % 240));            // bed 22:00..02:00
            if (within(t, evening, bed)) return true;
            if ((h2 & 31) == 0 && within(t, 3 * 60, 3 * 60 + 40)) return true;   // the insomniac
            const uint16_t wake = uint16_t(5 * 60 + 30 + (h3 % 150));        // up 5:30..8:00
            if ((h1 & 3) != 0 && within(t, wake, uint16_t(wake + 25 + h2 % 50))) return true;
            return false;
        }

        void sky(const core::Frame& f) const
        {
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                const auto up = uint8_t(y * 16);
                const CRGB s = CRGB(1, 2, uint8_t(10 - up / 32));
                for (uint8_t x = 0; x < f.width(); ++x) f.at(x, y) = s;
            }
            for (uint8_t i = 0; i < 10; ++i)
            {
                const uint8_t x = hash8(uint16_t(i * 13 + 5)) % f.width();
                const auto y = uint8_t(11 + hash8(uint16_t(i * 29 + 1)) % 5);
                const uint8_t b = uint8_t(20 + scale8(inoise8(uint16_t(i * 300), uint16_t(tvMs_ / 8)), 60));
                f.at(x, y) = CRGB(b, b, b);
            }
            // A thin moon over the right-hand block.
            core::discWu(f, core::q8(13.6), core::q8(13.6), core::q8(1.1), CRGB(150, 140, 90), core::Blend::Max);
            core::discWu(f, core::q8(14.3), core::q8(14.1), core::q8(1.0), CRGB(1, 2, 6), core::Blend::Over);
        }

        void blocks(const core::Frame& f, uint16_t t, uint16_t dtMs)
        {
            const CRGB warm = color.rgb();
            // Окон горит: linear, so the whole slider does something.
            const auto occupied = uint8_t(40 + uint16_t(lit) * 215 / 100);
            const uint8_t step = uint8_t(dtMs >= 255 / 3 ? 255 : dtMs * 3);   // ~85 ms on or off
            uint8_t i = 0;
            for (uint8_t b = 0; b < kBlocks; ++b)
            {
                const uint8_t x0 = blockX(b);
                const uint8_t w = blockW(b);
                const uint8_t top = blockTop(b);
                // Each block its own shade, well above the sky, with a lighter
                // roof edge: buildings, not a grid of dots.
                const CRGB wall = b == 0 ? CRGB(24, 18, 26) : (b == 1 ? CRGB(16, 17, 30) : CRGB(28, 20, 20));
                for (uint8_t y = 1; y <= top; ++y)
                    for (uint8_t x = x0; x < x0 + w; ++x) f.at(x, y) = y == top ? CRGB(wall).lerp8(CRGB(60, 56, 64), 110) : wall;

                for (uint8_t y = 2; y + 1 <= top; y += 2)
                    for (uint8_t x = uint8_t(x0 + 1); x + 1 < x0 + w; ++x)
                    {
                        if (i >= kMaxWindows) break;
                        bool on = home(i, t, occupied);
                        if (overridden(i)) on = !on;
                        uint8_t& lv = level_[i];
                        if (fresh_) lv = on ? 255 : 0;
                        else if (on) lv = qadd8(lv, step);
                        else lv = qsub8(lv, step);
                        f.at(x, y) = window(i, lv, warm);
                        ++i;
                    }
            }
            windows_ = i;

            // The antenna and its slow red light, on the middle of the tall
            // block.
            f.at(7, 14) = CRGB(10, 10, 14);
            f.at(7, 15) = CRGB(core::osc8(blink_.get(), 4, 200), 0, 0);
        }

        CRGB window(uint8_t i, uint8_t lv, CRGB warm) const
        {
            const CRGB off = CRGB(2, 2, 4);
            if (lv == 0) return off;
            const uint8_t kind = hash8(uint16_t(i * 11 + 4)) % 7;
            CRGB c;
            if (kind == 0)
            {
                // A TV: blue-white light that jumps between scenes but holds
                // each for a while - a flicker, not a strobe.
                const uint8_t n = inoise8(uint16_t(i * 900), uint16_t(tvMs_ / 2));
                const uint8_t v = uint8_t(70 + scale8(qsub8(n, 40), 160));
                c = CRGB(uint8_t(v / 3), uint8_t(v / 2), v);
            }
            else if (kind <= 2)
                c = CRGB(150, 170, 220);
            else
                c = CRGB(warm).nscale8_video(uint8_t(170 + hash8(uint16_t(i * 17)) % 86));
            return blend(off, c, lv);
        }

        // The street: dark asphalt, and now and then a car with headlights.
        // On a cylinder it cannot drive in from off the edge: it turns into
        // the street somewhere, lights coming up, drives one and a half times
        // round the lamp and turns off again. core/Draw.h wraps x.
        void street(const core::Frame& f, uint16_t dtMs)
        {
            for (uint8_t x = 0; x < f.width(); ++x) f.at(x, 0) = CRGB(3, 3, 4);
            if (!carOn_)
            {
                carWait_ = carWait_ > dtMs ? uint16_t(carWait_ - dtMs) : 0;
                if (carWait_ == 0)
                {
                    carOn_ = true;
                    carDir_ = random8(2) ? 1 : -1;
                    carX_ = Q8(random16(16 * 256));
                    carGone_ = 0;
                }
                return;
            }
            const Q8 step = Q8(int32_t(dtMs) * 6 * 256 / 1000); // 6 px/s
            carX_ = core::wrapQ8(carX_ + carDir_ * step);
            carGone_ += step;
            if (carGone_ >= kCarTrip)
            {
                carOn_ = false;
                carWait_ = uint16_t(6000 + random16(9000));
                return;
            }
            // Lights come up over the first 1.5 s and go out over the last.
            const Q8 left = kCarTrip - carGone_;
            const Q8 near = carGone_ < left ? carGone_ : left;
            const auto lights = uint8_t(near >= kCarFade ? 255 : (near * 255) / kCarFade);
            // Beam ahead, fading with distance.
            for (int8_t k = 1; k <= 4; ++k)
            {
                const Q8 bx = carX_ + Q8(carDir_ * k * 256);
                CRGB beam(uint8_t(70 - k * 15), uint8_t(60 - k * 13), uint8_t(30 - k * 6));
                core::pointWu(f, bx, 0, beam.nscale8_video(lights), core::Blend::Add);
            }
            core::pointWu(f, carX_, 0, CRGB(255, 235, 180).nscale8_video(lights), core::Blend::Max);
            core::pointWu(f, carX_ - Q8(carDir_ * 2 * 256), 0, CRGB(150, 0, 0).nscale8_video(lights), core::Blend::Max);
        }

        static constexpr Q8 kCarTrip = core::q8(24); // 1.5 times round
        static constexpr Q8 kCarFade = core::q8(9);  // 1.5 s at 6 px/s

        // Rain in front of everything, and the street wet with window light.
        void weather(const core::Frame& f, uint16_t dtMs)
        {
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                CRGB glow = f.at(x, 2);
                glow.nscale8(70);
                f.at(x, 0) += glow;
            }
            for (Drop& d : drops_)
            {
                d.y -= Q8(int32_t(dtMs) * (14 + d.speed) * 256 / 1000);
                if (d.y < 0)
                {
                    d.y = core::q8(16) + Q8(random16(512));
                    d.x = Q8(random16(16 * 256));
                }
                core::lineWu(f, d.x, d.y, d.x - 40, d.y + core::q8(1.6), CRGB(30, 38, 55), core::Blend::Add);
            }
        }

        uint8_t level_[kMaxWindows] = {};
        Override over_[kOverrides] = {};
        Drop drops_[kDrops] = {};
        core::Phase blink_;
        uint32_t tvMs_ = 0;
        Q8 carX_ = 0;
        Q8 carGone_ = 0;
        uint16_t carWait_ = 1500;
        uint16_t nextLife_ = 3000;
        int8_t carDir_ = 1;
        uint8_t windows_ = 0;
        bool carOn_ = false;
        bool fresh_ = true;
    };
}

REGISTER_EFFECT(NightCity, "Ночной город", Light)
