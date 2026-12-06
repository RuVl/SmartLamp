// Galaxy: a spiral galaxy turning in the dark - luminous arms twisting out
// of a bright core, clumped with dust and star clouds that turn with them,
// and a few faint stars twinkling between the arms. Mode Гипноз is the same
// spiral without the galaxy: full screen, high contrast, endlessly pulling
// inward, in black and white or in rainbow colours.
//
// Own implementation (spinwheel idea after zranger, MIT).

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Flash.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Polar.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    enum Mode : uint8_t
    {
        kGalaxy,
        kHypnosis,
        kHypnosisRainbow,
    };

    // Background stars, scattered by hand over the dark corners: a hash of
    // the coordinates lined them up in rows.
    constexpr uint8_t kStarCount = 12;
    alignas(4) const uint8_t kStars[kStarCount][2] CORE_PROGMEM = {
        {0, 1}, {2, 14}, {14, 0}, {15, 12}, {1, 5}, {12, 15}, {15, 3}, {4, 0}, {0, 12}, {11, 1}, {14, 9}, {6, 15}};

    struct Galaxy final : core::Effect
    {
        PARAM(arms, "Рукава", 1, 6, 2);
        PARAM(twist, "Закрутка", 1, 100, 70);
        PARAM(speed, "Скорость", 1, 100, 30);
        PARAM(mode, "Режим", core::Select{FSTR("Галактика;Гипноз;Гипноз-радуга"), 0});
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 8});

        void render(core::Frame& f, uint16_t dtMs) override
        {
            // Turns a second: 0.05 at 1, 1.5 at 100.
            const auto rate = int32_t(core::sliderMapF(speed, 50.0f, 1500.0f));
            const uint16_t spin = spin_.advance(dtMs, rate);
            const auto n = uint8_t(arms);
            // The arm angle for n arms; the u16 product wraps exactly on a
            // turn, so the pattern never jumps.
            const auto turn = uint8_t((uint32_t(spin) * n) >> 8);
            // How far an arm winds from the centre to the edge, signed: 50 is
            // straight spokes, 1 and 100 wind 1.4 turns either way. Q4 per
            // polar radius unit.
            const auto m = uint8_t(mode);
            // The hypnotic spiral wants more turns than a galaxy has.
            const int32_t wind = (int32_t(twist) - 50) * (m == kGalaxy ? 48 : 96) / 50;
            const core::PaletteRef p = core::palette(uint8_t(palette));
            const uint16_t twinkle = twinkle_.advance(dtMs, 400);
            // Dust drifts very slowly inside the turning frame.
            dust_ += dtMs;
            const auto dz = uint16_t(dust_ >> 3);
            // Rotation of the dust with the galaxy (the arms turn at
            // spin / 1 turn, whatever their number).
            const int32_t c = core::sinFull(uint16_t(16384 - spin));
            const int32_t s = core::sinFull(uint16_t(-spin));

            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const uint8_t a = core::polarAngle(x, y);
                    const uint8_t r = core::polarRadius(x, y);
                    const auto phase = uint8_t(a * n - ((int32_t(r) * wind) >> 4) - turn);
                    uint8_t arm = core::isin8(phase);
                    CRGB& px = f.at(x, y);
                    if (m == kHypnosis)
                    {
                        arm = scale8(arm, arm);
                        px = CRGB(arm, arm, arm);
                        continue;
                    }
                    if (m == kHypnosisRainbow)
                    {
                        px = CHSV(uint8_t(r * 2 + (spin >> 6)), 255, arm);
                        continue;
                    }

                    // Narrower arms with dark lanes between them.
                    arm = scale8(arm, arm);
                    // Arms keep their light to a third of the way out, then
                    // fade to nothing at 8.5 px, so the corners are empty sky
                    // and the galaxy reads as an object, not a pattern.
                    // 742/256 = 255/88.
                    const uint8_t fall = r <= 48 ? 255 : (r >= 136 ? 0 : uint8_t(255 - (((r - 48) * 742) >> 8)));
                    if (fall == 0 || arm == 0)
                    {
                        px = CRGB::Black;
                        continue;
                    }
                    // Dust and star clouds, in the galaxy's own frame.
                    const int32_t dx = int32_t(2 * x) - (f.width() - 1);
                    const int32_t dy = int32_t(2 * y) - (f.height() - 1);
                    const int32_t rx = (dx * c - dy * s) >> 15;
                    const int32_t ry = (dx * s + dy * c) >> 15;
                    const uint8_t clump = inoise8(uint16_t(rx * 40 + 32768), uint16_t(ry * 40 + 32768), dz);
                    arm = scale8(arm, uint8_t(96 + scale8(clump, 159)));
                    const uint8_t bri = scale8(arm, fall);
                    // Colour from the palette by radius: young blue arms
                    // outside, older warm light inside.
                    CRGB col = p(uint8_t(60 + (r > 150 ? 150 : r)), bri);
                    // The bulge: a soft white-gold glow that does not turn.
                    if (r < 64)
                    {
                        const auto core8 = uint8_t((64 - r) * 4 - 1);
                        col += CRGB(255, 200, 130).nscale8(scale8(core8, core8));
                    }
                    px = col;
                }
            if (m != kGalaxy) return;
            // Faint stars twinkle where the sky is dark; kept below the arms'
            // brightness so they do not outshine the galaxy.
            for (uint8_t i = 0; i < kStarCount; ++i)
            {
                CRGB& px = f.at(CORE_READ_BYTE(&kStars[i][0]), CORE_READ_BYTE(&kStars[i][1]));
                if (px.getAverageLight() > 24) continue;
                const uint8_t tw = core::osc8(uint16_t(twinkle * (1 + (i & 3)) + i * 9000), 8, 64);
                px += CRGB(tw, tw, uint8_t(tw + 12));
            }
        }

    private:
        core::Phase spin_;
        core::Phase twinkle_;
        uint32_t dust_ = 0;
    };
}

REGISTER_EFFECT(Galaxy, "Галактика", Space)
