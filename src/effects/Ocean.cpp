// Ocean: slow layered swells in blue-green water with whitecaps where the
// crests pile up.
//
// Port of the Pacifica example from FastLED (examples/Pacifica), by Mark
// Kriegsman and Mary Corey March, 2019. Changes: two-dimensional (each layer's
// colour index runs along a row and is offset per row, so the swells travel
// diagonally and each layer at its own angle); three layers instead of four
// (the fourth was barely visible and cost a millisecond); every beatsin/beat
// oscillator replaced by an accumulated core::Phase, because the originals
// read millis() and would jump when the speed slider moves; speed, foam and
// water-tint controls.
//
// Copyright (c) 2013 FastLED
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to
// deal in the Software without restriction, including without limitation the
// rights to use, copy, modify, merge, publish, distribute, sublicense, and/or
// sell copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
// FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
// IN THE SOFTWARE.
#include <FastLED.h>
#include "core/Curve.h"
#include "core/Flash.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    // Pacifica's three palettes, in flash. Mostly near-black blues with a
    // bright green-blue top: the bright end only shows where a layer's index
    // swings high, which is what draws the thin wave lines.
    const TProgmemRGBPalette16 kPacifica1 CORE_PROGMEM = {
        0x000507, 0x000409, 0x00030B, 0x00030D, 0x000210, 0x000212, 0x000114, 0x000117,
        0x000019, 0x00001C, 0x000026, 0x000031, 0x00003B, 0x000046, 0x14554B, 0x28AA50};
    const TProgmemRGBPalette16 kPacifica2 CORE_PROGMEM = {
        0x000507, 0x000409, 0x00030B, 0x00030D, 0x000210, 0x000212, 0x000114, 0x000117,
        0x000019, 0x00001C, 0x000026, 0x000031, 0x00003B, 0x000046, 0x0C5F52, 0x19BE5F};
    const TProgmemRGBPalette16 kPacifica3 CORE_PROGMEM = {
        0x000208, 0x00030E, 0x000514, 0x00061A, 0x000820, 0x000927, 0x000B2D, 0x000C33,
        0x000E39, 0x001040, 0x001450, 0x001860, 0x001C70, 0x002080, 0x1040BF, 0x2060FF};

    // Final per-channel scale and floor for each water choice. Pacifica's own
    // "deepen" step (blue x145, green x200, floor 2/5/7) is the first; the
    // others tint the same light instead of carrying three more palette sets.
    struct Tint
    {
        uint8_t r, g, b;   // scale8 factors
        uint8_t fr, fg, fb; // floor, so the deep water never goes black
    };
    const Tint kTints[] CORE_PROGMEM = {
        {255, 200, 145, 2, 5, 7},   // Пацифика
        {150, 255, 120, 1, 9, 8},   // Тропики: turquoise, lighter
        {120, 120, 170, 0, 1, 5},   // Ночь: deep blue, moonlit caps
    };

    struct Ocean final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(foam, "Пена", 1, 100, 50);
        PARAM(water, "Вода", core::Select{FSTR("Пацифика;Тропики;Ночь"), 0});

        void render(core::Frame& f, uint16_t dtMs) override
        {
            // Every oscillator runs on one scaled clock, so the speed slider
            // slows the whole sea uniformly, the way the original's would if it
            // were played back slower. The remainder carries between frames.
            if (int16_t(speed) != speedSeen_)
            {
                speedSeen_ = speed;
                mult_ = uint16_t(core::sliderMapF(speedSeen_, 0.3f, 4.0f) * 256.0f + 0.5f);
            }
            clock_ += uint32_t(dtMs) * mult_;
            const auto dt = uint16_t(clock_ >> 8);
            clock_ &= 0xFF;

            // The original's beatsin16(3), beatsin16(4), beatsin88(1011) and so
            // on, as phases; rates in millihertz (n bpm = n * 1000 / 60).
            const uint16_t sf1 = osc16(sf1_.advance(dt, 50), 179, 269);
            const uint16_t sf2 = osc16(sf2_.advance(dt, 67), 179, 269);
            const uint32_t d1 = (uint32_t(dt) * sf1) / 256;
            const uint32_t d2 = (uint32_t(dt) * sf2) / 256;
            const uint32_t d21 = (d1 + d2) / 2;
            ci1_ += uint16_t(d1 * osc16(m1_.advance(dt, 66), 10, 13));
            ci2_ -= uint16_t(d21 * osc16(m2_.advance(dt, 51), 8, 11));
            ci3_ -= uint16_t(d1 * osc16(m3_.advance(dt, 33), 5, 7));

            // Layer phases (beat16(301) etc. read as 1.18..2.35 bpm).
            const uint16_t off1 = uint16_t(0 - o1_.advance(dt, 20));
            const uint16_t off2 = o2_.advance(dt, 26);
            const uint16_t off3 = uint16_t(0 - o3_.advance(dt, 33));
            const uint16_t scale1 = osc16(s1_.advance(dt, 50), 11 * 256, 14 * 256);
            const uint16_t scale2 = osc16(s2_.advance(dt, 67), 6 * 256, 9 * 256);
            const uint8_t bri1 = core::osc8(b1_.advance(dt, 167), 70, 130);
            const uint8_t bri2 = core::osc8(b2_.advance(dt, 283), 40, 80);
            const uint8_t bri3 = core::osc8(b3_.advance(dt, 150), 10, 38);

            f.fill(CRGB(2, 6, 10));
            // Row offsets differ per layer so the swell systems cross at
            // different angles instead of all running along the rows.
            layer(f, kPacifica1, ci1_, scale1, bri1, off1, 3150, 97);
            layer(f, kPacifica2, ci2_, scale2, bri2, off2, uint16_t(-1950), 61);
            layer(f, kPacifica3, ci3_, 6 * 256, bri3, off3, 4500, 151);

            whitecaps(f, dt);
            deepen(f);
        }

    private:
        // beatsin16-style sine between lo and hi.
        static uint16_t osc16(uint16_t phase, uint16_t lo, uint16_t hi)
        {
            return uint16_t(lo + ((uint32_t(hi - lo) * core::wave16(phase)) >> 16));
        }

        // Pacifica's pacifica_one_layer, a row at a time. The colour index
        // accumulates a sine-modulated step along the row - that running sum is
        // what bunches the bright index values into wave lines - and each row
        // starts a little further along, which tilts the lines.
        static void layer(core::Frame& f, const TProgmemRGBPalette16& pal, uint16_t ciStart, uint16_t waveScale,
                          uint8_t bri, uint16_t ioff, uint16_t rowCi, uint16_t rowAngle)
        {
            const uint16_t half = (waveScale / 2) + 20;
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                auto ci = uint16_t(ciStart + y * rowCi);
                auto angle = uint16_t(ioff + y * rowAngle * 4);
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    angle += 250 * 4;
                    const auto s16 = uint16_t(core::isin16(angle) + 32768);
                    ci += uint16_t(((scale16(s16, half) + half) * 3) >> 1);
                    const auto idx = uint8_t(scale16(uint16_t(core::isin16(ci) + 32768), 240));
                    // Saturating add per channel, inline: CRGB::operator+= is
                    // an out-of-line call, and this runs 768 times a frame.
                    const CRGB c = ColorFromPalette(pal, idx, bri, LINEARBLEND);
                    CRGB& px = f.at(x, y);
                    px.r = qadd8(px.r, c.r);
                    px.g = qadd8(px.g, c.g);
                    px.b = qadd8(px.b, c.b);
                }
            }
        }

        // Extra white where the layers line up brightly. The threshold ripples
        // across the matrix so the foam breaks in patches, not everywhere at once.
        void whitecaps(core::Frame& f, uint16_t dt)
        {
            const int foamOffset = -((int(foam) - 1) * 70) / 99; // 1 -> no caps, 100 -> frothy
            const int base = core::osc8(t1_.advance(dt, 150), 55, 65) + foamOffset;
            const uint8_t wave = core::saw8(t2_.advance(dt, 117));
            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const int threshold = base + scale8(core::isin8(uint8_t(wave + x * 7 + y * 13)), 20);
                    CRGB& c = f.at(x, y);
                    const int l = c.getAverageLight();
                    if (l > threshold)
                    {
                        const auto o = uint8_t(l - threshold > 255 ? 255 : l - threshold);
                        const uint8_t o2 = qadd8(o, o);
                        c += CRGB(o, o2, qadd8(o2, o2));
                    }
                }
        }

        void deepen(core::Frame& f) const
        {
            uint8_t w = uint8_t(water);
            if (w >= sizeof(kTints) / sizeof(kTints[0])) w = 0;
            const auto* t = reinterpret_cast<const uint8_t*>(&kTints[w]);
            const uint8_t sr = CORE_READ_BYTE(t + 0), sg = CORE_READ_BYTE(t + 1), sb = CORE_READ_BYTE(t + 2);
            const CRGB floor(CORE_READ_BYTE(t + 3), CORE_READ_BYTE(t + 4), CORE_READ_BYTE(t + 5));
            for (uint16_t i = 0; i < f.count(); ++i)
            {
                CRGB& c = f[i];
                c.r = scale8(c.r, sr);
                c.g = scale8(c.g, sg);
                c.b = scale8(c.b, sb);
                c |= floor;
            }
        }

        core::Phase sf1_, sf2_, m1_, m2_, m3_;
        core::Phase o1_, o2_, o3_, s1_, s2_;
        core::Phase b1_, b2_, b3_, t1_, t2_;
        uint32_t clock_ = 0;
        uint16_t ci1_ = 0, ci2_ = 0, ci3_ = 0;
        uint16_t mult_ = 256;
        int16_t speedSeen_ = -1;
    };
}

REGISTER_EFFECT(Ocean, "Океан", Water)
