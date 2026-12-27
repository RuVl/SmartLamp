// Snowfall: a still winter night. Calm flakes drift down, swaying a little,
// near ones bigger, brighter and faster than far ones, and pile up in drifts
// that slowly settle and melt; a small house stands in them with a light in
// its window. Метель is the windy one; this one stays vertical.
//
// Flakes are particles at subpixel positions, each spread over its pixels so
// that its total light never changes: behind the shade it is the light that
// shows, not the pixel, and a flake that brightens between two LEDs twinkles.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    constexpr uint8_t kFlakes = 40;
    constexpr uint8_t kHouseX = 6; // its left wall; five columns wide, on the front

    struct Snow final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 45);
        PARAM(density, "Плотность", 1, 100, 42);
        PARAM(drifts, "Сугробы", core::Switch{true});
        PARAM(house, "Домик", core::Switch{true});

        void begin(core::Frame& f) override
        {
            for (Flake& k : flakes_)
            {
                spawn(k, f);
                k.y = int16_t(random16(uint16_t(f.height() << 8))); // already falling everywhere
            }
            settle(f);
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const int16_t sp = speed;
            if (sp != speedSeen_)
            {
                speedSeen_ = sp;
                // Fall of the nearest flake, px/s: 0.4 at 1 (a slow hover),
                // 1.6 in the middle, 9 at 100. Far flakes fall at half that.
                fall_ = uint16_t(core::sliderMapF(sp, 0.4f, 9.0f) * 256.0f + 0.5f); // Q8 px/s
            }
            const bool pile = drifts.on();
            if (pile && !piled_) settle(f);
            piled_ = pile;

            const uint8_t active = uint8_t(2 + ((int(density) - 1) * (kFlakes - 2)) / 99);
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                // A snowy night is never black: the sky glows low down.
                const uint8_t low = uint8_t(f.height() - y);
                const CRGB sky(uint8_t(1 + low / 5), uint8_t(2 + low / 3), uint8_t(8 + low / 2));
                for (uint8_t x = 0; x < f.width(); ++x) f.at(x, y) = sky;
            }
            if (pile) drawDrifts(f, dtMs);

            for (uint8_t i = 0; i < active; ++i)
            {
                if (i == active / 2 && house.on()) drawHouse(f, dtMs); // half the snow falls in front of it
                Flake& k = flakes_[i];
                // Parallax: depth 0 is far (half speed, faint), 255 is near.
                const uint32_t v = (uint32_t(fall_) * (128 + (k.depth >> 1))) >> 8;
                // Q8 px x ms / s; what does not make a whole 1/256 px is kept.
                const uint32_t moved = k.fall + v * dtMs;
                k.fall = uint16_t(moved % 1000);
                k.y = int16_t(k.y - int16_t(moved / 1000));
                k.phase = uint16_t(k.phase + dtMs * k.sway);

                const int16_t floor = pile ? int16_t(int16_t(height_[column(k.x)]) * 64) : int16_t(-256);
                if (k.y < floor)
                {
                    if (pile) land(column(k.x));
                    spawn(k, f);
                    continue;
                }

                // Sway: +-0.25 px for far flakes up to +-0.6 px for near ones.
                const core::Q8 amp = 64 + (k.depth * 90 >> 8);
                const core::Q8 x = k.x + core::q8Sin(k.phase, amp);
                // Far flakes are a sixth as bright as near ones: depth.
                splat(f, x, k.y, uint16_t(70 + (uint16_t(k.depth) * k.depth >> 8) * 3 / 2));
            }
        }

    private:
        struct Flake
        {
            int16_t x; // Q8 px; the centre of its sway
            int16_t y;
            uint16_t phase; // sway
            uint8_t depth; // 0 far .. 255 near
            uint8_t sway; // phase per ms
            uint16_t fall; // remainder of the fall below 1/256 px, x1000
        };

        void spawn(Flake& k, core::Frame& f)
        {
            k.x = int16_t(random16(uint16_t(f.width() << 8)));
            // Just above the top, staggered so a refill is not a row of flakes.
            k.y = int16_t((f.height() << 8) + random16(1024));
            k.depth = random8();
            k.phase = random16();
            k.sway = random8(8, 26); // a sway every 2.5..8 s
            k.fall = 0;
        }

        // Ground drifts, in quarter pixels. Every column gets its own cap
        // from a smooth random profile (1.5..4 px hills), so heavy snow
        // piles into a landscape instead of filling up to one flat slab.
        // The profile is whole sine periods round the lamp (x * 16, x * 48),
        // so the drifts close into a ring with no step at the joint.
        // They start a little above a third of it so the switch shows something at once,
        // then grow from landed flakes.
        void settle(core::Frame& f)
        {
            const uint8_t seed = random8();
            for (uint8_t x = 0; x < f.width() && x < MATRIX_WIDTH; ++x)
            {
                cap_[x] = uint8_t(6 + (core::isin8(uint8_t(seed + x * 16)) >> 5) + (core::isin8(uint8_t(seed * 3 + x * 48)) >> 6));
                height_[x] = uint8_t(3 + cap_[x] / 3);
            }
            meltMs_ = 0;
        }

        // A dot three pixels across whose shares (a quadratic B-spline) add up
        // to the same light wherever its centre is. `level` 256 is one full
        // LED's worth.
        static void splat(core::Frame& f, core::Q8 x, core::Q8 y, uint16_t level)
        {
            const int32_t px = core::q8Round(x);
            const int32_t py = core::q8Round(y);
            const int32_t dx = x - core::q8(int(px)), dy = y - core::q8(int(py)); // -128..127
            const uint32_t wx[3] = {square(128 - dx), 196 - uint32_t(dx * dx / 256), square(128 + dx)};
            const uint32_t wy[3] = {square(128 - dy), 196 - uint32_t(dy * dy / 256), square(128 + dy)};
            for (uint8_t j = 0; j < 3; ++j)
                for (uint8_t i = 0; i < 3; ++i)
                {
                    const uint32_t cover = (((wx[i] * wy[j]) >> 8) * level) >> 8;
                    if (cover) core::plot(f, px + i - 1, py + j - 1, CRGB(190, 215, 255), core::Blend::Add, uint16_t(cover > 256 ? 256 : cover));
                }
        }

        // v^2 / 2 in Q8: the outer share of the spline.
        static uint32_t square(int32_t v) { return uint32_t(v * v) >> 9; }

        // A cabin on the front, up to its sill in snow: dark walls, a white
        // roof, and a window lit by a fire that breathes slowly.
        void drawHouse(core::Frame& f, uint16_t dtMs)
        {
            const uint16_t t = hearth_.advance(dtMs, 420);
            const auto lit = uint8_t(150 + (t >> 10) + (core::wave8(uint16_t(t * 3)) >> 5)); // 150..220
            for (uint8_t x = kHouseX; x < kHouseX + 5; ++x)
                for (uint8_t y = 1; y < 5; ++y) f.at(x, y) = CRGB(9, 4, 2);
            const CRGB snow(70, 78, 100);
            for (uint8_t x = kHouseX; x < kHouseX + 5; ++x) f.at(x, 5) = snow;
            for (uint8_t x = kHouseX + 1; x < kHouseX + 4; ++x) f.at(x, 6) = snow;
            const CRGB fire = CRGB(255, 130, 28).nscale8(lit);
            for (uint8_t x = kHouseX + 1; x < kHouseX + 4; ++x)
                for (uint8_t y = 2; y < 4; ++y) f.at(x, y) = x == kHouseX + 3 ? CRGB(fire).nscale8(130) : fire;
            // Its light on the snow under the window.
            for (uint8_t x = kHouseX - 1; x < kHouseX + 6; ++x)
            {
                const uint8_t off = x < kHouseX + 2 ? uint8_t(kHouseX + 2 - x) : uint8_t(x - kHouseX - 2);
                f.at(x, 0) = blend(f.at(x, 0), CRGB(120, 60, 14), uint8_t(150 - off * 45));
            }
        }

        static uint8_t column(int16_t x)
        {
            const int16_t c = int16_t(x >> 8);
            return uint8_t(c < 0 ? 0 : (c >= MATRIX_WIDTH ? MATRIX_WIDTH - 1 : c));
        }

        void land(uint8_t x)
        {
            if (height_[x] < cap_[x]) ++height_[x];
            // A column taller than a neighbour by over a pixel slides onto it,
            // if that one has room under its own cap.
            const uint8_t l = uint8_t(x == 0 ? MATRIX_WIDTH - 1 : x - 1);
            const uint8_t r = uint8_t(x + 1 == MATRIX_WIDTH ? 0 : x + 1);
            const uint8_t lower = height_[l] < height_[r] ? l : r;
            if (height_[x] > height_[lower] + 4 && height_[lower] < cap_[lower])
            {
                --height_[x];
                ++height_[lower];
            }
        }

        void drawDrifts(core::Frame& f, uint16_t dtMs)
        {
            // Melting: a quarter pixel off one column or another, each about
            // once in 6 s, so the drifts settle at a height set by how hard it
            // snows. Not all at once: that was a step of the whole ground.
            meltMs_ = uint16_t(meltMs_ + dtMs);
            while (meltMs_ >= 6000 / MATRIX_WIDTH)
            {
                meltMs_ = uint16_t(meltMs_ - 6000 / MATRIX_WIDTH);
                uint8_t& h = height_[random8(MATRIX_WIDTH)];
                if (h > 4) --h;
            }
            // Shaded by depth: a lit crust on top, darker blue-grey below, so
            // it reads as a drift and not as a grey bar.
            const CRGB crust(70, 78, 100);
            const CRGB deep(20, 24, 40);
            for (uint8_t x = 0; x < f.width() && x < MATRIX_WIDTH; ++x)
            {
                const uint8_t h = height_[x];
                const uint8_t full = uint8_t(h >> 2);
                const uint8_t top = (h & 3) ? full : uint8_t(full - 1); // the crust row
                for (uint8_t y = 0; y < full; ++y)
                {
                    const uint8_t below = uint8_t(top - y);
                    f.at(x, y) = blend(crust, deep, uint8_t(below >= 3 ? 255 : below * 85));
                }
                if (h & 3) f.at(x, full) = blend(f.at(x, full), crust, uint8_t((h & 3) * 64));
            }
        }


        Flake flakes_[kFlakes] = {};
        uint8_t height_[MATRIX_WIDTH] = {};
        uint8_t cap_[MATRIX_WIDTH] = {};
        core::Drift hearth_;
        uint16_t fall_ = 0;
        uint16_t meltMs_ = 0;
        int16_t speedSeen_ = -1;
        bool piled_ = false;
    };
}

REGISTER_EFFECT(Snow, "Снегопад", Sky)
