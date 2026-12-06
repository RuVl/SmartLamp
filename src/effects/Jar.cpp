// Liquid in a jar: the lower part of the lamp is liquid with a foamy surface
// and rising bubbles. The lamp rocks gently like a ship's cabin and the
// liquid sloshes - or tilt it yourself with the joystick. A rubber duck rides
// the waves.
#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/Fixed.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kCols = MATRIX_WIDTH;
    constexpr uint8_t kBubbles = 5;

    struct Bubble
    {
        float x;
        float y;     // rows; below 0 it is still waiting to appear
        float speed; // rows a second
    };

    struct Jar final : core::Effect
    {
        PARAM(color, "Жидкость", core::Color{0x1060FF});
        PARAM(level, "Уровень", 3, 13, 7);
        PARAM(rock, "Качка", 0, 100, 40);
        PARAM(visc, "Вязкость", 1, 100, 30);
        PARAM(duck, "Уточка", core::Switch{true});
        PARAM(tilt, "Наклон", core::Joystick{core::Joystick::Hold});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t i = 0; i < kCols; ++i)
            {
                h_[i] = float(int(level));
                v_[i] = 0.0f;
            }
            for (Bubble& b : bubbles_) respawn(b);
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const float dt = float(dtMs) * 0.001f;
            steer(dtMs, dt);
            float left = dt > 0.25f ? 0.25f : dt; // a stall is not a kick
            while (left > 0.0f)
            {
                const float h = left > 0.008f ? 0.008f : left;
                slosh(h);
                left -= h;
            }
            ripple(dtMs);
            if (duck.on()) paddle(dt);
            for (Bubble& b : bubbles_) rise(b, dt);
            draw(f);
        }

    private:
        // The slope the surface wants, in rows per column: the joystick if it
        // is off centre, else a slow irregular roll.
        void steer(uint16_t dtMs, float dt)
        {
            const int8_t jx = tilt.x();
            float target;
            if (jx > 10 || jx < -10) target = float(jx) * 0.006f;
            else
            {
                const uint16_t a = roll_.advance(dtMs, 260);
                const uint16_t b = swell_.advance(dtMs, 67);
                const float amp = float(int(rock)) * 0.008f; // up to 0.8 rows a column
                target = amp * (0.8f * float(core::sinFull(a)) + 0.3f * float(core::sinFull(b))) / 32767.0f;
            }
            // The lamp does not snap to a new angle.
            const float k = dt * 3.0f;
            slope_ += (target - slope_) * (k > 1.0f ? 1.0f : k);
        }

        // Columns pulled towards the tilted surface and towards their
        // neighbours: the first makes the whole body slosh, the second makes
        // waves run along it.
        void slosh(float dt)
        {
            const float lvl = float(int(level));
            // Water sloshes on for seconds; honey creeps after the tilt and
            // never overshoots (damping well past critical, ~7.5).
            const float damp = core::sliderMapF(visc, 0.5f, 30.0f);
            float acc[kCols];
            for (uint8_t i = 0; i < kCols; ++i)
            {
                const float l = h_[i == 0 ? 0 : i - 1];
                const float r = h_[i == kCols - 1 ? kCols - 1 : i + 1];
                const float target = lvl + slope_ * (float(i) - 7.5f);
                acc[i] = 70.0f * (l + r - 2.0f * h_[i]) + 14.0f * (target - h_[i]) - damp * v_[i];
            }
            float sum = 0.0f;
            for (uint8_t i = 0; i < kCols; ++i)
            {
                v_[i] += acc[i] * dt;
                h_[i] += v_[i] * dt;
                sum += h_[i];
            }
            // Liquid is not created or lost: keep the mean at the level.
            const float fix = lvl - sum / kCols;
            for (float& h : h_)
            {
                h += fix;
                h = h < 0.3f ? 0.3f : (h > 15.7f ? 15.7f : h);
            }
        }

        // Now and then a small push somewhere along the surface, so even a
        // still jar is not a flat line. Thin liquid ripples more.
        void ripple(uint16_t dtMs)
        {
            rippleMs_ = uint16_t(rippleMs_ + dtMs);
            if (rippleMs_ < 400) return;
            rippleMs_ = uint16_t(random8(200));
            const float k = 2.0f / (1.0f + float(int(visc)) * 0.1f);
            v_[random8(kCols)] += (random8() & 1 ? k : -k);
        }

        [[nodiscard]] float surface(float x) const
        {
            if (x <= 0.0f) return h_[0];
            if (x >= kCols - 1) return h_[kCols - 1];
            const auto i = uint8_t(x);
            const float t = x - float(i);
            return h_[i] + (h_[i + 1] - h_[i]) * t;
        }

        // The duck slides down the local slope of the surface.
        void paddle(float dt)
        {
            const float s = surface(duckX_ + 0.5f) - surface(duckX_ - 0.5f);
            duckV_ += (-s * 9.0f - duckV_ * 1.5f) * dt;
            duckX_ += duckV_ * dt;
            if (duckX_ < 1.5f) { duckX_ = 1.5f; duckV_ = -duckV_ * 0.3f; }
            if (duckX_ > 13.5f) { duckX_ = 13.5f; duckV_ = -duckV_ * 0.3f; }
            // Face the way it drifts, with some hysteresis so it does not
            // flicker round at rest.
            if (duckV_ > 0.15f) facing_ = 1;
            if (duckV_ < -0.15f) facing_ = -1;
        }

        void respawn(Bubble& b)
        {
            b.x = 1.0f + float(random8(130)) * 0.1f;
            b.y = -float(random8(40)) * 0.1f; // a random wait before it appears
            b.speed = 1.5f + float(random8(20)) * 0.1f;
        }

        void rise(Bubble& b, float dt)
        {
            b.y += b.speed * dt;
            b.x += (float(random8(3)) - 1.0f) * 0.6f * dt;
            if (b.y > surface(b.x) - 0.6f) respawn(b);
        }

        void draw(core::Frame& f)
        {
            const CRGB base = color.rgb();
            CRGB air = base;
            air.nscale8_video(10); // the empty glass catches a little of the light
            for (uint8_t x = 0; x < kCols; ++x)
            {
                const float s = h_[x];
                const auto top = uint8_t(s);
                const auto cover = uint8_t((s - float(top)) * 255.0f);
                // Agitation whitens the surface: foam on a moving wave.
                const float speed = v_[x] < 0 ? -v_[x] : v_[x];
                const auto foam = uint8_t(70 + (speed > 4.0f ? 120 : int(speed * 30.0f)));
                for (uint8_t y = 0; y < f.height(); ++y)
                {
                    CRGB c;
                    if (y < top)
                    {
                        // Deeper is darker: light comes in through the surface.
                        const float depth = s - float(y) - 0.5f;
                        const auto k = uint8_t(depth > 10.0f ? 75 : 255 - int(depth * 18.0f));
                        c = base;
                        c.nscale8_video(k);
                        if (y + 1 == top && cover < 128) c = blend(c, CRGB(255, 250, 235), scale8(foam, 200));
                    }
                    else if (y == top)
                    {
                        // The partly filled top pixel is the foam line.
                        const CRGB foamC = blend(base, CRGB(255, 250, 235), foam);
                        c = blend(air, foamC, cover);
                    }
                    else c = air;
                    f.at(x, y) = c;
                }
            }
            for (const Bubble& b : bubbles_)
            {
                if (b.y < 0.0f) continue;
                core::pointWu(f, core::Q8(b.x * 256.0f), core::Q8(b.y * 256.0f), CRGB(120, 130, 140), core::Blend::Add);
            }
            if (duck.on()) drawDuck(f);
        }

        void drawDuck(core::Frame& f) const
        {
            const auto x = core::Q8(duckX_ * 256.0f);
            // Whole rows up and down, subpixel sideways: split across two
            // rows a five-pixel duck smears into a brown blur.
            const core::Q8 y = core::q8(int(surface(duckX_) - 0.35f + 0.5f));
            const CRGB yellow(255, 200, 0);
            const CRGB beak(255, 70, 0);
            const core::Q8 one = core::kQ8One;
            const core::Q8 dir = facing_ * one;
            // Body: three pixels on the water; head above the front; beak in front of the head.
            core::pointWu(f, x - one, y, yellow, core::Blend::Over);
            core::pointWu(f, x, y, yellow, core::Blend::Over);
            core::pointWu(f, x + one, y, yellow, core::Blend::Over);
            core::pointWu(f, x + dir, y + one, yellow, core::Blend::Over);
            core::pointWu(f, x + 2 * dir, y + one, beak, core::Blend::Over);
        }

        float h_[kCols] = {};
        float v_[kCols] = {};
        Bubble bubbles_[kBubbles] = {};
        core::Phase roll_;
        core::Phase swell_;
        float slope_ = 0.0f;
        float duckX_ = 7.5f;
        float duckV_ = 0.0f;
        uint16_t rippleMs_ = 0;
        int8_t facing_ = 1;
    };
}

REGISTER_EFFECT(Jar, "Жидкость в банке", Simulation)
