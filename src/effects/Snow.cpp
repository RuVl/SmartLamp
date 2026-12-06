// Snowfall: calm flakes drifting down, swaying a little, near ones bigger,
// brighter and faster than far ones. Optionally they pile up in drifts that
// slowly settle and melt. Метель is the windy one; this one stays vertical.
//
// Flakes are particles at subpixel positions drawn with Wu dots, so a slow
// flake glides instead of hopping a whole LED at a time.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kFlakes = 40;

    struct Snow final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 50);
        PARAM(density, "Плотность", 1, 100, 30);
        // Each flake gets a brightness from this band, in percent: a narrow
        // band is an even fall, a wide one has depth.
        PARAM(glow, "Яркость хлопьев", core::Range{10, 100, 80, 100});
        PARAM(drifts, "Сугробы", core::Switch{false});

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
                // Fall of the nearest flake, px/s: 0.5 at 1 (a slow hover),
                // 12 at 100 (a matrix in 1.3 s). Far flakes fall at half that.
                fall_ = uint16_t(core::sliderMapF(sp, 0.5f, 12.0f) * 256.0f + 0.5f); // Q8 px/s
            }
            const bool pile = drifts.on();
            if (pile && !piled_) settle(f);
            piled_ = pile;

            const uint8_t active = uint8_t(2 + ((int(density) - 1) * (kFlakes - 2)) / 99);
            const uint8_t lo = uint8_t(glow.lo() * 255 / 100);
            const uint8_t hi = uint8_t(glow.hi() * 255 / 100);

            f.clear();
            if (pile) drawDrifts(f, dtMs);

            for (uint8_t i = 0; i < active; ++i)
            {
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
                const uint8_t bri = uint8_t(lo + (((hi - lo) * k.depth) >> 8));
                splat(f, x, k.y, CRGB(0xE0, 0xF0, 0xFF).nscale8_video(bri), uint16_t(320 + k.depth));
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
            k.sway = random8(12, 40); // a sway every 1.6..5.5 s
            k.fall = 0;
        }

        // Ground drifts, in quarter pixels: start as low hills so the switch
        // shows something at once, then grow from landed flakes.
        void settle(core::Frame& f)
        {
            const uint8_t seed = random8();
            for (uint8_t x = 0; x < f.width() && x < MATRIX_WIDTH; ++x)
                height_[x] = uint8_t(2 + (sin8(uint8_t(seed + x * 23)) >> 5) + (sin8(uint8_t(seed * 3 + x * 61)) >> 6));
            meltMs_ = 0;
        }

        // A Wu dot with its four shares boosted by gain/256 (capped at the full
        // colour): a plain Wu dot between pixels is four grey quarters, a
        // flake should stay a bright speck. Near flakes get more, so they
        // read bigger.
        static void splat(core::Frame& f, core::Q8 x, core::Q8 y, CRGB c, uint16_t gain)
        {
            const int32_t px = core::q8Floor(x);
            const int32_t py = core::q8Floor(y);
            const uint16_t fx = core::q8Frac(x);
            const uint16_t fy = core::q8Frac(y);
            const uint16_t wx[2] = {uint16_t(256 - fx), fx};
            const uint16_t wy[2] = {uint16_t(256 - fy), fy};
            for (uint8_t j = 0; j < 2; ++j)
                for (uint8_t i = 0; i < 2; ++i)
                {
                    const uint32_t w = (((uint32_t(wx[i]) * wy[j]) >> 8) * gain) >> 8;
                    if (w) core::plot(f, px + i, py + j, c, core::Blend::Max, uint16_t(w > 256 ? 256 : w));
                }
        }

        static uint8_t column(int16_t x)
        {
            const int16_t c = int16_t(x >> 8);
            return uint8_t(c < 0 ? 0 : (c >= MATRIX_WIDTH ? MATRIX_WIDTH - 1 : c));
        }

        void land(uint8_t x)
        {
            if (height_[x] < kMaxDrift) ++height_[x];
            // A column taller than a neighbour by over a pixel slides onto it.
            const uint8_t l = uint8_t(x == 0 ? MATRIX_WIDTH - 1 : x - 1);
            const uint8_t r = uint8_t(x + 1 == MATRIX_WIDTH ? 0 : x + 1);
            const uint8_t lower = height_[l] < height_[r] ? l : r;
            if (height_[x] > height_[lower] + 4)
            {
                --height_[x];
                ++height_[lower];
            }
        }

        void drawDrifts(core::Frame& f, uint16_t dtMs)
        {
            // Melting: one quarter pixel off every column every ~6 s, so the
            // drifts settle at a height set by how hard it snows.
            meltMs_ = uint16_t(meltMs_ + dtMs);
            const bool melt = meltMs_ >= 6000;
            if (melt) meltMs_ = 0;
            const CRGB snow(0x50, 0x58, 0x68);
            for (uint8_t x = 0; x < f.width() && x < MATRIX_WIDTH; ++x)
            {
                if (melt && height_[x] > 1) --height_[x];
                const uint8_t h = height_[x];
                for (uint8_t y = 0; y < (h >> 2); ++y) f.at(x, y) = snow;
                if (h & 3) f.at(x, uint8_t(h >> 2)) = CRGB(snow).nscale8_video(uint8_t((h & 3) * 64));
            }
        }

        static constexpr uint8_t kMaxDrift = 20; // 5 px

        Flake flakes_[kFlakes] = {};
        uint8_t height_[MATRIX_WIDTH] = {};
        uint16_t fall_ = 0;
        uint16_t meltMs_ = 0;
        int16_t speedSeen_ = -1;
        bool piled_ = false;
    };
}

REGISTER_EFFECT(Snow, "Снегопад", Nature)
