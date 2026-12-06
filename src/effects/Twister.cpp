// Twister: a square bar standing upright, turning about its own axis and
// twisting like a candy stick - the Amiga demo classic, made for 16 rows.
// Each row is a slice of the bar: its four corners turn by an angle that
// varies along the height, and the faces between corners that point at the
// viewer are drawn, each in its own colour and lit by how squarely it faces
// us.
//
// Own implementation.

#include <FastLED.h>

#include "core/Fixed.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    struct Twister final : core::Effect
    {
        PARAM(rot, "Вращение", 1, 100, 65);
        PARAM(twist, "Закрутка", 1, 100, 50);
        PARAM(width, "Толщина", 1, 100, 50);
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});
        PARAM(stripes, "Полоски", core::Switch{false});

        // Retrofit hook for two colour pickers (B9): alternate faces in two
        // colours instead of four from the palette.
        void faceColors(CRGB a, CRGB b)
        {
            colorA_ = a;
            colorB_ = b;
            twoColors_ = true;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            // -0.6..0.6 turns a second; 50 stands still (and still twists).
            const uint16_t spin = spin_.advance(dtMs, (int32_t(rot) - 50) * 12);
            // The twist travels up the bar at its own slow pace.
            const uint16_t wave = wave_.advance(dtMs, 230);
            // From a sixteenth to half a turn of twist along the height:
            // even at 1 the bar keeps a little life.
            const int32_t amp = 4096 + (int32_t(twist) - 1) * 28672 / 99;
            // Half-diagonal of the bar: 2..7 px.
            const core::Q8 half = core::q8(2) + (int32_t(width) - 1) * core::q8(5) / 99;
            const core::Q8 cx = core::q8(f.width() - 1) / 2;
            const core::PaletteRef p = core::palette(uint8_t(palette));
            const bool striped = stripes.on();

            f.clear();
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                // This row's angle: the spin plus the twist wave.
                const auto theta = uint16_t(spin + ((amp * core::sinFull(uint16_t(wave + y * 4096))) >> 15));
                core::Q8 e[5];
                for (uint8_t i = 0; i < 4; ++i)
                    e[i] = cx + core::q8Sin(uint16_t(theta + i * 16384), half);
                e[4] = e[0];

                for (uint8_t i = 0; i < 4; ++i)
                {
                    const core::Q8 l = e[i];
                    const core::Q8 r = e[i + 1];
                    if (r <= l) continue; // facing away
                    // Face lit by how squarely it faces us: its projected
                    // width against the full width of a side.
                    const int32_t span = r - l;
                    const int32_t full = (half * 181) >> 7; // side = half-diagonal x sqrt 2
                    const auto lit = uint8_t(45 + (span >= full ? 210 : span * 210 / full));
                    // Faces a quarter of a cyclic palette apart; a linear one (fire
                    // starts at black) is spread over its visible part.
                    CRGB c = twoColors_ ? ((i & 1) ? colorB_ : colorA_)
                                        : p(uint8_t(p.cyclic ? i * 64 : 48 + i * 64 - i * 8));
                    uint8_t bri = lit;
                    if (striped)
                    {
                        // Candy stripes wind round the bar and slide as it turns.
                        // White bands over the face colour, as on a candy
                        // stick; dimming alone read as a darker bar.
                        const uint8_t s = core::isin8(uint8_t(y * 48 + (theta >> 8) + i * 64));
                        c = blend(c, CRGB::White, uint8_t(scale8(s, s) >> 1));
                    }
                    c.nscale8_video(bri);
                    span1(f, y, l, r, c);
                }
            }
        }

    private:
        // Pixels of row y covered by [l, r) in Q8, each by the share of it the
        // span covers: the bar's sides glide instead of stepping.
        static void span1(core::Frame& f, uint8_t y, core::Q8 l, core::Q8 r, CRGB c)
        {
            // Pixel x covers [x - 0.5, x + 0.5).
            const int32_t x0 = core::q8Floor(l + 128);
            const int32_t x1 = core::q8Floor(r + 127);
            for (int32_t x = x0; x <= x1; ++x)
            {
                if (x < 0 || x >= f.width()) continue;
                const core::Q8 pl = core::q8(int(x)) - 128;
                const core::Q8 pr = pl + 256;
                const core::Q8 a = l > pl ? l : pl;
                const core::Q8 b = r < pr ? r : pr;
                if (b <= a) continue;
                CRGB part = c;
                if (b - a < 256) part.nscale8(uint8_t(b - a));
                f.at(uint8_t(x), y) += part; // two faces meeting share an edge pixel
            }
        }

        core::Phase spin_;
        core::Phase wave_;
        CRGB colorA_ = CRGB::Red;
        CRGB colorB_ = CRGB::White;
        bool twoColors_ = false;
    };
}

REGISTER_EFFECT(Twister, "Твистер", Geometry)
