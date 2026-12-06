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
        kLine,  // a row of burners low down, the smoke rising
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
        PARAM(tail, "Хвост", 1, 100, 45);
        PARAM(mode, "Вариант", core::Select{FSTR("Комета;Три кометы;Огненная линия;Верховой огонь"), 0});
        PARAM(hue, "Оттенок", core::Hue{150});
        PARAM(rainbow, "Радуга", core::Switch{false});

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

            const bool fire = m == kCrown || m == kLine;
            f.fade(core::dtFade(dtMs, fire ? uint8_t(fade_ + 6) : fade_));
            // Burning smoke cools as it drifts: green leaves faster than red,
            // so yellow tongues go orange, then red, then out.
            if (fire)
            {
                const uint8_t keep = uint8_t(255 - core::dtFade(dtMs, 10));
                for (uint16_t i = 0; i < f.count(); ++i)
                {
                    // Blue goes first of all, or white-hot smoke cools to pink.
                    f[i].g = scale8(f[i].g, keep);
                    f[i].b = scale8(f[i].b, scale8(keep, keep));
                }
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
                line(f, dtMs);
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
            // Smear strength in Q8 px per 16 ms at full noise (the shift is
            // this x (noise - 128) / 64, so about twice it at the extremes):
            // faster comets blow their smoke harder, but the linear
            // resampling turns a trail to mush past ~0.5 px a frame.
            smearQ8_ = int16_t(12.0f + 18.0f * (pace_ > 2.0f ? 2.0f : pace_));
            // Noise clocks, units per ms in Q12: ~0.3 cells a second at pace 1.
            rateT_ = uint32_t(0.33f * pace_ * 4096.0f + 0.5f);
            rateU_ = uint32_t(0.26f * pace_ * 4096.0f + 0.5f);
            // "Хвост" is how far the smoke travels before it is gone.
            const float k = core::sliderMapF(tailSeen_, 16.0f, 2.0f);
            fade_ = uint8_t(k + 0.5f);
        }

        // Rows, then columns, each dragged by its own noise value.
        void smear(core::Frame& f, uint16_t dtMs, Mode m)
        {
            // inoise8 repeats every 65536, so the 16-bit coordinate wraps
            // seamlessly.
            noiseT_ += rateT_ * dtMs;
            noiseU_ += rateU_ * dtMs;
            const auto t = uint16_t(noiseT_ >> 12);
            const auto u = uint16_t(noiseU_ >> 12);
            // The smear is per frame: a long frame must not throw the whole
            // picture across the matrix.
            const int32_t amp = int32_t(smearQ8_) * (dtMs > 33 ? 33 : dtMs); // / 16 below
            // Neighbouring rows sample noise almost half a cell apart, so they
            // shear against each other and the smoke curls instead of the
            // whole trail sliding bodily.
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                const int32_t n = int32_t(inoise8(uint16_t(y * 110), t, 1000)) - 128;
                smearLine(f.width(), whole(rowAcc_[y & 15], n * amp / (16 * 64)),
                          [&](uint8_t x) -> CRGB& { return f.at(x, y); });
            }
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                int32_t n = int32_t(inoise8(uint16_t(x * 110), u, 9000)) - 128;
                // The crown fire's smoke sinks from the top; the fire line's
                // rises from its row - both twice as hard as a comet's
                // draught, or the flames never get away from their burners.
                if (m == kCrown) n = n * 3 / 2 - 50;
                if (m == kLine) n = n * 3 / 2 + 60;
                smearLine(f.height(), whole(colAcc_[x & 15], n * amp / (16 * 64)),
                          [&](uint8_t y) -> CRGB& { return f.at(x, y); });
            }
        }

        // Lines move by whole pixels only; the fraction waits in the line's
        // accumulator. A fractional shift is a blend of two neighbours, and
        // two of those a frame diffuse a one-pixel trail into darkness
        // within half a second - whole-pixel moves keep the smoke crisp for
        // as long as the fade lets it live.
        static core::Q8 whole(int16_t& acc, int32_t d)
        {
            const int32_t sum = acc + d;
            const int32_t px = core::q8Floor(sum);
            acc = int16_t(sum - px * 256);
            return core::Q8(px * 256);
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
                // A small coloured head with a blue-white core: the smoke
                // takes the colour, and a white blob would smear it grey.
                const CRGB c = CHSV(uint8_t(base + i * 85), 255, 255);
                if (!fresh_) core::lineWu(f, prevX_[i], prevY_[i], x, y, c, core::Blend::Max);
                core::discWu(f, x, y, core::q8(0.6), c, core::Blend::Max);
                core::pointWu(f, x, y, CRGB(150, 170, 220), core::Blend::Max);
                prevX_[i] = x;
                prevY_[i] = y;
            }
        }

        // Every third pixel of a low row is a flickering burner; its smoke
        // rises and cools.
        void line(core::Frame& f, uint16_t dtMs)
        {
            const uint16_t t = pulse_.advance(dtMs, int32_t(12.0f * pace_ + 0.5f));
            const uint8_t y = uint8_t(f.height() / 4);
            for (uint8_t x = 1; x < f.width(); x = uint8_t(x + 3))
            {
                const uint8_t heat = qadd8(120, scale8(inoise8(uint16_t(x * 60), t), 135));
                core::plot(f, x, y, HeatColor(heat), core::Blend::Max);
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

        int16_t rowAcc_[16] = {};
        int16_t colAcc_[16] = {};
        uint32_t noiseT_ = 0;
        uint32_t noiseU_ = 0;
        uint32_t rateT_ = 1;
        uint32_t rateU_ = 1;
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
