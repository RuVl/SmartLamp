// Three double pendulums - red, green and blue - hung from one pivot and let
// go a hair's breadth apart. For a while they swing as one white pendulum;
// then chaos pulls them apart into three separate dances, each lower bob
// drawing a fading trail. After a while they are lifted back together and
// released again.
// Own implementation.

#include <math.h>

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/FrameOps.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMax = 3;
    // g / L in 1/s^2: a small swing takes about two seconds.
    constexpr float kG = 12.0f;
    // Each rod in pixels: the lower bob reaches 7.2 px from the pivot, so a
    // pendulum flipping over the top stays on the matrix.
    constexpr float kRod = 3.6f;
    constexpr uint16_t kLiftMs = 2500;
    // How long the dance goes on once they have split, and at most overall.
    constexpr uint16_t kAfterSplitMs = 25000;
    constexpr uint16_t kMaxRunMs = 60000;

    struct Arm
    {
        float t1, t2; // angles from straight down, rad
        float w1, w2; // angular velocities, rad/s
        float energy; // what it had at release, kept against integration drift
        float from1, from2; // where a lift started
        core::Q8 px, py; // lower bob a frame ago
    };

    // Equal masses, equal rods, both of length 1 in units of L.
    float energyOf(const Arm& a)
    {
        const float c = cosf(a.t1 - a.t2);
        const float kinetic = a.w1 * a.w1 + 0.5f * a.w2 * a.w2 + a.w1 * a.w2 * c;
        const float potential = -kG * (2.0f * cosf(a.t1) + cosf(a.t2));
        return kinetic + potential;
    }

    void accelerate(const Arm& a, float& a1, float& a2)
    {
        const float s1 = sinf(a.t1), c1 = cosf(a.t1);
        const float s2 = sinf(a.t2), c2 = cosf(a.t2);
        const float sd = s1 * c2 - c1 * s2; // sin(t1 - t2)
        const float cd = c1 * c2 + s1 * s2; // cos(t1 - t2)
        const float den = 3.0f - (2.0f * cd * cd - 1.0f); // 3 - cos(2(t1 - t2))
        const float sin1m2 = s1 * (2.0f * c2 * c2 - 1.0f) - c1 * (2.0f * s2 * c2); // sin(t1 - 2 t2)
        a1 = (-3.0f * kG * s1 - kG * sin1m2 - 2.0f * sd * (a.w2 * a.w2 + a.w1 * a.w1 * cd)) / den;
        a2 = (2.0f * sd * (2.0f * a.w1 * a.w1 + 2.0f * kG * c1 + a.w2 * a.w2 * cd)) / den;
    }

    struct DoublePendulum final : core::Effect
    {
        PARAM(chaos, "Хаос", 1, 100, 60);
        PARAM(spread, "Расхождение", 1, 100, 40);
        PARAM(count, "Маятники", 1, kMax, kMax);
        PARAM(trail, "След", 1, 100, 60);

        void begin(core::Frame& f) override
        {
            f.clear();
            release();
            for (auto& a : arms_) a.w1 = a.w2 = 0;
            fresh_ = true;
        }

        // Lift them together and let go. The future "Отпустить" button calls
        // this; until then the timer does.
        void release()
        {
            const float start = (60.0f + (float(chaos) - 1.0f) * 115.0f / 99.0f) * 0.0174533f;
            const float delta = core::sliderMapF(spread, 1e-6f, 1e-2f);
            for (uint8_t i = 0; i < kMax; ++i)
            {
                Arm& a = arms_[i];
                a.from1 = a.t1;
                a.from2 = a.t2;
                // Both rods raised to the same side; the second slightly
                // further, which makes the first seconds a graceful swing.
                target1_[i] = start + delta * float(i);
                target2_[i] = start * 1.1f + delta * float(i);
            }
            lifting_ = true;
            clock_ = 0;
            splitAt_ = 0;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const uint8_t n = uint8_t(count);
            if (int16_t(trail) != trailSeen_)
            {
                trailSeen_ = trail;
                fade_ = uint8_t(core::sliderMap(trailSeen_, 60, 3));
            }
            clock_ = clock_ + dtMs > 65535 ? 65535 : uint16_t(clock_ + dtMs);

            if (lifting_) lift();
            else
            {
                simulate(n, dtMs);
                watchSplit(n);
                if ((splitAt_ != 0 && clock_ > splitAt_ + kAfterSplitMs) || clock_ > kMaxRunMs) release();
            }

            f.fade(core::dtFade(dtMs, fade_));
            const core::Q8 cx = core::q8(7.5);
            const core::Q8 cy = core::q8(7.5);
            for (uint8_t i = 0; i < n; ++i)
            {
                Arm& a = arms_[i];
                const CRGB c = colour(i, n);
                const core::Q8 x1 = cx + core::Q8(sinf(a.t1) * kRod * 256.0f);
                const core::Q8 y1 = cy - core::Q8(cosf(a.t1) * kRod * 256.0f);
                const core::Q8 x2 = x1 + core::Q8(sinf(a.t2) * kRod * 256.0f);
                const core::Q8 y2 = y1 - core::Q8(cosf(a.t2) * kRod * 256.0f);

                // Max, not Add: a slow bob redrawn over its own trail must
                // not burn it to white. The colours of different pendulums
                // live in different channels, so where they coincide they
                // still add up to white.
                CRGB rod = c;
                rod.nscale8(26);
                core::lineWu(f, cx, cy, x1, y1, rod, core::Blend::Max);
                core::lineWu(f, x1, y1, x2, y2, rod, core::Blend::Max);
                if (!fresh_) core::lineWu(f, a.px, a.py, x2, y2, c, core::Blend::Max);
                CRGB elbow = c;
                elbow.nscale8(110);
                core::discWu(f, x1, y1, core::q8(0.5), elbow, core::Blend::Max);
                core::discWu(f, x2, y2, core::q8(0.7), c, core::Blend::Max);
                a.px = x2;
                a.py = y2;
            }
            // The pivot.
            core::discWu(f, cx, cy, core::q8(0.5), CRGB(60, 60, 60), core::Blend::Max);
            fresh_ = false;
        }

    private:
        static CRGB colour(uint8_t i, uint8_t n)
        {
            if (n == 1) return CRGB(255, 255, 255);
            if (n == 2) return i == 0 ? CRGB(255, 0, 0) : CRGB(0, 255, 255);
            return i == 0 ? CRGB(255, 0, 0) : (i == 1 ? CRGB(0, 255, 0) : CRGB(0, 0, 255));
        }

        void lift()
        {
            // Ease all of them to the start pose together: the three trails
            // gather into one white streak before the release.
            const float t = clock_ >= kLiftMs ? 1.0f : float(clock_) / float(kLiftMs);
            const float e = t * t * (3.0f - 2.0f * t);
            for (uint8_t i = 0; i < kMax; ++i)
            {
                Arm& a = arms_[i];
                a.t1 = a.from1 + (target1_[i] - a.from1) * e;
                a.t2 = a.from2 + (target2_[i] - a.from2) * e;
                a.w1 = a.w2 = 0;
            }
            if (t < 1.0f) return;
            for (auto& a : arms_) a.energy = energyOf(a);
            lifting_ = false;
            clock_ = 0;
            renorm_ = 0;
        }

        void simulate(uint8_t n, uint16_t dtMs)
        {
            // A stall is not simulated: the pendulums just pause.
            const float total = float(dtMs > 40 ? 40 : dtMs) * 0.001f;
            constexpr uint8_t kSteps = 6;
            const float h = total / kSteps;
            for (uint8_t i = 0; i < n; ++i)
            {
                Arm& a = arms_[i];
                for (uint8_t s = 0; s < kSteps; ++s)
                {
                    // Semi-implicit Euler: velocities first, then angles with
                    // the new velocities. Cheap and stable enough; the energy
                    // check below takes care of the slow drift.
                    float a1, a2;
                    accelerate(a, a1, a2);
                    a.w1 += a1 * h;
                    a.w2 += a2 * h;
                    a.t1 += a.w1 * h;
                    a.t2 += a.w2 * h;
                }
                // Keep angles in range so float precision does not erode.
                if (a.t1 > 3.14159f) a.t1 -= 6.28318f;
                if (a.t1 < -3.14159f) a.t1 += 6.28318f;
                if (a.t2 > 3.14159f) a.t2 -= 6.28318f;
                if (a.t2 < -3.14159f) a.t2 += 6.28318f;
            }

            renorm_ = uint16_t(renorm_ + dtMs);
            if (renorm_ < 1000) return;
            renorm_ = 0;
            // Once a second, scale the velocities so the energy is what it
            // was at release: no slow wind-down, no runaway spinning.
            for (uint8_t i = 0; i < n; ++i)
            {
                Arm& a = arms_[i];
                const float c = cosf(a.t1 - a.t2);
                const float kinetic = a.w1 * a.w1 + 0.5f * a.w2 * a.w2 + a.w1 * a.w2 * c;
                const float potential = -kG * (2.0f * cosf(a.t1) + cosf(a.t2));
                const float want = a.energy - potential;
                if (kinetic > 0.01f && want > 0.0f)
                {
                    const float k = sqrtf(want / kinetic);
                    a.w1 *= k;
                    a.w2 *= k;
                }
            }
        }

        void watchSplit(uint8_t n)
        {
            if (splitAt_ != 0) return;
            if (n == 1)
            {
                splitAt_ = 15000; // one pendulum: dance 40 s in all
                return;
            }
            // Split = lower bobs more than a pixel and a half apart.
            for (uint8_t i = 1; i < n; ++i)
            {
                const float dx = (sinf(arms_[i].t1) + sinf(arms_[i].t2)) - (sinf(arms_[0].t1) + sinf(arms_[0].t2));
                const float dy = (cosf(arms_[i].t1) + cosf(arms_[i].t2)) - (cosf(arms_[0].t1) + cosf(arms_[0].t2));
                if ((dx * dx + dy * dy) * kRod * kRod > 2.25f)
                {
                    splitAt_ = clock_ == 0 ? 1 : clock_;
                    return;
                }
            }
        }

        Arm arms_[kMax] = {};
        float target1_[kMax] = {};
        float target2_[kMax] = {};
        uint16_t clock_ = 0;
        uint16_t splitAt_ = 0;
        uint16_t renorm_ = 0;
        int16_t trailSeen_ = -1;
        uint8_t fade_ = 8;
        bool lifting_ = false;
        bool fresh_ = true;
    };
}

REGISTER_EFFECT(DoublePendulum, "Двойной маятник", Simulation)
