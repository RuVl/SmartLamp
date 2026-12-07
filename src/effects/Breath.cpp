// Breath: a guided-breathing night light. A soft glow grows while you breathe
// in, holds, shrinks while you breathe out; over a session it turns dimmer and
// warmer and finally goes dark.
//
// On the cylinder the glow breathes on the front; at full lungs it reaches the
// joint from both sides at the same height, and the shimmer noise is made
// periodic round the lamp so the back has no seam either.
#include <FastLED.h>

#include "core/Polar.h"
#include "core/Registry.h"

namespace
{
    // Glow radius at empty and full lungs, in 1/256 px: finer than the polar
    // table's 1/16, or a slow breath grows in visible steps.
    constexpr int32_t kRMin = 384;  // 1.5 px
    constexpr int32_t kRMax = 1920; // 7.5 px: the middle of an edge
    constexpr int32_t kEdge = 384;  // soft rim, 1.5 px

    struct Rhythm
    {
        uint16_t in, holdIn, out, holdOut; // ms
    };

    // Three cases of four values each. (Beware: GCC may turn a dense switch
    // that returns constants into a lookup table in DRAM - check `nm` for
    // CSWTCH when adding cases; this one stays code.)
    Rhythm rhythm(uint8_t which)
    {
        switch (which)
        {
        case 1: return {4000, 4000, 4000, 4000}; // box breathing
        case 2: return {4000, 7000, 8000, 1000}; // 4-7-8, with a breath of pause
        default: return {5500, 0, 5500, 0};      // coherent breathing, ~5.5 a minute
        }
    }

    struct Breath final : core::Effect
    {
        PARAM(pattern, "Ритм", core::Select{FSTR("Ровное 5,5;Квадрат 4-4-4-4;4-7-8"), 0});
        PARAM(session, "Сеанс", core::Select{FSTR("Без конца;5 мин;10 мин;15 мин;20 мин;30 мин"), 0});
        PARAM(color, "Цвет", core::Color{0x4060FF});
        PARAM(restart, "Заново", core::Button{});

        void begin(core::Frame& f) override { f.clear(); }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (restart.pressed())
            {
                cycleMs_ = 0;
                sessionMs_ = 0;
            }

            const Rhythm r = rhythm(uint8_t(pattern));
            const uint32_t period = uint32_t(r.in) + r.holdIn + r.out + r.holdOut;
            cycleMs_ = (cycleMs_ + dtMs) % period;

            // Lung fill 0..1 and whether we are holding.
            float fill = 0.0f;
            bool hold = false;
            uint32_t t = cycleMs_;
            if (t < r.in) fill = ease(float(t) / r.in);
            else if ((t -= r.in) < r.holdIn) { fill = 1.0f; hold = true; }
            else if ((t -= r.holdIn) < r.out) fill = 1.0f - ease(float(t) / r.out);
            else hold = true;

            // Session: dimmer and warmer towards the end, then dark.
            const uint32_t length = sessionLength(uint8_t(session));
            float fadeOut = 0.0f;
            if (length > 0)
            {
                if (sessionMs_ < length) sessionMs_ += dtMs;
                fadeOut = sessionMs_ >= length ? 1.0f : float(sessionMs_) / float(length);
            }
            CRGB tone = blend(color.rgb(), CRGB(255, 110, 20), uint8_t(fadeOut * 200.0f));
            const float left = 1.0f - fadeOut;
            const auto level = uint8_t(255.0f * left * left);
            if (level == 0)
            {
                f.clear();
                return;
            }
            tone.nscale8_video(level);

            shimmer_ = uint16_t(shimmer_ + (dtMs >> 1)); // a slow drift: ~10 px/s of faint noise
            draw(f, tone, kRMin + int32_t(fill * float(kRMax - kRMin)), hold, fill);
        }

    private:
        static uint32_t sessionLength(uint8_t which)
        {
            // 0 endless, then 5, 10, 15, 20, 30 minutes. Arithmetic, not a
            // switch: GCC turns that switch into a lookup table in DRAM.
            const uint8_t minutes = which >= 5 ? 30 : uint8_t(which * 5);
            return uint32_t(minutes) * 60000UL;
        }

        // Smoothstep: a breath starts and ends slowly. Within 1 % of a sine
        // in-out, and without cosf, whose argument reduction drags ~1 KB of
        // newlib tables into DRAM on the ESP8266.
        static float ease(float t) { return t * t * (3.0f - 2.0f * t); }

        void draw(core::Frame& f, CRGB tone, int32_t radius, bool hold, float fill)
        {
            // A faint light over the whole lamp, breathing with the glow, so a
            // dark room is never quite dark between breaths.
            const auto ambient = uint8_t(14 + fill * 16.0f);
            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const int32_t d = int32_t(core::polarRadius(x, y)) * 16;
                    int32_t v;
                    if (d <= radius) v = 255 - (d * 110) / (radius + 1); // brighter in the middle: a glow, not a disc
                    else if (d < radius + kEdge)
                    {
                        const int32_t k = 255 - ((d - radius) * 255) / kEdge;
                        v = (185 * k * k) >> 16;
                    }
                    else v = 0;
                    // While holding, the glow shimmers faintly, like held breath.
                    if (hold && v > 0)
                    {
                        // 2D noise drifting sideways: a quarter of the cost
                        // of 3D noise over 256 pixels. Two samples a lamp's
                        // width apart, crossfaded along x, close it into a
                        // ring: at x = 0 it is the first, a column past 15
                        // it is the second, which is the first at x = 0 again.
                        const auto ny = uint16_t(y * 50);
                        const int32_t a = inoise8(uint16_t(x * 50 + shimmer_), ny);
                        const int32_t b = inoise8(uint16_t((int16_t(x) - MATRIX_WIDTH) * 50 + shimmer_), ny);
                        const int32_t n = (a * (MATRIX_WIDTH - x) + b * x) / MATRIX_WIDTH - 128;
                        v += (v * n) >> 9;
                    }
                    if (v < ambient) v = ambient;
                    if (v > 255) v = 255;
                    CRGB c = tone;
                    c.nscale8_video(uint8_t(v));
                    f.at(x, y) = c;
                }
        }

        uint32_t cycleMs_ = 0;
        uint32_t sessionMs_ = 0;
        uint16_t shimmer_ = 0;
    };
}

REGISTER_EFFECT(Breath, "Дыхание", Light)
