// Boiling: the whole lamp is a churning liquid that wells upwards, hotter and
// brighter at the bottom, and bubbles rise through it, swelling as they go,
// and burst at the surface in a small ring.
//
// The liquid is a 3D noise rising through the matrix, coloured from a palette
// that slowly breathes, like the GyverLamp «Кипение» (SottNick, after ldirko's
// "Land"). The bubbles are particles drawn on top. Own code.
//
// The lamp is a cylinder: the noise is sampled on a ring (core::CylNoise) and
// the bubbles wobble round the lamp through the joint.
//
// Noise is the expensive part (a 3D inoise8 is ~1000 cycles), so it is taken
// on every second row only and the rows between are the average of their
// neighbours: the field is smooth at this scale and the eye cannot tell. And
// each frame refreshes only half of those sample rows, alternately: the
// liquid moves a quarter of a pixel a frame at most.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kW = MATRIX_WIDTH;
    constexpr uint8_t kH = MATRIX_HEIGHT;
    constexpr uint8_t kGridRows = kH / 2 + 1; // rows 0, 2, ... kH
    constexpr uint8_t kMaxBubbles = 10;

    struct Boiling final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(scale, "Масштаб", 1, 100, 45);
        PARAM(bubbles, "Пузыри", 0, 100, 50);
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 11}); // «Глубина»: boiling water

        void begin(core::Frame& f) override
        {
            f.clear();
            field_ = 2; // the first frame samples every row
            for (Bubble& b : bubbles_) b.state = 0;
            cu_ = uint32_t(random16()) << 8;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (dtMs > 50) dtMs = 50; // a stall must not jump the noise by a cell
            configure();

            rise_ += risePerMs_ * dtMs;
            // The pattern also changes in place: the ring's centre drifts
            // through the noise plane on a slowly turning heading.
            const uint16_t heading = turn_.advance(dtMs, 40);
            const int32_t z = int32_t(risePerMs_ / 2) * dtMs;
            cu_ += uint32_t((z * core::icos16(heading)) >> 15);
            cv_ += uint32_t((z * core::isin16(heading)) >> 15);
            // The colours breathe a little along the palette (+-16 over
            // ~40 s): enough to keep the liquid alive, not enough to walk
            // lava into its white or water into the next colour.
            const auto shift = uint8_t(core::osc8(slide_.advance(dtMs, 25), 0, 32));

            liquid(f, shift);
            bubble(f, dtMs, shift);
        }

    private:
        void configure()
        {
            const int16_t s = speed;
            const int16_t k = scale;
            if (s == speedSeen_ && k == scaleSeen_) return;
            speedSeen_ = s;
            scaleSeen_ = k;
            step_ = uint8_t(core::expMap(k, 1, 100, 90, 28)); // bigger = larger cells
            field_ = 2; // a new scale: resample every row at once
            ring_.setup(step_);
            const float pxPerS = core::sliderMapF(s, 1.0f, 14.0f);
            climbQ8_ = uint16_t(pxPerS * 1.3f * 256.0f); // Q8 px a second
            // Noise units x256 per ms; the noise is stretched 1.5x upwards.
            risePerMs_ = uint32_t(pxPerS * float(step_) * (2.0f / 3.0f) * 256.0f / 1000.0f + 0.5f);
        }

        void liquid(core::Frame& f, uint8_t shift)
        {
            const core::PaletteRef pal = core::palette(uint8_t(palette));
            const auto rise = uint16_t(rise_ >> 8);
            const auto cu = uint16_t(cu_ >> 8);
            const auto cv = uint16_t(cv_ >> 8);
            const auto stepY = uint16_t(step_ * 2 / 3);

            uint8_t (&grid)[kGridRows][kW] = grid_;
            const uint8_t field = field_;
            field_ = field_ == 0 ? 1 : 0;
            for (uint8_t g = 0; g < kGridRows; ++g)
            {
                if (field != 2 && (g & 1) != field) continue;
                const auto ny = uint16_t(uint16_t(g * 2) * stepY - rise);
                for (uint8_t x = 0; x < kW; ++x)
                {
                    // inoise8 hugs the middle; stretch it so the liquid has
                    // dark troughs and bright welling crests.
                    int16_t n = int16_t(inoise8(uint16_t(ring_.u(x) + cu), uint16_t(ring_.v(x) + cv), ny));
                    n = int16_t((n - 128) * 2 + 128);
                    grid[g][x] = uint8_t(n < 0 ? 0 : (n > 255 ? 255 : n));
                }
            }
            for (uint8_t y = 0; y < kH; ++y)
            {
                const uint8_t* lo = grid[y >> 1];
                const uint8_t* hi = grid[(y >> 1) + 1];
                const bool odd = (y & 1) != 0;
                // Hotter towards the bottom: the bottom rows sit further up
                // the palette and are brighter.
                const auto warm = uint8_t((kH - 1 - y) * 3);
                for (uint8_t x = 0; x < kW; ++x)
                {
                    const uint8_t n = odd ? uint8_t((uint16_t(lo[x]) + hi[x]) >> 1) : lo[x];
                    const auto idx = uint8_t(shift + scale8(n, 140) + warm);
                    const auto bri = uint8_t(40 + scale8(n, 170) + warm); // tops out at 255
                    f.at(x, y) = pal(idx, bri);
                }
            }
        }

        void bubble(core::Frame& f, uint16_t dtMs, uint8_t shift)
        {
            const core::PaletteRef pal = core::palette(uint8_t(palette));
            const uint8_t want = uint8_t((uint16_t(uint8_t(bubbles)) * kMaxBubbles + 99) / 100);
            constexpr core::Q8 kTop = core::q8(kH - 1);
            for (uint8_t i = 0; i < kMaxBubbles; ++i)
            {
                Bubble& b = bubbles_[i];
                if (b.state == 0)
                {
                    // Only the first `want` slots are used, and each waits a
                    // random while, so bubbles come up one by one.
                    if (i >= want || random8() > uint8_t(dtMs / 3)) continue;
                    b.x = core::Q8(random16(uint16_t(kW) * 256));
                    b.y = core::q8(-0.5);
                    b.r = core::q8(0.35);
                    b.vy = uint8_t(random8(140, 255));
                    b.wob = random8();
                    b.state = 1;
                    continue;
                }
                if (b.state == 1)
                {
                    // Rising, a little faster than the liquid, and faster as
                    // it grows; it wobbles round the lamp along a slow noise.
                    const auto climb = int32_t((uint32_t(climbQ8_) * b.vy) >> 8);
                    b.y = core::Q8(b.y + (climb * (256 + b.r) * dtMs) / 256000);
                    const int16_t w = int16_t(inoise8(uint16_t(b.wob * 64), uint16_t(b.y * 2))) - 128;
                    b.x = core::wrapQ8(b.x + ((w * int16_t(dtMs)) >> 6));
                    // Swells with the height it has climbed (less pressure
                    // above it), from 0.35 px at the bottom to ~1.1 at the top.
                    b.r = core::Q8(core::q8(0.35) + (b.y > 0 ? b.y / 20 : 0));
                    if (b.y >= kTop - b.r / 2)
                    {
                        b.state = 2; // burst
                        b.pop = 0;
                    }
                    CRGB c = pal(uint8_t(shift + 200), 255);
                    c = blend(c, CRGB::White, 110);
                    core::discWu(f, b.x, b.y, b.r, c, core::Blend::Max);
                    continue;
                }
                // Burst: a ring that widens and fades in ~0.2 s.
                b.pop = uint8_t(b.pop + dtMs > 255 ? 255 : b.pop + dtMs);
                if (b.pop >= 200)
                {
                    b.state = 0;
                    continue;
                }
                CRGB c = blend(pal(uint8_t(shift + 200), 255), CRGB::White, 140);
                c.nscale8(uint8_t(255 - b.pop));
                core::circleWu(f, b.x, b.y, core::Q8(b.r + b.pop * 3), c, core::Blend::Max);
            }
        }

        struct Bubble
        {
            core::Q8 x, y, r;
            uint8_t vy;    // share of the rise speed, 255 = 1x
            uint8_t wob;   // own sideways noise track
            uint8_t state; // 0 free, 1 rising, 2 bursting
            uint8_t pop;   // ms into the burst
        };

        core::CylNoise ring_;
        Bubble bubbles_[kMaxBubbles] = {};
        core::Phase turn_;
        core::Phase slide_;
        uint16_t climbQ8_ = 1300; // bubble rise, Q8 px a second
        uint32_t rise_ = 0;
        uint32_t risePerMs_ = 0;
        uint32_t cu_ = 0;
        uint32_t cv_ = 0;
        int16_t speedSeen_ = -1;
        int16_t scaleSeen_ = -1;
        uint8_t grid_[kGridRows][kW] = {}; // noise samples on rows 0, 2, ... kH
        uint8_t field_ = 2;                // sample rows refreshed next: even, odd, or 2 = all
        uint8_t step_ = 50;
    };
}

REGISTER_EFFECT(Boiling, "Кипение", Water)
