// Micro-benchmarks behind `preview.py perf`: what one operation of a few
// classes costs on this host, next to what it is estimated to cost on the
// lamp's LX106. The ratio turns host time into a rough device time.
//
// The device figures are estimates, not measurements: instruction counts of
// the hot path read off the d1_mini disassembly (FastLED's functions as the
// board build compiles them; the ESP8266 ROM's __udivsi3/__mulsf3/__addsf3,
// which are not in the toolchain, from the size and shape of libgcc's xtensa
// lib1funcs/ieee754-sf), at ~1.2 cycles per instruction for load-use and
// taken-branch stalls, plus the call. Each is good to maybe +-30 %, which is
// why the script prints the spread between the integer kernels and calls the
// result +-2x. Corrected against the lamp's own "Кадр" readout, the factor
// becomes a measurement (`preview.py perf --device NAME=MS`).
//
// Every kernel does 256 operations - one per LED of the 16x16 matrix - on
// inputs the compiler cannot see through, into outputs it must keep.

#include "Calibrate.h"

#include <chrono>
#include <cstdio>
#include <random>

#include <FastLED.h>

namespace
{
    constexpr int kOps = 256;

    // Inputs drawn at run time, outputs read back into a checksum: neither
    // side can be folded away.
    uint8_t g_u8a[kOps], g_u8b[kOps];
    uint16_t g_u16[kOps];
    uint32_t g_num[kOps], g_den[kOps], g_q[kOps];
    float g_fin[kOps], g_fout[kOps];
    CRGB g_px[kOps];
    CRGBPalette16 g_pal = PartyColors_p;
    volatile uint32_t g_knob = 1;
    volatile uint32_t g_sink = 0;

    // The optimiser must assume memory changed between passes.
    inline void barrier() { asm volatile("" ::: "memory"); }

    void fade()
    {
        // fadeToBlackBy() on the whole frame: 3 loads, 3 multiplies, 3 stores.
        nscale8(g_px, kOps, uint8_t(200 + g_knob));
    }

    void sine()
    {
        for (int i = 0; i < kOps; ++i) g_u16[i] = uint16_t(sin16(uint16_t(g_u16[i] + g_knob * 977)));
    }

    void noise()
    {
        const uint16_t z = uint16_t(g_knob * 13);
        for (int i = 0; i < kOps; ++i)
            g_u8a[i] = inoise8(uint16_t((i & 15) * 37 + g_knob), uint16_t((i >> 4) * 41), z);
    }

    void palette()
    {
        for (int i = 0; i < kOps; ++i) g_px[i] = ColorFromPalette(g_pal, g_u8a[i], uint8_t(g_u8b[i] | 1));
    }

    void hsv()
    {
        for (int i = 0; i < kOps; ++i) g_px[i] = CHSV(g_u8a[i], 240, uint8_t(g_u8b[i] | 1));
    }

    void divide()
    {
        for (int i = 0; i < kOps; ++i) g_q[i] = g_num[i] / g_den[i];
    }

    void floatMadd()
    {
        const float k = float(g_knob) * 0.37f;
        for (int i = 0; i < kOps; ++i) g_fout[i] = g_fin[i] * k + 1.5f;
    }

    struct Kernel
    {
        const char* name;
        const char* cls; // int, div, float: the script groups by it
        // Estimated LX106 cycles per operation, loop and call included.
        unsigned cycles;
        const char* basis;
        void (*run)();
    };

    const Kernel kKernels[] = {
        {"fade", "int", 17,
         "fl::nscale8 per LED: 3 l8ui, 3 mul16u, 3 shifts, 3 s8i, pointer/loop ~14 insns", fade},
        {"sin16", "int", 24,
         "sin16_C inline: ~18 insns, two DRAM table loads; l16ui/s16i and loop", sine},
        {"inoise8_3d", "int", 450,
         "inoise8_raw: 14 P() lookups, 3 ease8, 8 grad8 with branches, 7 lerp7by8 "
         "~350 insns on the taken path (3.3 KB of code for all paths)", noise},
        {"ColorFromPalette", "int", 90,
         "CRGBPalette16, blend: 65 insns read off the d1_mini disassembly, call, 3 stores", palette},
        {"hsv2rgb", "int", 95,
         "hsv2rgb_rainbow: ~70 insns on one of 8 section paths (375 B of code), call, 3 stores", hsv},
        {"div32", "div", 90,
         "u32 / u32 (16-bit / 8-bit operands) in the ROM's __udivsi3: no divide unit, "
         "table-driven normalise + ~5 insns per quotient bit, call", divide},
        {"float_madd", "float", 120,
         "a * k + c in the ROM's soft-float: __mulsf3 (no 32x32 high multiply, 16-bit "
         "partial products) ~55 + __addsf3 ~45 insns, two calls", floatMadd},
    };

    void seed()
    {
        std::mt19937 rng(7);
        for (int i = 0; i < kOps; ++i)
        {
            g_u8a[i] = uint8_t(rng());
            g_u8b[i] = uint8_t(rng());
            g_u16[i] = uint16_t(rng());
            g_num[i] = rng() & 0xFFFF;
            g_den[i] = 1 + rng() % 255;
            g_fin[i] = float(rng() % 1000) / 7.0f;
            g_px[i] = CRGB(uint8_t(rng()), uint8_t(rng()), uint8_t(rng()));
        }
    }

    uint32_t checksum()
    {
        uint32_t s = 0;
        for (int i = 0; i < kOps; ++i)
            s += g_u8a[i] + g_u16[i] + g_q[i] + uint32_t(g_fout[i]) + g_px[i].r + g_px[i].g + g_px[i].b;
        return s;
    }
}

namespace preview
{
    int calibrate()
    {
        using clock = std::chrono::steady_clock;
        // Many short trials, the fastest counts: a trial well under a
        // scheduler timeslice is usually not preempted even on a busy host.
        constexpr int kPasses = 20;
        constexpr int kTrials = 60;
        seed();
        // A laptop core idles at a fraction of its clock and takes a moment
        // to ramp up; timing the first kernel during the ramp skews the factor.
        for (const auto until = clock::now() + std::chrono::milliseconds(300); clock::now() < until;) noise();
        for (const Kernel& k : kKernels)
        {
            for (int i = 0; i < 50; ++i) k.run(); // warm the cache and the branch predictor
            double best = 1e30;
            for (int t = 0; t < kTrials; ++t)
            {
                const auto t0 = clock::now();
                for (int p = 0; p < kPasses; ++p)
                {
                    k.run();
                    barrier();
                }
                const double ns = std::chrono::duration<double, std::nano>(clock::now() - t0).count();
                if (ns < best) best = ns;
            }
            g_sink = g_sink + checksum();
            printf("{\"kernel\":\"%s\",\"class\":\"%s\",\"host_ns\":%.4f,\"lx106_cycles\":%u,\"basis\":\"%s\"}\n",
                   k.name, k.cls, best / (double(kPasses) * kOps), k.cycles, k.basis);
        }
        return 0;
    }
}
