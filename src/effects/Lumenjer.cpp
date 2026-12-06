// Lumenjer: points of light wandering in short diagonal steps, painting
// trails that glow, blur and slowly fade - a long-exposure photograph of a
// firefly that cannot make up its mind. Each step goes one LED across and
// one up or down; each axis keeps its direction or flips with a one-in-three
// chance, so the path zigzags in runs. The colour walks through the palette
// as the light goes.
//
// The light glides from LED to LED rather than hopping, drawn as a Wu line
// from where it was a frame ago, so the trail is unbroken at any speed. It
// walks through the joint of the tube and turns back at the top and the
// bottom.
//
// Idea: SottNick's «Люменьер». Own implementation.

#include <math.h>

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
    constexpr uint8_t kMaxLights = 5;
    constexpr uint16_t kGlowMs = 33; // the trail is blurred and faded in steps this long

    struct Light
    {
        int8_t x, y;   // the LED it is leaving
        int8_t dx, dy; // the step it is taking, +-1 each
        int16_t px, py; // where it was drawn last frame, Q8 (x unfolded)
        uint8_t colour; // palette position
    };

    struct Lumenjer final : core::Effect
    {
        PARAM(count, "Количество", 1, kMaxLights, 3);
        PARAM(speed, "Скорость", 1, 100, 50);
        PARAM(tail, "Шлейф", 1, 100, 85);
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 1});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t i = 0; i < kMaxLights; ++i)
            {
                Light& l = lights_[i];
                l.x = int8_t(random8(f.width()));
                l.y = int8_t(random8(1, uint8_t(f.height() - 1)));
                l.dx = random8(2) ? 1 : -1;
                l.dy = random8(2) ? 1 : -1;
                l.px = int16_t(l.x << 8);
                l.py = int16_t(l.y << 8);
                l.colour = uint8_t(i * 51);
            }
            progress_ = 0;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (speed != speedSeen_ || tail != tailSeen_)
            {
                speedSeen_ = speed;
                tailSeen_ = tail;
                // Steps a second, Q8: three at 1, ~14 at 50, 60 at 100.
                rate_ = uint16_t(core::sliderMapF(speedSeen_, 3.0f, 60.0f) * 256.0f);
                // Fade per glow step: the trail lasts ~1 s at 1, ~5 s at 60,
                // 15 s at 100.
                const float lifeMs = core::sliderMapF(tailSeen_, 1000.0f, 15000.0f);
                // To 5 % over a lifetime: the trail holds its light longer
                // and only its far end goes dim (to 1 % the lamp was mostly
                // dark at the default).
                const float k = 256.0f * (1.0f - expf(-3.0f * kGlowMs / lifeMs));
                fade_ = uint8_t(k < 1.0f ? 1.0f : k);
            }
            const uint16_t dt = dtMs > 100 ? 100 : dtMs;

            glowMs_ = uint16_t(glowMs_ + dt);
            while (glowMs_ >= kGlowMs)
            {
                glowMs_ = uint16_t(glowMs_ - kGlowMs);
                f.fade(fade_);
                // A light blur: the trail glows, but stays a trail and not a
                // dim haze.
                core::blur2d(f, 5);
            }

            // All lights step together; progress is how far into the step they are.
            progress_ += uint32_t(rate_) * dt; // Q8 steps a second x ms
            const uint32_t oneStep = 256000u;  // one step in those units
            bool stepped = false;
            if (progress_ >= oneStep)
            {
                progress_ -= oneStep;
                if (progress_ >= oneStep) progress_ = 0; // after a stall, do not run on
                stepped = true;
            }
            const auto t = uint16_t((progress_ << 8) / oneStep); // 0..255 through the current step

            const core::PaletteRef p = core::palette(uint8_t(palette));
            const uint8_t n = uint8_t(count) < kMaxLights ? uint8_t(count) : kMaxLights;
            const int8_t top = int8_t(f.height() - 1);
            for (uint8_t i = 0; i < n; ++i)
            {
                Light& l = lights_[i];
                if (stepped) advance(l, top);
                const core::Q8 x = (int32_t(l.x) << 8) + l.dx * int32_t(t);
                const core::Q8 y = (int32_t(l.y) << 8) + l.dy * int32_t(t);
                // From last frame's point, the short way round the joint.
                const core::Q8 sx = x - core::dxWrapQ8(x - l.px);
                const CRGB c = p(uint8_t(l.colour + (t >> 6)), 255);
                // A Wu dot under Max: as it passes over an LED's centre that
                // LED reaches the full colour, so the trail is as bright as
                // the light. A line only bridges a gap a fast light leaves
                // (a short Wu line is dim by design).
                core::pointWu(f, x, y, c, core::Blend::Max);
                const int32_t gx = sx - x, gy = l.py - y;
                if (gx > 192 || gx < -192 || gy > 192 || gy < -192) core::lineWu(f, sx, l.py, x, y, c, core::Blend::Max);
                l.px = int16_t(core::wrapQ8(x));
                l.py = int16_t(y);
            }
        }

    private:
        static void advance(Light& l, int8_t top)
        {
            l.x = int8_t(core::wrapX(l.x + l.dx));
            l.y = int8_t(l.y + l.dy);
            l.colour = uint8_t(l.colour + 4);
            // Each axis keeps going, or turns with a one-in-three chance;
            // the floor and the ceiling turn it back.
            if (random8(3) == 0) l.dx = int8_t(-l.dx);
            if (random8(3) == 0) l.dy = int8_t(-l.dy);
            if (l.y + l.dy < 0 || l.y + l.dy > top) l.dy = int8_t(-l.dy);
        }

        Light lights_[kMaxLights] = {};
        uint32_t progress_ = 0;
        uint16_t rate_ = 256;
        uint16_t glowMs_ = 0;
        uint8_t fade_ = 8;
        int16_t speedSeen_ = -1;
        int16_t tailSeen_ = -1;
    };
}

REGISTER_EFFECT(Lumenjer, "Люменьер", Particles)
