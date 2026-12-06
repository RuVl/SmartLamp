// Smoke: two thin spirals wind up the lamp in opposite directions, like a
// barber's pole seen twice, and the air smears them into slowly rising,
// curling smoke. «Разноцветный» lets the colour wander round the wheel, so
// the smoke comes out in soft bands of changing colour.
//
// The spirals are what feeds the smoke: each makes exactly one turn over the
// height of the lamp and turns round it, which on a tube reads as rising.
// The smoke itself is the frame: every frame each row slides sideways and
// each column slides up by a slow noise of its own, sampled between pixels,
// and the whole picture fades a little. Idea: SottNick's «Дым» / «Разноцветный
// дым» for GyverLamp. Own code.
//
// The lamp is a cylinder: the spirals wrap round it by construction, rows
// slide with wrap, and the column noise comes from a ring (core::CylNoise),
// so column 15 moves like its neighbour column 0.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kW = MATRIX_WIDTH;
    constexpr uint8_t kH = MATRIX_HEIGHT;
    constexpr uint8_t kSide = kW > kH ? kW : kH;

    // TODO(helpers): core::shiftRow/shiftColumn with a fade and unbiased
    // rounding. The core ones truncate, so a frame slid by a fraction every
    // frame loses about one level a frame - 60 a second - and the faint parts
    // of the smoke vanish whatever the fade is set to. Here the rounding bias
    // changes every frame, so on average nothing is lost but the fade asked
    // for.
    //
    // Slides the n pixels at(i) by d (Q8) towards higher i and scales them by
    // mul/256. On a ring (wrap) what leaves one end comes in at the other;
    // otherwise black comes in.
    template <typename At>
    void slide(uint8_t n, core::Q8 d, bool wrap, uint16_t mul, uint16_t bias, At at)
    {
        CRGB tmp[kSide];
        for (uint8_t i = 0; i < n; ++i) tmp[i] = at(i);
        const int32_t whole = core::q8Floor(d);
        const uint32_t fb = uint32_t(core::q8Frac(d));
        const uint32_t fa = 256u - fb;
        // A slide is under a pixel or two, so one fold brings any source
        // index back onto the line - no division per pixel.
        const CRGB black = CRGB::Black;
        auto src = [&](int32_t s) -> const CRGB& {
            if (wrap)
            {
                while (s < 0) s += n;
                while (s >= n) s -= n;
                return tmp[s];
            }
            return (s >= 0 && s < n) ? tmp[s] : black;
        };
        for (uint8_t i = 0; i < n; ++i)
        {
            const CRGB& a = src(int32_t(i) - whole);
            const CRGB& b = src(int32_t(i) - whole - 1);
            CRGB& out = at(i);
            for (uint8_t c = 0; c < 3; ++c)
            {
                const uint32_t v = (uint32_t(a.raw[c]) * fa + uint32_t(b.raw[c]) * fb) * mul + bias;
                const uint32_t o = v >> 16;
                out.raw[c] = uint8_t(o > 255 ? 255 : o);
            }
        }
    }

    struct Smoke final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 35);
        PARAM(mode, "Режим", core::Select{FSTR("Обычный;Разноцветный"), 0});
        PARAM(color, "Цвет", core::Color{0xC8D0E0});
        PARAM(swirl, "Завихрения", 1, 100, 50);

        void begin(core::Frame& f) override
        {
            f.clear();
            ring_.setup(90);
            hue_.from = hue_.to = random16();
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (dtMs > 60) dtMs = 60;
            const int16_t s = speed;
            if (s != speedSeen_)
            {
                speedSeen_ = s;
                // How fast the spirals turn, in mHz of one turn round the
                // lamp: 1 is a turn in ~16 s, 100 a turn a second.
                turnRate_ = int32_t(core::sliderMap(s, 60, 1000));
                // How fast the noise moves, and the steady part of the rise.
                flowRate_ = core::sliderMap(s, 4, 40);
            }
            const int32_t rate = turnRate_;

            // The two spirals. Spiral A climbs to the right and turns one way,
            // B climbs to the left and turns the other, a little slower, so
            // the crossings wander instead of repeating. Both appear to rise.
            const uint16_t pa = a_.advance(dtMs, rate);
            const uint16_t pb = b_.advance(dtMs, -(rate * 15 / 16));
            const CRGB c = smokeColour(dtMs);
            // One turn over the height: a row up is a column over.
            constexpr core::Q8 kTurn = core::Q8(kW) * 256;
            for (uint8_t y = 0; y < kH; ++y)
            {
                const auto ya = core::Q8(y) * 256;
                const core::Q8 xa = core::wrapQ8(core::Q8((int32_t(pa) * kW) >> 8) - ya + kTurn);
                const core::Q8 xb = core::wrapQ8(core::Q8((int32_t(pb) * kW) >> 8) + ya);
                core::pointWu(f, xa, ya, c);
                core::pointWu(f, xb, ya, c);
            }

            drift(f, dtMs);
        }

    private:
        CRGB smokeColour(uint16_t dtMs)
        {
            // A little light per frame: the smoke is the sum of many frames.
            CRGB c;
            if (int(mode) == 1)
            {
                // A new hue every ~3 s, eased into: bands of colour, no jumps.
                // Saturated colour is less light than white, hence twice the share.
                const auto h = uint8_t(hue_.advance(dtMs, 330) >> 8);
                c = CHSV(h, 230, 255);
                c.nscale8(uint8_t(8 + dtMs * 2));
                return c;
            }
            else
            {
                c = color.rgb();
            }
            c.nscale8(uint8_t(4 + dtMs));
            return c;
        }

        // Every row slides sideways and every column up by its own slow
        // noise, and the frame fades a little.
        void drift(core::Frame& f, uint16_t dtMs)
        {
            flow_ += uint32_t(flowRate_) * dtMs;
            const auto t = uint16_t(flow_ >> 5);
            const int32_t amp = int32_t(swirl) * dtMs; // up to 6000 per 60 ms

            // Fade: ~60 % a second (0.985 a frame at 60 fps), time-correct.
            const uint16_t mul = uint16_t(256 - (dtMs * 15 + 8) / 16);

            for (uint8_t y = 0; y < kH; ++y)
            {
                const int32_t n = int32_t(inoise8(uint16_t(y * 90), uint16_t(t + 20000))) - 128;
                const auto dx = core::Q8((n * amp) >> 10); // up to ~0.8 px a frame at full swirl
                slide(kW, dx, true, 256, random16(), [&](uint8_t x) -> CRGB& { return f.at(x, y); });
            }
            // The steady rise: ~1.5..15 px/s with the speed, Q8 per frame.
            const auto rise = core::Q8((uint32_t(flowRate_) * dtMs * 256u) / 2700u);
            for (uint8_t x = 0; x < kW; ++x)
            {
                const int32_t n = int32_t(inoise8(ring_.u(x), ring_.v(x), t)) - 128;
                core::Q8 dy = core::Q8(rise + ((n * amp) >> 11));
                if (dy < 0) dy = 0; // smoke never sinks
                slide(kH, dy, false, mul, random16(), [&](uint8_t y) -> CRGB& { return f.at(x, y); });
            }
        }

        core::CylNoise ring_;
        core::Phase a_;
        core::Phase b_;
        core::Drift hue_;
        uint32_t flow_ = 0;
        int32_t turnRate_ = 300;
        uint16_t flowRate_ = 12;
        int16_t speedSeen_ = -1;
    };
}

REGISTER_EFFECT(Smoke, "Дым", Flame)
