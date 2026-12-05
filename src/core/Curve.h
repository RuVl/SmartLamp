#pragma once
// Perceptual mapping of a user slider onto an effect's internal range.
//
// The eye judges speed, size and density by ratio, not by difference: going
// from 2 to 4 steps a second looks like as big a change as 20 to 40. A linear
// map spends most of a 1..100 slider on "too fast to read" and crams the slow
// end into the first few positions. An exponential map gives every slider step
// the same visible change.
//
// Convention: user-facing sliders ("Скорость", "Масштаб", "Плотность") run
// 1..100. The effect author picks lo and hi so that 1 is barely moving and 100
// is the fastest that still reads as the effect - fire at 100 is still fire,
// not a strobe. See docs/writing-effects.md, "Скорость и другие слайдеры".
//
// Float, because a pow per frame is nothing even on a core without an FPU;
// call it once per render, not per pixel.

#include <math.h>
#include <stdint.h>

namespace core
{
    constexpr int16_t kSliderMin = 1;
    constexpr int16_t kSliderMax = 100;

    // v in [vmin, vmax] -> [lo, hi] along lo * (hi / lo)^t. lo > hi is fine
    // and gives a falling curve (a step period that shrinks as speed grows).
    // v outside the range is clamped. If lo or hi is not positive there is no
    // exponential through it, and the map falls back to linear.
    inline float expMapF(int16_t v, int16_t vmin, int16_t vmax, float lo, float hi)
    {
        if (vmax <= vmin) return lo;
        if (v <= vmin) return lo;
        if (v >= vmax) return hi;
        const float t = float(v - vmin) / float(vmax - vmin);
        if (lo <= 0.0f || hi <= 0.0f) return lo + (hi - lo) * t;
        return lo * expf(t * logf(hi / lo));
    }

    // The same, rounded to an integer: step periods, counts, scales.
    inline uint16_t expMap(int16_t v, int16_t vmin, int16_t vmax, uint16_t lo, uint16_t hi)
    {
        const float r = expMapF(v, vmin, vmax, float(lo), float(hi));
        return uint16_t(r + 0.5f);
    }

    // A 1..100 slider, the common case:
    //     const uint16_t stepMs = core::sliderMap(speed, 400, 15); // 1 -> 400 ms, 100 -> 15 ms
    inline uint16_t sliderMap(int16_t v, uint16_t lo, uint16_t hi)
    {
        return expMap(v, kSliderMin, kSliderMax, lo, hi);
    }

    inline float sliderMapF(int16_t v, float lo, float hi)
    {
        return expMapF(v, kSliderMin, kSliderMax, lo, hi);
    }
}
