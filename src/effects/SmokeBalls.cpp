// Smoke bombs: a few coloured smoke pots sit at the bottom of the lamp and
// swing to and fro; their smoke climbs the lamp in soft wavy ribbons and
// thins out on the way up.
//
// The pots only ever draw a dot on the bottom row. Everything else is the
// frame itself: every frame it is carried up by a fraction of a pixel and
// fades a little in proportion to the lift, so a puff thins out over the
// same height at any speed, and each row drifts sideways along a slow noise,
// which bends the ribbons into smoke. Idea: «Дымовые шашки» / «Детские
// сны» by Stepko, as the FireLamp and GyverLamp firmwares had it. Own code.
//
// The lamp is a cylinder: the pots swing round it and cross the joint, and
// the sideways drift wraps, so there is no edge anywhere.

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
    constexpr uint8_t kMaxPots = 8;
    constexpr uint8_t kW = MATRIX_WIDTH;

    // TODO(helpers): a "lift and fade the frame by a sub-pixel amount"
    // helper. core::shiftColumn, blur and Frame::fade all truncate, so a
    // frame moved and faded by a fraction every frame loses about one level a
    // frame - 60 a second - and a dim smoke trail is gone after a few rows
    // whatever the fade is set to. This does both in one pass and rounds with
    // a bias that changes every frame, so on average nothing is lost but the
    // fade asked for.
    //
    // Moves every column up by dy/256 px (dy <= 256) and scales it by
    // mul/256. Light leaves over the top; the bottom row is fed from black.
    void lift(const core::Frame& f, uint16_t dy, uint16_t mul, uint16_t bias)
    {
        const uint16_t keep = uint16_t(256 - dy);
        for (uint8_t x = 0; x < kW; ++x)
        {
            // Top-down: the pixel below is still the old one when it is read.
            for (int8_t y = int8_t(f.height() - 1); y >= 0; --y)
            {
                CRGB& out = f.at(x, uint8_t(y));
                const CRGB below = y > 0 ? f.at(x, uint8_t(y - 1)) : CRGB(CRGB::Black);
                for (uint8_t c = 0; c < 3; ++c)
                {
                    const uint32_t v = uint32_t(out.raw[c]) * keep + uint32_t(below.raw[c]) * dy; // 0..65280
                    const uint32_t o = (v * mul + bias) >> 16;
                    out.raw[c] = uint8_t(o > 255 ? 255 : o);
                }
            }
        }
    }

    struct SmokeBalls final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(count, "Количество", 1, kMaxPots, 3);
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});
        PARAM(swirl, "Завихрения", 1, 100, 25);

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t i = 0; i < kMaxPots; ++i)
            {
                Pot& p = pots_[i];
                // Golden-ratio steps round the lamp: any first n are spread out.
                p.home.from = p.home.to = uint16_t(i * 40503u + random16(4096));
                p.home.acc = uint32_t(random16()) << 16;
                p.swing.set(random16());
                p.rate = uint16_t(random16(250, 600));
                p.reach = uint8_t(random8(80, 200));
                p.hue = uint8_t(i * 83 + random8(16)); // far apart on the palette
            }
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (dtMs > 100) dtMs = 100;
            const int16_t s = speed;
            if (s != speedSeen_)
            {
                speedSeen_ = s;
                // Rise in Q8 pixels per ms x256: 1 is a lazy 3 px/s, 100 a
                // brisk 30 px/s - a puff crosses the lamp in about half a second.
                const float pxPerS = core::sliderMapF(s, 3.0f, 30.0f);
                risePerMs_ = uint32_t(pxPerS * 256.0f * 256.0f / 1000.0f + 0.5f);
                swingScale_ = uint16_t(core::sliderMap(s, 120, 900));
            }

            // Lift: a whole pixel after a stall is a pass of its own, the
            // rest a fraction.
            rise_ += risePerMs_ * dtMs;
            uint8_t passes = 0;
            while (rise_ >= (256u << 8) && passes < 3)
            {
                rise_ -= 256u << 8;
                ++passes;
            }
            if (passes == 3) rise_ = 0;
            const auto dy = uint16_t(rise_ >> 8);
            rise_ &= 0xFF;
            // Light loses ~90 % over the height of the lamp whatever the speed:
            // the fade follows the lift.
            const uint32_t step = risePerMs_ * dtMs; // Q16 px this frame
            const uint32_t loss = (step * 36u) >> 16;
            const auto mul = uint16_t(loss >= 200 ? 56 : 256 - loss);
            for (uint8_t i = 0; i < passes; ++i) lift(f, 256, 256, random16());
            lift(f, dy, mul, random16());

            // A slow noise per row pushes it sideways round the lamp, in whole
            // pixels (lossless, and a fractional blend every frame would blur
            // the ribbons into haze). Whole rows move, so the joint stays
            // seamless; neighbouring rows move nearly together, so a ribbon
            // bends instead of tearing. Higher rows sway more, as smoke does
            // once it has left the pot.
            const uint8_t sw = uint8_t(swirl);
            swirlT_ += dtMs * uint32_t(swingScale_);
            const auto t = uint16_t(swirlT_ >> 7);
            for (uint8_t y = 1; y < f.height() && y < MATRIX_HEIGHT; ++y)
            {
                const int16_t n = int16_t(inoise8(uint16_t(y * 40), t)) - 128;
                int32_t push = (int32_t(n) * sw * y * int32_t(dtMs)) >> 12;
                if (push > 200) push = 200; // under a pixel a frame: a row slides, never jumps
                if (push < -200) push = -200;
                drift_[y] = int16_t(drift_[y] + push);
                const int16_t whole = int16_t(drift_[y] / 256);
                if (whole == 0) continue;
                core::shiftRow(f, y, core::q8(whole), true);
                drift_[y] = int16_t(drift_[y] - whole * 256);
            }

            // The pots.
            hueT_ += dtMs;
            const core::PaletteRef pal = core::palette(uint8_t(palette));
            const uint8_t n = uint8_t(count) > kMaxPots ? kMaxPots : uint8_t(count);
            for (uint8_t i = 0; i < n; ++i)
            {
                Pot& p = pots_[i];
                // Home wanders round the lamp; one new target every ~12 s.
                const uint16_t home = p.home.advance(dtMs, 80);
                const uint16_t a = p.swing.advance(dtMs, int32_t(p.rate) * swingScale_ / 256);
                const core::Q8 cx = core::Q8((uint32_t(home) * kW) >> 8);
                // Swing of 1.3..3 px each way.
                const core::Q8 x = core::wrapQ8(cx + core::q8Sin(a, core::Q8(p.reach) * 4));
                // The colour walks slowly along the palette (a full turn in
                // ~2 min), each pot from its own place.
                const auto idx = uint8_t(p.hue + (hueT_ >> 9));
                CRGB c = pal(idx);
                c.maximizeBrightness(255);
                core::discWu(f, x, core::q8(0.3), core::q8(0.9), c, core::Blend::Max);
            }
        }

    private:
        struct Pot
        {
            core::Drift home;  // centre of the swing, round the lamp
            core::Phase swing; // position in the swing
            uint16_t rate;     // swing frequency, mHz before the speed scale
            uint8_t reach;     // swing amplitude, 256 = 4 px
            uint8_t hue;       // place on the palette
        };

        Pot pots_[kMaxPots] = {};
        int16_t drift_[MATRIX_HEIGHT] = {}; // sideways offset of each row, Q8, under a pixel
        uint32_t rise_ = 0;
        uint32_t risePerMs_ = 0;
        uint32_t swirlT_ = 0;
        uint32_t hueT_ = 0;
        uint16_t swingScale_ = 256;
        int16_t speedSeen_ = -1;
    };
}

REGISTER_EFFECT(SmokeBalls, "Дымовые шашки", Particles)
