// Sparkler: a white-hot point spitting showers of short sparks that arc
// down under gravity, cooling from white to their colour and dying. The point
// can wander on a slow Lissajous path. "Фея" is the gentle variant: a bright
// fairy flies around and leaves slow, twinkling pixie dust behind her.
//
// Idea: FireLamp's EffectBengalL, Stepko's sparkler, SottNick's Фея. Own
// implementation.
//
// The lamp is a cylinder: when it roams, the sparkler circles round the lamp
// with a wobble rather than bouncing between two sides that do not exist,
// and its sparks fly through the joint (core/Draw.h wraps x).

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Flash.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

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
    // 64-bit: v x dt x 1049 leaves int32 within a few hundred ms.
    inline int32_t travel(int32_t v, uint16_t dtMs)
    {
        return int32_t((int64_t(v) * dtMs * 1049 + (int64_t(1) << 19)) >> 20);
    }

    // Simulated time per frame never exceeds this: after a long hitch the
    // scene resumes instead of every spark leaping a second ahead at once.
    constexpr uint16_t kMaxStepMs = 64;

    struct Sparkler final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 50);
        PARAM(move, "Движение", core::Switch{true});
        PARAM(mode, "Вид", core::Select{FSTR("Бенгальский;Фея"), 0});
        PARAM(palette, "Палитра", core::Select{FSTR("Золото;Радуга;Лёд"), 0});
        // While deflected the stick holds the sparkler; released, it goes
        // back to its own path.
        PARAM(hand, "Огонь в руке", core::Joystick{core::Joystick::Spring});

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
                pace_ = uint16_t(core::sliderMapF(speedSeen_, 0.6f, 2.5f) * 256.0f);
            }
            // Simulated time: the speed slider runs the whole scene faster.
            const uint32_t sim = (uint32_t(dtMs) * pace_) >> 8;
            const auto dt = uint16_t(sim > kMaxStepMs ? kMaxStepMs : sim);
            const bool fairy = uint8_t(mode) == 1;

            place(dtMs, dt, fairy);
            // The emitter's own velocity, for the fairy's dust; the short way
            // round, or crossing the joint would read as a leap.
            const int32_t evx = dt != 0 ? core::dxWrapQ8(int32_t(emitX) - prevX_) * 1000 / dt : 0;
            const int32_t evy = dt != 0 ? (int32_t(emitY) - prevY_) * 1000 / dt : 0;

            f.fade(core::dtFade(dtMs, fairy ? 22 : 48));

            // New sparks at a steady rate, whatever the frame rate.
            spawnAcc_ = uint16_t(spawnAcc_ + dt * (fairy ? 40 : 55));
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
                if (fairy)
                {
                    if (ox != s.x || oy != s.y) core::lineWu(f, ox, oy, s.x, s.y, c);
                    else core::pointWu(f, s.x, s.y, c);
                }
                else
                {
                    // A spark is a short ray: the last 50 ms of its flight.
                    core::lineWu(f, s.x - s.vx / 20, s.y - s.vy / 20, s.x, s.y, c);
                }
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
        // The stick while it is deflected; otherwise a slow orbit round the
        // lamp with a Lissajous wobble, or a gentle hover on the front when
        // "Движение" is off. The sparkler eases to the target the short way
        // round, so letting go of the stick is a glide, not a jump.
        void place(uint16_t dtMs, uint16_t dt, bool fairy)
        {
            const bool roam = move.on();
            // Once round in ~14 s (~11 s for the fairy).
            const uint16_t around = orbit_.advance(roam ? dt : 0, fairy ? 90 : 70);
            const uint16_t ax = pathX_.advance(dt, fairy ? 170 : 110);
            const uint16_t ay = pathY_.advance(dt, fairy ? 240 : 160);
            int32_t tx, ty;
            const int8_t jx = hand.x();
            const int8_t jy = hand.y();
            if (jx != 0 || jy != 0)
            {
                tx = core::q8(7.5) + int32_t(jx) * core::q8(7) / 100;
                ty = core::q8(7.5) + int32_t(jy) * core::q8(7) / 100;
            }
            else
            {
                const core::Q8 spanX = roam ? core::q8(2.0) : core::q8(0.4);
                const core::Q8 spanY = roam ? core::q8(3.5) : core::q8(0.4);
                tx = core::q8(7.5) + (roam ? int32_t(around) * MATRIX_WIDTH / 256 : 0) + core::q8Sin(ax, spanX);
                ty = core::q8(8.5) + core::q8Sin(ay, spanY);
            }
            const int32_t k = dtMs >= 80 ? 256 : int32_t(dtMs) * 256 / 80;
            emitX = int16_t(core::wrapQ8(emitX + core::dxWrapQ8(tx - emitX) * k / 256));
            emitY = int16_t(emitY + (ty - emitY) * k / 256);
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
                    // A ray in any direction at 12..20 px/s, a little upward
                    // so the shower arcs over; short-lived, so the rays read
                    // as rays and not as a ball of dots.
                    const uint8_t a = random8();
                    const int32_t v = random8(12, 20) * 2; // Q8 px/s / 128
                    s.vx = int16_t((int32_t(core::icos8(a)) - 128) * v);
                    s.vy = int16_t((int32_t(core::isin8(a)) - 128) * v + 3 * 256);
                    s.decay = random8(142, 255);
                }
                s.life = 255;
                s.x = int16_t(s.x + (s.vx >> 5));
                s.y = int16_t(s.y + (s.vy >> 5));
                return;
            }
        }

        CRGB colour(const Spark& s, uint8_t i, bool fairy) const
        {
            // Cooling: white when fresh, then the colour deepens and slides
            // (gold to orange-red, ice to deep blue) and the last 40 % fades.
            const uint8_t l = s.life;
            const auto age = uint8_t(255 - l);
            uint8_t hue;
            switch (uint8_t(palette))
            {
            case 1: hue = uint8_t(i * 37); break; // a colour per spark
            case 2: hue = uint8_t(150 + scale8(age, 20)); break;
            default: hue = uint8_t(34 - scale8(age, 18)); break;
            }
            const uint8_t sat = age < 85 ? uint8_t(age * 3) : 255;
            uint8_t val = l > 102 ? 255 : uint8_t(l * 5 / 2);
            if (fairy) val = scale8(val, random8(110, 255)); // twinkle
            return CHSV(hue, sat, val);
        }

        int16_t emitX = int16_t(7.5 * 256); // Q8 px
        int16_t emitY = int16_t(8 * 256);
        Spark sparks_[kSparks] = {};
        core::Phase orbit_;
        core::Phase pathX_;
        core::Phase pathY_;
        int16_t prevX_ = 0;
        int16_t prevY_ = 0;
        uint16_t pace_ = 256;
        uint16_t spawnAcc_ = 0;
        int16_t speedSeen_ = -1;
    };
}

REGISTER_EFFECT(Sparkler, "Бенгальский огонь", Flame)
