// Round dance: glowing comets chasing each other round the lamp on a wavy
// ring that slowly changes shape - a Lissajous figure rolled onto the tube:
// x is an angle (one cycle = all 16 columns, so the ring closes on itself),
// y a sine that bobs 1.25 to 2.25 times per turn. A showcase of the core helpers - Phase and
// Drift for motion, Wu lines and dots for subpixel drawing, dtFade and blur2d
// for the trails, the shared palette catalogue for colour.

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
    constexpr uint8_t kMaxComets = 6;

    struct RoundDance final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(count, "Огоньки", 1, kMaxComets, 3);
        PARAM(trail, "Шлейф", 1, 100, 60);
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 10});

        void begin(core::Frame& f) override
        {
            f.clear();
            fresh_ = true;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const auto n = uint8_t(count);
            if (n != comets_ || int16_t(speed) != speedSeen_ || int16_t(trail) != trailSeen_) configure(n);

            f.fade(core::dtFade(dtMs, fade_));
            core::blur2d(f, 6);

            // The y frequency wanders between 1.25x and 2.25x the x one, so the
            // figure keeps morphing; both are accumulated, so nothing jumps
            // when it - or the speed slider - moves.
            const uint16_t morph = morph_.advance(dtMs, 40);
            const int32_t ratio = 320 + (int32_t(morph) * 256 >> 16); // Q8
            const uint16_t ax = x_.advance(dtMs, rate_);
            const uint16_t ay = y_.advance(dtMs, (rate_ * ratio) >> 8);
            const uint16_t hue = hue_.advance(dtMs, 25);

            const core::PaletteRef p = core::palette(uint8_t(palette));
            const auto step = uint16_t(65536 / n);
            for (uint8_t i = 0; i < n; ++i)
            {
                // Comet i is comet 0 a fixed fraction of a turn ago, on the
                // same curve: x lags by step, y by step x ratio.
                const auto lag = uint16_t(step * i);
                const auto px = uint16_t(ax - lag);
                const auto py = uint16_t(ay - uint16_t((uint32_t(lag) * ratio) >> 8));
                const auto x = core::Q8(px >> 4); // 65536 = 16 columns
                const core::Q8 y = core::oscQ8(uint16_t(py + 16384), kLo, kHi);

                // Ping-pong through the palette so that a linear one (fire,
                // ice) never wraps from its brightest end back to black, and
                // skip its darkest part, which would be an invisible comet.
                const uint8_t idx = uint8_t(48 + scale8(core::tri8(uint16_t(hue + lag)), 207));
                const CRGB c = p(idx);

                // A line from where the comet was a frame ago keeps the trail
                // continuous however fast it flies. Max, not Add: a slow comet
                // redraws the same pixels every frame, and adding would burn
                // its colour out to white.
                // From where it was, the short way round across the joint.
                if (!fresh_) core::lineWu(f, x - core::dxWrapQ8(x - prevX_[i]), prevY_[i], x, y, c, core::Blend::Max);
                // A touch of white makes the head read as hot; Max again, so it
                // does not pile up while the comet crosses a pixel.
                core::discWu(f, x, y, kHead, c + CRGB(50, 50, 50), core::Blend::Max);
                prevX_[i] = x;
                prevY_[i] = y;
            }
            fresh_ = false;
        }

    private:
        // Paths stay half a pixel inside the top and the bottom so a head is
        // never clipped.
        static constexpr core::Q8 kLo = core::q8(0.5);
        static constexpr core::Q8 kHi = core::q8(14.5);
        // A head about two pixels across: a lone Wu dot spreads one pixel's
        // worth of light over four and reads as dim on the lamp.
        static constexpr core::Q8 kHead = core::q8(0.9);

        void configure(uint8_t n)
        {
            // A different number of comets puts them at new places: start
            // their trails afresh instead of drawing lines across the matrix.
            if (n != comets_) fresh_ = true;
            comets_ = n;
            speedSeen_ = speed;
            trailSeen_ = trail;
            // 0.06..0.7 turns a second. A turn is 16 columns now, and the comets bob
            // up to 2.25 times per turn: 1.2 (a flat figure's top) was a blur.
            rate_ = int32_t(core::sliderMapF(speedSeen_, 60, 700) + 0.5f);
            // "Шлейф" is a length on the matrix, not a time: a fast comet's
            // trail fades sooner, or at full speed the trails fill the whole
            // matrix and the comets are lost in them.
            const float perFrame = float(int32_t(core::sliderMapF(int16_t(101 - trailSeen_), 2, 48) + 0.5f)) * (float(rate_) / 300.0f);
            fade_ = uint8_t(perFrame < 1.0f ? 1.0f : (perFrame > 160.0f ? 160.0f : perFrame));
        }

        core::Phase x_;
        core::Phase y_;
        core::Phase hue_;
        core::Drift morph_;
        core::Q8 prevX_[kMaxComets] = {};
        core::Q8 prevY_[kMaxComets] = {};
        int32_t rate_ = 0;
        int16_t speedSeen_ = -1;
        int16_t trailSeen_ = -1;
        uint8_t comets_ = 0;
        uint8_t fade_ = 0;
        bool fresh_ = true;
    };
}

REGISTER_EFFECT(RoundDance, "Хоровод", Particles)
