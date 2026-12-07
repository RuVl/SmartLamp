// Hyperjump: flying through a field of stars. Each star has a fixed place in
// 3D and the viewer moves towards it; the perspective division makes far
// stars crawl out of the vanishing point and near ones rush past. Each star
// is drawn as a line from where it was a moment ago, so at low speed they are
// dots and at high speed warp streaks. «Прыжок» throws the ship into warp,
// and the stick steers the flight.
//
// The lamp is a tube, and this is a view: the vanishing point stays on the
// front and the stars rush out round both sides. They fade over the last
// 3 px before the joint, so the back of the lamp, where the two sides meet,
// is quiet sky instead of streaks cut off against each other.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMaxStars = 32;
    constexpr uint16_t kFar = 1400;  // spawn depth: close enough that a new star already drifts
    constexpr uint16_t kNear = 48;   // a star this close has left the screen anyway
    constexpr int32_t kFocal = 10240; // Q8 px per world unit at depth 1: a far star sits up to 5 px off centre
    constexpr uint16_t kJumpMs = 1200;
    constexpr uint16_t kCalmMs = 2500;

    struct Star
    {
        int8_t x, y; // world position across the flight
        uint16_t z;  // depth ahead
    };

    struct Hyperjump final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 55);
        PARAM(count, "Звёзды", 12, kMaxStars, 24); // 8 left the lamp nearly black (bright 0.026)
        PARAM(colored, "Цветные", core::Switch{true});
        PARAM(jumpButton, "Прыжок", core::Button{});
        // Where the flight is heading: shifts the vanishing point and the
        // camera, so near stars sweep past more than far ones. Released, a
        // slow drift steers.
        PARAM(helm, "Руль", core::Joystick{core::Joystick::Spring});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (Star& s : stars_)
            {
                respawn(s);
                s.z = uint16_t(kNear + random16(kFar - kNear)); // spread through the volume at start
            }
            jumpMs_ = 0;
            calmMs_ = 0;
        }

        // The jump: speed climbs steeply for ~1 s, a white flash, then the
        // ship drops out into a slow field and picks up speed again.
        void jump()
        {
            if (jumpMs_ == 0 && calmMs_ == 0) jumpMs_ = 1;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (speed != speedSeen_)
            {
                speedSeen_ = speed;
                // 3000 at 100 was close to a strobe (0.018): streaks a
                // third of the lamp long, redrawn every frame.
                zPerSec_ = core::sliderMapF(speedSeen_, 150.0f, 2400.0f);
            }
            if (jumpButton.pressed()) jump();
            steer(dtMs);

            // Flight never advances more than 50 ms a frame: after a hitch
            // the stars resume instead of all leaping past at once.
            const uint16_t sim = dtMs > 50 ? 50 : dtMs;
            const float v = zPerSec_ * jumpFactor(dtMs);
            // Depth travelled this frame, Q4 for slow speeds.
            dz16_ += uint32_t(v * 16.0f * float(sim) / 1000.0f);
            const auto dz = uint16_t(dz16_ >> 4);
            dz16_ &= 15;
            // The streak spans the last ~250 ms of flight, at least a frame:
            // at warp speed a star crosses the matrix in a few frames, and only
            // a continuous streak keeps that from reading as a flicker. Shorter
            // streaks left a 16x16 field of stubby dots: grey speckle.
            const auto streak = uint16_t(v * 0.25f + float(dz));

            // A short afterglow, so a slow star is a dot with a faint wake
            // rather than a grey speckle.
            f.fade(core::dtFade(dtMs, 90));

            const core::Q8 cx = core::q8(7.5) + steerX * 2 * 256 / 100;
            const core::Q8 cy = core::q8(7.5) + steerY * 2 * 256 / 100;
            const uint8_t n = uint8_t(count);
            const bool tint = colored.on();
            for (uint8_t i = 0; i < n && i < kMaxStars; ++i)
            {
                Star& s = stars_[i];
                s.z = s.z > kNear + dz ? uint16_t(s.z - dz) : kNear;
                core::Q8 x1, y1;
                if (s.z <= kNear || !project(s, s.z, cx, cy, x1, y1))
                {
                    respawn(s);
                    continue;
                }
                core::Q8 x0, y0;
                const uint32_t back = uint32_t(s.z) + streak;
                project(s, uint16_t(back > 65535 ? 65535 : back), cx, cy, x0, y0);

                // Brightness rises with nearness, squared, so distant stars
                // are faint pinpricks and the near ones blaze.
                const uint8_t near = uint8_t(255 - uint32_t(s.z) * 255 / kFar);
                const uint8_t bri = qadd8(scale8(near, near), near >> 2);
                // Tinted stars keep a pale core and stay in the blue-violet-pink
                // band of a nebula: full-saturation rainbow stars read as
                // confetti and look half as bright.
                CRGB c = tint ? CRGB(CHSV(uint8_t(150 + (i * 37) % 90), 140, qadd8(bri, bri >> 1)))
                                    : starColour(i, bri);
                const uint8_t rim = backFade(x1, f.width());
                if (rim != 255) c.nscale8_video(rim);
                core::lineWu(f, x0, y0, x1, y1, c);
                core::pointWu(f, x1, y1, c);
            }

            if (flash_ != 0)
            {
                // The flash fades over a few hundred ms instead of blinking.
                for (uint16_t i = 0; i < f.count(); ++i) f[i] += CRGB(flash_, flash_, flash_);
                flash_ = scale8(flash_, uint8_t(255 - core::dtFade(dtMs, 14)));
            }
        }

    private:
        // The stick while it is deflected, else a slow wander; either way
        // the heading eases there, so letting go is a turn, not a jump.
        void steer(uint16_t dtMs)
        {
            int32_t tx, ty;
            if (helm.x() != 0 || helm.y() != 0)
            {
                tx = helm.x();
                ty = helm.y();
            }
            else
            {
                tx = (int32_t(driftX_.advance(dtMs, 60)) - 32768) * 35 / 32768;
                ty = (int32_t(driftY_.advance(dtMs, 45)) - 32768) * 35 / 32768;
            }
            const int32_t k = dtMs >= 300 ? 256 : int32_t(dtMs) * 256 / 300;
            steerQ4X_ = int16_t(steerQ4X_ + (tx * 16 - steerQ4X_) * k / 256);
            steerQ4Y_ = int16_t(steerQ4Y_ + (ty * 16 - steerQ4Y_) * k / 256);
            steerX = int8_t(steerQ4X_ / 16);
            steerY = int8_t(steerQ4Y_ / 16);
        }

        // 255 on the front, falling to 0 at the joint (x = -0.5, the same
        // place as x = width - 0.5) over the last kBackFade.
        static uint8_t backFade(core::Q8 x, uint8_t w)
        {
            constexpr core::Q8 kBackFade = core::q8(3);
            const core::Q8 left = x + core::q8(0.5);
            const core::Q8 right = core::q8(w) - core::q8(0.5) - x;
            const core::Q8 d = left < right ? left : right;
            if (d <= 0) return 0;
            if (d >= kBackFade) return 255;
            return uint8_t(d * 255 / kBackFade);
        }

        // White, pale blue or pale yellow, as real stars are.
        static CRGB starColour(uint8_t i, uint8_t bri)
        {
            switch (i % 5)
            {
            case 1: return CRGB(scale8(bri, 170), scale8(bri, 200), bri);
            case 3: return CRGB(bri, scale8(bri, 220), scale8(bri, 150));
            default: return CRGB(bri, bri, bri);
            }
        }

        void respawn(Star& s) const
        {
            // Not dead ahead: a star at the vanishing point never moves.
            do
            {
                s.x = int8_t(random8());
                s.y = int8_t(random8());
            } while (abs(s.x) + abs(s.y) < 24);
            s.z = uint16_t(kFar - random8(64));
        }

        bool project(const Star& s, uint16_t z, core::Q8 cx, core::Q8 cy, core::Q8& x, core::Q8& y) const
        {
            // The camera slides with the steering: near stars shift more.
            const int32_t wx = int32_t(s.x) - steerX / 4;
            const int32_t wy = int32_t(s.y) - steerY / 4;
            x = cx + wx * kFocal / z;
            y = cy + wy * kFocal / z;
            return x > -core::q8(1) && x < core::q8(16) && y > -core::q8(1) && y < core::q8(16);
        }

        // Speed multiplier for the jump sequence, 1 outside it.
        float jumpFactor(uint16_t dtMs)
        {
            if (jumpMs_ != 0)
            {
                jumpMs_ = uint16_t(jumpMs_ + dtMs);
                if (jumpMs_ < kJumpMs)
                {
                    const float t = float(jumpMs_) / kJumpMs;
                    return 1.0f + 40.0f * t * t * t;
                }
                jumpMs_ = 0;
                calmMs_ = 1;
                flash_ = 150;
            }
            if (calmMs_ != 0)
            {
                calmMs_ = uint16_t(calmMs_ + dtMs);
                if (calmMs_ >= kCalmMs) calmMs_ = 0;
                else return 0.15f + 0.85f * float(calmMs_) / kCalmMs;
            }
            return 1.0f;
        }

        Star stars_[kMaxStars] = {};
        int8_t steerX = 0; // heading, -100..100
        int8_t steerY = 0;
        int16_t steerQ4X_ = 0; // the same in sixteenths, so slow easing does not stall
        int16_t steerQ4Y_ = 0;
        core::Drift driftX_;
        core::Drift driftY_;
        float zPerSec_ = 0.0f;
        uint32_t dz16_ = 0;
        uint16_t jumpMs_ = 0;
        uint16_t calmMs_ = 0;
        int16_t speedSeen_ = -1;
        uint8_t flash_ = 0;
    };
}

REGISTER_EFFECT(Hyperjump, "Гиперпрыжок", Space)
