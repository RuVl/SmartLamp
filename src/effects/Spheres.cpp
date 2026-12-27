// Spheres: soft coloured balls drift about the lamp, slowly swelling and
// shrinking as they go; a ball that has shrunk to a dot comes back in a new
// colour. They leave a soft glow behind and blend where they meet.
// «Бульбулятор»: glowing circles well up at random places, swell, shrink
// away and well up somewhere else in another colour, like bubbles boiling
// up through a pot.
//
// Ideas: SottNick's «Шары» (stepko and kostyamat) and FireLamp's
// «Бульбулятор» (kostyamat, after Elliott Kember's Soulmate "Circles").
// Own implementation, integer, on the effect's clock.
//
// The lamp is a tube: a ball drifts round it through the joint and is only
// turned back by the top and the bottom; a circle that wells up near the
// joint spreads across it (every x distance goes the short way round).

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMax = 12;

    inline int32_t over(int32_t rate, uint32_t dtQ8)
    {
        return int32_t((int64_t(rate) * dtQ8 * 1049 + (int64_t(1) << 27)) >> 28);
    }

    struct Ball
    {
        int16_t x, y;    // Q8.8 px, the centre
        int16_t vx, vy;  // Q8.8 px/s
        int16_t r;       // Q8.8 px
        uint16_t phase;  // «Бульбулятор»: where in its swell it is
        uint8_t hue;
        uint8_t pace;    // its own speed, 128..255 of the slider's
        bool swelling;
    };

    struct Spheres final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 35);
        PARAM(count, "Количество", 1, kMax, 6);
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});
        PARAM(mode, "Режим", core::Select{FSTR("Шары;Бульбулятор"), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            w_ = f.width();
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
                scale_ = uint16_t(core::sliderMapF(speedSeen_, 0.3f, 4.0f) * 256.0f);
            }
            const uint16_t dt = dtMs > 50 ? 50 : dtMs;
            const uint32_t sim = uint32_t(dt) * scale_;
            const core::PaletteRef pal = core::palette(uint8_t(palette));
            if (uint8_t(mode) == 1) bubbles(f, sim, pal);
            else spheres(f, dtMs, sim, pal);
        }

    private:
        // Largest radius: a single ball may fill a quarter of the lamp's
        // height, many share the room (the original's H/4 / (2 - 1/n)).
        int16_t rMax() const { return int16_t(128 + (h_ * 64 * n_) / (2 * n_ - 1)); }

        void grow()
        {
            const uint8_t want = uint8_t(count);
            n_ = want;
            for (uint8_t i = 0; i < want; ++i)
            {
                Ball& b = balls_[i];
                if (b.pace != 0) continue; // already in the lamp: keep it where it is
                b.x = int16_t(random16(uint16_t(w_ * 256)));
                b.y = int16_t(256 + random16(uint16_t((h_ - 2) * 256)));
                kick(b.vx);
                kick(b.vy);
                b.r = int16_t(128 + random16(uint16_t(rMax() - 127)));
                b.swelling = random8(2) != 0;
                b.hue = random8();
                b.pace = uint8_t(128 + random8(128));
                b.phase = random16();
            }
        }

        // A random drift speed, 1.5..3.5 px/s of simulated time, either way.
        static void kick(int16_t& v)
        {
            const auto s = int16_t(384 + random16(512));
            v = random8(2) != 0 ? s : int16_t(-s);
        }

        // «Шары»: discs drifting, swelling and shrinking, in a glow of what
        // they leave behind.
        void spheres(core::Frame& f, uint16_t dtMs, uint32_t sim, const core::PaletteRef& pal)
        {
            // The original blurred the whole frame every frame for its glow;
            // that alone is half the budget here. The balls drift slowly, so
            // a fade behind soft-edged discs looks the same: a short glowing
            // wake, colours blending where two overlap.
            f.fade(core::dtFade(dtMs, 12));

            const int16_t top = rMax();
            const int16_t hi = int16_t((h_ - 1) * 256);
            for (uint8_t i = 0; i < n_; ++i)
            {
                Ball& b = balls_[i];
                const uint32_t own = (sim * b.pace) >> 8;
                // The radius breathes with the ball's speed, as in the original.
                const int32_t dr = over(160, own);
                if (b.swelling)
                {
                    b.r = int16_t(b.r + dr);
                    if (b.r >= top) b.swelling = false;
                }
                else
                {
                    b.r = int16_t(b.r - dr);
                    if (b.r < 192)
                    {
                        b.swelling = true;
                        b.hue = random8(); // shrunk to a dot: back in a new colour
                    }
                }
                b.x = int16_t(core::wrapQ8(b.x + over(b.vx, own)));
                b.y = int16_t(b.y + over(b.vy, own));
                // Only the top and the bottom turn a ball back.
                if (b.y < 0)
                {
                    b.y = int16_t(-b.y);
                    kick(b.vy);
                    if (b.vy < 0) b.vy = int16_t(-b.vy);
                }
                else if (b.y > hi)
                {
                    b.y = int16_t(2 * hi - b.y);
                    kick(b.vy);
                    if (b.vy > 0) b.vy = int16_t(-b.vy);
                }
                const CRGB c = pal(uint8_t(24 + scale8(b.hue, 220)));
                soft(f, b, c);
            }
        }

        // A ball with a glowing rim: bright in the middle, fading out to a
        // pixel past its radius - the halo the original got
        // from blurring the whole frame, for a fraction of its cost. Brightness
        // is 1 - d^2/R^2 eased, so no square root per pixel.
        void soft(core::Frame& f, const Ball& b, CRGB c) const
        {
            const int32_t R = b.r + 256;                    // Q8.8 outer radius
            const auto R2 = uint32_t(R * R) >> 8;           // Q8.8 of px^2
            const uint32_t inv = (uint32_t(1) << 24) / (R2 == 0 ? 1 : R2);
            const int32_t reach = (R >> 8) + 1;
            const int32_t cx = b.x >> 8;
            const int32_t cy = b.y >> 8;
            for (int32_t j = -reach; j <= reach; ++j)
            {
                const int32_t y = cy + j;
                if (y < 0 || y >= h_) continue;
                const int32_t dy = (y << 8) - b.y;
                for (int32_t i = -reach; i <= reach; ++i)
                {
                    const int32_t dx = core::dxWrapQ8(((cx + i) << 8) - b.x);
                    const auto d2 = uint32_t(dx * dx + dy * dy) >> 8;
                    if (d2 >= R2) continue;
                    const uint32_t t = 256 - ((d2 * inv) >> 16);     // 0..256 from rim to centre
                    // Ease so the body is solid and only the rim is soft.
                    const uint32_t e = t * (512 - t) >> 8;          // 1 - (1 - t)^2
                    core::plot(f, core::wrapX(cx + i), y, c, core::Blend::Max, uint16_t(e));
                }
            }
        }

        // «Бульбулятор»: each circle swells from nothing to five pixels across
        // and back, a cone of light brightest in its middle; when it is gone
        // it wells up somewhere else in another colour.
        void bubbles(core::Frame& f, uint32_t sim, const core::PaletteRef& pal)
        {
            f.clear();
            for (uint8_t i = 0; i < n_; ++i)
            {
                Ball& b = balls_[i];
                const uint16_t before = b.phase;
                // ~0.5 swells a second at time scale 1.
                b.phase = uint16_t(b.phase + over(int32_t(170) * b.pace, sim));
                if (b.phase < before)
                {
                    b.x = int16_t(random8(w_) << 8);
                    b.y = int16_t(random8(h_) << 8);
                    b.hue = random8();
                }
                // Triangle 0 -> 5 px -> 0 over one phase.
                const int32_t r = (int32_t(core::tri8(b.phase)) * 5 * 256) / 255;
                if (r < 16) continue;
                cone(f, b, r, pal(uint8_t(24 + scale8(b.hue, 220))));
            }
        }

        // Brightness 1 - d/r inside radius r, added to what is there.
        void cone(core::Frame& f, const Ball& b, int32_t r, CRGB c) const
        {
            const int32_t cx = b.x >> 8;
            const int32_t cy = b.y >> 8;
            const int32_t reach = (r >> 8) + 1;
            // 2^16 / r once, so the per-pixel fall-off is a multiply.
            const uint32_t inv = (uint32_t(1) << 24) / uint32_t(r);
            for (int32_t dy = -reach; dy <= reach; ++dy)
            {
                const int32_t y = cy + dy;
                if (y < 0 || y >= h_) continue;
                for (int32_t dx = -reach; dx <= reach; ++dx)
                {
                    const uint32_t d = core::isqrt32(uint32_t(dx * dx + dy * dy) << 16); // Q8.8
                    if (d >= uint32_t(r)) continue;
                    const auto fall = uint8_t(255 - ((d * inv) >> 16));
                    CRGB p = c;
                    p.nscale8(fall);
                    core::plot(f, core::wrapX(cx + dx), y, p, core::Blend::Add);
                }
            }
        }

        Ball balls_[kMax] = {};
        int16_t speedSeen_ = -1;
        uint16_t scale_ = 256;
        uint8_t n_ = 0;
        uint8_t w_ = 16;
        uint8_t h_ = 16;
    };
}

REGISTER_EFFECT(Spheres, "Шары", Light)
