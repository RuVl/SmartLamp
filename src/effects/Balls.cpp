// Bouncing balls: each ball is dropped on the floor of the lamp, bounces
// lower and lower as it loses energy, and when it has nearly stopped it is
// kicked back up to the top with a new bounciness. They leave fading tails.
// «Без границ»: the balls also fly sideways, so they hop round the lamp in
// arcs and get an occasional sideways kick from the floor.
//
// Idea: SottNick's «Мячики» (after Daniel Wilson's BouncingBalls2014) and
// «Мячики без границ» (after Jason Coon's Aurora "Bounce"). Own
// implementation: Q8.8 integer kinematics on the effect's clock, not
// millis() since the last bounce.
//
// The lamp is a tube, so there are no side walls to bounce off: a ball that
// moves sideways goes round through the joint (core::wrapQ8), and the floor
// is the only thing it bounces on. In the plain mode a lively ball sometimes
// hops over to the next column - also through the joint.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMaxBalls = 16;

    // Gravity in Q8.8 px/s^2 at time scale 1: a ball dropped from the top
    // reaches the floor in about 0.45 s - the original's one metre in 9.8 m/s^2.
    constexpr int32_t kG = 148 * 256;

    // Rate (Q8.8 per second) over a Q8 number of milliseconds -> Q8.8.
    // 1049 / 2^28 is 1 / (1000 x 256), rounded.
    inline int32_t over(int32_t rate, uint32_t dtQ8)
    {
        return int32_t((int64_t(rate) * dtQ8 * 1049 + (int64_t(1) << 27)) >> 28);
    }

    struct Ball
    {
        int16_t x;   // Q8.8 column, 0..16 px
        int16_t y;   // Q8.8 height above the floor row
        int16_t vx;  // Q8.8 px/s
        int16_t vy;  // Q8.8 px/s, + is up
        int16_t px;  // where it was drawn last frame, Q8.8
        int16_t py;
        uint8_t hue;
        uint8_t cor; // bounciness: speed kept on a bounce, /256
        int8_t hop;  // plain mode: column it is hopping to, -1 when not
    };

    struct Balls final : core::Effect
    {
        PARAM(count, "Количество", 1, kMaxBalls, 7);
        PARAM(speed, "Скорость", 1, 100, 45);
        PARAM(tail, "Хвосты", 0, 100, 45);
        PARAM(white, "Белые", core::Switch{false});
        PARAM(mode, "Режим", core::Select{FSTR("Мячики;Без границ"), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            h_ = f.height();
            reset();
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (uint8_t(count) != n_ || uint8_t(mode) != modeSeen_) reset();
            if (speed != speedSeen_)
            {
                speedSeen_ = speed;
                // Time runs slower than the original's real-world metre: at 1
                // a slow dribble, at 100 a little faster than real balls.
                scale_ = uint16_t(core::sliderMapF(speedSeen_, 0.22f, 1.5f) * 256.0f);
            }
            if (tail != tailSeen_)
            {
                tailSeen_ = tail;
                // 0: no tail at all; 100: a long comet's tail.
                fade_ = uint8_t(core::expMap(tailSeen_, 0, 100, 200, 7));
            }

            f.fade(core::dtFade(dtMs, fade_));
            const bool free = modeSeen_ == 1;

            // A stalled frame (flash write, WiFi) moves the balls on by at most
            // 50 ms, so no ball tunnels through the floor and out of the picture.
            const uint16_t dt = dtMs > 50 ? 50 : dtMs;
            const uint32_t sim = uint32_t(dt) * scale_; // Q8 ms of simulated time
            const auto hueShift = uint8_t(hue_.advance(dtMs, 45) >> 8);
            const bool mono = white.on();

            for (uint8_t i = 0; i < n_; ++i)
            {
                Ball& b = balls_[i];
                if (free) flyFree(b, sim);
                else bounce(b, sim);
                const CRGB c = mono ? CRGB(255, 255, 255) : CRGB(CHSV(uint8_t(b.hue + hueShift), 255, 255));
                draw(f, b, c);
            }
            fresh_ = false;
        }

    private:
        // Speed at the floor of a ball dropped from the top row.
        // v^2 = 2 g h; Q8.8 x Q8.8 is Q16.16, and its root is Q8.8 again.
        int32_t v0() const { return int32_t(core::isqrt32(uint32_t(2 * kG) * uint32_t((h_ - 1) * 256))); }

        void reset()
        {
            n_ = uint8_t(count);
            modeSeen_ = uint8_t(mode);
            // Spread round the lamp, so a handful of balls do not share columns.
            const uint8_t turn = random8(16);
            for (uint8_t i = 0; i < n_; ++i)
            {
                Ball& b = balls_[i];
                const uint8_t col = uint8_t((turn + i * 16 / n_) & 15);
                b.x = int16_t(col << 8);
                // Start at different heights and so out of step.
                b.y = int16_t(random16(uint16_t((h_ - 1) << 8)));
                b.vx = 0;
                b.vy = 0;
                b.hue = uint8_t(i * 256 / n_ + random8(24));
                b.cor = uint8_t(200 + random8(30));
                b.hop = -1;
                if (modeSeen_ == 1) b.vx = sideways();
                b.px = b.x;
                b.py = b.y;
            }
            fresh_ = true;
        }

        // A random sideways speed for the free mode, either way round.
        static int16_t sideways()
        {
            const auto v = int16_t(160 + random16(700)); // 0.6..3.4 px/s
            return random8(2) != 0 ? v : int16_t(-v);
        }

        // Plain mode: up and down in its column. Each bounce keeps `cor` of the
        // speed; a ball that has nearly stopped is kicked to the top again with
        // a new bounciness. The bounciest ones may hop to a neighbour column on
        // that first arc (the original's sideways step, but gliding).
        void bounce(Ball& b, uint32_t sim)
        {
            b.vy = int16_t(b.vy - over(kG, sim));
            b.y = int16_t(b.y + over(b.vy, sim));
            if (b.hop >= 0) b.x = int16_t(core::wrapQ8(b.x + over(b.vx, sim)));
            if (b.y >= 0) return;

            b.y = int16_t(-b.y);
            int32_t v = (int32_t(-b.vy) * b.cor) >> 8;
            if (b.hop >= 0) // landed: settle exactly on the new column
            {
                b.x = int16_t(b.hop << 8);
                b.vx = 0;
                b.hop = -1;
            }
            const int32_t top = v0();
            if (v < top / 8)
            {
                v = top;
                // Mostly bouncy balls, sometimes a dead one: 0.50..0.90.
                b.cor = uint8_t(230 - random8(4) * random8(32));
                if (b.cor >= 215 && random8(3) == 0)
                {
                    // The arc lasts 2 v0 / g: one column over it is g / 2 v0.
                    const int8_t dir = (b.hue & 1) != 0 ? 1 : -1;
                    b.hop = int8_t(core::wrapX((b.x >> 8) + dir));
                    b.vx = int16_t(dir * (256 * kG / (2 * top)));
                }
            }
            b.vy = int16_t(v);
        }

        // Free mode: the balls fly sideways too and lose a little of that on
        // every bounce. Now and then - or when it has run down - the floor
        // kicks a ball up and sideways again; the roof is a ceiling.
        void flyFree(Ball& b, uint32_t sim)
        {
            b.vy = int16_t(b.vy - over(kG, sim));
            b.y = int16_t(b.y + over(b.vy, sim));
            b.x = int16_t(core::wrapQ8(b.x + over(b.vx, sim)));
            const int16_t roof = int16_t((h_ - 1) << 8);
            if (b.y > roof)
            {
                b.y = int16_t(2 * roof - b.y);
                b.vy = int16_t(-b.vy);
            }
            if (b.y >= 0) return;

            b.y = int16_t(-b.y);
            int32_t v = (int32_t(-b.vy) * 235) >> 8;
            b.vx = int16_t((int32_t(b.vx) * 230) >> 8);
            const int32_t top = v0();
            if (v < top / 3 || random8() < 20)
            {
                // A kick of 70..100 % of the drop speed: a hop of half to the
                // full height of the lamp.
                v = (top * (180 + random8(76))) >> 8;
                b.vx = sideways();
            }
            b.vy = int16_t(v);
        }

        // A ball is one bright pixel. Between pixels its light is split as in a
        // Wu dot, but scaled so the nearest pixel is at full brightness: a ball
        // crossing a row stays as bright as one sitting on it, and a ball in
        // its own column stays one column wide. When it moved more than a pixel
        // since the last frame, a dimmer line joins the two so a fast ball is a
        // streak, not a row of beads.
        void draw(core::Frame& f, Ball& b, CRGB c)
        {
            const core::Q8 x = b.x;
            const core::Q8 y = b.y;
            const core::Q8 x0 = x - core::dxWrapQ8(x - b.px);
            const core::Q8 y0 = b.py;
            b.px = b.x;
            b.py = b.y;
            const core::Q8 dy = y > y0 ? y - y0 : y0 - y;
            const core::Q8 dx = x > x0 ? x - x0 : x0 - x;
            if (!fresh_ && (dx >= 256 || dy >= 256))
            {
                CRGB s = c;
                s.nscale8(150);
                core::lineWu(f, x0, y0, x, y, s, core::Blend::Max);
            }
            dot(f, x, y, c);
        }

        static void dot(core::Frame& f, core::Q8 x, core::Q8 y, CRGB c)
        {
            const int32_t ix = core::q8Floor(x);
            const int32_t iy = core::q8Floor(y);
            const uint16_t fx = core::q8Frac(x);
            const uint16_t fy = core::q8Frac(y);
            const uint16_t wx[2] = {uint16_t(256 - fx), fx};
            const uint16_t wy[2] = {uint16_t(256 - fy), fy};
            const uint16_t mx = wx[0] > wx[1] ? wx[0] : wx[1];
            const uint16_t my = wy[0] > wy[1] ? wy[0] : wy[1];
            for (uint8_t j = 0; j < 2; ++j)
            {
                if (wy[j] == 0) continue;
                for (uint8_t i = 0; i < 2; ++i)
                {
                    if (wx[i] == 0) continue;
                    // Each axis normalised to its larger share: 256 for the nearest pixel.
                    const uint32_t w = (uint32_t(wx[i]) * 256 / mx) * (uint32_t(wy[j]) * 256 / my) >> 8;
                    core::plot(f, core::wrapX(ix + i), iy + j, c, core::Blend::Max, uint16_t(w));
                }
            }
        }

        Ball balls_[kMaxBalls] = {};
        core::Phase hue_;
        int16_t speedSeen_ = -1;
        int16_t tailSeen_ = -1;
        uint16_t scale_ = 160; // simulated time per real time, Q8
        uint8_t fade_ = 40;
        uint8_t n_ = 0;
        uint8_t modeSeen_ = 0;
        uint8_t h_ = 16;
        bool fresh_ = true;
    };
}

REGISTER_EFFECT(Balls, "Мячики", Particles)
