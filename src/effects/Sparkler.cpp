// Sparkler: a white-hot point spitting showers of short sparks that arc
// down under gravity, cooling from white to their colour and dying. The point
// can wander on a slow Lissajous path. "Фея" is the gentle variant: a bright
// fairy flies around and leaves slow, twinkling pixie dust behind her.
//
// Idea: FireLamp's EffectBengalL, Stepko's sparkler, SottNick's Фея. Own
// implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/Flash.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kSparks = 48;

    struct Spark
    {
        int16_t x, y;   // Q8 px
        int16_t vx, vy; // Q8 px/s
        uint8_t life;   // 0 = free; counts down, and the spark cools as it does
        uint8_t decay;  // life lost per second / 4
    };

    // v (Q8 px/s) over dt ms -> Q8 px, rounded: 1049 / 2^20 is 1/1000.
    inline int32_t travel(int32_t v, uint16_t dtMs) { return (v * dtMs * 1049 + (int32_t(1) << 19)) >> 20; }

    struct Sparkler final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 50);
        PARAM(move, "Движение", core::Switch{true});
        PARAM(mode, "Вид", core::Select{FSTR("Бенгальский;Фея"), 0});
        PARAM(palette, "Палитра", core::Select{FSTR("Золото;Радуга;Лёд"), 0});

        // Where the sparkler is, Q8 px. Something else (a joystick) can hold
        // it there by setting emitHeld; otherwise it follows its own path.
        bool emitHeld = false;
        int16_t emitX = int16_t(7.5 * 256);
        int16_t emitY = int16_t(8 * 256);

        void begin(core::Frame& f) override
        {
            f.clear();
            for (Spark& s : sparks_) s.life = 0;
            prevX_ = emitX;
            prevY_ = emitY;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (speed != speedSeen_)
            {
                speedSeen_ = speed;
                pace_ = uint16_t(core::sliderMapF(speedSeen_, 0.4f, 2.5f) * 256.0f);
            }
            // Simulated time: the speed slider runs the whole scene faster.
            const auto dt = uint16_t((uint32_t(dtMs) * pace_) >> 8);
            const bool fairy = uint8_t(mode) == 1;

            if (!emitHeld) path(dt, fairy);
            // The emitter's own velocity, for the fairy's dust.
            const int32_t evx = dt != 0 ? (int32_t(emitX) - prevX_) * 1000 / dt : 0;
            const int32_t evy = dt != 0 ? (int32_t(emitY) - prevY_) * 1000 / dt : 0;

            f.fade(core::dtFade(dtMs, fairy ? 22 : 48));

            // New sparks at a steady rate, whatever the frame rate.
            spawnAcc_ = uint16_t(spawnAcc_ + dt * (fairy ? 40 : 75));
            while (spawnAcc_ >= 1000)
            {
                spawnAcc_ = uint16_t(spawnAcc_ - 1000);
                spawn(fairy, evx, evy);
            }

            const int16_t g = fairy ? 3 * 256 : 22 * 256; // px/s^2, Q8
            for (uint8_t i = 0; i < kSparks; ++i)
            {
                Spark& s = sparks_[i];
                if (s.life == 0) continue;
                const int16_t ox = s.x;
                const int16_t oy = s.y;
                s.vy = int16_t(s.vy - travel(g, dt));
                s.vx = int16_t(s.vx - travel(s.vx, dt)); // drag, 1/s
                s.x = int16_t(s.x + travel(s.vx, dt));
                s.y = int16_t(s.y + travel(s.vy, dt));
                const uint32_t lost = uint32_t(s.decay) * 4 * dt;
                uint16_t drop = uint16_t(lost / 1000);
                if (random16(1000) < lost % 1000) ++drop;
                if (drop >= s.life || s.y < -512)
                {
                    s.life = 0;
                    continue;
                }
                s.life = uint8_t(s.life - drop);
                const CRGB c = colour(s, i, fairy);
                if (ox != s.x || oy != s.y) core::lineWu(f, ox, oy, s.x, s.y, c);
                else core::pointWu(f, s.x, s.y, c);
            }

            // The source itself: a hot core that flickers a little.
            const uint8_t hot = random8(190, 255);
            if (fairy)
            {
                core::discWu(f, emitX, emitY, core::q8(1.0), CRGB(hot, hot, scale8(hot, 230)), core::Blend::Max);
            }
            else
            {
                core::discWu(f, emitX, emitY, core::q8(0.9), CRGB(hot, scale8(hot, 230), scale8(hot, 170)),
                             core::Blend::Max);
            }
            prevX_ = emitX;
            prevY_ = emitY;
        }

    private:
        // A slow Lissajous wander, or a gentle hover when "Движение" is off.
        void path(uint16_t dt, bool fairy)
        {
            const bool roam = move.on();
            const uint16_t ax = pathX_.advance(dt, fairy ? 170 : 110);
            const uint16_t ay = pathY_.advance(dt, fairy ? 240 : 160);
            const core::Q8 spanX = roam ? core::q8(4.5) : core::q8(0.4);
            const core::Q8 spanY = roam ? core::q8(3.5) : core::q8(0.4);
            emitX = int16_t(core::q8(7.5) + core::q8Sin(ax, spanX));
            emitY = int16_t(core::q8(8.5) + core::q8Sin(ay, spanY));
        }

        void spawn(bool fairy, int32_t evx, int32_t evy)
        {
            for (Spark& s : sparks_)
            {
                if (s.life != 0) continue;
                s.x = emitX;
                s.y = emitY;
                if (fairy)
                {
                    // Dust is shed behind her, slowly, with a little scatter.
                    s.vx = int16_t(-evx / 3 + (int32_t(random8()) - 128) * 3);
                    s.vy = int16_t(-evy / 3 + (int32_t(random8()) - 128) * 3);
                    s.decay = random8(16, 32);
                }
                else
                {
                    // Mostly up and out, so the sparks arc over and fall.
                    s.vx = int16_t((int32_t(random8()) - 128) * 22);
                    s.vy = int16_t((int32_t(random8()) - 90) * 22);
                    s.decay = random8(75, 130);
                }
                s.life = 255;
                s.x = int16_t(s.x + (s.vx >> 5));
                s.y = int16_t(s.y + (s.vy >> 5));
                return;
            }
        }

        CRGB colour(const Spark& s, uint8_t i, bool fairy) const
        {
            uint8_t hue;
            switch (uint8_t(palette))
            {
            case 1: hue = uint8_t(i * 37); break; // a colour per spark
            case 2: hue = 150; break;
            default: hue = 34; break;
            }
            const uint8_t l = s.life;
            // White when fresh, its colour as it cools.
            const uint8_t sat = l > 200 ? uint8_t((255 - l) * 7 / 2) : 195;
            uint8_t val = l > 100 ? 255 : uint8_t(l * 5 / 2);
            if (fairy) val = scale8(val, random8(110, 255)); // twinkle
            return CHSV(hue, sat, val);
        }

        Spark sparks_[kSparks] = {};
        core::Phase pathX_;
        core::Phase pathY_;
        int16_t prevX_ = 0;
        int16_t prevY_ = 0;
        uint16_t pace_ = 256;
        uint16_t spawnAcc_ = 0;
        int16_t speedSeen_ = -1;
    };
}

REGISTER_EFFECT(Sparkler, "Бенгальский огонь", Particles)
