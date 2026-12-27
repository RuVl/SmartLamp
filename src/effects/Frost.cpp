// Frost: a window at night, warm light behind it, and ferns of ice growing on
// the glass. Every fern is a tip that creeps on, bends a little, and throws
// side branches left and right; a tip that comes near other ice stops, so
// the feathers never close into a sheet and the light shows between them.
// When the window has filled, warmth comes to one side of it: the ice there
// thins into patches, drops run down - and when it is cold again something
// else grows in its place. The lamp is never all white and never bare.
//
// The window goes round the lamp: ferns, drops and the thaw all pass through
// the joint.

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

    constexpr uint8_t kW = MATRIX_WIDTH;
    constexpr uint8_t kH = MATRIX_HEIGHT;
    constexpr uint8_t kTips = 14;
    constexpr uint8_t kDrops = 2;
    constexpr uint16_t kTickMs = 40;         // of melting and seeding
    constexpr int32_t kRound = int32_t(kW) << 16;   // round the lamp, Q16
    constexpr int32_t kStep = 40;            // the longest single move of a tip, Q8
    constexpr uint8_t kIce = 80;             // thickness that counts as ice in the way
    constexpr uint16_t kTwinkleMs = 1800;

    constexpr uint8_t kThawWidth = 8;        // columns a thaw takes
    constexpr uint16_t kThawMs = 30000;      // from the first drop to cold again

    // Per window: the glass low and high, the ice thin and thick, the thaw's light.
    enum : uint8_t { kLow, kHigh, kThin, kThick, kWarm, kTones };
    const uint8_t kRgb[3][kTones][3] CORE_PROGMEM = {
        {{30, 10, 1}, {8, 3, 14}, {22, 34, 58}, {150, 172, 180}, {72, 28, 4}},   // Вечер
        {{5, 8, 22}, {2, 3, 12}, {18, 38, 74}, {128, 166, 190}, {54, 24, 7}},     // Лунная ночь
        {{36, 11, 6}, {20, 5, 16}, {52, 34, 62}, {205, 160, 160}, {80, 36, 8}},   // Рассвет
    };

    struct Tip
    {
        int32_t x, y;       // Q16: a frame's way is a couple of Q8 units
        uint16_t heading;   // 65536 = a turn, 0 to the right, 16384 up
        int16_t curl;       // turn per pixel
        uint8_t left;       // way to go, 1/8 px; 0: no tip here
        uint8_t next;       // way to the next side branch, 1/8 px
        uint8_t flags;      // bit 0: next branch goes left, bit 1: a stem
    };

    struct Drop
    {
        int16_t x, y;       // Q8
        uint16_t age;       // ms; 0: no drop
    };

    struct Frost final : core::Effect
    {
        PARAM(mood, "Окно", core::Select{FSTR("Вечер;Лунная ночь;Рассвет"), 0});
        PARAM(speed, "Скорость", 1, 100, 45);
        PARAM(amount, "Густота", 1, 100, 50);

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t& i : ice_) i = 0;
            for (Tip& t : tips_) t.left = 0;
            for (Drop& d : drops_) d.age = 0;
            thaw_ = 0;
            cold_ = 45000;
            thawFrom_ = random8(kW);
            plant(random8(6, 10), true);   // the first one in front
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (dtMs > 100) dtMs = 100;
            const uint32_t t = uint32_t(dtMs) * core::sliderMap(speed, 50, 1000) + rest_;
            rest_ = uint8_t(t);
            const auto ms = uint16_t(t >> 8);

            weather(ms);
            grow(ms);
            tick_ = uint16_t(tick_ + ms);
            while (tick_ >= kTickMs)
            {
                tick_ = uint16_t(tick_ - kTickMs);
                melt();
                mist();
                seed();
            }
            draw(f, dtMs);
            glint(f);
            twinkle(f, dtMs);
            drip(f, ms);
        }

    private:
        uint8_t& ice(int32_t x, int32_t y) { return ice_[uint16_t(y) * kW + uint16_t(core::wrapX(x))]; }

        CRGB tone(uint8_t t) const
        {
            const uint8_t* p = kRgb[uint8_t(mood) < 3 ? uint8_t(mood) : 0][t];
            return CRGB(CORE_READ_BYTE(p), CORE_READ_BYTE(p + 1), CORE_READ_BYTE(p + 2));
        }

        // ---- growing ----

        void grow(uint16_t ms)
        {
            way_ += uint32_t(ms) * 85;   // a third of a pixel a second, in Q8 / 1000
            int32_t go = int32_t(way_ / 1000);
            way_ %= 1000;
            while (go > 0)
            {
                const int32_t d = go > kStep ? kStep : go;
                go -= d;
                for (Tip& t : tips_)
                    if (t.left != 0) creep(t, d);
            }
        }

        void creep(Tip& t, int32_t d)
        {
            t.heading = uint16_t(t.heading + ((t.curl * d + random8()) >> 8));
            t.x += core::q8Cos(t.heading, d * 256);
            if (t.x < 0) t.x += kRound;
            if (t.x >= kRound) t.x -= kRound;
            t.y += core::q8Sin(t.heading, d * 256);
            const Q8 x = t.x / 256;
            const Q8 y = t.y / 256;
            // 1/8 px: d is Q8, what is lost to rounding only makes branches
            // uneven, which they are anyway.
            const auto way = uint8_t((d + random8(32)) / 32);
            t.left = t.left > way ? uint8_t(t.left - way) : 0;
            const bool stem = (t.flags & 2) != 0;
            const uint8_t ahead = blocked(t);
            // A stem bends away from ice on one side of its way; a branch, or
            // a stem with ice right in front, has arrived.
            if (stem && ahead == 1)
                t.heading = uint16_t(t.heading + 14 * d);
            else if (stem && ahead == 4)
                t.heading = uint16_t(t.heading - 14 * d);
            else if (ahead != 0)
                t.left = 0;
            if (y < core::q8(-1) || y > core::q8(kH)) t.left = 0;
            lay(x, y, stem ? 235 : 205, stem ? 240 : 222);
            if (!stem || t.left == 0) return;
            if (t.next > way)
            {
                t.next = uint8_t(t.next - way);
                return;
            }
            t.next = uint8_t(core::expMap(amount, 1, 100, 32, 11) + random8(5));
            const bool left = (t.flags & 1) != 0;
            t.flags ^= 1;
            // Longest near the root and shorter towards the tip: a feather.
            sprout(x, y, uint16_t(t.heading + (left ? 8192 : -8192)), int16_t(random8()) - 128,
                   uint8_t(26 + t.left / 4 + random8(8)), 0);
        }

        // Ice two pixels ahead: a bit each for right of ahead, ahead, left.
        uint8_t blocked(const Tip& t)
        {
            uint8_t seen = 0;
            for (int8_t k = -1; k <= 1; ++k)
            {
                const auto a = uint16_t(t.heading + k * 7000);
                const int32_t x = core::q8Round(t.x / 256 + core::q8Cos(a, core::q8(2.3)));
                const int32_t y = core::q8Round(t.y / 256 + core::q8Sin(a, core::q8(2.3)));
                if (y >= 0 && y < kH && ice(x, y) > kIce) seen |= uint8_t(1 << (k + 1));
            }
            return seen;
        }

        // Ice thickens as the tip comes near a pixel and stays: nothing pops.
        void lay(Q8 x, Q8 y, uint8_t most, Q8 reach)
        {
            const int32_t x0 = core::q8Round(x);
            const int32_t y0 = core::q8Round(y);
            for (int32_t py = y0 - 1; py <= y0 + 1; ++py)
            {
                if (py < 0 || py >= kH) continue;
                for (int32_t px = x0 - 1; px <= x0 + 1; ++px)
                {
                    const int32_t d = int32_t(core::hypot32(core::q8(int(px)) - x, core::q8(int(py)) - y));
                    const int32_t v = (reach - d) * most / 200;
                    if (v <= 0) continue;
                    uint8_t& i = ice(px, py);
                    if (v > i) i = uint8_t(v > most ? most : v);
                }
            }
        }

        void sprout(Q8 x, Q8 y, uint16_t heading, int16_t curl, uint8_t way, uint8_t flags)
        {
            const Tip born{core::wrapQ8(x) * 256, y * 256, heading, curl, way, uint8_t(random8(18, 26)), flags};
            if (blocked(born) != 0) return;   // it would stay a dot
            for (Tip& t : tips_)
            {
                if (t.left != 0) continue;
                t = born;
                return;
            }
        }

        // A new fern where the window is emptiest, from the bottom or the
        // top; none if no place is empty enough.
        void seed()
        {
            // One place is looked at a tick: a look is three walks over the
            // whole window.
            if (++seedWait_ < 54) return;
            if (seedWait_ == 54) best_ = 0;
            if (seedWait_ < 60)
            {
                const uint8_t x = random8(kW);
                const bool up = random8() < 170;
                // Room for the whole feather, not only for its root.
                uint8_t c = 255;
                for (uint8_t y = 1; y < 12; y = uint8_t(y + 5))
                {
                    const uint8_t here = clear(x, up ? y : uint8_t(kH - 1 - y));
                    if (here < c) c = here;
                }
                if (warmth(x) != 0 || c <= best_) return;
                best_ = c;
                bestX_ = x;
                bestUp_ = up;
                return;
            }
            seedWait_ = 0;
            uint8_t stems = 0;
            for (const Tip& t : tips_) stems = uint8_t(stems + (t.left != 0 && (t.flags & 2) != 0));
            if (stems >= 3) return;
            // The longer nothing has found room, the less room will do: a
            // stub or two must not keep half the window bare.
            const uint16_t need = core::expMap(amount, 1, 100, 72, 28);   // 1/16 px
            if (best_ + waited_ < need || best_ < 24)
            {
                if (waited_ < 24) waited_ = uint8_t(waited_ + 3);
                return;
            }
            waited_ = 0;
            plant(bestX_, bestUp_);
        }

        void plant(uint8_t x, bool up)
        {
            // It leans one way and curves back the other.
            auto lean = int16_t(1200 + random16(3400));
            if ((random8() & 1) != 0) lean = int16_t(-lean);
            sprout(core::q8(x), up ? 0 : core::q8(kH - 1), uint16_t((up ? 16384 : 49152) + lean), int16_t(-lean / 7), random8(96, 126),
                   uint8_t(2 | (random8() & 1)));
        }

        // While the ferns stand, the glass round them slowly mists over; thin
        // enough not to count as ice.
        void mist()
        {
            const auto most = uint8_t(4 + int(amount) / 2);
            for (uint8_t k = 0; k < 3; ++k)
            {
                const uint8_t x = random8(kW);
                const uint8_t y = random8(1, kH - 1);
                uint8_t& i = ice(x, y);
                if (i >= most || warmth(x) != 0) continue;
                if (ice(x + 1, y) > kIce || ice(x - 1, y) > kIce || ice(x, y + 1) > kIce || ice(x, y - 1) > kIce) i += 4;
            }
        }

        // Distance from (x, y) to the nearest ice, 1/16 px, at most 255.
        uint8_t clear(uint8_t x, uint8_t y)
        {
            uint32_t least = 255u * 255u;
            for (uint8_t py = 0; py < kH; ++py)
                for (uint8_t px = 0; px < kW; ++px)
                {
                    if (ice_[py * kW + px] < kIce) continue;
                    const int32_t dx = core::dxWrap(int32_t(px) - x) * 16;
                    const int32_t dy = (int32_t(py) - y) * 16;
                    const auto d = uint32_t(dx * dx + dy * dy);
                    if (d < least) least = d;
                }
            return uint8_t(core::isqrt32(least));
        }

        // ---- thawing ----

        void weather(uint16_t ms)
        {
            if (thaw_ != 0)
            {
                thaw_ = thaw_ > ms ? uint16_t(thaw_ - ms) : 0;
                if (thaw_ != 0) return;
                // The next one takes the other half of the lamp, or nearly:
                // what stood through this thaw goes in the next.
                thawFrom_ = uint8_t(core::wrapX(int32_t(thawFrom_) + kThawWidth + random8(4) - 1));
                cold_ = uint16_t(16000 + random8() * 70u);
                return;
            }
            cold_ = cold_ > ms ? uint16_t(cold_ - ms) : 0;
            if (cold_ != 0) return;
            thaw_ = kThawMs;
            // From either side, over the same columns.
            if ((random8() & 1) != 0)
            {
                thawFrom_ = uint8_t(core::wrapX(int32_t(thawFrom_) + (thawLeft_ ? -kThawWidth : kThawWidth)));
                thawLeft_ = !thawLeft_;
            }
        }

        // How warm the glass is at a column, 0..255: the warmth comes in from
        // one side, stays, and leaves the way it came.
        uint8_t warmth(uint8_t x) const
        {
            if (thaw_ == 0) return 0;
            const int32_t along = core::wrapX(thawLeft_ ? int32_t(thawFrom_) - x : int32_t(x) - thawFrom_);
            if (along > kThawWidth) return 0;
            // 1/16 px of front, in over the first half, out over the last quarter.
            const int32_t t = kThawMs - thaw_;
            const int32_t in = t * (kThawWidth + 4) * 32 / kThawMs - along * 16;
            const int32_t out = (int32_t(thaw_) * 4 * (kThawWidth + 4) * 16) / kThawMs - along * 16;
            const int32_t edge = (kThawWidth + 1 - along) * 48;   // soft at the far end
            int32_t v = in < out ? in : out;
            v = v * 5;
            if (v > edge * 2) v = edge * 2;
            return uint8_t(v < 0 ? 0 : v > 255 ? 255 : v);
        }

        void melt()
        {
            if (thaw_ == 0) return;
            for (uint8_t x = 0; x < kW; ++x)
            {
                const uint8_t w = warmth(x);
                if (w == 0) continue;
                for (Tip& t : tips_)
                    if (w > 60 && core::wrapX(core::q8Round(t.x / 256)) == x) t.left = 0;
                for (uint8_t y = 0; y < kH; ++y)
                {
                    uint8_t& i = ice_[y * kW + x];
                    // Uneven glass: some spots clear long before others.
                    const auto soft = uint8_t(105 + (core::isin8(uint8_t(x * 48 + y * 21)) + core::isin8(uint8_t(y * 37 + thawFrom_ * 40))) * 3 / 10);
                    if (random8() < scale8(w, soft)) i = qsub8(i, 3);
                }
                if (random8() < 3) shed(x);
            }
        }

        void shed(uint8_t x)
        {
            const uint8_t y = random8(5, kH);
            const uint8_t i = ice_[y * kW + x];
            if (i < 40 || i > 170) return;
            for (const Drop& d : drops_)
                if (d.age != 0 && core::dxWrapQ8(d.x - core::q8(x)) / core::q8(3) == 0) return;
            for (Drop& d : drops_)
            {
                if (d.age != 0) continue;
                d = Drop{int16_t(core::q8(x)), int16_t(core::q8(y)), 1};
                return;
            }
        }

        void drip(core::Frame& f, uint16_t ms)
        {
            for (Drop& d : drops_)
            {
                if (d.age == 0) continue;
                d.age = uint16_t(d.age + ms);
                // It gathers first, then runs.
                const uint16_t run = d.age < 1500 ? 0 : uint16_t(d.age - 1500);
                const int32_t v = run > 2500 ? 520 : run * 520 / 2500;
                d.y = int16_t(d.y - v * ms / 1000);
                if (d.y < core::q8(-1))
                {
                    d.age = 0;
                    continue;
                }
                const int32_t x = core::q8Round(d.x);
                const int32_t y = core::q8Round(d.y);
                if (y >= 0 && y < kH)
                {
                    uint8_t& i = ice(x, y);
                    i = qsub8(i, uint8_t(ms / 3));
                }
                const uint8_t lit = d.age > 1200 ? 255 : uint8_t(uint32_t(d.age) * 255 / 1200);
                core::discWu(f, d.x, d.y, core::q8(0.8), CRGB(255, 190, 110).nscale8(scale8(lit, 200)), core::Blend::Max);
            }
        }

        // ---- the window ----

        void draw(core::Frame& f, uint16_t dtMs)
        {
            const CRGB low = tone(kLow), high = tone(kHigh), thin = tone(kThin), thick = tone(kThick), warm = tone(kWarm);
            const uint8_t lamp = uint8_t(180 + (light_.advance(dtMs, 70) >> 10));
            for (uint8_t x = 0; x < kW; ++x)
            {
                const uint8_t w = warmth(x);
                for (uint8_t y = 0; y < kH; ++y)
                {
                    CRGB glass = blend(low, high, uint8_t(y * 17)).nscale8(lamp);
                    if (w != 0) glass = blend(glass, warm, scale8(w, uint8_t(150 - y * 7)));
                    const uint8_t i = ice_[y * kW + x];
                    if (i != 0)
                    {
                        glass = i < 128 ? blend(glass, thin, uint8_t(i * 2)) : blend(thin, thick, uint8_t((i - 128) * 2));
                    }
                    f.at(x, y) = glass;
                }
            }
        }

        // Where the ice grows it catches the light: that is what the eye
        // follows while the rest stands still.
        void glint(core::Frame& f)
        {
            const CRGB c = tone(kThick);
            for (const Tip& t : tips_)
            {
                if (t.left == 0) continue;
                const uint8_t v = t.left > 16 ? 255 : uint8_t(t.left * 15);
                core::pointWu(f, t.x / 256, t.y / 256, CRGB(c).nscale8(scale8(v, 160)), core::Blend::Add);
            }
        }

        // Now and then a crystal catches the light.
        void twinkle(core::Frame& f, uint16_t dtMs)
        {
            twinkle_ = uint16_t(twinkle_ + dtMs);
            if (twinkle_ >= 60000)
            {
                twinkle_ = 0;
                twinkling_ = false;
                for (uint8_t k = 0; k < 6 && !twinkling_; ++k)
                {
                    spotX_ = random8(kW);
                    spotY_ = random8(kH);
                    twinkling_ = ice(spotX_, spotY_) > 150 && warmth(spotX_) == 0;
                }
            }
            if (twinkle_ >= kTwinkleMs)
            {
                // Between two of them 6 to 14 s.
                if (twinkle_ < 46000) twinkle_ = uint16_t(46000 + random16(8000));
                return;
            }
            if (!twinkling_) return;
            const uint8_t v = core::wave8(uint16_t(uint32_t(twinkle_) * 65536 / kTwinkleMs + 49152));
            core::discWu(f, core::q8(spotX_), core::q8(spotY_), core::q8(0.7), CRGB(255, 215, 160).nscale8(scale8(v, 130)), core::Blend::Add);
        }

        uint8_t ice_[kW * kH] = {};
        Tip tips_[kTips] = {};
        Drop drops_[kDrops] = {};
        core::Drift light_;
        uint32_t way_ = 0;
        uint16_t tick_ = 0;
        uint16_t thaw_ = 0;          // ms left of the thaw, 0: none
        uint16_t cold_ = 0;          // ms left before the next one
        uint16_t twinkle_ = kTwinkleMs;   // ms into a twinkle, or on the way to the next
        uint8_t spotX_ = 0;
        uint8_t spotY_ = 0;
        bool twinkling_ = false;
        uint8_t thawFrom_ = 0;
        bool thawLeft_ = false;
        uint8_t seedWait_ = 40;
        uint8_t best_ = 0;           // the emptiest place found so far, its distance to ice
        uint8_t waited_ = 0;
        uint8_t bestX_ = 0;
        bool bestUp_ = true;
        uint8_t rest_ = 0;
    };
}

REGISTER_EFFECT(Frost, "Иней", Simulation)
