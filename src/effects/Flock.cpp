// Flock: Reynolds boids. Each bird steers away from birds that are too close,
// turns towards the heading of its neighbours and drifts towards their
// centre; together that is a flock that swirls, splits and regroups. A red
// predator hunts the nearest bird and scatters the flock when it comes close.
// The lamp is a tube: birds fly round it through the joint, and the floor and
// the ceiling are real - the flock turns away from them instead of vanishing
// at the top and coming back at the bottom.
//
// After Aurora's PatternFlock (MIT), rewritten in fixed point.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    constexpr uint8_t kMaxBirds = 16;
    constexpr int32_t kTop = 15 * 256; // highest row centre, Q8 px
    constexpr int32_t kEdge = 3 * 256; // the birds start to turn this far from the floor or the ceiling

    struct Bird
    {
        int16_t x, y;   // Q8 px: x round the lamp 0..16 px, y 0..kTop
        int16_t vx, vy; // Q8 px/s
    };

    // Moves a bird on by its velocity: round the lamp, and kept between the
    // floor and the ceiling (a bird that still reaches one bounces off it).
    inline void fly(Bird& b, uint16_t dtMs)
    {
        b.x = int16_t(core::wrapQ8(b.x + b.vx * int32_t(dtMs) / 1000));
        int32_t y = b.y + b.vy * int32_t(dtMs) / 1000;
        if (y < 0 || y > kTop)
        {
            y = y < 0 ? 0 : kTop;
            b.vy = int16_t(-b.vy);
        }
        b.y = int16_t(y);
    }

    // Push away from the floor and the ceiling, Q8 px/s^2: nothing in the
    // middle, growing over the last kEdge.
    inline int32_t edgeAvoid(int32_t y)
    {
        if (y < kEdge) return (kEdge - y) * 8;
        if (y > kTop - kEdge) return -(y - (kTop - kEdge)) * 8;
        return 0;
    }

    // |v| approximated by the octagonal norm max + min/2: within 12 %, no root.
    inline int32_t norm(int32_t x, int32_t y)
    {
        x = x < 0 ? -x : x;
        y = y < 0 ? -y : y;
        return x > y ? x + y / 2 : y + x / 2;
    }

    // a (Q8 px/s^2) over dt ms -> change of velocity in Q8 px/s.
    inline int32_t dv(int32_t a, uint16_t dtMs) { return a * dtMs / 1000; }

    struct Flock final : core::Effect
    {
        PARAM(count, "Птицы", 4, kMaxBirds, 10);
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(cohesion, "Сплочённость", 1, 100, 30);
        PARAM(predator, "Хищник", core::Switch{true});
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});

        // Where the predator heads, when something else steers it (a
        // joystick): set hunterHeld and hunterX/Y in Q8 px. Otherwise it
        // hunts the nearest bird on its own.
        bool hunterHeld = false;
        int16_t hunterX = 8 * 256;
        int16_t hunterY = 8 * 256;

        void begin(core::Frame& f) override
        {
            f.clear();
            for (Bird& b : birds_)
            {
                b.x = int16_t(random16(16 * 256));
                b.y = int16_t(random16(kTop));
                const uint8_t a = random8();
                b.vx = int16_t((int32_t(core::icos8(a)) - 128) * 8);
                b.vy = int16_t((int32_t(core::isin8(a)) - 128) * 8);
            }
            hawk_ = Bird{0, 2 * 256, 300, 200};
            fresh_ = true;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (speed != speedSeen_)
            {
                speedSeen_ = speed;
                vMax_ = int32_t(core::sliderMapF(speedSeen_, 1.5f, 9.0f) * 256.0f);
            }
            const uint8_t n = uint8_t(count);
            const bool hunt = predator.on();
            // Pull towards the neighbours' centre, 0..8 per s^2 (Q8): at the
            // low end the birds keep apart in loose groups, at the top the
            // flock is one tight ball.
            const int32_t coh = (int32_t(cohesion) - 1) * 8 * 256 / 99;
            const bool loose = cohesion < 20;
            // Physics never steps more than 50 ms: after a long frame the
            // birds resume, they do not jump across the matrix.
            const uint16_t sim = dtMs > 50 ? 50 : dtMs;

            // A new random nudge for every bird ten times a second, so the
            // restlessness does not depend on the frame rate.
            nudgeMs_ = uint16_t(nudgeMs_ + dtMs);
            if (nudgeMs_ >= 100)
            {
                nudgeMs_ = 0;
                for (uint8_t i = 0; i < kMaxBirds; ++i)
                {
                    nudgeX_[i] = int8_t(random8() - 128);
                    nudgeY_[i] = int8_t(random8() - 128);
                }
            }

            for (uint8_t i = 0; i < n; ++i) steer(i, n, coh, loose, hunt, sim);
            if (hunt) chase(n, sim);

            // Short tails, so each bird's heading reads.
            f.fade(core::dtFade(dtMs, 18));
            const core::PaletteRef p = core::palette(uint8_t(palette));
            for (uint8_t i = 0; i < n; ++i)
            {
                Bird& b = birds_[i];
                const int16_t ox = b.x;
                const int16_t oy = b.y;
                fly(b, sim);
                // Stay clear of the rainbow's red end: red is the predator's.
                draw(f, ox, oy, b, p(uint8_t(i * 10 + 50)));
            }
            if (hunt)
            {
                const int16_t ox = hawk_.x;
                const int16_t oy = hawk_.y;
                fly(hawk_, sim);
                draw(f, ox, oy, hawk_, CRGB(255, 0, 0));
                core::discWu(f, hawk_.x, hawk_.y, core::q8(1.0), CRGB(255, 10, 0), core::Blend::Max);
            }
            fresh_ = false;
        }

    private:
        void steer(uint8_t i, uint8_t n, int32_t coh, bool loose, bool hunt, uint16_t dtMs)
        {
            Bird& b = birds_[i];
            int32_t sepX = 0, sepY = 0, avX = 0, avY = 0, cX = 0, cY = 0;
            uint8_t aligned = 0;
            uint8_t flock = 0;
            // Personal space, squared: 3 px, 4 when the flock is loose. On a
            // 16x16 lamp anything tighter packs ten birds into one blob.
            const int32_t sep2 = loose ? 16 * 256 : 9 * 256;
            for (uint8_t j = 0; j < n; ++j)
            {
                if (j == i) continue;
                const Bird& o = birds_[j];
                const int32_t dx = core::dxWrapQ8(int32_t(o.x) - b.x);
                const int32_t dy = int32_t(o.y) - b.y;
                const int32_t d2 = (dx * dx + dy * dy) >> 8; // Q8 px^2
                if (d2 < sep2)
                {
                    sepX -= dx;
                    sepY -= dy;
                }
                if (d2 < 25 * 256)
                {
                    avX += o.vx;
                    avY += o.vy;
                    ++aligned;
                }
                // Cohesion looks further than alignment: birds see the flock
                // from across half the matrix.
                if (d2 < 64 * 256)
                {
                    cX += dx;
                    cY += dy;
                    ++flock;
                }
            }
            // Accelerations, Q8 px/s^2.
            int32_t ax = sepX * 6;
            int32_t ay = sepY * 6;
            if (aligned != 0)
            {
                ax += (avX / aligned - b.vx) * 3 / 2;
                ay += (avY / aligned - b.vy) * 3 / 2;
            }
            if (flock != 0)
            {
                ax += (cX / flock) * coh / 256;
                ay += (cY / flock) * coh / 256;
            }
            if (hunt)
            {
                const int32_t dx = core::dxWrapQ8(int32_t(hawk_.x) - b.x);
                const int32_t dy = int32_t(hawk_.y) - b.y;
                const int32_t d = norm(dx, dy);
                if (d < 4 * 256)
                {
                    // Flee: harder the closer it is.
                    const int32_t k = (4 * 256 - d) / 32; // 0..32
                    ax -= dx * k / 4;
                    ay -= dy * k / 4;
                }
            }
            // A little restlessness, so a settled flock never flies in a
            // perfectly straight line.
            ax += nudgeX_[i] * 3;
            ay += nudgeY_[i] * 3;
            ay += edgeAvoid(b.y);

            int32_t vx = b.vx + dv(ax, dtMs);
            int32_t vy = b.vy + dv(ay, dtMs);
            limit(vx, vy, vMax_ / 2, vMax_);
            b.vx = int16_t(vx);
            b.vy = int16_t(vy);
        }

        void chase(uint8_t n, uint16_t dtMs)
        {
            int32_t tx, ty;
            if (hunterHeld)
            {
                tx = core::dxWrapQ8(int32_t(hunterX) - hawk_.x);
                ty = int32_t(hunterY) - hawk_.y;
            }
            else
            {
                // The nearest bird.
                int32_t best = 0x7FFFFFFF;
                tx = ty = 0;
                for (uint8_t i = 0; i < n; ++i)
                {
                    const int32_t dx = core::dxWrapQ8(int32_t(birds_[i].x) - hawk_.x);
                    const int32_t dy = int32_t(birds_[i].y) - hawk_.y;
                    const int32_t d = norm(dx, dy);
                    if (d < best)
                    {
                        best = d;
                        tx = dx;
                        ty = dy;
                    }
                }
            }
            // A heavy, slower hunter: it turns wide and the birds outrun it.
            int32_t vx = hawk_.vx + dv(tx * 2, dtMs);
            int32_t vy = hawk_.vy + dv(ty * 2 + edgeAvoid(hawk_.y), dtMs);
            limit(vx, vy, vMax_ / 3, vMax_ * 3 / 4);
            hawk_.vx = int16_t(vx);
            hawk_.vy = int16_t(vy);
        }

        static void limit(int32_t& vx, int32_t& vy, int32_t lo, int32_t hi)
        {
            const int32_t s = norm(vx, vy);
            if (s > hi)
            {
                vx = vx * hi / s;
                vy = vy * hi / s;
            }
            else if (s < lo && s > 0)
            {
                vx = vx * lo / s;
                vy = vy * lo / s;
            }
        }

        // A short line from the last position keeps the trail continuous;
        // across the joint it starts a step back, the short way round.
        void draw(core::Frame& f, int16_t ox, int16_t oy, const Bird& b, CRGB c) const
        {
            const int32_t jx = core::dxWrapQ8(int32_t(b.x) - ox);
            const int32_t jy = int32_t(b.y) - oy;
            if (!fresh_ && jx < 256 && jx > -256 && jy < 256 && jy > -256 && (jx != 0 || jy != 0))
                core::lineWu(f, b.x - jx, oy, b.x, b.y, c, core::Blend::Max);
            // Max: birds that pass close stay their own colour instead of
            // adding up to a white blob.
            core::pointWu(f, b.x, b.y, c, core::Blend::Max);
        }

        Bird birds_[kMaxBirds] = {};
        Bird hawk_ = {};
        int8_t nudgeX_[kMaxBirds] = {};
        int8_t nudgeY_[kMaxBirds] = {};
        uint16_t nudgeMs_ = 0;
        int32_t vMax_ = 0;
        int16_t speedSeen_ = -1;
        bool fresh_ = true;
    };
}

REGISTER_EFFECT(Flock, "Стая", Particles)
