// Rain on glass: a window at night. City lights blur into bokeh low down in
// the dark; drops settle on the pane, and now and then one gathers, lets go
// and runs down in fits and starts, taking the drops in its way and leaving a
// wet streak through which the lights look brighter until it dries.
//
// The pane is the lamp's whole glass tube: the city drifts round it, and
// drops wander across the joint like anywhere else.
//
// Idea: the "Капли на стекле" effect of the FireLamp/SottNick firmwares.
// Own implementation.
#include <FastLED.h>
#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Fixed.h"
#include "core/Flash.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    constexpr uint8_t kW = MATRIX_WIDTH;
    constexpr uint8_t kH = MATRIX_HEIGHT;
    constexpr uint8_t kRunners = 6;
    constexpr uint8_t kDrops = 18;
    constexpr uint8_t kLights = 6;

    // Bokeh profile by squared distance over squared radius, 16 steps over
    // 0..2: a bright, nearly flat disc with a soft rim - an out-of-focus
    // light, not a gaussian smudge.
    const uint8_t kBokeh[17] CORE_PROGMEM = {255, 252, 245, 232, 212, 185, 150, 115, 85, 60, 40, 26, 16, 9, 4, 1, 0};

    // Hue ranges of the lights per «Город» choice: base, spread, saturation,
    // and the hue of the one light that is not like the others.
    const uint8_t kCity[3][4] CORE_PROGMEM = {
        {22, 20, 235, 125},  // Тёплый: sodium lamps, amber windows, one teal sign
        {190, 50, 225, 125}, // Неон: violet and pink signs, one cyan
        {142, 30, 200, 26},  // Синий: blue night, one warm window
    };

    struct Light
    {
        int32_t x;     // Q16 px, so a crawl of a tenth of a pixel a second still moves
        int16_t y;     // Q8
        uint8_t hue, sat;
        uint8_t r;     // Q4 px
        uint16_t phase; // of its shimmer
    };

    struct Runner
    {
        int16_t x, y;  // Q8
        int16_t v, want; // Q8 px/s down: now, and what it is easing to
        int16_t lean;  // Q8 px/s sideways while it runs
        uint16_t wait; // ms until it changes its mind
        uint8_t size;  // grows from 0 where it gathers; 0 = free
    };

    struct Drop
    {
        uint8_t x, y;
        uint8_t level; // 0 = free
        bool drying;
    };

    struct RainOnGlass final : core::Effect
    {
        PARAM(rain, "Дождь", 1, 100, 40);
        PARAM(lights, "Огни", 1, 100, 70);
        PARAM(palette, "Город", core::Select{FSTR("Тёплый;Неон;Синий"), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            paletteSeen_ = uint8_t(palette);
            for (uint8_t k = 0; k < kLights; ++k) spawnLight(lights_[k], k);
            // A pane that has been in the rain a while.
            for (uint8_t i = 0; i < kDrops / 2; ++i)
            {
                settle();
                drops_[i].level = random8(80, 200);
            }
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (uint8_t(palette) != paletteSeen_)
            {
                paletteSeen_ = uint8_t(palette);
                for (uint8_t k = 0; k < kLights; ++k) spawnLight(lights_[k], k);
            }
            if (int16_t(rain) != rainSeen_)
            {
                rainSeen_ = rain;
                runnerMs_ = core::sliderMap(rainSeen_, 15000, 900);
                dropMs_ = core::sliderMap(rainSeen_, 4000, 150);
                if (untilRunner_ > runnerMs_) untilRunner_ = runnerMs_;
                if (untilDrop_ > dropMs_) untilDrop_ = dropMs_;
            }
            if (due(untilDrop_, dropMs_, dtMs)) settle();
            if (due(untilRunner_, runnerMs_, dtMs)) gather();

            dry(dtMs);
            for (Runner& r : runners_) run(r, dtMs);
            for (Drop& d : drops_) age(d, dtMs);
            city(f, dtMs);
            glass(f);
        }

    private:
        // Counts down and re-arms at 0.5..1.5 of the mean: rain does not tick.
        static bool due(uint16_t& left, uint16_t mean, uint16_t dtMs)
        {
            if (left > dtMs)
            {
                left = uint16_t(left - dtMs);
                return false;
            }
            left = uint16_t((uint32_t(mean) * (128 + random8())) >> 8);
            return true;
        }

        // ---- the glass --------------------------------------------------

        // A small drop lands and stays; it swells up rather than pops up.
        void settle()
        {
            for (Drop& d : drops_)
                if (d.level == 0)
                {
                    d = {random8(kW), random8(kH), 1, false};
                    return;
                }
        }

        // A drop begins to gather in the upper half; it runs when it is big.
        void gather()
        {
            for (Runner& r : runners_)
                if (r.size == 0)
                {
                    r = {int16_t(random16(kW * 256)), int16_t(random16(9 * 256, 16 * 256)), 0, 0, 0, 0, 1};
                    return;
                }
        }

        static void age(Drop& d, uint16_t dtMs)
        {
            if (d.level == 0) return;
            // Up in 0.8 s, away in ~20 s, or in half a second when a runner
            // has swallowed it: a chance of one step a frame does for the
            // fraction.
            const uint32_t rate = d.drying ? (d.level > 210 ? 6 : 11) : 260; // a second
            const uint32_t k = rate * dtMs + random16(1000);
            const uint32_t step = k / 1000;
            if (d.drying) d.level = d.level > step ? uint8_t(d.level - step) : 0;
            else if (d.level + step >= 220)
            {
                d.level = 220;
                d.drying = true;
            }
            else d.level = uint8_t(d.level + step);
        }

        void run(Runner& r, uint16_t dtMs)
        {
            if (r.size == 0) return;
            if (dtMs > 100) dtMs = 100; // a hitch is a pause, not a leap
            if (r.size < 255)
            {
                // Gathering, 1.2 s.
                r.size = qadd8(r.size, uint8_t(1 + dtMs / 5));
                if (r.size == 255) r.wait = 0;
            }
            else
            {
                if (r.wait <= dtMs)
                {
                    // Creeps, slips, creeps: water on glass.
                    const bool slip = r.want < 300;
                    r.want = int16_t(slip ? random16(700, 1500) : random16(40, 220));
                    r.wait = uint16_t(slip ? random16(400, 1300) : random16(500, 1800));
                    r.lean = int16_t(int16_t(random16(420)) - 210);
                }
                else r.wait = uint16_t(r.wait - dtMs);
                r.v = int16_t(r.v + (int32_t(r.want) - r.v) * dtMs / 220);
                r.y = int16_t(r.y - int32_t(r.v) * dtMs / 1000);
                r.x = int16_t(core::wrapQ8(r.x + int32_t(r.lean) * r.v / 1500 * dtMs / 1000));
                if (r.y < -256)
                {
                    r.size = 0;
                    return;
                }
                for (Drop& d : drops_)
                    if (d.level != 0 && core::dxWrap(int32_t(d.x) - core::q8Round(r.x)) == 0 && d.y >= core::q8Round(r.y))
                    {
                        // Swallowed by the streak passing over it.
                        d.level = d.level > dtMs / 2 ? uint8_t(d.level - dtMs / 2) : 0;
                        d.drying = true;
                    }
            }
            // The head: a drop about a pixel and a half across, wet glass
            // where it has been.
            const int32_t x0 = core::q8Floor(r.x), y0 = core::q8Floor(r.y);
            for (int32_t y = y0 - 1; y <= y0 + 2; ++y)
            {
                if (y < 0 || y >= kH) continue;
                for (int32_t x = x0 - 1; x <= x0 + 2; ++x)
                {
                    const uint32_t d = core::hypot32(core::q8(int(x)) - r.x, core::q8(int(y)) - r.y);
                    if (d >= 330) continue;
                    const auto a = scale8(uint8_t(d < 75 ? 255 : 330 - d), r.size);
                    uint8_t& w = wet_[y * kW + core::wrapX(x)];
                    if (a > w) w = a;
                }
            }
        }

        // A streak dries in three seconds or so, the thick of it first.
        void dry(uint16_t dtMs)
        {
            dryAcc_ += uint32_t(dtMs) * 60;
            const uint32_t step = dryAcc_ / 1000;
            dryAcc_ %= 1000;
            if (step == 0) return;
            for (uint8_t& w : wet_)
            {
                const uint32_t s = w > 150 ? step * 4 : step; // the head's own glint goes with the head
                w = w > s ? uint8_t(w - s) : 0;
            }
        }

        // ---- the city behind it -----------------------------------------

        // Light k starts in its own sixth of the circumference and all move
        // at one pace, so the lights stay spread round the lamp instead of
        // piling into one slab; they are low down: a street, with dark sky over it for the rain to show on.
        void spawnLight(Light& l, uint8_t k) const
        {
            const uint8_t p = paletteSeen_ < 3 ? paletteSeen_ : 0;
            const bool odd = k == 2;
            l.hue = odd ? CORE_READ_BYTE(&kCity[p][3])
                        : uint8_t(CORE_READ_BYTE(&kCity[p][0]) + random8(CORE_READ_BYTE(&kCity[p][1])));
            l.sat = uint8_t(CORE_READ_BYTE(&kCity[p][2]) - random8(40));
            l.r = uint8_t(random8(20, 32)); // 1.3..2 px, the soft rim reaches 1.4x that
            l.x = int32_t((uint32_t(k) * 65536 + random16()) / kLights) * kW;
            l.y = int16_t((k & 1) ? random16(5 * 256, 9 * 256) : random16(1 * 256, 5 * 256));
            l.phase = random16();
        }

        void city(core::Frame& f, uint16_t dtMs)
        {
            for (uint8_t y = 0; y < kH; ++y)
            {
                // Night, a touch lighter where the street is.
                const CRGB night(uint8_t(2 + (kH - y) / 4), uint8_t(3 + (kH - y) / 6), uint8_t(8 + (kH - y) / 4));
                for (uint8_t x = 0; x < kW; ++x) f.at(x, y) = night;
            }
            const auto level = uint8_t(60 + ((int(lights) - 1) * 195) / 99);
            for (uint8_t k = 0; k < kLights; ++k)
            {
                Light& l = lights_[k];
                // The whole street drifts by, a lap in three and a half minutes,
                // each light swaying a little ahead and back by its own.
                l.x += int32_t(5) * dtMs * 1024 / 1000;
                if (l.x >= int32_t(kW) << 16) l.x -= int32_t(kW) << 16;
                l.phase = uint16_t(l.phase + uint32_t(dtMs) * (5 + k)); // 6..13 s
                const uint8_t v = scale8(level, core::osc8(l.phase, 150, 255));
                const auto sway = uint16_t((l.x >> 4) * (2 + (k & 1)) + k * 11000);
                paint(f, core::wrapQ8((l.x >> 8) + core::q8Sin(sway, 180)), l.y, l.r, CHSV(l.hue, l.sat, v));
            }
            // Once a minute or so a car goes by, down on the street.
            if (carMs_ > dtMs) carMs_ = uint16_t(carMs_ - dtMs);
            else
            {
                carMs_ = uint16_t(30000 + random16(35000));
                car_ = 1;
            }
            if (car_ != 0)
            {
                // Round the lamp from its back in 7 s, swelling and fading.
                const uint32_t at = car_ + uint32_t(dtMs) * 65536 / 7000;
                car_ = at > 65535 ? 0 : uint16_t(at);
                const auto v = scale8(core::wave8(uint16_t(car_ - 16384)), level);
                if (car_ != 0 && v != 0) paint(f, core::wrapQ8(int32_t(car_ / 16) - 128), core::q8(1.2), 24, CRGB(255, 190, 90).nscale8(v));
            }
        }

        // One out-of-focus light, added to what is there.
        static void paint(core::Frame& f, core::Q8 cx, core::Q8 cy, uint8_t r, CRGB col)
        {
            const int32_t reach = 2 * int32_t(r) * r;             // Q8: squared radius of the rim
            const int32_t inv = (int32_t(8) << 16) / (int32_t(r) * r);
            const int32_t x0 = core::q8Round(cx), y0 = core::q8Round(cy);
            for (int32_t y = y0 - 3; y <= y0 + 3; ++y)
            {
                if (y < 0 || y >= kH) continue;
                const int32_t dy = (core::q8(int(y)) - cy) >> 4;
                for (int32_t x = x0 - 3; x <= x0 + 3; ++x)
                {
                    const int32_t dx = (core::q8(int(x)) - cx) >> 4;
                    const int32_t d2 = dx * dx + dy * dy;
                    if (d2 >= reach) continue;
                    // Between two steps of the table: a slow light would
                    // otherwise pass them one by one, as ticks.
                    const uint32_t q = uint32_t(d2 * inv) >> 8;
                    const uint8_t* p = &kBokeh[q >> 8];
                    const uint8_t a = lerp8by8(CORE_READ_BYTE(p), CORE_READ_BYTE(p + 1), uint8_t(q));
                    f.at(uint8_t(core::wrapX(x)), uint8_t(y)) += CRGB(col).nscale8(a);
                }
            }
        }

        // Water is a lens: over a light it gathers it, over the dark it is a
        // cool glint.
        static void wetten(CRGB& px, uint8_t w)
        {
            px += CRGB(px).nscale8(w);
            px += CRGB(70, 95, 120).nscale8(scale8(w, w));
        }

        void glass(core::Frame& f) const
        {
            for (uint8_t y = 0; y < kH; ++y)
                for (uint8_t x = 0; x < kW; ++x)
                {
                    const uint8_t w = wet_[y * kW + x];
                    if (w != 0) wetten(f.at(x, y), w);
                }
            for (const Drop& d : drops_)
                if (d.level != 0) wetten(f.at(d.x, d.y), scale8(d.level, 150));
        }

        uint8_t wet_[uint16_t(kW) * kH] = {};
        Runner runners_[kRunners] = {};
        Drop drops_[kDrops] = {};
        Light lights_[kLights] = {};
        uint32_t dryAcc_ = 0;
        uint16_t untilRunner_ = 800;
        uint16_t untilDrop_ = 500;
        uint16_t runnerMs_ = 4000;
        uint16_t dropMs_ = 1000;
        uint16_t carMs_ = 20000;
        uint16_t car_ = 0; // how far round the lamp the car is, 0 = none
        int16_t rainSeen_ = -1;
        uint8_t paletteSeen_ = 0;
    };
}

// store: Ночное окно в дождь: капли копятся, срываются и бегут по стеклу, а в мокром следе ярче видны размытые огни города.
// store-version: 1
REGISTER_EFFECT(RainOnGlass, "Дождь на стекле", Water)
