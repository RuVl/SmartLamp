// Patterns: a tiled picture - zigzags, diamonds, hearts, bricks, smileys -
// scrolls over the lamp in any direction, with subpixel smoothness, its two
// colours slowly drifting round the colour wheel. «По очереди» changes the
// picture every ten seconds with a short cross-fade.
//
// Idea: FireLamp's «Узоры» (kostyamat and kDn, after vvip-68's patterns).
// Own implementation and own tile set.
//
// The original's tiles were 10x10, which does not divide 16: on the tube
// there would be a cut at the joint. These are 8x8, two of them round the
// lamp, so the picture closes on itself however it scrolls.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Flash.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kW = MATRIX_WIDTH;
    constexpr uint8_t kH = MATRIX_HEIGHT;
    constexpr uint8_t kTile = 8; // divides the circumference: the tiling closes round the lamp
    static_assert(MATRIX_WIDTH % kTile == 0, "tiles must divide the lamp's circumference");
    constexpr uint16_t kShowMs = 10000;
    constexpr uint16_t kFadeMs = 1200;

    // A tile: 8 rows of 8 two-bit texels, the top row first, as drawn below.
    // 0 background, 1 figure, 2 highlight, 3 black.
    struct Tile
    {
        uint8_t b[kTile * 2];
    };

    constexpr uint8_t texel(char c) { return c == '#' ? 1 : (c == 'o' ? 2 : (c == 'x' ? 3 : 0)); }

    constexpr Tile tile(const char (&s)[kTile * kTile + 1])
    {
        Tile t{};
        for (int y = 0; y < kTile; ++y)
            for (int x = 0; x < kTile; ++x)
            {
                const int bit = x * 2;
                t.b[y * 2 + bit / 8] = uint8_t(t.b[y * 2 + bit / 8] | (texel(s[y * kTile + x]) << (bit % 8)));
            }
        return t;
    }

    alignas(4) const Tile kTiles[] CORE_PROGMEM = {
        tile("##....##" // zigzag
             ".##..##."
             "..####.."
             "...##..."
             "##....##"
             ".##..##."
             "..####.."
             "...##..."),
        tile("...##..." // diamonds
             "..####.."
             ".######."
             "###oo###"
             ".######."
             "..####.."
             "...##..."
             "........"),
        tile("........" // hearts
             ".##.##.."
             "#o#####."
             "#######."
             ".#####.."
             "..###..."
             "...#...."
             "........"),
        tile("####...." // checks
             "#oo#...."
             "#oo#...."
             "####...."
             "....####"
             "....#..#"
             "....#..#"
             "....####"),
        tile("#......#" // scales
             ".#....#."
             "..####.."
             "oo....oo"
             "...##..."
             "..#..#.."
             ".#....#."
             "#......#"),
        tile(".##....." // polka dots
             "#o##...."
             "####...."
             ".##....."
             ".....##."
             "....#o##"
             "....####"
             ".....##."),
        tile("xxxxxxxx" // bricks
             "###x####"
             "#o#x#o##"
             "###x####"
             "xxxxxxxx"
             "#######x"
             "##o####x"
             "#######x"),
        tile("##......" // arrows
             ".##....."
             "..##...."
             "...oo..."
             "..##...."
             ".##....."
             "##......"
             "#......."),
        tile("...#...." // crosses
             "...#...."
             ".##o##.."
             "...#...."
             "...#...."
             "........"
             "........"
             "........"),
        tile("..####.." // smileys
             ".######."
             "##x##x##"
             "########"
             "#x####x#"
             "##xxxx##"
             ".######."
             "..####.."),
    };
    constexpr uint8_t kTileCount = sizeof(kTiles) / sizeof(kTiles[0]);

    struct TilePatterns final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 35);
        PARAM(dir, "Направление", core::Joystick{core::Joystick::Hold, 60, 30});
        PARAM(pattern, "Узор",
              core::Select{FSTR("По очереди;Зигзаг;Ромбы;Сердца;Клетка;Чешуя;Горошек;Кирпичи;Стрелки;Крестики;Смайлики"), 0});
        PARAM(sway, "Покачивание", core::Switch{false});

        void begin(core::Frame& f) override
        {
            f.clear();
            shown_ = random8(kTileCount);
            next_ = shown_;
            clockMs_ = 0;
            // Start between texels, the picture already a little soft, and
            // not with a tile's edge on the joint.
            offX_ = int32_t(5) << 15;
            offY_ = int32_t(1) << 15;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (dtMs > 100) dtMs = 100;
            if (speed != speedSeen_)
            {
                speedSeen_ = speed;
                pxPerS_ = int32_t(core::sliderMapF(speedSeen_, 0.3f, 8.0f) * 256.0f); // Q8 px/s
            }
            const int32_t jx = dir.x();
            const int32_t jy = dir.y();

            core::Q8 ox;
            core::Q8 oy;
            if (sway.on())
            {
                // Rocking about instead of running on: as far as the stick
                // says, about every five seconds at the default pace.
                const int32_t rate = pxPerS_ / 4;
                const core::Q8 reach = core::q8(kTile);
                ox = core::q8Sin(swayX_.advance(dtMs, rate), reach * jx / 100);
                oy = core::q8Sin(swayY_.advance(dtMs, rate * 4 / 5), reach * jy / 100);
            }
            else
            {
                // Kept within one tile: the picture repeats every 8 pixels
                // either way.
                constexpr int32_t kSpan = int32_t(kTile) << 16; // Q16 px
                offX_ = (offX_ + pxPerS_ * jx / 100 * dtMs * 256 / 1000) % kSpan;
                offY_ = (offY_ + pxPerS_ * jy / 100 * dtMs * 256 / 1000) % kSpan;
                ox = offX_ >> 8;
                oy = offY_ >> 8;
            }

            // The figure's colour runs a third of the wheel from the ground's
            // and breathes in saturation, as in the original.
            const uint8_t h = uint8_t(hue_.advance(dtMs, 25 + pxPerS_ / 64) >> 8);
            const uint8_t s = core::osc8(satPh_.advance(dtMs, 90), 150, 255);
            CRGB ink[4];
            ink[0] = CHSV(h, 255, 70); // dark ground: at 170 it was nearly as bright as the figure
            ink[1] = CHSV(uint8_t(h + 96), s, 255);
            ink[2] = CRGB(230, 230, 210);
            ink[3] = CRGB::Black;

            const uint8_t pick = uint8_t(pattern);
            uint8_t mix = 0;
            if (pick != 0)
            {
                shown_ = next_ = uint8_t(pick - 1);
                clockMs_ = 0;
            }
            else
            {
                clockMs_ = uint16_t(clockMs_ + dtMs);
                if (next_ == shown_ && clockMs_ >= kShowMs)
                {
                    next_ = uint8_t((shown_ + 1) % kTileCount);
                    clockMs_ = 0;
                }
                if (next_ != shown_)
                {
                    if (clockMs_ >= kFadeMs)
                    {
                        shown_ = next_;
                        clockMs_ = 0;
                    }
                    else
                    {
                        mix = uint8_t(uint32_t(clockMs_) * 255 / kFadeMs);
                    }
                }
            }

            // Every pixel sits at the same fraction of a texel (the whole
            // picture moves as one), so the horizontal half of the bilinear
            // blend is the same for every pair of inks: worked out once here,
            // 16 colours, and a pixel is one lookup per row and one blend.
            const uint8_t fx = core::q8Frac(ox);
            const uint8_t fy = core::q8Frac(oy);
            CRGB pair[16];
            for (uint8_t a = 0; a < 4; ++a)
                for (uint8_t b = 0; b < 4; ++b) pair[a * 4 + b] = blend(ink[a], ink[b], fx);
            const int32_t tx0 = core::q8Floor(ox);
            const int32_t ty0 = core::q8Floor(oy);
            for (uint8_t y = 0; y < kH; ++y)
            {
                const int32_t ty = ty0 + y;
                const uint16_t lo0 = row(shown_, ty);
                const uint16_t hi0 = row(shown_, ty + 1);
                const uint16_t lo1 = mix ? row(next_, ty) : 0;
                const uint16_t hi1 = mix ? row(next_, ty + 1) : 0;
                for (uint8_t x = 0; x < kW; ++x)
                {
                    const auto tx = uint8_t((tx0 + x) & (kTile - 1));
                    const auto tn = uint8_t((tx + 1) & (kTile - 1));
                    CRGB c = blend(pair[texel2(lo0, tx) * 4 + texel2(lo0, tn)], pair[texel2(hi0, tx) * 4 + texel2(hi0, tn)], fy);
                    if (mix)
                        c = blend(c, blend(pair[texel2(lo1, tx) * 4 + texel2(lo1, tn)], pair[texel2(hi1, tx) * 4 + texel2(hi1, tn)], fy),
                                  mix);
                    f.at(x, y) = c;
                }
            }
        }

    private:
        // Row ty of tile t (counted from the bottom) as 8 two-bit texels.
        static uint16_t row(uint8_t t, int32_t ty)
        {
            const int32_t r = (kTile - 1) - (ty & (kTile - 1)); // the tile is stored top row first
            return uint16_t(CORE_READ_BYTE(&kTiles[t].b[r * 2]) | (CORE_READ_BYTE(&kTiles[t].b[r * 2 + 1]) << 8));
        }

        static uint8_t texel2(uint16_t r, uint8_t tx) { return uint8_t((r >> (tx * 2)) & 3); }

        core::Phase hue_;
        core::Phase satPh_;
        core::Phase swayX_;
        core::Phase swayY_;
        int32_t offX_ = 0; // Q16 px
        int32_t offY_ = 0;
        int32_t pxPerS_ = 256;
        int16_t speedSeen_ = -1;
        uint16_t clockMs_ = 0;
        uint8_t shown_ = 0;
        uint8_t next_ = 0;
    };
}

REGISTER_EFFECT(TilePatterns, "Узоры", Patterns)
