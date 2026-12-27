// Leapers: glowing dots that hop about the lamp - a leap up and sideways,
// a few bounces as they land, a moment's rest and the next leap.
// «Магма»: the bottom of the lamp is a bubbling floor of molten rock, and the
// leapers are hot drops thrown out of it that fall back in.
//
// Idea: «Прыгуны» (FireLamp/SottNick, "Leapers") and SottNick's «Магма»
// (that effect's leapers over a noise fire). Own implementation: Q8.8
// integer kinematics on the effect's clock, drag that does not depend on the
// frame rate.
//
// The lamp is a tube: a leap goes round it through the joint rather than off
// a side wall, and the magma is noise read on a ring (core::CylNoise), so
// its blobs close up across the joint.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/FrameOps.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMax = 24;

    constexpr int32_t kG = 120 * 256;  // Q8.8 px/s^2 at time scale 1
    constexpr uint8_t kMagmaRows = 7;  // rows the molten floor can reach
    constexpr uint8_t kFirePalette = 6; // «Огонь» in core/Palettes: black to white heat

    inline int32_t over(int32_t rate, uint32_t dtQ8)
    {
        return int32_t((int64_t(rate) * dtQ8 * 1049 + (int64_t(1) << 27)) >> 28);
    }

    struct Leaper
    {
        int16_t x, y;   // Q8.8 px
        int16_t vx, vy; // Q8.8 px/s
        uint8_t hue;
        uint8_t rest;   // x 8 ms on the floor before the next leap
    };

    struct Leapers final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(count, "Количество", 2, kMax, 10);
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});
        PARAM(magma, "Магма", core::Switch{false});

        void begin(core::Frame& f) override
        {
            f.clear();
            h_ = f.height();
            n_ = 0;
            grow();
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (uint8_t(count) != n_) grow();
            if (speed != speedSeen_)
            {
                speedSeen_ = speed;
                // Up to 1.3x: faster than that the bouncing strobes.
                const float s = core::sliderMapF(speedSeen_, 0.3f, 1.3f);
                scale_ = uint16_t(s * 256.0f);
                drag_ = uint16_t(s * 1.0f * 65.536f); // 1/s of simulated time, /65536 per ms
            }
            const bool hot = magma.on();

            const uint16_t dt = dtMs > 50 ? 50 : dtMs;
            const uint32_t sim = uint32_t(dt) * scale_;
            const uint32_t keep = 65536 - uint32_t(drag_) * dt;
            for (uint8_t i = 0; i < n_; ++i) step(ls_[i], sim, keep, dt);

            if (hot)
            {
                lava(f, dtMs);
                drops(f);
                return;
            }
            // The original drew into a cleared frame and blurred it: soft
            // glowing beads, no trails. A dim disc under each bead gives the
            // same halo for a tenth of the cost of blurring the whole frame.
            f.clear();
            const core::PaletteRef pal = core::palette(uint8_t(palette));
            for (uint8_t i = 0; i < n_; ++i)
            {
                // Palettes that start black would hide some beads: stay in the
                // bright part.
                const CRGB c = pal(uint8_t(24 + scale8(ls_[i].hue, 220)));
                CRGB halo = c;
                halo.nscale8(48);
                core::discWu(f, ls_[i].x, ls_[i].y, core::q8(1.5), halo, core::Blend::Max);
                dot(f, ls_[i].x, ls_[i].y, c);
            }
        }

    private:
        void grow()
        {
            const uint8_t want = uint8_t(count);
            for (uint8_t i = n_; i < want; ++i)
            {
                Leaper& l = ls_[i];
                l.x = int16_t(random16(16 * 256));
                l.y = int16_t(random16(uint16_t((h_ - 1) * 256)));
                l.vx = 0;
                l.vy = 0;
                l.hue = random8();
                l.rest = 0;
            }
            n_ = want;
        }

        static void leap(Leaper& l)
        {
            // Up and to one side, by a random amount; now and then a big one.
            int32_t vy = 26 * 256 + random16(40 * 256);
            int32_t vx = 256 + random16(10 * 256);
            if (random8() < 16)
            {
                vy += vy / 2;
                vx += vx / 2;
            }
            l.vy = int16_t(vy);
            l.vx = int16_t(random8(2) != 0 ? vx : -vx);
        }

        void step(Leaper& l, uint32_t sim, uint32_t keep, uint16_t dt)
        {
            if (l.rest > 0)
            {
                const uint8_t d = uint8_t((dt + 7) >> 3);
                l.rest = l.rest > d ? uint8_t(l.rest - d) : 0;
                if (l.rest == 0) leap(l);
                return;
            }
            l.vy = int16_t(((int32_t(l.vy) * int32_t(keep)) >> 16) - over(kG, sim));
            l.vx = int16_t((int32_t(l.vx) * int32_t(keep)) >> 16);
            l.y = int16_t(l.y + over(l.vy, sim));
            l.x = int16_t(core::wrapQ8(l.x + over(l.vx, sim)));

            const int16_t roof = int16_t((h_ - 1) * 256);
            if (l.y > roof)
            {
                l.y = int16_t(2 * roof - l.y);
                l.vy = int16_t(-l.vy / 2);
            }
            if (l.y >= 0) return;
            l.y = int16_t(-l.y);
            // A landing keeps half the bounce and most of the slide.
            l.vy = int16_t(-l.vy / 2);
            l.vx = int16_t((int32_t(l.vx) * 200) >> 8);
            if (l.vy < 5 * 256)
            {
                // Settled: sit still a moment (0.1..0.9 s), then leap again.
                l.y = 0;
                l.vy = 0;
                l.vx = 0;
                l.rest = uint8_t(12 + random8(100));
            }
        }

        // The molten floor: noise on a ring rising slowly through the bottom
        // rows, minus a cooling that grows with height, through the fire
        // palette. Above kMagmaRows nothing is left of it, so those rows
        // are not sampled at all.
        void lava(core::Frame& f, uint16_t dtMs)
        {
            rise_ += uint32_t(dtMs) * scale_ / 8; // noise units x 256
            drift_ += uint32_t(dtMs) * scale_ / 40;
            ring_.setup(48, uint16_t(drift_ >> 4), uint16_t(drift_ >> 8), 0);
            const core::PaletteRef fire = core::palette(kFirePalette);
            const auto z = uint16_t(rise_ >> 8);
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                const uint16_t u = ring_.u(x);
                const uint16_t v = ring_.v(x);
                for (uint8_t y = 0; y < f.height(); ++y)
                {
                    if (y >= kMagmaRows)
                    {
                        f.at(x, y) = CRGB::Black;
                        continue;
                    }
                    int16_t n = int16_t(inoise8(u, v, uint16_t(y * 56 - z)));
                    n = int16_t((n - 128) * 3 + 95);                 // contrast round a glowing middle
                    n = int16_t(n - y * y * 6 - y * 10);               // cools faster the higher it is
                    f.at(x, y) = fire(uint8_t(n < 0 ? 0 : (n > 180 ? 180 : n)));
                }
            }
        }

        // Drops of magma: yellow-hot low down, cooling to orange-red as they
        // fly. Inside the magma they are hidden; they appear as they come out.
        void drops(core::Frame& f)
        {
            const core::PaletteRef fire = core::palette(kFirePalette);
            for (uint8_t i = 0; i < n_; ++i)
            {
                const Leaper& l = ls_[i];
                const int32_t y = l.y;
                if (y < 2 * 256) continue;
                const uint8_t heat = uint8_t(195 - (y >> 6));          // 195 at the floor .. 135 at the top
                CRGB c = fire(heat);
                const uint8_t in = y >= 4 * 256 ? 255 : uint8_t((y - 2 * 256) >> 1);
                c.nscale8(in);
                dot(f, l.x, l.y, c);
            }
        }

        // One bright pixel, its light split between neighbours as in a Wu dot
        // but scaled so the nearest pixel is at full brightness.
        static void dot(core::Frame& f, core::Q8 x, core::Q8 y, CRGB c)
        {
            const int32_t ix = core::q8Floor(x);
            const int32_t iy = core::q8Floor(y);
            const uint16_t fx = core::q8Frac(x);
            const uint16_t fy = core::q8Frac(y);
            const uint16_t wx[2] = {uint16_t(256 - fx), fx};
            const uint16_t wy[2] = {uint16_t(256 - fy), fy};
            const uint16_t mx = wx[0] > wx[1] ? wx[0] : wx[1];
            const uint16_t my = wy[0] > wy[1] ? wy[0] : wy[1];
            for (uint8_t j = 0; j < 2; ++j)
            {
                if (wy[j] == 0) continue;
                for (uint8_t i = 0; i < 2; ++i)
                {
                    if (wx[i] == 0) continue;
                    const uint32_t w = (uint32_t(wx[i]) * 256 / mx) * (uint32_t(wy[j]) * 256 / my) >> 8;
                    core::plot(f, core::wrapX(ix + i), iy + j, c, core::Blend::Max, uint16_t(w));
                }
            }
        }

        Leaper ls_[kMax] = {};
        core::CylNoise ring_;
        uint32_t rise_ = 0;
        uint32_t drift_ = 0;
        int16_t speedSeen_ = -1;
        uint16_t scale_ = 256;
        uint16_t drag_ = 100;
        uint8_t n_ = 0;
        uint8_t h_ = 16;
    };
}

REGISTER_EFFECT(Leapers, "Прыгуны", Particles)
