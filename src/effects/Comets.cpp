// Comets: bright heads whose trails do not just fade but billow away like
// smoke in a draught. Every frame each row, then each column, of the old
// picture is dragged sideways by its own slowly changing noise value - the
// "noise smear" - so a trail curls, folds and tears instead of following the
// head. Unlike «Хоровод», where the trail is the path, here the trail is
// weather.
//
// Idea: Stefan Petrick's NoiseSmearing, SottNick's MultipleStream, FireLamp's
// EffectComet. Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/Flash.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    enum Mode : uint8_t
    {
        kOne = 0,
        kThree,
        kLine,  // a row of emitters across the middle
        kCrown, // emitters along the top, the smoke pulled down: a crown fire
    };

    constexpr uint8_t kHeads = 3;

    // TODO(helpers): core::shiftRow/shiftColumn round the blend down, which
    // costs a dim pixel up to a level per pass - two passes a frame are a
    // second fade that eats the faint end of a smoke trail. This one rounds.
    template <typename At>
    void smearLine(uint8_t n, core::Q8 d, At at)
    {
        CRGB tmp[16];
        if (n > 16) n = 16;
        for (uint8_t i = 0; i < n; ++i) tmp[i] = at(i);
        const int32_t whole = core::q8Floor(d);
        const uint16_t frac = core::q8Frac(d);
        const uint16_t keep = uint16_t(256 - frac);
        for (uint8_t i = 0; i < n; ++i)
        {
            const int32_t s = int32_t(i) - whole;
            const CRGB a = s >= 0 && s < n ? tmp[s] : CRGB::Black;
            const CRGB b = s - 1 >= 0 && s - 1 < n ? tmp[s - 1] : CRGB::Black;
            at(i) = CRGB(uint8_t((a.r * keep + b.r * frac + 128) >> 8), uint8_t((a.g * keep + b.g * frac + 128) >> 8),
                         uint8_t((a.b * keep + b.b * frac + 128) >> 8));
        }
    }

    struct Comets final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 45);
        PARAM(tail, "Хвост", 1, 100, 60);
        PARAM(mode, "Вариант", core::Select{FSTR("Комета;Три кометы;Огненная линия;Верховой огонь"), 0});
        PARAM(hue, "Оттенок", core::Hue{0});
        PARAM(rainbow, "Радуга", core::Switch{true});

        void begin(core::Frame& f) override
        {
            f.clear();
            fresh_ = true;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            configure();
            const auto m = Mode(uint8_t(mode));
            if (m != modeSeen_)
            {
                modeSeen_ = m;
                fresh_ = true;
            }

            f.fade(core::dtFade(dtMs, m == kCrown ? uint8_t(fade_ + 6) : fade_));
            // Burning embers cool as they sink: green leaves faster than red,
            // so yellow tongues go orange, then red, then out.
            if (m == kCrown)
            {
                const uint8_t keep = uint8_t(255 - core::dtFade(dtMs, 10));
                for (uint16_t i = 0; i < f.count(); ++i) f[i].g = scale8(f[i].g, keep);
            }
            smear(f, dtMs, m);

            const uint8_t base = rainbow.on() ? uint8_t(uint8_t(hue) + (hueDrift_.advance(dtMs, 40) >> 8)) : uint8_t(hue);
            switch (m)
            {
            case kOne:
            case kThree:
                heads(f, dtMs, m == kOne ? 1 : kHeads, base);
                break;
            case kLine:
                line(f, dtMs, base);
                break;
            default:
                crown(f, dtMs);
                break;
            }
            fresh_ = false;
        }

    private:
        void configure()
        {
            if (speed == speedSeen_ && tail == tailSeen_) return;
            speedSeen_ = speed;
            tailSeen_ = tail;
            pace_ = core::sliderMapF(speedSeen_, 0.3f, 3.0f);
            // Smear strength in Q8 px per 16 ms at full noise: faster comets
            // blow their smoke harder, but never by more than half a pixel a
            // frame, or the linear resampling turns the trail to mush.
            smearQ8_ = int16_t(40.0f + 60.0f * (pace_ > 2.0f ? 2.0f : pace_));
            // "Хвост" is how far the smoke travels before it is gone.
            const float k = core::sliderMapF(tailSeen_, 24.0f, 1.0f);
            fade_ = uint8_t(k < 1.0f ? 1.0f : k);
        }

        // Rows, then columns, each dragged by its own noise value.
        void smear(core::Frame& f, uint16_t dtMs, Mode m)
        {
            // A 16-bit phase is a seamless noise coordinate (inoise8 repeats
            // every 65536); ~1 lattice cell a second at the middle speed.
            const uint16_t t = noiseT_.advance(dtMs, int32_t(5.0f * pace_ + 0.5f));
            const uint16_t u = noiseU_.advance(dtMs, int32_t(4.0f * pace_ + 0.5f));
            const int32_t amp = int32_t(smearQ8_) * dtMs; // / 16 below
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                const int32_t n = int32_t(inoise8(uint16_t(y * 45), t, 1000)) - 128;
                smearLine(f.width(), core::Q8(n * amp / (16 * 64)), [&](uint8_t x) -> CRGB& { return f.at(x, y); });
            }
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                int32_t n = int32_t(inoise8(uint16_t(x * 45), u, 9000)) - 128;
                // The crown fire's smoke sinks from the top: bias the columns down.
                if (m == kCrown) n = n / 2 - 45;
                smearLine(f.height(), core::Q8(n * amp / (16 * 64)), [&](uint8_t y) -> CRGB& { return f.at(x, y); });
            }
        }

        // One or three heads on Lissajous paths of different speeds, so three
        // comets keep meeting and parting rather than chasing in a ring.
        void heads(core::Frame& f, uint16_t dtMs, uint8_t n, uint8_t base)
        {
            for (uint8_t i = 0; i < n; ++i)
            {
                const auto rx = int32_t(900 + 230 * i);
                const auto ry = int32_t(1270 - 180 * i);
                const uint16_t ax = ax_[i].advance(dtMs, int32_t(rx * pace_ / 2));
                const uint16_t ay = ay_[i].advance(dtMs, int32_t(ry * pace_ / 2));
                const core::Q8 x = core::oscQ8(uint16_t(ax + i * 21000), core::q8(1.5), core::q8(13.5));
                const core::Q8 y = core::oscQ8(uint16_t(ay + i * 9000 + 16384), core::q8(1.5), core::q8(13.5));
                const CRGB c = CHSV(uint8_t(base + i * 85), 230, 255);
                if (!fresh_) core::lineWu(f, prevX_[i], prevY_[i], x, y, c, core::Blend::Max);
                core::discWu(f, x, y, core::q8(0.9), c + CRGB(70, 70, 70), core::Blend::Max);
                prevX_[i] = x;
                prevY_[i] = y;
            }
        }

        // Every third pixel of the middle row breathes out colour.
        void line(core::Frame& f, uint16_t dtMs, uint8_t base)
        {
            const uint16_t t = pulse_.advance(dtMs, int32_t(600 * pace_));
            const uint8_t y = uint8_t(f.height() / 2);
            for (uint8_t x = 1; x < f.width(); x = uint8_t(x + 3))
            {
                const uint8_t v = qadd8(140, scale8(core::wave8(uint16_t(t + x * 6000)), 115));
                core::plot(f, x, y, CHSV(uint8_t(base + x * 6), 240, v), core::Blend::Max);
            }
        }

        // Flame tongues along the top edge, flickering in the fire palette.
        void crown(core::Frame& f, uint16_t dtMs)
        {
            const uint16_t t = pulse_.advance(dtMs, int32_t(12.0f * pace_ + 0.5f));
            const uint8_t y = uint8_t(f.height() - 1);
            for (uint8_t x = 0; x < f.width(); x = uint8_t(x + 2))
            {
                const uint8_t heat = qadd8(110, scale8(inoise8(uint16_t(x * 60), t), 145));
                core::plot(f, x, y, HeatColor(heat), core::Blend::Max);
            }
        }

        core::Phase noiseT_;
        core::Phase noiseU_;
        core::Phase hueDrift_;
        core::Phase pulse_;
        core::Phase ax_[kHeads];
        core::Phase ay_[kHeads];
        core::Q8 prevX_[kHeads] = {};
        core::Q8 prevY_[kHeads] = {};
        float pace_ = 1.0f;
        int16_t speedSeen_ = -1;
        int16_t tailSeen_ = -1;
        int16_t smearQ8_ = 0;
        uint8_t fade_ = 8;
        Mode modeSeen_ = kOne;
        bool fresh_ = true;
    };
}

REGISTER_EFFECT(Comets, "Кометы", Space)
