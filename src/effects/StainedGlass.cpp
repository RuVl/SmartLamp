// Stained glass: a Voronoi mosaic of coloured cells with dark leading. The
// seeds drift and bounce, so borders slide and cells swallow each other.
// "Неон" keeps only the borders, glowing; "Мягкий" melts the cells into soft
// pools of light around their seeds.
// Own implementation (Voronoi / Worley distance).

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Fixed.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMax = 10;

    struct Seed
    {
        int32_t x, y; // Q16 px
        int16_t vx, vy; // direction, Q8 of a unit vector
        uint8_t hue;
    };

    struct StainedGlass final : core::Effect
    {
        PARAM(cells, "Ячейки", 3, kMax, 7);
        PARAM(speed, "Скорость", 1, 100, 35);
        PARAM(seam, "Швы", 1, 100, 50);
        PARAM(mode, "Режим", core::Select{FSTR("Витраж;Неон;Мягкий"), 0});
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t i = 0; i < kMax; ++i)
            {
                Seed& s = seeds_[i];
                s.x = int32_t(random16()) * 15;
                s.y = int32_t(random16()) * 15;
                const uint16_t a = random16();
                s.vx = int16_t(core::q8Cos(a, 256));
                s.vy = int16_t(core::q8Sin(a, 256));
                // Spread the colours evenly round the palette, then shuffle a
                // little: neighbours rarely end up the same colour.
                s.hue = uint8_t(i * 256 / kMax * 3 + random8(16));
            }
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (int16_t(speed) != speedSeen_)
            {
                speedSeen_ = speed;
                pxPerS_ = uint16_t(core::sliderMapF(speedSeen_, 0.3f, 6.0f) * 256.0f); // Q8 px/s
            }
            const uint8_t n = uint8_t(cells);
            move(n, dtMs);

            const core::PaletteRef p = core::palette(uint8_t(palette));
            const uint8_t drift = uint8_t(drift_.advance(dtMs, 12) >> 8);
            const int m = int(mode);
            // Half the width of the leading, Q8 px: 0.15 .. 1.2.
            const core::Q8 half = core::Q8(38 + (int32_t(seam) - 1) * 270 / 99);

            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    // The nearest two seeds, by squared distance in Q4 (the
                    // squares then fit 32 bits with room to spare).
                    uint32_t d1 = UINT32_MAX, d2 = UINT32_MAX;
                    uint8_t o1 = 0, o2 = 0;
                    for (uint8_t i = 0; i < n; ++i)
                    {
                        const int32_t dx = (core::q8(int(x)) - (seeds_[i].x >> 8)) >> 4;
                        const int32_t dy = (core::q8(int(y)) - (seeds_[i].y >> 8)) >> 4;
                        const auto d = uint32_t(dx * dx + dy * dy);
                        if (d < d1)
                        {
                            d2 = d1;
                            o2 = o1;
                            d1 = d;
                            o1 = i;
                        }
                        else if (d < d2)
                        {
                            d2 = d;
                            o2 = i;
                        }
                    }
                    // Distance to the border between the two cells, in Q8 px:
                    // (d2^2 - d1^2) / (2 |s2 - s1|). Exact, so the leading is
                    // equally wide everywhere, not thin between far seeds.
                    const int32_t sx = (seeds_[o2].x - seeds_[o1].x) >> 12;
                    const int32_t sy = (seeds_[o2].y - seeds_[o1].y) >> 12;
                    const uint32_t gap = core::isqrt32(uint32_t(sx * sx + sy * sy)); // Q4
                    const core::Q8 edge = gap == 0 ? 0 : core::Q8(((d2 - d1) << 3) / gap); // Q8 px

                    const CRGB own = p(uint8_t(seeds_[o1].hue + drift));
                    CRGB c;
                    if (m == 1)
                    {
                        // Neon: light only along the borders, fading over a
                        // pixel or two, in the colour of both cells.
                        const core::Q8 t = edge - half;
                        const auto glow = uint8_t(t <= 0 ? 255 : (t >= 320 ? 0 : 255 - (t * t) / 402)); // 320^2 / 255
                        c = blend(own, p(uint8_t(seeds_[o2].hue + drift)), 100);
                        c.nscale8(glow);
                    }
                    else if (m == 2)
                    {
                        // Soft: each cell a pool of light, brightest at its
                        // seed, and the colours melt into each other across
                        // the border instead of meeting at a line.
                        const uint32_t r = core::isqrt32(d1); // Q4 px
                        const auto b = uint8_t(r >= 72 ? 70 : 255 - r * 185 / 72);
                        const auto mix = uint8_t(edge >= 384 ? 0 : 128 - edge / 3); // half at the border, none 1.5 px in
                        c = blend(own, p(uint8_t(seeds_[o2].hue + drift)), mix);
                        c.nscale8(b);
                    }
                    else
                    {
                        // Glass: lead is dark, a soft pixel-wide shoulder,
                        // and the glass a touch brighter towards its middle.
                        const core::Q8 t = edge - half;
                        const auto lead = uint8_t(t <= 0 ? 0 : (t >= 256 ? 255 : t));
                        const uint32_t r = core::isqrt32(d1);
                        const auto body = uint8_t(r >= 80 ? 170 : 255 - r * 85 / 80);
                        c = own;
                        c.nscale8(scale8(lead, body));
                    }
                    f.at(x, y) = c;
                }
        }

    private:
        void move(uint8_t n, uint16_t dtMs)
        {
            // Positions are Q16, so even 0.3 px/s moves a little every frame
            // instead of in visible ticks. A stall moves them a pixel at most.
            const auto dt = int32_t(dtMs > 250 ? 250 : dtMs);
            constexpr int32_t kLo = 0;
            constexpr int32_t kHi = int32_t(15) << 16;
            for (uint8_t i = 0; i < n; ++i)
            {
                Seed& s = seeds_[i];
                s.x += int32_t(s.vx) * pxPerS_ * dt / 1000;
                s.y += int32_t(s.vy) * pxPerS_ * dt / 1000;
                if (s.x < kLo || s.x > kHi)
                {
                    s.vx = int16_t(-s.vx);
                    s.x = s.x < kLo ? kLo : kHi;
                }
                if (s.y < kLo || s.y > kHi)
                {
                    s.vy = int16_t(-s.vy);
                    s.y = s.y < kLo ? kLo : kHi;
                }
            }
        }

        Seed seeds_[kMax] = {};
        core::Phase drift_;
        uint16_t pxPerS_ = 0;
        int16_t speedSeen_ = -1;
    };
}

REGISTER_EFFECT(StainedGlass, "Витраж", Patterns)
