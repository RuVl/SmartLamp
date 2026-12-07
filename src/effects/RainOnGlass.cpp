// Rain on glass: a rainy window at night. City lights blur into bokeh
// behind the fogged pane; fine droplets collect, and now and then a heavy one
// slides down in stick-slip jerks, swallowing the drops in its way and
// leaving a clear trail through which the lights look sharp and bright.
//
// The pane is the lamp's whole glass tube: the city drifts round it, and
// drops coalesce and wander across the joint like anywhere else.
//
// Idea: the "Капли на стекле" effect of the FireLamp/SottNick firmwares.
// Own implementation.
#include <FastLED.h>
#include "core/Curve.h"
#include "core/Flash.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kW = MATRIX_WIDTH;
    constexpr uint8_t kH = MATRIX_HEIGHT;
    constexpr uint16_t kCells = uint16_t(kW) * kH;
    // The lights wrap round the lamp with masks: 16 columns are 65536 in Q12
    // and 256 in Q4.
    static_assert(kW == 16, "light wrapping masks assume 16 columns");
    constexpr uint8_t kSliders = 4;
    constexpr uint8_t kLights = 8;
    constexpr uint8_t kHeavy = 90;   // a drop this heavy starts to run
    constexpr uint8_t kVisible = 20; // below this a drop is just mist

    // Bokeh profile by squared distance over squared radius, 16 steps over
    // 0..2: a bright, nearly flat disc with a soft rim - an out-of-focus
    // light, not a gaussian smudge.
    const uint8_t kBokeh[16] CORE_PROGMEM = {255, 252, 245, 232, 212, 185, 150, 115,
                                              85, 60, 40, 26, 16, 9, 4, 0};

    // Hue ranges of the lights per «Город» choice: base, spread, saturation.
    const uint8_t kCity[3][3] CORE_PROGMEM = {
        {10, 35, 210},  // Тёплый: sodium lamps, amber windows
        {190, 60, 230}, // Неон: violet and pink signs; a third are cyan, see spawnLight
        {140, 40, 200}, // Синий: blue night
    };

    struct Light
    {
        int32_t x;    // Q12, so a crawl of a tenth of a pixel a second still moves
        int16_t y;    // Q8
        int8_t vx;    // 1/16 px/s
        uint8_t hue, sat, r; // r in Q4 px
    };

    struct Slider
    {
        int16_t x, y;   // Q8; y < 0 = free
        uint8_t mass;
        int8_t dir;     // current sideways lean
        uint16_t wait;  // ms until the next slide (stuck) or left to slide
        bool sliding;
    };

    struct RainOnGlass final : core::Effect
    {
        PARAM(rain, "Дождь", 1, 100, 40);
        PARAM(lights, "Огни", 1, 100, 70);
        PARAM(palette, "Город", core::Select{FSTR("Тёплый;Неон;Синий"), 0});

        void begin(core::Frame& f) override
        {
            for (auto& m : mass_) m = 0;
            for (auto& c : clear_) c = 0;
            for (auto& s : sliders_) s.y = -1;
            paletteSeen_ = uint8_t(palette);
            for (uint8_t k = 0; k < kLights; ++k) spawnLight(lights_[k], k);
            // Start with a pane that has been in the rain a while.
            for (uint16_t i = 0; i < 140; ++i) mist();
            (void)f;
        }

        // A big drop hits the top of the pane and runs. The «Капля» button
        // will call this.
        void drop()
        {
            for (auto& s : sliders_)
                if (s.y < 0)
                {
                    start(s, int16_t(random8(kW) * 256), int16_t(15 * 256), 220);
                    return;
                }
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (uint8_t(palette) != paletteSeen_)
            {
                paletteSeen_ = uint8_t(palette);
                for (uint8_t k = 0; k < kLights; ++k) spawnLight(lights_[k], k);
            }
            // Mist: fine droplets landing, 1 a second at 1 (a few drops on a
            // dry pane), 150 at 100 (a downpour that keeps the glass covered).
            mistAcc_ += uint32_t(core::sliderMapF(rain, 1.0f, 150.0f) * 256.0f) * dtMs;
            while (mistAcc_ >= 256000)
            {
                mistAcc_ -= 256000;
                mist();
            }
            // Now and then a big drop from above runs down the pane - more
            // often in heavier rain.
            if (untilRunner_ > dtMs) untilRunner_ = uint16_t(untilRunner_ - dtMs);
            else
            {
                drop();
                // 20 s apart at 1, under a second at 100; at most 30 s, so
                // the uint16 holds it.
                untilRunner_ = uint16_t(core::sliderMapF(rain, 20000.0f, 800.0f) * (0.5f + float(random8()) / 255.0f));
            }
            age(dtMs);
            for (auto& s : sliders_) slide(s, dtMs);
            for (auto& l : lights_) drift(l, dtMs);
            // Each light's colour and reciprocal radius once a frame, not
            // once per pixel it touches: a CHSV conversion and a division
            // per hit would double the frame time with lights this big.
            const auto level = uint8_t(115 + ((int(lights) - 1) * 140) / 99); // 0.45..1
            Lit lit[kLights];
            for (uint8_t k = 0; k < kLights; ++k)
            {
                const Light& l = lights_[k];
                lit[k].x4 = l.x >> 8;
                lit[k].y4 = l.y >> 4;
                lit[k].rr2 = 2 * int32_t(l.r) * l.r;
                lit[k].inv = (int32_t(8) << 16) / (int32_t(l.r) * l.r);
                lit[k].col = CHSV(l.hue, l.sat, level);
            }
            draw(f, lit);
        }

    private:
        struct Lit
        {
            int32_t x4, y4, rr2, inv;
            CRGB col;
        };

        // ---- the glass --------------------------------------------------

        bool cleared(uint16_t i) const { return (clear_[i >> 3] >> (i & 7)) & 1; }
        void setCleared(uint16_t i, bool on)
        {
            if (on) clear_[i >> 3] = uint8_t(clear_[i >> 3] | (1 << (i & 7)));
            else clear_[i >> 3] = uint8_t(clear_[i >> 3] & ~(1 << (i & 7)));
        }

        void mist()
        {
            uint16_t i = random16(kCells);
            // Drops coalesce: a droplet landing next to a big one joins it,
            // so big drops grow among a scatter of small ones.
            const uint8_t x = uint8_t(i % kW);
            uint16_t best = i;
            // Sideways neighbours wrap round the lamp.
            const auto left = uint16_t(x > 0 ? i - 1 : i + kW - 1);
            const auto right = uint16_t(x + 1 < kW ? i + 1 : i + 1 - kW);
            if (mass_[left] > mass_[best]) best = left;
            if (mass_[right] > mass_[best]) best = right;
            if (i >= kW && mass_[i - kW] > mass_[best]) best = uint16_t(i - kW);
            if (i + kW < kCells && mass_[i + kW] > mass_[best]) best = uint16_t(i + kW);
            if (mass_[best] >= 40) i = best;
            mass_[i] = qadd8(mass_[i], random8(12, 45));
            // A drop grown heavy enough starts to run, if a runner is free.
            if (mass_[i] > kHeavy)
                for (auto& s : sliders_)
                    if (s.y < 0)
                    {
                        start(s, int16_t((i % kW) * 256), int16_t((i / kW) * 256), mass_[i]);
                        mass_[i] = 0;
                        break;
                    }
        }

        // Tiny drops slowly evaporate, and cleared glass fogs up again.
        void age(uint16_t dtMs)
        {
            ageAcc_ += dtMs;
            while (ageAcc_ >= 100)
            {
                ageAcc_ -= 100;
                for (uint8_t k = 0; k < 6; ++k)
                {
                    const uint16_t i = random16(kCells);
                    if (mass_[i] > 0 && (mass_[i] < kVisible || k == 0)) --mass_[i];
                    if (cleared(i) && random8() < 90) setCleared(i, false);
                }
            }
        }

        void start(Slider& s, int16_t x, int16_t y, uint8_t mass) const
        {
            s.x = x;
            s.y = y;
            s.mass = mass;
            s.dir = 0;
            s.sliding = false;
            s.wait = uint16_t(random16(50, 400));
        }

        // Stick-slip: a running drop holds still for a moment, then lurches
        // down a few pixels, picking up whatever it meets.
        void slide(Slider& s, uint16_t dtMs)
        {
            if (s.y < 0) return;
            if (s.wait > dtMs)
            {
                s.wait = uint16_t(s.wait - dtMs);
                if (s.sliding)
                {
                    const int16_t before = int16_t(s.y >> 8);
                    s.y = int16_t(s.y - (dtMs * 8 * 256) / 1000); // 8 px/s
                    if (s.y < 0)
                    {
                        s.y = -1;
                        return;
                    }
                    if ((s.y >> 8) != before) enterRow(s);
                }
                return;
            }
            s.sliding = !s.sliding;
            if (s.sliding) s.wait = uint16_t((random8(1, 7) * 1000) / 8); // 1..6 px at 8 px/s
            else s.wait = uint16_t(random16(50, 400) * 2 / (1 + (s.mass >> 6)));   // heavier sticks less
        }

        void enterRow(Slider& s)
        {
            // Wander sideways now and then, keeping the lean for a while.
            if (random8() < 40) s.dir = int8_t(random8(3)) - 1;
            if (s.dir != 0 && random8() < 70)
            {
                const int nx = ((s.x >> 8) + s.dir + kW) % kW;
                s.x = int16_t(nx * 256);
            }
            const uint16_t i = uint16_t((s.y >> 8) * kW + (s.x >> 8));
            s.mass = qadd8(s.mass, mass_[i] / 2);
            mass_[i] = 0;
            setCleared(i, true);
            // It leaves tiny drops in its trail and loses weight doing so;
            // too light, and it stops and stays as an ordinary drop.
            const uint16_t above = uint16_t(i + kW);
            if (above < kCells && random8() < 70)
            {
                mass_[above] = uint8_t(random8(kVisible, kVisible + 25));
                s.mass = qsub8(s.mass, 10);
            }
            s.mass = qsub8(s.mass, 3);
            if (s.mass < 50)
            {
                mass_[i] = qadd8(s.mass, 40);
                s.y = -1;
            }
        }

        // ---- the city behind it -----------------------------------------

        // Light k lives in its own eighth of the circumference,
        // so the lights spread round the lamp instead of piling into one
        // slab; they drift out of it later, but slowly.
        void spawnLight(Light& l, uint8_t k8) const
        {
            const uint8_t k = paletteSeen_ < 3 ? paletteSeen_ : 0;
            const uint8_t base = CORE_READ_BYTE(&kCity[k][0]);
            const uint8_t spread = CORE_READ_BYTE(&kCity[k][1]);
            l.hue = uint8_t(base + random8(spread));
            if (k == 1 && random8() < 90) l.hue = uint8_t(random8(115, 140)); // neon also comes in cyan
            l.sat = uint8_t(CORE_READ_BYTE(&kCity[k][2]) - random8(60));
            // 1.1..2 px (the soft rim reaches 1.4x that): discs, not dots,
            // yet eight of them still leave dark pane between.
            l.r = uint8_t(random8(18, 33));
            l.vx = int8_t(random8() < 128 ? -int(random8(1, 6)) : random8(1, 6));
            l.x = int32_t(k8) * (65536 / kLights) + random16(65536 / kLights); // Q12 round the lamp
            // Alternate halves of the height, so neighbours round the lamp
            // do not line up either.
            l.y = int16_t((k8 & 1) ? random16(8 * 256, 14 * 256) : random16(1 * 256, 8 * 256));
        }

        void drift(Light& l, uint16_t dtMs) const
        {
            // vx/16 px/s in Q12; the city drifts round the lamp, 16 columns
            // being exactly 65536 in Q12.
            l.x = (l.x + (int32_t(l.vx) * dtMs * 256) / 1000) & 0xFFFF;
        }

        // Light from the out-of-focus city at a point, Q4 coordinates.
        [[nodiscard]] static CRGB bokeh(const Lit* lit, int32_t x4, int32_t y4)
        {
            uint16_t r = 0, g = 0, b = 0;
            for (uint8_t k = 0; k < kLights; ++k)
            {
                const Lit& l = lit[k];
                // Round the lamp the short way: 16 columns are 256 in Q4.
                const int32_t dx = ((x4 - l.x4 + 128) & 255) - 128, dy = y4 - l.y4;
                const int32_t d2 = dx * dx + dy * dy;
                if (d2 >= l.rr2) continue;
                const uint8_t a = CORE_READ_BYTE(&kBokeh[(d2 * l.inv) >> 16]);
                CRGB c = l.col;
                c.nscale8_video(a);
                r = uint16_t(r + c.r);
                g = uint16_t(g + c.g);
                b = uint16_t(b + c.b);
            }
            return CRGB(uint8_t(r > 255 ? 255 : r), uint8_t(g > 255 ? 255 : g), uint8_t(b > 255 ? 255 : b));
        }

        void draw(core::Frame& f, const Lit* lit) const
        {
            for (uint8_t y = 0; y < kH; ++y)
                for (uint8_t x = 0; x < kW; ++x)
                {
                    const uint16_t i = uint16_t(y * kW + x);
                    const CRGB behind = bokeh(lit, x * 16, y * 16);
                    CRGB c = behind;
                    if (cleared(i))
                    {
                        // Through a clear trail the lights are sharp and at
                        // full strength, three times what the fog lets
                        // through; where there is no light the trail is a
                        // dark, cool streak. Either way the path reads
                        // against the milky fog.
                        c.r = qadd8(c.r, c.r);
                        c.g = qadd8(c.g, c.g);
                        c.b = qadd8(c.b, c.b);
                        c += CRGB(4, 6, 10);
                    }
                    else
                    {
                        // Fogged glass: the lights dimmed and milky.
                        c.nscale8_video(140);
                        c += CRGB(14, 14, 18);
                    }
                    const uint8_t m = mass_[i];
                    if (m >= kVisible) c = droplet(lit, c, x, y, m);
                    f.at(x, y) = c;
                }
            // Running drops: a 1x2 lens - the head, and half of it above -
            // with a glint, shared between the two rows the head straddles so
            // a sliding drop glides rather than hops.
            for (const auto& s : sliders_)
            {
                if (s.y < 0) continue;
                const auto x = uint8_t(s.x >> 8), y = uint8_t(s.y >> 8);
                const auto frac = uint8_t(s.y & 0xFF);
                const uint8_t m = s.mass < 200 ? uint8_t(s.mass + 55) : 255;
                for (uint8_t row = 0; row < 3; ++row)
                {
                    // Coverage of rows y, y+1, y+2 by a head at y + frac and
                    // a half-bright tail one pixel above it.
                    const uint16_t head = row == 0 ? 255 - frac : (row == 1 ? frac : 0);
                    const uint16_t tail = row == 1 ? (255 - frac) / 2 : (row == 2 ? frac / 2 : 0);
                    const auto a = uint8_t(head + tail > 255 ? 255 : head + tail);
                    const auto ry = uint8_t(y + row);
                    if (a == 0 || ry >= kH) continue;
                    CRGB& px = f.at(x, ry);
                    CRGB lens = droplet(lit, px, x, ry, m);
                    lens += CRGB(70, 70, 80);
                    px = blend(px, lens, a);
                }
            }
        }

        // A drop is a tiny lens: it shows the lights from a little way off,
        // gathered and brighter, with a glint when it is big.
        [[nodiscard]] static CRGB droplet(const Lit* lit, CRGB under, uint8_t x, uint8_t y, uint8_t m)
        {
            CRGB lens = bokeh(lit, x * 16, y * 16 + 20);
            lens.r = qadd8(lens.r, lens.r);
            lens.g = qadd8(lens.g, lens.g);
            lens.b = qadd8(lens.b, lens.b);
            lens += CRGB(22, 22, 26);
            if (m > 120) lens += CRGB(m >> 2, m >> 2, m >> 2);
            return blend(under, lens, uint8_t(m > 100 ? 255 : 140 + (m - kVisible) * 115 / (100 - kVisible)));
        }

        uint8_t mass_[kCells] = {};
        uint8_t clear_[kCells / 8] = {};
        Slider sliders_[kSliders] = {};
        Light lights_[kLights] = {};
        uint32_t mistAcc_ = 0;
        uint16_t ageAcc_ = 0;
        uint16_t untilRunner_ = 1500;
        uint8_t paletteSeen_ = 0;
    };
}

REGISTER_EFFECT(RainOnGlass, "Дождь на стекле", Water)
