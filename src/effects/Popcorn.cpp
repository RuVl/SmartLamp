// Popcorn: kernels are shot up from the bottom of the lamp, slow down in a
// thick, buttery air, pop at the top of their arc and fall back as fluffy
// coloured popcorn, bounce once off the floor and are shot up again.
// «Белый»: the kernels go up coloured and come down white.
//
// Idea: SottNick's «Попкорн» (a rethink of Aaron Gotwalt's Soulmate
// "Popcorn"). Own implementation: Q8.8 integer kinematics on the effect's
// clock, drag that does not depend on the frame rate.
//
// The lamp is a tube: a kernel flies sideways round it through the joint
// (core::wrapQ8) instead of being turned back at an edge.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/FrameOps.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMax = 32;

    constexpr int32_t kG = 40 * 256; // Q8.8 px/s^2 at time scale 1

    // How long the pop lasts: a kernel swells into a puff and shrinks back.
    constexpr uint16_t kPopMs = 220;

    // Rate (Q8.8 per second) over a Q8 number of milliseconds -> Q8.8.
    inline int32_t over(int32_t rate, uint32_t dtQ8)
    {
        return int32_t((int64_t(rate) * dtQ8 * 1049 + (int64_t(1) << 27)) >> 28);
    }

    struct Kernel
    {
        int16_t x, y;   // Q8.8 px
        int16_t vx, vy; // Q8.8 px/s
        uint16_t pop;   // ms of the pop left; 0 once it has finished
        uint8_t hue;
        uint8_t state;  // kRising, kFalling, kBounced
    };

    enum : uint8_t
    {
        kRising = 0,
        kFalling = 1,
        kBounced = 2,
        kWaiting = 3, // not launched yet; `pop` counts down to it
    };

    struct Popcorn final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(count, "Количество", 4, kMax, 14);
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});
        PARAM(kind, "Попкорн", core::Select{FSTR("Цветной;Белый"), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            n_ = 0;
            grow();
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (uint8_t(count) != n_) grow();
            if (speed != speedSeen_)
            {
                speedSeen_ = speed;
                scale_ = uint16_t(core::sliderMapF(speedSeen_, 0.3f, 1.8f) * 256.0f);
                // Drag of about 1.6 per second of simulated time, applied per
                // real frame as a factor: exp(-1.6 s dt).
                drag_ = uint16_t(core::sliderMapF(speedSeen_, 0.3f, 1.8f) * 1.6f * 65.536f); // /65536 per ms
            }

            f.fade(core::dtFade(dtMs, 48));

            const uint16_t dt = dtMs > 50 ? 50 : dtMs;
            const uint32_t sim = uint32_t(dt) * scale_;
            // Linear drag: keep 1 - k dt of the speed (k dt stays well under 1).
            const uint32_t keep = 65536 - uint32_t(drag_) * dt;
            const core::PaletteRef pal = core::palette(uint8_t(palette));
            const bool white = uint8_t(kind) == 1;

            for (uint8_t i = 0; i < n_; ++i)
            {
                Kernel& k = ks_[i];
                if (k.state == kWaiting)
                {
                    if (k.pop > dt) k.pop = uint16_t(k.pop - dt);
                    else launch(k);
                    continue;
                }
                const int16_t vyBefore = k.vy;
                k.vy = int16_t(((int32_t(k.vy) * int32_t(keep)) >> 16) - over(kG, sim));
                k.vx = int16_t((int32_t(k.vx) * int32_t(keep)) >> 16);
                k.y = int16_t(k.y + over(k.vy, sim));
                k.x = int16_t(core::wrapQ8(k.x + over(k.vx, sim)));
                k.pop = k.pop > dt ? uint16_t(k.pop - dt) : 0;

                if (k.state == kRising && vyBefore > 0 && k.vy <= 0)
                {
                    k.state = kFalling; // the top of the arc: pop
                    k.pop = kPopMs;
                }
                if (k.y < 0)
                {
                    if (k.state == kBounced)
                    {
                        // Lie on the floor a moment: kernels drift out of step
                        // with each other instead of popping in volleys.
                        k.state = kWaiting;
                        k.pop = uint16_t(50 + random16(700));
                        continue;
                    }
                    else
                    {
                        // A light popcorn hops once off the floor.
                        k.y = int16_t(-k.y);
                        k.vy = int16_t(-k.vy / 3);
                        k.state = kBounced;
                    }
                }
                draw(f, k, pal, white);
            }
        }

    private:
        // New kernels start on the floor at random moments of a launch, so
        // the first second is not one volley.
        void grow()
        {
            const uint8_t want = uint8_t(count);
            for (uint8_t i = n_; i < want; ++i)
            {
                ks_[i].state = kWaiting;
                ks_[i].pop = random16(1500); // a staggered start
            }
            n_ = want;
        }

        void launch(Kernel& k)
        {
            k.x = int16_t(random16(uint16_t(16 * 256)));
            k.y = 0;
            const int16_t side = int16_t(random16(900)); // up to 3.5 px/s round the lamp
            k.vx = random8(2) != 0 ? side : int16_t(-side);
            // Speeds that, with the drag, carry it a third of the way up to
            // just under the top.
            k.vy = int16_t((27 + random8(17)) * 256 + random8());
            k.hue = random8();
            k.state = kRising;
            k.pop = 0;
        }

        void draw(core::Frame& f, const Kernel& k, const core::PaletteRef& pal, bool white)
        {
            if (k.y < 0) return;
            // Pick from the palette's bright middle: palettes that start black
            // would give invisible popcorn.
            const CRGB colour = pal(uint8_t(32 + scale8(k.hue, 200)));
            const CRGB kernel = white ? colour : CRGB(80, 50, 16);    // a raw corn grain
            const CRGB puff = white ? CRGB(255, 225, 190) : colour;   // popped
            const bool popped = k.state != kRising;
            if (popped && k.pop > 0)
            {
                // The pop: a puff a little over a pixel across, shrinking to a dot.
                const core::Q8 r = core::q8(0.6) + core::Q8(uint32_t(k.pop) * 160 / kPopMs);
                core::discWu(f, k.x, k.y, r, puff, core::Blend::Max);
                return;
            }
            dot(f, k.x, k.y, popped ? puff : kernel);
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

        Kernel ks_[kMax] = {};
        int16_t speedSeen_ = -1;
        uint16_t scale_ = 256;
        uint16_t drag_ = 100;
        uint8_t n_ = 0;
    };
}

REGISTER_EFFECT(Popcorn, "Попкорн", Particles)
