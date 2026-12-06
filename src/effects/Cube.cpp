// A square gliding around the lamp, bouncing off the edges and changing
// colour on every bounce. Positions are subpixel: the edge pixels are lit by
// how much of them the square covers, so it slides instead of hopping.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/FrameOps.h"
#include "core/Registry.h"

namespace
{
    struct Cube final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(size, "Размер", 1, 5, 3);
        PARAM(trail, "Шлейф", core::Switch{false});

        void begin(core::Frame& f) override
        {
            f.clear();
            x_ = int16_t((f.width() / 2) << 8);
            y_ = int16_t((f.height() / 2) << 8);
            // A heading well away from the axes, so it visits the whole lamp.
            dx_ = int16_t(random8(90, 166));
            dy_ = int16_t(random8(90, 166));
            if (random8() & 1) dx_ = int16_t(-dx_);
            if (random8() & 1) dy_ = int16_t(-dy_);
            hue_ = target_ = uint8_t(random8(9) * 28);
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const int16_t sp = speed;
            if (sp != speedSeen_)
            {
                speedSeen_ = sp;
                // Speed along the diagonal, Q8 px/s: 0.8 px/s at 1, ~3 at the default, 20 at 100.
                pace_ = uint16_t(core::sliderMapF(sp, 0.8f, 20.0f) * 256.0f);
            }
            const auto n = uint8_t(size);

            // dx_, dy_ are a direction scaled to ~1/181 of the pace each.
            x_ = int16_t(x_ + move(int32_t(dx_) * pace_ / 181, dtMs));
            y_ = int16_t(y_ + move(int32_t(dy_) * pace_ / 181, dtMs));
            bounce(x_, dx_, int16_t((f.width() - n) << 8));
            bounce(y_, dy_, int16_t((f.height() - n) << 8));

            // The new colour after a bounce blends in over ~0.3 s instead of
            // switching in one frame.
            hueMs_ = uint16_t(hueMs_ + dtMs);
            while (hueMs_ >= 4 && hue_ != target_)
            {
                hueMs_ = uint16_t(hueMs_ - 4);
                hue_ = uint8_t(hue_ + (int8_t(target_ - hue_) > 0 ? 1 : -1));
            }
            if (hue_ == target_) hueMs_ = 0;

            if (trail.on())
            {
                // A trail of about two cube lengths whatever the speed.
                const uint32_t k = 2 + uint32_t(pace_) * 3 / (256 * n);
                f.fade(core::dtFade(dtMs, uint8_t(k > 80 ? 80 : k)));
            }
            else
            {
                f.clear();
            }
            box(f, x_, y_, n, CHSV(hue_, 255, 255));
        }

    private:
        // Pixel i spans [i, i + 1) here, so a square at x covers [x, x + n).
        static void box(core::Frame& f, int32_t x, int32_t y, uint8_t n, CRGB c)
        {
            const int32_t x1 = x + (int32_t(n) << 8);
            const int32_t y1 = y + (int32_t(n) << 8);
            for (int32_t py = y >> 8; py <= (y1 - 1) >> 8; ++py)
            {
                const uint16_t cy = overlap(py, y, y1);
                for (int32_t px = x >> 8; px <= (x1 - 1) >> 8; ++px)
                {
                    const uint16_t cover = uint16_t((uint32_t(overlap(px, x, x1)) * cy) >> 8);
                    if (cover) core::plot(f, px, py, c, core::Blend::Max, cover);
                }
            }
        }

        // How much of pixel p, [p, p + 1), lies inside [a, b), in 1/256.
        static uint16_t overlap(int32_t p, int32_t a, int32_t b)
        {
            const int32_t lo = (p << 8) > a ? (p << 8) : a;
            const int32_t hi = ((p + 1) << 8) < b ? ((p + 1) << 8) : b;
            return uint16_t(hi > lo ? hi - lo : 0);
        }

        // Q8 px at `perSecond` Q8 px/s over dtMs, dithered so a crawl adds up.
        static int16_t move(int32_t perSecond, uint16_t dtMs)
        {
            const int32_t d = perSecond * dtMs;
            const int32_t r = random16(1000);
            return int16_t(d >= 0 ? (d + r) / 1000 : -((r - d) / 1000));
        }

        void bounce(int16_t& pos, int16_t& dir, int16_t max)
        {
            if (pos < 0) { pos = int16_t(-pos); dir = int16_t(-dir); recolour(); }
            if (pos > max) { pos = int16_t(2 * max - pos); dir = int16_t(-dir); recolour(); }
            if (pos < 0 || pos > max) pos = pos < 0 ? int16_t(0) : max; // size just changed
        }

        // One of nine evenly spaced hues, never the same one again.
        void recolour()
        {
            uint8_t h;
            do h = uint8_t(random8(9) * 28); while (h == target_);
            target_ = h;
        }

        int16_t x_ = 0; // Q8 px, lower-left corner
        int16_t y_ = 0;
        int16_t dx_ = 0; // direction, |dx|, |dy| ~ 90..166
        int16_t dy_ = 0;
        uint16_t pace_ = 0;
        uint16_t hueMs_ = 0;
        int16_t speedSeen_ = -1;
        uint8_t hue_ = 0;
        uint8_t target_ = 0;
    };
}

REGISTER_EFFECT(Cube, "Блуждающий кубик", Geometry)
