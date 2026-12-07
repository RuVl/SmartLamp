// Formulas: a gallery of tiny maths animations. Every pixel's value is a
// function of time and its coordinates in -1..1: positive glows in one
// colour, negative in the other. "Авто" walks through them with a crossfade.
//
// The lamp is a cylinder, and every formula closes round it. Those centred
// on the front (rings, pulse, diamonds) are mirror images about the front,
// so they are mirrors about the back too and meet themselves at the joint.
// Waves along x make a whole number of periods in 16 columns (a phase of
// 4096 a column is one wave round the lamp), the turning arms and the
// diagonal are wound round the lamp as helices, and the interfering sources
// measure x the short way round.
//
// Idea: tixy.land by Martin Kleppe. Own formulas and implementation.
#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Fixed.h"
#include "core/Osc.h"
#include "core/Polar.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    constexpr uint8_t kFormulas = 11;
    // «Авто» opens on «Интерференция»: the rings it used to start with are what
    // «Тоннель» shows, and the first seconds decide whether a user stays.
    constexpr uint8_t kAutoFirst = 10;
    constexpr uint32_t kShowMs = 20000;
    constexpr uint32_t kFadeMs = 1500;
    constexpr uint16_t kRadPerPx = 652; // one radian per pixel of polar radius (16 per px): 10430 / 16
    // One period round the lamp, as a phase step per column.
    constexpr uint16_t kRound = uint16_t(65536u / MATRIX_WIDTH);

    // sin in -256..256 of a 16-bit angle (65536 = one turn).
    int16_t s(uint16_t a) { return int16_t(core::isin16(a) >> 7); }

    int16_t clampV(int32_t v) { return int16_t(v > 256 ? 256 : (v < -256 ? -256 : v)); }

    // A small hash for per-column and per-pixel variety.
    uint8_t hash8(uint16_t i) { return uint8_t(((i * 157U + 89U) * 31U) >> 3); }

    struct Formulas final : core::Effect
    {
        PARAM(formula, "Формула",
              core::Select{FSTR("Авто;Кольца;Волны;Вращение;Шахматы;Серпинский;Пульс;Ромбы;Дождь;Диагональ;"
                                "Интерференция;Мерцание"),
                           0});
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(pos, "Цвет 1", core::Color{0x40D0FF});
        PARAM(neg, "Цвет 2", core::Color{0xFF2060});

        void render(core::Frame& f, uint16_t dtMs) override
        {
            // Time in radians, as a 16-bit angle: one turn is 2 pi seconds at 1x.
            const float rate = core::sliderMapF(speed, 0.2f, 1.6f);
            const auto milliHz = int32_t(159.155f * rate);
            p_ = t_.advance(dtMs, milliHz);
            // Rows of travel for the scrolling ones: 2.5 rows a radian, Q8.
            travel_ += uint32_t(float(dtMs) * rate * 0.64f + 0.5f); // 2.5 rows/rad * 256 / 1000 ms

            uint8_t a = uint8_t(formula);
            uint8_t b = a;
            uint8_t mix = 0;
            if (a == 0)
            {
                // Auto: each formula for 20 s, crossfading into the next.
                autoMs_ = (autoMs_ + dtMs) % (kShowMs * kFormulas);
                const uint32_t slot = autoMs_ / kShowMs;
                const uint32_t into = autoMs_ % kShowMs;
                a = uint8_t(1 + (kAutoFirst - 1 + slot) % kFormulas);
                b = uint8_t(1 + (kAutoFirst + slot) % kFormulas);
                if (into > kShowMs - kFadeMs) mix = uint8_t(((into - (kShowMs - kFadeMs)) * 255) / kFadeMs);
            }
            prepare();

            const CRGB plus = pos.rgb();
            const CRGB minus = neg.rgb();
            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    int32_t v = value(a, x, y);
                    if (mix > 0) v += ((value(b, x, y) - v) * mix) >> 8;
                    CRGB c = v >= 0 ? plus : minus;
                    int32_t m = v >= 0 ? v : -v;
                    if (m > 255) m = 255;
                    // Squared: only the crests glow, so the pattern reads as
                    // lines on dark rather than two colours filling the frame.
                    c.nscale8_video(uint8_t((m * m) >> 8));
                    f.at(x, y) = c;
                }
        }

    private:
        // Per frame, for the formulas that need it.
        void prepare()
        {
            // Two wave sources circling the centre, opposite each other.
            const core::Q8 rx = core::q8Cos(p_, core::q8(3.5));
            const core::Q8 ry = core::q8Sin(p_, core::q8(3.5));
            s1x_ = core::q8(7.5) + rx;
            s1y_ = core::q8(7.5) + ry;
            s2x_ = core::q8(7.5) - rx;
            s2y_ = core::q8(7.5) - ry;
            // Their x offsets from each column, the short way round.
            for (uint8_t x = 0; x < MATRIX_WIDTH; ++x)
            {
                d1x_[x] = int16_t(core::dxWrapQ8(core::q8(int(x)) - s1x_));
                d2x_[x] = int16_t(core::dxWrapQ8(core::q8(int(x)) - s2x_));
            }
        }

        int16_t value(uint8_t which, uint8_t x, uint8_t y) const
        {
            const uint16_t p = p_;
            switch (which)
            {
            case 1: // rings from the centre
                return s(uint16_t(core::polarRadius(x, y) * kRadPerPx * 6 / 5 - 2 * p)); // 5 px apart
            case 2:
            {
                // A water line: liquid below in +, air above in -.
                // One wave and two round the lamp (16 and 8 px long).
                const int32_t h = 1920 + 2 * s(uint16_t(x * kRound - p)) + s(uint16_t(x * 2 * kRound + 2 * p));
                return clampV((h - int32_t(y) * 256) >> 1);
            }
            case 3:
                // Three arms turning: on the lamp the angle is the way round
                // it, so they are a three-start helix, a barber's pole, each
                // arm climbing half a column a row.
                return s(uint16_t(x * 3 * kRound + y * 3 * kRound / 2 - 3 * p));
            case 4: // a checkerboard that waves
                return int16_t((int32_t(s(uint16_t(x * 8192 + p))) * s(uint16_t(y * 8192 - p))) >> 8); // 8 px period
            case 5:
            {
                // Sierpinski's triangle climbing up, crossfaded between rows.
                // Two of them back to back, mirrored about the front: the
                // edge of one triangle next to the sparse far side of the
                // other was a seam round the lamp. Folded this way column 0
                // is the mirror at the back, and 8 | 7 is a step the
                // triangle has inside it anyway.
                const auto row = uint8_t(travel_ >> 8);
                const auto frac = uint8_t(travel_);
                const auto fx = uint8_t(x > 8 ? x - 8 : 8 - x);
                const int32_t a = ((fx & uint8_t(y - row)) & 15) == 0 ? 256 : -40;
                const int32_t b = ((fx & uint8_t(y - row - 1)) & 15) == 0 ? 256 : -40;
                return int16_t(a + (((b - a) * frac) >> 8));
            }
            case 6:
            {
                // A disc swelling and shrinking, with a dark halo of the other colour.
                // In 1/256 px: a slow swell must not move in 1/16 px steps.
                const int32_t radius = 896 + ((s(uint16_t(2 * p)) * 3) >> 1); // 2..5 px
                const int32_t r = int32_t(core::polarRadius(x, y)) * 16;
                if (r < radius) return clampV((radius - r) * 2);
                return clampV(-((1536 - (r - radius)) * 3) / 16);
            }
            case 7: // diamonds: rings in the taxicab metric
            {
                const int32_t md = (x > 7 ? 2 * x - 15 : 15 - 2 * x) + (y > 7 ? 2 * y - 15 : 15 - 2 * y);
                return s(uint16_t(md * 6553 - 2 * p));
            }
            case 8:
            {
                // Rain: a falling streak per column, each at its own speed.
                const uint8_t h = hash8(x);
                const uint32_t fall = (travel_ * (3 + (h & 3))) >> 1;
                const uint32_t u = (uint32_t(y) * 256 + fall + uint32_t(h) * 16) & 4095;
                return int16_t(u < 1280 ? 256 - int32_t(u) / 5 : -24);
            }
            case 9:
            {
                // A diagonal sweeping to and fro. Round the lamp a 45 degree
                // line is a helix that comes back a whole lamp-height
                // higher, so the two colours are bands 8 px wide wound
                // round it, a triangle wave across them with the dark edge
                // where it crosses zero; up to 6 px of sweep.
                const auto q = uint16_t((int32_t(x) - int32_t(y)) * kRound - 96 * s(p));
                const int32_t tri = int32_t(q < 32768 ? q : 65535 - q) / 64 - 256; // -256..255
                return clampV(tri * 3 / 2);
            }
            case 10:
            {
                // Two circling sources, their ripples adding and cancelling.
                const core::Q8 py = core::q8(int(y));
                const auto d1 = uint32_t(core::hypot32(d1x_[x], py - s1y_));
                const auto d2 = uint32_t(core::hypot32(d2x_[x], py - s2y_));
                // One radian a pixel (d is Q8): 10430 / 256 = 41.
                return int16_t((s(uint16_t(d1 * 41 - 3 * p)) + s(uint16_t(d2 * 41 - 3 * p))) >> 1);
            }
            default:
            {
                // Twinkle: every pixel its own phase and pace, sparkles of
                // the + colour over a faint - ground (both at full swing
                // read as static noise).
                const uint8_t h = hash8(uint16_t(y * 16 + x));
                const int16_t v = s(uint16_t(h * 256 + p * (1 + (h & 3))));
                return int16_t(v > 0 ? v : v / 6);
            }
            }
        }

        core::Phase t_;
        core::Q8 s1x_ = 0;
        core::Q8 s1y_ = 0;
        core::Q8 s2x_ = 0;
        core::Q8 s2y_ = 0;
        int16_t d1x_[MATRIX_WIDTH] = {};
        int16_t d2x_[MATRIX_WIDTH] = {};
        uint32_t travel_ = 0;
        uint32_t autoMs_ = 0;
        uint16_t p_ = 0;
    };
}

REGISTER_EFFECT(Formulas, "Формулы", Patterns)
