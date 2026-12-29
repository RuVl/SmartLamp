#pragma once
// Oscillators that run on the effect's own clock.
//
// FastLED's beatsin8/beat16/EVERY_N_MILLIS read millis(), which core/ and
// effects/ must not touch - and they compute "time x rate", so moving a speed
// slider rescales all the time that has already passed and the picture jumps.
// A Phase accumulates instead: each frame adds dtMs x rate, so a new rate only
// changes how fast it goes from here on.
//
//   core::Phase spin_;                                    // effect state, 4 bytes
//   const uint16_t a = spin_.advance(dtMs, 1500);         // 1.5 turns a second
//   const core::Q8 x = core::q8(7) + core::q8Cos(a, core::q8(5));

#include <stdint.h>

#include <FastLED.h>

#include "Fixed.h"
#include "Trig.h"

namespace core
{
    // Rates are in millihertz - thousandths of a cycle per second - so slow
    // drifts (0.05 Hz = 50) and fast spins (5 Hz = 5000) are both integers.
    constexpr int32_t hz(int32_t cyclesPerSecond) { return cyclesPerSecond * 1000; }
    constexpr int32_t bpm(int32_t beatsPerMinute) { return (beatsPerMinute * 1000 + 30) / 60; }

    // A 16-bit angle (65536 = one full cycle) that advances with time.
    struct Phase
    {
        // 2^-32 of a cycle, so even 1 mHz over a 16 ms frame still moves.
        uint32_t acc = 0;

        // Moves the phase on by dtMs at `milliHz` (negative runs backwards)
        // and returns the new value. |milliHz| up to 1 000 000 (1 kHz).
        uint16_t advance(uint16_t dtMs, int32_t milliHz)
        {
            // 2^32 / 10^6 cycles-per-ms scale, in Q16: 4294.967296 * 65536.
            // Wraps modulo 2^32, which is exactly modulo one cycle.
            const auto perMs = uint32_t((int64_t(milliHz) * 281474977LL) >> 16);
            acc += perMs * dtMs;
            return get();
        }

        [[nodiscard]] uint16_t get() const { return uint16_t(acc >> 16); }

        void set(uint16_t phase) { acc = uint32_t(phase) << 16; }
    };

    // ---- shapes over a 16-bit phase -------------------------------------
    // sin16/cos16 from FastLED take the same phase directly, but their
    // piecewise-linear table peaks at 32645, not 32767: an oscillator built on
    // them raw stops 0.4 % short of its ends. These are rescaled to reach them.

    // FastLED's sin16 scaled to a true +-32767 peak.
    inline int32_t sinFull(uint16_t phase) { return (int32_t(isin16(phase)) * 32892) >> 15; }

    // Sine, 0..65535, starting at the middle and rising.
    inline uint16_t wave16(uint16_t phase)
    {
        const int32_t v = sinFull(phase) + 32768;
        return uint16_t(v < 0 ? 0 : (v > 65535 ? 65535 : v));
    }

    // Sine, 0..255, starting at the middle and rising.
    inline uint8_t wave8(uint16_t phase) { return uint8_t(wave16(phase) >> 8); }

    // Triangle 0 -> 255 -> 0 over one cycle.
    inline uint8_t tri8(uint16_t phase)
    {
        const uint16_t t = phase < 32768 ? phase : uint16_t(65535 - phase);
        return uint8_t(t >> 7);
    }

    // Saw, 0..255.
    inline uint8_t saw8(uint16_t phase) { return uint8_t(phase >> 8); }

    // Sine between lo and hi inclusive (hi < lo runs inverted).
    inline uint8_t osc8(uint16_t phase, uint8_t lo, uint8_t hi)
    {
        return uint8_t(lo + ((int16_t(hi) - lo) * int16_t(wave8(phase)) + 127) / 255);
    }

    // Sine between two Q8 positions: `oscQ8(p, q8(0), q8(15))` sweeps the
    // whole width of the matrix with subpixel precision, for pointWu().
    inline Q8 oscQ8(uint16_t phase, Q8 lo, Q8 hi)
    {
        // w + (w >> 15) maps 0..65535 onto 0..65536, so the top lands on hi.
        const uint32_t w = wave16(phase);
        return lo + Q8((int64_t(hi - lo) * (w + (w >> 15))) >> 16);
    }

    // amplitude * sin(phase) and amplitude * cos(phase): a point on a circle,
    // `cx + q8Cos(a, r), cy + q8Sin(a, r)`, without a float in sight.
    inline Q8 q8Sin(uint16_t phase, Q8 amplitude) { return Q8((int64_t(amplitude) * sinFull(phase)) >> 15); }
    inline Q8 q8Cos(uint16_t phase, Q8 amplitude) { return q8Sin(uint16_t(phase + 16384), amplitude); }

    // A value that wanders smoothly and unpredictably over 0..65535: a new
    // random target every 1/rate seconds, eased into with a smoothstep, so
    // there is never a corner. For slow drift of a centre, a hue, a wind.
    //
    //   core::Drift wind_;                                  // 8 bytes
    //   const uint16_t w = wind_.advance(dtMs, 300);         // ~3 s per turn
    struct Drift
    {
        // From the middle, so that a fresh Drift is all zeros: GCC would start
        // an array of anything else from a constant, which costs RAM and which
        // a module (src/modules) cannot have.
        uint32_t acc = 0;
        int16_t from = 0;
        int16_t to = 0;

        // `milliHz` is how many new targets a second, x1000.
        uint16_t advance(uint16_t dtMs, uint32_t milliHz)
        {
            const uint32_t before = acc;
            const auto perMs = uint32_t((uint64_t(milliHz) * 281474977ULL) >> 16);
            acc += perMs * dtMs;
            if (acc < before) // passed a knot: start towards a new target
            {
                from = to;
                to = int16_t(random16() - 32768);
            }
            return get();
        }

        [[nodiscard]] uint16_t get() const
        {
            // Smoothstep 3t^2 - 2t^3 on the position between knots.
            const uint64_t t = acc >> 16;
            const uint64_t s = (t * t * ((3ULL << 16) - 2 * t)) >> 32;
            return uint16_t(32768 + from + ((int32_t(to) - from) * int64_t(s) >> 16));
        }
    };
}
