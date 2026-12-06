// Twinkle: fairy lights. Every pixel fades in and out on its own clock and at
// its own pace, over a dim background in the palette's colour; incandescent
// palettes redden as they dim, like a cooling filament.
//
// Port of FastLED examples/TwinkleFox (c) 2015 Mark Kriegsman. MIT licence:
// https://github.com/FastLED/FastLED/blob/master/LICENSE
// Changes: the clock is the effect's own accumulated time (no millis()), the
// speed is a continuous multiplier, palettes live in flash, Russian names.
// Tuned for a 16x16 lamp rather than a strip: twinkles peak at full value
// even in the dim palettes, the background of light palettes is darker and
// the incandescent cooling is strong enough to see.
//
// Stateless: each pixel's clock offset, speed and colour come from a tiny
// PRNG reseeded to the same value every frame, so the whole effect is 4
// bytes of state.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Flash.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    // The TwinkleFox palettes. A palette whose first two entries are equal
    // gets a dim background in that colour (see background()).
    constexpr uint32_t kC9Red = 0xB80400;
    constexpr uint32_t kC9Orange = 0x902C02;
    constexpr uint32_t kC9Green = 0x046002;
    constexpr uint32_t kC9Blue = 0x070758;
    constexpr uint32_t kC9White = 0x606820;
    const TProgmemRGBPalette16 kRetro FL_PROGMEM = {kC9Red,   kC9Orange, kC9Red,   kC9Orange, kC9Orange, kC9Red,
                                                    kC9Orange, kC9Red,   kC9Green, kC9Green,  kC9Green,  kC9Green,
                                                    kC9Blue,  kC9Blue,   kC9Blue,  kC9White};

    constexpr uint32_t kFairy = 0xFFE42D;
    constexpr uint32_t kHalfFairy = (kFairy >> 1) & 0x7F7F7F;
    constexpr uint32_t kQuarterFairy = (kFairy >> 2) & 0x3F3F3F;
    const TProgmemRGBPalette16 kFairyLight FL_PROGMEM = {
        kFairy, kFairy, kFairy, kFairy, kHalfFairy, kHalfFairy, kFairy, kFairy,
        kQuarterFairy, kQuarterFairy, kFairy, kFairy, kFairy, kFairy, kFairy, kFairy};

    const TProgmemRGBPalette16 kSnow FL_PROGMEM = {0x304048, 0x304048, 0x304048, 0x304048, 0x304048, 0x304048,
                                                   0x304048, 0x304048, 0x304048, 0x304048, 0x304048, 0x304048,
                                                   0x304048, 0x304048, 0x304048, 0xE0F0FF};

    constexpr uint32_t kHollyGreen = 0x00580C;
    constexpr uint32_t kHollyRed = 0xB00402;
    const TProgmemRGBPalette16 kHolly FL_PROGMEM = {
        kHollyGreen, kHollyGreen, kHollyGreen, kHollyGreen, kHollyGreen, kHollyGreen, kHollyGreen, kHollyGreen,
        kHollyGreen, kHollyGreen, kHollyGreen, kHollyGreen, kHollyGreen, kHollyGreen, kHollyGreen, kHollyRed};

    constexpr uint32_t kIce1 = 0x0C1040;
    constexpr uint32_t kIce2 = 0x182080;
    constexpr uint32_t kIce3 = 0x5080C0;
    const TProgmemRGBPalette16 kIce FL_PROGMEM = {kIce1, kIce1, kIce1, kIce1, kIce1, kIce1, kIce1, kIce1,
                                                  kIce1, kIce1, kIce1, kIce1, kIce2, kIce2, kIce2, kIce3};

    constexpr uint32_t kRed = 0xFF0000;
    constexpr uint32_t kGreen = 0x008000;
    constexpr uint32_t kGray = 0x808080;
    constexpr uint32_t kBlue = 0x0000FF;
    const TProgmemRGBPalette16 kRedGreenWhite FL_PROGMEM = {kRed, kRed, kRed, kRed, kRed, kRed, kRed, kRed,
                                                            kRed, kRed, kGray, kGray, kGreen, kGreen, kGreen, kGreen};
    const TProgmemRGBPalette16 kBlueWhite FL_PROGMEM = {kBlue, kBlue, kBlue, kBlue, kBlue, kBlue, kBlue, kBlue,
                                                        kBlue, kBlue, kBlue, kBlue, kBlue, kGray, kGray, kGray};

    const TProgmemRGBPalette16& paletteAt(uint8_t i)
    {
        switch (i)
        {
        case 1: return kFairyLight;
        case 2: return kSnow;
        case 3: return kHolly;
        case 4: return kIce;
        case 5: return kRedGreenWhite;
        case 6: return kBlueWhite;
        default: return kRetro;
        }
    }

    // 0 -> 255 in a third of the cycle, then back down over the rest: a
    // quick swell and a long fade, the way a fairy light glints.
    uint8_t attackDecayWave8(uint8_t i)
    {
        if (i < 86) return uint8_t(i * 3);
        i = uint8_t(i - 86);
        return uint8_t(255 - (i + (i / 2)));
    }

    struct Twinkle final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(density, "Плотность", 1, 8, 3);
        PARAM(palette, "Палитра", core::Select{FSTR("Ретро;Феи;Снег;Остролист;Лёд;Праздник;Сине-белый"), 1});
        PARAM(warm, "Тёплое затухание", core::Switch{true});

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (int16_t(speed) != speedSeen_)
            {
                speedSeen_ = speed;
                rate_ = uint16_t(core::sliderMapF(speedSeen_, 0.25f, 4.0f) * 256.0f);
            }
            // The effect's own clock in TwinkleFox milliseconds, with the
            // fraction kept apart so the whole part runs for weeks before it
            // wraps (as millis() did in the original).
            frac_ += uint32_t(rate_) * dtMs;
            clock_ += frac_ >> 8;
            frac_ &= 0xFF;
            const uint32_t clock32 = clock_;

            const TProgmemRGBPalette16& pal = paletteAt(uint8_t(palette));
            const CRGB bg = background(pal);
            const uint8_t bgLight = bg.getAverageLight();
            const auto dens = uint8_t(density);
            const bool incandescent = warm.on();

            // A hash of the pixel index: pixel i always gets the same offset,
            // speed and colour salt, so nothing needs storing. The
            // original's 16-bit LCG stepped from pixel to pixel correlates
            // neighbours, and on a 16-wide matrix whole rows and columns
            // twinkled in sync; a finalising mix (murmur3's) has no such
            // structure.
            uint32_t i = 0;
            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    uint32_t h = (++i) * 0x9E3779B1u;
                    h ^= h >> 15;
                    h *= 0x85EBCA6Bu;
                    h ^= h >> 13;
                    const auto offset = uint16_t(h);
                    const auto bits = uint8_t(h >> 16);
                    // Speed 1.0 .. 2.9x, in Q5.3.
                    const auto speedQ53 = uint8_t((((bits >> 4) + (bits & 0x0F)) & 0x0F) + 0x08);
                    const uint32_t myClock = ((clock32 * speedQ53) >> 3) + offset;
                    const auto salt = uint8_t(h >> 24);

                    const CRGB c = oneTwinkle(pal, myClock, salt, dens, incandescent);
                    const uint8_t cLight = c.getAverageLight();
                    const int16_t delta = int16_t(cLight) - bgLight;
                    CRGB& px = f.at(x, y);
                    // A twinkle brighter than the background shows; one just
                    // above it blends in, so it rises out of the background
                    // instead of popping.
                    if (delta >= 32 || !bg)
                        px = c;
                    else if (delta > 0)
                        px = blend(bg, c, uint8_t(delta * 8));
                    else
                        px = bg;
                }
        }

    private:
        static CRGB oneTwinkle(const TProgmemRGBPalette16& pal, uint32_t ms, uint8_t salt, uint8_t density,
                               bool incandescent)
        {
            // TWINKLE_SPEED 4 of the original: a tick is 16 ms of the clock.
            const auto ticks = uint16_t(ms >> 4);
            const auto fastCycle = uint8_t(ticks);
            auto slowCycle = uint16_t((ticks >> 8) + salt);
            slowCycle = uint16_t(slowCycle + core::isin8(uint8_t(slowCycle)));
            slowCycle = uint16_t((slowCycle * 2053) + 1384);
            const auto slowCycle8 = uint8_t((slowCycle & 0xFF) + (slowCycle >> 8));

            uint8_t bright = 0;
            if (((slowCycle8 & 0x0E) / 2) < density) bright = attackDecayWave8(fastCycle);
            if (bright == 0) return CRGB::Black;

            const auto hue = uint8_t(slowCycle8 - salt);
            // At full value before dimming: Snow, Holly and Ice peak at
            // 72-128 and over a background of the same colour they would
            // hardly twinkle.
            CRGB c = ColorFromPalette(pal, hue, 255, NOBLEND);
            c.maximizeBrightness();
            c.nscale8(bright);
            // A dimming incandescent bulb loses blue and green first. The
            // original's >> 4 is invisible at 8 bits on a lamp.
            if (incandescent && fastCycle >= 128)
            {
                const auto cooling = uint8_t((fastCycle - 128) >> 2);
                c.g = qsub8(c.g, cooling);
                c.b = qsub8(c.b, uint8_t(cooling * 2));
            }
            return c;
        }

        // A palette that starts with two equal colours is "mostly that
        // colour": its background is that colour, dimmed by how bright it is.
        static CRGB background(const TProgmemRGBPalette16& pal)
        {
            const CRGB first = ColorFromPalette(pal, 0, 255, NOBLEND);
            const CRGB second = ColorFromPalette(pal, 16, 255, NOBLEND);
            if (first != second) return CRGB::Black;
            CRGB bg = first;
            const uint8_t light = bg.getAverageLight();
            if (light > 64)
                bg.nscale8_video(8);
            else if (light > 16)
                bg.nscale8_video(64);
            else
                bg.nscale8_video(86);
            return bg;
        }

        uint32_t clock_ = 0;
        uint32_t frac_ = 0;
        uint16_t rate_ = 256;
        int16_t speedSeen_ = -1;
    };
}

REGISTER_EFFECT(Twinkle, "Мерцание", Light)
