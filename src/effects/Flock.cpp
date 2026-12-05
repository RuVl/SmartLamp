// Flock: Reynolds boids. Each bird steers away from birds that are too close,
// turns towards the heading of its neighbours and drifts towards their
// centre; together that is a flock that swirls, splits and regroups. A red
// predator hunts the nearest bird and scatters the flock when it comes close.
// The matrix is a torus: what flies out of one edge comes in at the other.
//
// After Aurora's PatternFlock (MIT), rewritten in fixed point.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMaxBirds = 16;
    constexpr int32_t kSide = 16 * 256; // world size, Q8 px

    struct Bird
    {
        int16_t x, y;   // Q8 px, 0..kSide
        int16_t vx, vy; // Q8 px/s
    };

    // Shortest offset on the torus.
    inline int32_t wrapDelta(int32_t d)
    {
        if (d > kSide / 2) return d - kSide;
        if (d < -kSide / 2) return d + kSide;
        return d;
    }

    inline int16_t wrapPos(int32_t p)
    {
        while (p < 0) p += kSide;
        while (p >= kSide) p -= kSide;
        return int16_t(p);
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
        PARAM(cohesion, "Сплочённость", 1, 100, 50);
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
                b.x = int16_t(random16(kSide));
                b.y = int16_t(random16(kSide));
                const uint8_t a = random8();
                b.vx = int16_t((int32_t(cos8(a)) - 128) * 8);
                b.vy = int16_t((int32_t(sin8(a)) - 128) * 8);
            }
            hawk_ = Bird{0, 0, 300, 200};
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
            const int32_t coh = (int32_t(cohesion) - 1) * 2 * 256 / 99; // 0..2 per s^2, Q8

            for (uint8_t i = 0; i < n; ++i) steer(i, n, coh, hunt, dtMs);
            if (hunt) chase(n, dtMs);

            f.fade(core::dtFade(dtMs, 40));
            const core::PaletteRef p = core::palette(uint8_t(palette));
            for (uint8_t i = 0; i < n; ++i)
            {
                Bird& b = birds_[i];
                const int16_t ox = b.x;
                const int16_t oy = b.y;
                b.x = wrapPos(b.x + b.vx * int32_t(dtMs) / 1000);
                b.y = wrapPos(b.y + b.vy * int32_t(dtMs) / 1000);
                // Stay clear of the rainbow's red end: red is the predator's.
                draw(f, ox, oy, b, p(uint8_t(i * 10 + 50)));
            }
            if (hunt)
            {
                const int16_t ox = hawk_.x;
                const int16_t oy = hawk_.y;
                hawk_.x = wrapPos(hawk_.x + hawk_.vx * int32_t(dtMs) / 1000);
                hawk_.y = wrapPos(hawk_.y + hawk_.vy * int32_t(dtMs) / 1000);
                draw(f, ox, oy, hawk_, CRGB(255, 0, 0));
                core::discWu(f, hawk_.x, hawk_.y, core::q8(1.0), CRGB(255, 10, 0), core::Blend::Max);
            }
            fresh_ = false;
        }

    private:
        void steer(uint8_t i, uint8_t n, int32_t coh, bool hunt, uint16_t dtMs)
        {
            Bird& b = birds_[i];
            int32_t sepX = 0, sepY = 0, avX = 0, avY = 0, cX = 0, cY = 0;
            uint8_t near = 0;
            for (uint8_t j = 0; j < n; ++j)
            {
                if (j == i) continue;
                const Bird& o = birds_[j];
                const int32_t dx = wrapDelta(int32_t(o.x) - b.x);
                const int32_t dy = wrapDelta(int32_t(o.y) - b.y);
                if (dx > 5 * 256 || dx < -5 * 256 || dy > 5 * 256 || dy < -5 * 256) continue;
                const int32_t d2 = (dx * dx + dy * dy) >> 8; // Q8 px^2
                if (d2 < 4 * 256)
                {
                    sepX -= dx;
                    sepY -= dy;
                }
                if (d2 < 25 * 256)
                {
                    avX += o.vx;
                    avY += o.vy;
                    cX += dx;
                    cY += dy;
                    ++near;
                }
            }
            // Accelerations, Q8 px/s^2.
            int32_t ax = sepX * 6;
            int32_t ay = sepY * 6;
            if (near != 0)
            {
                ax += (avX / near - b.vx) * 3 / 2;
                ay += (avY / near - b.vy) * 3 / 2;
                ax += (cX / near) * coh / 256;
                ay += (cY / near) * coh / 256;
            }
            if (hunt)
            {
                const int32_t dx = wrapDelta(int32_t(hawk_.x) - b.x);
                const int32_t dy = wrapDelta(int32_t(hawk_.y) - b.y);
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
            ax += (int32_t(random8()) - 128) * 3;
            ay += (int32_t(random8()) - 128) * 3;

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
                tx = wrapDelta(int32_t(hunterX) - hawk_.x);
                ty = wrapDelta(int32_t(hunterY) - hawk_.y);
            }
            else
            {
                // The nearest bird.
                int32_t best = 0x7FFFFFFF;
                tx = ty = 0;
                for (uint8_t i = 0; i < n; ++i)
                {
                    const int32_t dx = wrapDelta(int32_t(birds_[i].x) - hawk_.x);
                    const int32_t dy = wrapDelta(int32_t(birds_[i].y) - hawk_.y);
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
            int32_t vy = hawk_.vy + dv(ty * 2, dtMs);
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

        // A short line from the last position keeps the trail continuous,
        // unless the bird just wrapped round an edge.
        void draw(core::Frame& f, int16_t ox, int16_t oy, const Bird& b, CRGB c) const
        {
            const int32_t jx = int32_t(b.x) - ox;
            const int32_t jy = int32_t(b.y) - oy;
            if (!fresh_ && jx < 256 && jx > -256 && jy < 256 && jy > -256 && (jx != 0 || jy != 0))
                core::lineWu(f, ox, oy, b.x, b.y, c, core::Blend::Max);
            core::pointWu(f, b.x, b.y, c);
            // The edge: draw the copy on the far side as it crosses.
            if (b.x > kSide - 256) core::pointWu(f, b.x - kSide, b.y, c);
            if (b.y > kSide - 256) core::pointWu(f, b.x, b.y - kSide, c);
        }

        Bird birds_[kMaxBirds] = {};
        Bird hawk_ = {};
        int32_t vMax_ = 0;
        int16_t speedSeen_ = -1;
        bool fresh_ = true;
    };
}

REGISTER_EFFECT(Flock, "Стая", Particles)
