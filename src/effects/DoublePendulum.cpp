// Three double pendulums in three colours hung from one pivot. For a moment
// they swing as one, in the first one's colour; then they are nudged a hair's
// breadth apart and chaos pulls them into three separate dances, the other
// colours peeling out from behind, each lower bob drawing a fading trail.
// After a while they are lifted back together and released again, in a new
// set of colours.
//
// The trail is the bob's recent path, kept as points and redrawn every frame,
// not a fading frame buffer: a fading frame smears the rods and elbows into a
// dim cloud, while a redrawn path stays one sharp, bright line.
// Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMax = 3;
    // g / L in 1/s^2: a small swing takes about two seconds.
    constexpr float kG = 12.0f;
    // Each rod in pixels: the lower bob reaches 6 px from the pivot, so a
    // pendulum flipping over the top stays on the matrix and its swing stays
    // round the front of the lamp, where the pivot hangs.
    constexpr float kRod = 3.0f;
    // The trail: up to kTrail points, one every kTrailStepMs - 1.6 s at most.
    constexpr uint8_t kTrail = 40;
    constexpr uint8_t kTrailStepMs = 40;
    constexpr uint16_t kLiftMs = 2500;
    // How long the dance goes on once they have split, and at most overall.
    constexpr uint16_t kAfterSplitMs = 25000;
    constexpr uint16_t kMaxRunMs = 65000;
    // The nudge that separates them, rad: far above float rounding, far below
    // anything the eye sees (0.01 px), so the split itself is chaos at work.
    // Each tenfold smaller costs ~1.4 s more before the colours part.
    constexpr float kNudge = 3e-3f;

    constexpr float kPi = 3.14159265f;
    constexpr float kTwoPi = 6.28318531f;

    // sin and cos without newlib's sinf/cosf: their argument reduction keeps
    // ~1 KB of tables (two_over_pi and friends) in .rodata, which on the
    // ESP8266 is heap. Reduce to [-pi/2, pi/2] and use the Taylor series to
    // x^11 there: error under 1e-6, a dozen float operations, no tables.
    float sinPoly(float x)
    {
        // Inputs are angles a few turns at most; a loop is cheaper than a
        // division and cannot run long.
        while (x > kPi) x -= kTwoPi;
        while (x < -kPi) x += kTwoPi;
        if (x > kPi / 2) x = kPi - x;
        else if (x < -kPi / 2) x = -kPi - x;
        const float x2 = x * x;
        return x * (1.0f + x2 * (-1.0f / 6 + x2 * (1.0f / 120 + x2 * (-1.0f / 5040 + x2 * (1.0f / 362880 - x2 * (1.0f / 39916800))))));
    }

    float cosPoly(float x) { return sinPoly(x + kPi / 2); }

    struct Arm
    {
        float t1, t2; // angles from straight down, rad
        float w1, w2; // angular velocities, rad/s
        float energy; // what it had at release, kept against integration drift
        float from1, from2; // where a lift started
        core::Q8 x1, y1, x2, y2; // elbow and lower bob this frame
    };

    // A trail point, Q4 px (16 = one pixel): the bob never leaves 0..16.
    struct Spot
    {
        uint8_t x, y;
    };

    uint8_t toQ4(core::Q8 v) { return uint8_t(v < 0 ? 0 : (v >= 256 * 16 ? 255 : v >> 4)); }

    // Equal masses, equal rods, both of length 1 in units of L.
    float energyOf(const Arm& a)
    {
        const float c = cosPoly(a.t1 - a.t2);
        const float kinetic = a.w1 * a.w1 + 0.5f * a.w2 * a.w2 + a.w1 * a.w2 * c;
        const float potential = -kG * (2.0f * cosPoly(a.t1) + cosPoly(a.t2));
        return kinetic + potential;
    }

    void accelerate(const Arm& a, float& a1, float& a2)
    {
        const float s1 = sinPoly(a.t1), c1 = cosPoly(a.t1);
        const float s2 = sinPoly(a.t2), c2 = cosPoly(a.t2);
        const float sd = s1 * c2 - c1 * s2; // sin(t1 - t2)
        const float cd = c1 * c2 + s1 * s2; // cos(t1 - t2)
        const float inv = 1.0f / (3.0f - (2.0f * cd * cd - 1.0f)); // 1 / (3 - cos(2(t1 - t2)))
        const float sin1m2 = s1 * (2.0f * c2 * c2 - 1.0f) - c1 * (2.0f * s2 * c2); // sin(t1 - 2 t2)
        a1 = (-3.0f * kG * s1 - kG * sin1m2 - 2.0f * sd * (a.w2 * a.w2 + a.w1 * a.w1 * cd)) * inv;
        a2 = (2.0f * sd * (2.0f * a.w1 * a.w1 + 2.0f * kG * c1 + a.w2 * a.w2 * cd)) * inv;
    }

    struct DoublePendulum final : core::Effect
    {
        PARAM(chaos, "Хаос", 1, 100, 60);
        // Seconds they swing as one before the nudge that splits them.
        PARAM(spread, "Вместе, секунд", 1, 30, 7);
        PARAM(count, "Маятники", 1, kMax, kMax);
        PARAM(trail, "След", 1, 100, 60);

        void begin(core::Frame& f) override
        {
            f.clear();
            for (auto& a : arms_) a = Arm{};
            seen_ = Seen{int16_t(chaos), int16_t(spread), uint8_t(count)};
            hue_ = random8();
            release();
            // The first time they start already raised: a lift from hanging
            // straight down is 2.5 s of nothing much while the effect is new.
            for (auto& a : arms_)
            {
                a.t1 = target1_;
                a.t2 = target2_;
            }
            settle();
            filled_ = 0;
            stepMs_ = 0;
        }

        // Lift them together and let go. The future "Отпустить" button calls
        // this; until then the timer and the sliders do.
        void release()
        {
            const float start = (60.0f + (float(chaos) - 1.0f) * 115.0f / 99.0f) * 0.0174533f;
            for (uint8_t i = 0; i < kMax; ++i)
            {
                Arm& a = arms_[i];
                a.from1 = a.t1;
                a.from2 = a.t2;
            }
            // Both rods raised to the same side; the second slightly further,
            // which makes the first seconds a graceful swing.
            target1_ = start;
            target2_ = start * 1.1f;
            // How long they swing as one, then the nudge.
            togetherMs_ = uint16_t(int(spread) * 1000);
            hue_ = uint8_t(hue_ + 40);
            lifting_ = true;
            together_ = true;
            clock_ = 0;
            splitAt_ = 0;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const uint8_t n = uint8_t(count);
            const auto trailLen = uint8_t(core::sliderMap(trail, 3, kTrail));
            // A new start pose, a new timing or a pendulum appearing from
            // stale state: lift them all and start over, so the panel
            // answers at once instead of at the next lift.
            if (int16_t(chaos) != seen_.chaos || int16_t(spread) != seen_.spread || n > seen_.count) release();
            seen_ = Seen{int16_t(chaos), int16_t(spread), n};

            clock_ = clock_ + dtMs > 65535 ? 65535 : uint16_t(clock_ + dtMs);

            if (lifting_) lift();
            else
            {
                simulate(n, dtMs);
                if (together_ && clock_ >= togetherMs_) nudge();
            }
            place(n);
            if (!lifting_)
            {
                watchSplit(n);
                if ((splitAt_ != 0 && clock_ > splitAt_ + kAfterSplitMs) || clock_ > kMaxRunMs) release();
            }

            record(dtMs);

            f.clear();
            const core::Q8 cx = core::q8(7.5);
            const core::Q8 cy = core::q8(7.5);
            // Until they have split they coincide, and three hues drawn on
            // top of each other mix to grey: only the first is drawn, and the
            // others come out from behind it as they part.
            const bool merged = !lifting_ && splitAt_ == 0;
            const uint8_t drawn = merged ? 1 : n;
            // Trails first, under every rod and bob. Max, not Add: paths
            // crossing must not burn to white.
            for (uint8_t i = 0; i < drawn; ++i) drawTrail(f, i, colour(i, n), trailLen);
            for (uint8_t i = 0; i < drawn; ++i)
            {
                const Arm& a = arms_[i];
                const CRGB c = colour(i, n);
                CRGB rod = c;
                rod.nscale8(90);
                core::lineWu(f, cx, cy, a.x1, a.y1, rod, core::Blend::Max);
                core::lineWu(f, a.x1, a.y1, a.x2, a.y2, rod, core::Blend::Max);
                CRGB elbow = c;
                elbow.nscale8(170);
                core::discWu(f, a.x1, a.y1, core::q8(0.5), elbow, core::Blend::Max);
                // The bob a little hotter than its colour, so it leads the trail.
                CRGB bob = c;
                bob += CRGB(60, 60, 60);
                core::discWu(f, a.x2, a.y2, core::q8(0.8), bob, core::Blend::Max);
            }
            // The pivot.
            core::discWu(f, cx, cy, core::q8(0.5), CRGB(90, 90, 90), core::Blend::Max);
        }

    private:
        struct Seen
        {
            int16_t chaos;
            int16_t spread;
            uint8_t count;
        };

        // Every bob's position, one point per kTrailStepMs. All of them, drawn
        // or not, so a pendulum that peels out at the split brings its path.
        void record(uint16_t dtMs)
        {
            stepMs_ = uint16_t(stepMs_ + dtMs);
            if (filled_ != 0 && stepMs_ < kTrailStepMs) return;
            // A stall does not owe a burst of points: one, then carry on.
            stepMs_ = stepMs_ >= 2 * kTrailStepMs || filled_ == 0 ? 0 : uint16_t(stepMs_ - kTrailStepMs);
            head_ = uint8_t((head_ + 1) % kTrail);
            for (uint8_t i = 0; i < kMax; ++i) trail_[i][head_] = Spot{toQ4(arms_[i].x2), toQ4(arms_[i].y2)};
            if (filled_ < kTrail) ++filled_;
        }

        // Pendulum i's path over its last `len` points, from the bob back,
        // fading to nothing (half linear, half quadratic: most of it bright,
        // the tail soft).
        void drawTrail(const core::Frame& f, uint8_t i, CRGB c, uint8_t len) const
        {
            const uint8_t m = len < filled_ ? len : filled_;
            if (m == 0) return;
            const Arm& a = arms_[i];
            core::Q8 x = a.x2;
            core::Q8 y = a.y2;
            const uint16_t perPoint = uint16_t(255 * 256 / m);   // one division, not one a point
            uint8_t idx = head_;
            for (uint8_t k = 0; k < m; ++k)
            {
                const Spot& s = trail_[i][idx];
                idx = idx == 0 ? kTrail - 1 : uint8_t(idx - 1);
                const core::Q8 sx = core::Q8(s.x) << 4;
                const core::Q8 sy = core::Q8(s.y) << 4;
                const auto t = uint8_t((uint32_t(m - k) * perPoint) >> 8);
                CRGB seg = c;
                seg.nscale8_video(uint8_t((t + scale8(t, t)) / 2));
                core::lineWu(f, sx, sy, x, y, seg, core::Blend::Max);
                x = sx;
                y = sy;
            }
        }

        // Evenly spaced hues, turned on by 40 at every release.
        CRGB colour(uint8_t i, uint8_t n) const
        {
            return CHSV(uint8_t(hue_ + (n == 2 ? 128 : 85) * i), 255, 255);
        }

        // Pixel positions of elbow and bob, once a frame, for drawing and for
        // the split test alike.
        void place(uint8_t n)
        {
            const core::Q8 cx = core::q8(7.5);
            const core::Q8 cy = core::q8(7.5);
            constexpr float k = kRod * 256.0f;
            for (uint8_t i = 0; i < n; ++i)
            {
                Arm& a = arms_[i];
                a.x1 = cx + core::Q8(sinPoly(a.t1) * k);
                a.y1 = cy - core::Q8(cosPoly(a.t1) * k);
                a.x2 = a.x1 + core::Q8(sinPoly(a.t2) * k);
                a.y2 = a.y1 - core::Q8(cosPoly(a.t2) * k);
            }
        }

        void lift()
        {
            // Ease all of them to the start pose together: the three trails
            // gather into one white streak before the release.
            const float t = clock_ >= kLiftMs ? 1.0f : float(clock_) / float(kLiftMs);
            const float e = t * t * (3.0f - 2.0f * t);
            for (auto& a : arms_)
            {
                a.t1 = a.from1 + (target1_ - a.from1) * e;
                a.t2 = a.from2 + (target2_ - a.from2) * e;
                a.w1 = a.w2 = 0;
            }
            if (t < 1.0f) return;
            settle();
        }

        // In the start pose and at rest: let go.
        void settle()
        {
            for (auto& a : arms_)
            {
                a.w1 = a.w2 = 0;
                a.energy = energyOf(a);
            }
            lifting_ = false;
            clock_ = 0;
            renorm_ = 0;
        }

        // The end of "together": every pendulum but the first moves its lower
        // rod by a ten-thousandth of a radian. Until then they are exact
        // copies of the first and only it is simulated.
        void nudge()
        {
            together_ = false;
            for (uint8_t i = 1; i < kMax; ++i) arms_[i].t2 += kNudge * float(i);
        }

        void simulate(uint8_t n, uint16_t dtMs)
        {
            // A stall is not simulated: the pendulums just pause.
            const float total = float(dtMs > 40 ? 40 : dtMs) * 0.001f;
            constexpr uint8_t kSteps = 6;
            const float h = total / kSteps;
            const uint8_t live = together_ ? 1 : n;
            for (uint8_t i = 0; i < live; ++i)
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
                if (a.t1 > kPi) a.t1 -= kTwoPi;
                if (a.t1 < -kPi) a.t1 += kTwoPi;
                if (a.t2 > kPi) a.t2 -= kTwoPi;
                if (a.t2 < -kPi) a.t2 += kTwoPi;
            }
            if (together_)
                for (uint8_t i = 1; i < kMax; ++i)
                {
                    arms_[i].t1 = arms_[0].t1;
                    arms_[i].t2 = arms_[0].t2;
                    arms_[i].w1 = arms_[0].w1;
                    arms_[i].w2 = arms_[0].w2;
                    arms_[i].energy = arms_[0].energy;
                }

            renorm_ = uint16_t(renorm_ + dtMs);
            if (renorm_ < 1000) return;
            renorm_ = 0;
            // Once a second, scale the velocities so the energy is what it
            // was at release: no slow wind-down, no runaway spinning.
            for (uint8_t i = 0; i < n; ++i)
            {
                Arm& a = arms_[i];
                const float c = cosPoly(a.t1 - a.t2);
                const float kinetic = a.w1 * a.w1 + 0.5f * a.w2 * a.w2 + a.w1 * a.w2 * c;
                const float potential = -kG * (2.0f * cosPoly(a.t1) + cosPoly(a.t2));
                const float want = a.energy - potential;
                if (kinetic > 0.01f && want > 0.0f)
                {
                    // sqrt(want / kinetic) by two Newton steps from 1: the
                    // ratio stays within a few per cent of 1.
                    const float r = want / kinetic;
                    float k = 0.5f * (1.0f + r);
                    k = 0.5f * (k + r / k);
                    a.w1 *= k;
                    a.w2 *= k;
                }
            }
        }

        void watchSplit(uint8_t n)
        {
            if (splitAt_ != 0 || together_) return;
            if (n == 1)
            {
                splitAt_ = clock_ == 0 ? 1 : clock_; // one pendulum: dance the usual time
                return;
            }
            // Split = lower bobs more than a pixel and a half apart.
            for (uint8_t i = 1; i < n; ++i)
            {
                const int32_t dx = (arms_[i].x2 - arms_[0].x2) >> 4;
                const int32_t dy = (arms_[i].y2 - arms_[0].y2) >> 4;
                if (dx * dx + dy * dy > 24 * 24)
                {
                    splitAt_ = clock_ == 0 ? 1 : clock_;
                    return;
                }
            }
        }

        Arm arms_[kMax] = {};
        float target1_ = 0;
        float target2_ = 0;
        Seen seen_{};
        uint16_t clock_ = 0;
        uint16_t splitAt_ = 0;
        uint16_t renorm_ = 0;
        uint16_t togetherMs_ = 0;
        uint16_t stepMs_ = 0;
        Spot trail_[kMax][kTrail] = {};
        uint8_t head_ = 0;     // newest point in trail_
        uint8_t filled_ = 0;   // points recorded so far, up to kTrail
        uint8_t hue_ = 0;
        bool lifting_ = false;
        bool together_ = true;
    };
}

REGISTER_EFFECT(DoublePendulum, "Двойной маятник", Simulation)
