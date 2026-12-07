// Stars: star outlines bloom one after another from a slowly wandering
// centre, each growing, turning and fading as it goes, like ripples shaped
// as stars. Each has its own colour and turns its own way.
//
// A star is drawn as Wu lines from each inner corner to each tip. The
// centre drifts round the lamp and gently up and down; a star stops growing
// before it is wide enough to meet itself round the back of the tube, and
// fades out on the way, so it never wraps onto its own other side.
//
// Idea: SottNick and Stepko's «Звёзды» (FieryLedLamp, FireLamp). Own
// implementation.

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
    constexpr uint8_t kMaxStars = 8;
    // The largest tip radius: under half the lamp's circumference, so a star
    // never reaches round to its own other side.
    constexpr core::Q8 kMaxRadius = core::q8(7.5);

    struct Star
    {
        uint16_t age;  // 0..65535 over the star's life
        uint16_t turn; // rotation
        int8_t spin;   // which way and how fast it turns
        uint8_t colour;
    };

    struct Stars final : core::Effect
    {
        PARAM(count, "Количество", 1, kMaxStars, 2);
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(rays, "Лучей", 3, 6, 5); // a star is at most 15 px across: 7 and 8 rays looked like 6
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t i = 0; i < kMaxStars; ++i) launch(stars_[i], uint16_t(i * (65536 / kMaxStars)));
            cx_ = core::q8(7.5);
            countSeen_ = 0;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const uint8_t n = uint8_t(count) < kMaxStars ? uint8_t(count) : kMaxStars;
            if (n != countSeen_)
            {
                // Spread the ages evenly again, so the stars keep their rhythm.
                countSeen_ = n;
                const uint32_t gap = 65536u / n;
                for (uint8_t i = 0; i < n; ++i) stars_[i].age = uint16_t(i * gap);
            }
            if (speed != speedSeen_)
            {
                speedSeen_ = speed;
                // A star's life: ~7 s at 1, ~2.4 s at 40, 0.8 s at 100.
                const float lifeMs = core::sliderMapF(speedSeen_, 7000.0f, 800.0f);
                ageRate_ = uint32_t(65536.0f * 256.0f / lifeMs); // Q8 age units a ms
                drift_ = int32_t(core::sliderMapF(speedSeen_, 0.25f, 2.5f) * 256.0f); // Q8 px a second
            }
            const uint16_t dt = dtMs > 100 ? 100 : dtMs;

            f.fade(core::dtFade(dtMs, 150));
            blurMs_ = uint16_t(blurMs_ + dt);
            if (blurMs_ >= 33)
            {
                blurMs_ = 0;
                core::blur2d(f, 10); // the original's soft glow round the lines
            }

            // The centre: round the lamp at a slow pace, up and down on a
            // slower sine between the third and two thirds of the height.
            cx_ = core::wrapQ8(cx_ + drift_ * dt / 1000);
            const uint16_t bob = bob_.advance(dt, 70);
            const core::Q8 cy = core::oscQ8(bob, int32_t(f.height()) * 256 / 3, int32_t(f.height()) * 512 / 3);

            const core::PaletteRef p = core::palette(uint8_t(palette));
            const uint8_t k = uint8_t(rays);
            const auto step = uint16_t(65536u / (k < 3 ? 3 : k)); // angle between tips
            ageCarry_ += ageRate_ * dt;
            const auto grow = uint16_t(ageCarry_ >> 8);
            ageCarry_ &= 0xFF;
            for (uint8_t i = 0; i < n; ++i)
            {
                Star& s = stars_[i];
                const uint32_t aged = uint32_t(s.age) + grow;
                if (aged > 0xFFFF)
                {
                    launch(s, uint16_t(aged));
                    continue;
                }
                s.age = uint16_t(aged);
                s.turn = uint16_t(s.turn + ((int32_t(s.spin) * dt * drift_) >> 9)); // ~0.3 turns a second at 40

                const core::Q8 r = core::Q8((int64_t(kMaxRadius) * s.age) >> 16);
                // In fast, held, out slowly: full from a sixth of the life to
                // a third, gone at its end. Fading straight from the peak
                // left the star at full brightness for a single moment.
                constexpr uint16_t kUp = 10923;   // 1/6
                constexpr uint16_t kHold = 21845; // 1/3
                const uint16_t a = s.age;
                uint8_t bri = 255;
                if (a < kUp)
                    bri = uint8_t(uint32_t(a) * 255 / kUp);
                else if (a > kHold)
                    bri = uint8_t(255 - uint32_t(a - kHold) * 255 / (65535 - kHold));
                if (r < 64 || bri < 4) continue;
                draw(f, cx_, cy, r, s.turn, step, k, p(s.colour, bri));
            }
        }

    private:
        static void launch(Star& s, uint16_t age)
        {
            s.age = age;
            s.turn = random16();
            s.spin = int8_t(random8(2) ? random8(24, 64) : -int8_t(random8(24, 64)));
            s.colour = random8();
        }

        // Tips at radius r, inner corners at 2/5 r halfway between them.
        static void draw(const core::Frame& f, core::Q8 cx, core::Q8 cy, core::Q8 r, uint16_t turn, uint16_t step,
                         uint8_t k, CRGB c)
        {
            const core::Q8 ri = r * 2 / 5; // spikier than the original 1/2: at 16 LEDs a fat star reads as a blob
            const auto half = uint16_t(step / 2);
            for (uint8_t i = 0; i < k; ++i)
            {
                const auto a = uint16_t(turn + i * step);
                const core::Q8 tx = cx + core::q8Cos(a, r), ty = cy + core::q8Sin(a, r);
                const auto b = uint16_t(a + half);
                const core::Q8 ix = cx + core::q8Cos(b, ri), iy = cy + core::q8Sin(b, ri);
                const auto d = uint16_t(a - half);
                const core::Q8 jx = cx + core::q8Cos(d, ri), jy = cy + core::q8Sin(d, ri);
                core::lineWu(f, jx, jy, tx, ty, c, core::Blend::Max);
                core::lineWu(f, tx, ty, ix, iy, c, core::Blend::Max);
            }
        }

        Star stars_[kMaxStars] = {};
        core::Phase bob_;
        core::Q8 cx_ = 0;
        uint32_t ageRate_ = 1;
        uint32_t ageCarry_ = 0;
        int32_t drift_ = 0;
        uint16_t blurMs_ = 0;
        int16_t speedSeen_ = -1;
        uint8_t countSeen_ = 0;
    };
}

REGISTER_EFFECT(Stars, "Звёзды", Space)
