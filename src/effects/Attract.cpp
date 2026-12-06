// Attraction: coloured bodies orbit a glowing attractor on precessing
// rosettes and slingshot paths, a small solar system with comet trails. The
// pull falls off as 1/d^1.5 rather than Newton's 1/d^2: a Newtonian ellipse
// closes on itself and the trails trace the same ring forever, while this
// one turns a little every lap and draws a rosette. The distance is clamped
// near the centre so a close pass is a sharp swing, not a singularity.
// "Блуждать" lets the attractor drift; «Взрыв» throws everything out for
// half a second and lets it fall back.
//
// The lamp is a tube: the attractor stays on the front, and the pull comes
// the short way round it, so a body on a wide orbit swings round the back
// of the lamp and comes back from the other side instead of vanishing into
// the joint.
//
// After Aurora's PatternAttract (MIT) and "The Nature of Code", rewritten.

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
    constexpr uint8_t kMaxBodies = 10;
    constexpr float kGM = 60.0f;       // px^2.5/s^2: a 5 px orbit at ~5 px/s
    constexpr float kMinD2 = 2.25f;    // px^2: closest the force is computed for
    constexpr uint16_t kStepMs = 8;    // integration substep
    constexpr uint16_t kBoomMs = 500;

    // TODO(helpers): core::wrapX/dxWrap for float coordinates.
    constexpr float kRound = float(core::kCylWidth);

    // x folded back round the lamp, 0..width.
    inline float wrapF(float x)
    {
        if (!core::kWrapX) return x;
        while (x < 0.0f) x += kRound;
        while (x >= kRound) x -= kRound;
        return x;
    }

    // Horizontal distance the short way round, -width/2..width/2.
    inline float dxWrapF(float dx)
    {
        if (!core::kWrapX) return dx;
        dx = wrapF(dx);
        return dx > kRound / 2.0f ? dx - kRound : dx;
    }

    struct Body
    {
        float x, y, vx, vy; // px, px/s
    };

    struct Attract final : core::Effect
    {
        PARAM(gravity, "Тяготение", 1, 100, 50);
        PARAM(count, "Тела", 2, kMaxBodies, 6);
        PARAM(tail, "Шлейф", 1, 100, 40);
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});
        PARAM(wander, "Блуждать", core::Switch{false});
        PARAM(boomButton, "Взрыв", core::Button{});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t i = 0; i < kMaxBodies; ++i) launch(bodies_[i], i);
            boomMs_ = 0;
            fresh_ = true;
        }

        // Gravity turns to repulsion for half a second: the system blows
        // apart, then falls back together.
        void boom() { boomMs_ = kBoomMs; }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (boomButton.pressed()) boom();
            if (gravity != gravitySeen_ || tail != tailSeen_)
            {
                gravitySeen_ = gravity;
                tailSeen_ = tail;
                const float gm = kGM * core::sliderMapF(gravitySeen_, 0.3f, 3.0f);
                // Orbital speed goes with sqrt(g): rescale the bodies so a
                // gravity change keeps the orbits instead of flinging them out
                // or dropping them into the centre.
                const float k = sqrtf(gm / gm_);
                for (Body& b : bodies_)
                {
                    b.vx *= k;
                    b.vy *= k;
                }
                gm_ = gm;
                fade_ = uint8_t(core::sliderMapF(int16_t(101 - tailSeen_), 1.5f, 30.0f) + 0.5f);
            }
            const uint8_t n = uint8_t(count);
            if (n != countSeen_)
            {
                countSeen_ = n;
                fresh_ = true;
            }

            if (wander.on())
            {
                centreX_ = 7.5f + 3.5f * float(core::sinFull(wx_.advance(dtMs, 70))) / 32767.0f;
                centreY_ = 7.5f + 3.0f * float(core::sinFull(wy_.advance(dtMs, 53))) / 32767.0f;
            }
            else
            {
                centreX_ = 7.5f;
                centreY_ = 7.5f;
            }

            float px[kMaxBodies];
            float py[kMaxBodies];
            for (uint8_t i = 0; i < n; ++i)
            {
                px[i] = bodies_[i].x;
                py[i] = bodies_[i].y;
            }

            // Fixed substeps: a body swinging past the centre covers a lot of
            // ground in one 16 ms frame, and one big Euler step there flings
            // it out of the system.
            uint16_t left = dtMs > 200 ? 200 : dtMs;
            while (left > 0)
            {
                const uint16_t step = left > kStepMs ? kStepMs : left;
                left = uint16_t(left - step);
                float g = gm_;
                if (boomMs_ > 0)
                {
                    g = -2.0f * gm_;
                    boomMs_ = boomMs_ > step ? uint16_t(boomMs_ - step) : 0;
                }
                const float h = float(step) / 1000.0f;
                for (uint8_t i = 0; i < n; ++i) advance(bodies_[i], g, h);
            }

            f.fade(core::dtFade(dtMs, fade_));
            const core::PaletteRef p = core::palette(uint8_t(palette));
            for (uint8_t i = 0; i < n; ++i)
            {
                Body& b = bodies_[i];
                if (b.y < -12.0f || b.y > 28.0f)
                {
                    // Escaped: a new body comes in on a fresh orbit.
                    launch(b, i);
                    continue;
                }
                const CRGB c = p(uint8_t(i * 256 / n + 16));
                const core::Q8 x = core::Q8(b.x * 256.0f);
                const core::Q8 y = core::Q8(b.y * 256.0f);
                // The trail from where it was, the short way round the joint.
                if (!fresh_)
                    core::lineWu(f, core::Q8((b.x - dxWrapF(b.x - px[i])) * 256.0f), core::Q8(py[i] * 256.0f), x, y, c,
                                 core::Blend::Max);
                core::discWu(f, x, y, core::q8(0.7), c, core::Blend::Max);
            }

            // The attractor: a warm glow that breathes a little.
            const uint8_t glow = core::osc8(pulse_.advance(dtMs, 400), 150, 230);
            core::discWu(f, core::Q8(centreX_ * 256.0f), core::Q8(centreY_ * 256.0f), core::q8(1.0),
                         CRGB(glow, scale8(glow, 200), scale8(glow, 120)), core::Blend::Max);
            fresh_ = false;
        }

    private:
        void advance(Body& b, float g, float h) const
        {
            const float dx = dxWrapF(centreX_ - b.x);
            const float dy = centreY_ - b.y;
            float d2 = dx * dx + dy * dy;
            if (d2 < kMinD2) d2 = kMinD2;
            // a = g / d^1.5 along the unit vector: g * delta / d^2.5.
            const float inv = 1.0f / (d2 * sqrtf(sqrtf(d2)));
            b.vx += g * dx * inv * h;
            b.vy += g * dy * inv * h;
            b.x = wrapF(b.x + b.vx * h);
            b.y += b.vy * h;
        }

        // On an orbit around the attractor at 2.5..7.5 px, sideways at 0.7 to
        // 1.2 of circular speed, so the rosettes range from tight loops
        // through the centre to wide petals. Never more than circular far
        // out, or the apocentre is off the matrix. Odd ones go the other
        // way round.
        void launch(Body& b, uint8_t i)
        {
            const uint16_t a = random16();
            const float r = 2.5f + float(random8()) / 51.0f;
            const float cs = float(core::sinFull(uint16_t(a + 16384))) / 32767.0f;
            const float sn = float(core::sinFull(a)) / 32767.0f;
            b.x = centreX_ + r * cs;
            b.y = centreY_ + r * sn;
            const float g = gm_ > 0.0f ? gm_ : kGM;
            // Circular: v^2 / r = g / r^1.5.
            const float hi = r > 5.0f ? 1.0f : 1.2f;
            const float v = sqrtf(g / sqrtf(r)) * (0.7f + (hi - 0.7f) * float(random8()) / 255.0f);
            const float dir = (i & 1) ? -1.0f : 1.0f;
            b.vx = -sn * v * dir;
            b.vy = cs * v * dir;
        }

        Body bodies_[kMaxBodies] = {};
        core::Phase wx_;
        core::Phase wy_;
        core::Phase pulse_;
        float centreX_ = 7.5f; // the attractor, px
        float centreY_ = 7.5f;
        float gm_ = kGM;
        uint16_t boomMs_ = 0;
        int16_t gravitySeen_ = -1;
        int16_t tailSeen_ = -1;
        uint8_t countSeen_ = 0;
        uint8_t fade_ = 20;
        bool fresh_ = true;
    };
}

REGISTER_EFFECT(Attract, "Притяжение", Space)
