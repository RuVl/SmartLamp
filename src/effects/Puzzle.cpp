// Puzzle toys that scramble and solve themselves: a 4x4 grid of colour tiles
// whose rows and columns slide round, the fifteen puzzle, and a combination
// lock of four spinning rings. Each mixes itself up move by move, then plays
// the moves back in reverse until it is solved, glows for a moment, and
// starts again.
//
// The lamp is a tube, and the grid of four tiles of four pixels goes round
// it exactly: rows slide and lock rings spin round the lamp, and in the
// fifteen puzzle a tile can slide across the joint, as round a real
// cylinder. The dark gap between tiles falls on the joint, where a rolled
// matrix's seam is least visible ("seam" in the preview reads ~2 because a
// gap meets a tile there, as at every tile edge).
// Idea: FireLamp/SottNick puzzle effects. Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kGrid = 4; // tiles per side
    constexpr uint8_t kTile = 4; // pixels per tile, the last one a dark gap
    static_assert(MATRIX_WIDTH == kGrid * kTile && MATRIX_HEIGHT == kGrid * kTile, "Puzzle assumes a 16x16 matrix");
    constexpr uint8_t kHistory = 24; // moves to scramble, then undo
    constexpr uint16_t kRestMs = 1500; // the solved picture, glowing

    // Smoothstep on 0..256: moves start and stop softly.
    uint16_t ease(uint16_t t)
    {
        const uint32_t s = uint32_t(t) * t * (3 * 256 - 2 * uint32_t(t)) >> 16;
        return uint16_t(s);
    }

    struct Puzzle final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(mode, "Режим", core::Select{FSTR("Сдвиги;Пятнашки;Замок"), 0});
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            reset();
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (int16_t(speed) != speedSeen_)
            {
                speedSeen_ = speed;
                // 0.5 .. 5 moves a second: faster, a sliding tile is a blink.
                moveMs_ = core::sliderMap(speedSeen_, 2000, 200);
            }
            if (uint8_t(mode) != modeSeen_) reset();

            const uint16_t dt = dtMs > 250 ? 250 : dtMs;
            if (resting_)
            {
                restMs_ = uint16_t(restMs_ + dt);
                if (restMs_ >= kRestMs) nextMove();
            }
            else
            {
                elapsed_ = uint16_t(elapsed_ + dt);
                if (elapsed_ >= moveMs_) finishMove();
            }

            const core::PaletteRef p = core::palette(uint8_t(palette));
            const uint8_t hue = uint8_t(hue_.advance(dtMs, 10) >> 8);
            // Progress of the current move, eased, 0..256.
            const uint16_t t = resting_ ? 0 : ease(uint16_t(uint32_t(elapsed_) * 256 / moveMs_));
            switch (modeSeen_)
            {
            case 0: drawSlides(f, p, hue, t); break;
            case 1: drawFifteen(f, p, hue, t); break;
            default: drawLock(f, p, hue, t); break;
            }
            if (resting_) glow(f);
        }

    private:
        // ---- sequencing: scramble kHistory moves, undo them, rest --------

        void reset()
        {
            modeSeen_ = uint8_t(mode);
            for (uint8_t i = 0; i < kGrid * kGrid; ++i)
            {
                cell_[i] = uint8_t(i / kGrid); // slides: one colour a row
                tile_[i] = i; // fifteen: tile i at i, 0 is the gap
            }
            gap_ = 0;
            for (auto& o : ring_) o = 0;
            count_ = 0;
            undoing_ = false;
            resting_ = true;
            restMs_ = kRestMs / 2;
        }

        void nextMove()
        {
            resting_ = false;
            elapsed_ = 0;
            if (!undoing_)
            {
                move_ = pickMove();
                history_[count_++] = move_;
            }
            else
            {
                move_ = inverse(history_[--count_]);
                // Fifteen: the tile goes back to where the gap was before
                // this move - which is where the previous move took it from.
                undoFrom_ = count_ > 0 ? history_[count_ - 1] : 0;
            }
        }

        void finishMove()
        {
            apply(move_);
            elapsed_ = 0;
            if (!undoing_ && count_ >= kHistory) undoing_ = true;
            if (undoing_ && count_ == 0)
            {
                // Solved: rest in glory, then mix it up again.
                undoing_ = false;
                resting_ = true;
                restMs_ = 0;
                return;
            }
            nextMove();
        }

        // A move is one byte. Slides: bit 0 axis (0 row, 1 column), bits
        // 1-2 which, bit 3 direction. Fifteen: the cell the tile comes from.
        // Lock: bits 0-1 the ring, bits 2-7 how far it spins (signed, px).
        uint8_t pickMove()
        {
            const uint8_t last = count_ > 0 ? history_[count_ - 1] : 0xFF;
            switch (modeSeen_)
            {
            case 0:
                for (;;)
                {
                    const uint8_t m = random8(16);
                    // Never straight back the way it came: that is no move.
                    if (count_ == 0 || m != inverse(last)) return m;
                }
            case 1:
            {
                uint8_t options[4];
                uint8_t n = 0;
                const uint8_t gx = gap_ % kGrid;
                const uint8_t gy = gap_ / kGrid;
                // Round the lamp there is always a tile on either side.
                options[n++] = uint8_t(gy * kGrid + (gx + kGrid - 1) % kGrid);
                options[n++] = uint8_t(gy * kGrid + (gx + 1) % kGrid);
                if (gy > 0) options[n++] = uint8_t(gap_ - kGrid);
                if (gy + 1 < kGrid) options[n++] = uint8_t(gap_ + kGrid);
                for (;;)
                {
                    const uint8_t m = options[random8(n)];
                    if (m != prevGap_ || n == 1) return m;
                }
            }
            default:
            {
                // A spin of 3..12 px either way, never onto a whole turn.
                const auto dist = int8_t(3 + random8(10));
                const int8_t d = random8() & 1 ? dist : int8_t(-dist);
                return uint8_t(random8(4) | (uint8_t(d) << 2));
            }
            }
        }

        uint8_t inverse(uint8_t m) const
        {
            switch (modeSeen_)
            {
            case 0: return uint8_t(m ^ 8);
            case 1: return m; // undone through undoFrom_, see nextMove()
            default: return uint8_t((m & 3) | uint8_t(uint8_t(-(int8_t(m) >> 2)) << 2));
            }
        }

        void apply(uint8_t m)
        {
            switch (modeSeen_)
            {
            case 0:
            {
                const uint8_t k = (m >> 1) & 3;
                const bool fwd = (m & 8) == 0;
                uint8_t line[kGrid];
                for (uint8_t i = 0; i < kGrid; ++i) line[i] = cell_[(m & 1) == 0 ? k * kGrid + i : i * kGrid + k];
                for (uint8_t i = 0; i < kGrid; ++i)
                {
                    const uint8_t from = fwd ? uint8_t((i + kGrid - 1) % kGrid) : uint8_t((i + 1) % kGrid);
                    cell_[(m & 1) == 0 ? k * kGrid + i : i * kGrid + k] = line[from];
                }
                break;
            }
            case 1:
            {
                const uint8_t from = moveFrom();
                tile_[gap_] = tile_[from];
                tile_[from] = 0;
                prevGap_ = gap_;
                gap_ = from;
                break;
            }
            default:
            {
                // Kept modulo a turn (16 px), so a long scramble cannot overflow.
                ring_[m & 3] = int16_t((ring_[m & 3] + (int8_t(m) >> 2) * 256) & 4095);
                break;
            }
            }
        }

        // Fifteen: the cell the moving tile leaves.
        uint8_t moveFrom() const { return undoing_ ? undoFrom_ : move_; }

        // ---- drawing ---------------------------------------------------

        static bool inGap(uint8_t v) { return v % kTile == kTile - 1; }

        // Slides: one tile colour per cell, a dark line between tiles. The
        // moving row or column is drawn shifted by a fraction of a pixel,
        // sampled from two neighbouring pixels so it glides.
        void drawSlides(core::Frame& f, const core::PaletteRef& p, uint8_t hue, uint16_t t)
        {
            const bool moving = !resting_;
            const uint8_t axis = move_ & 1;
            const uint8_t which = (move_ >> 1) & 3;
            const int32_t shift = moving ? int32_t(t) * kTile * ((move_ & 8) == 0 ? 1 : -1) : 0; // Q8 px
            for (uint8_t y = 0; y < 16; ++y)
                for (uint8_t x = 0; x < 16; ++x)
                {
                    const bool row = moving && axis == 0 && y / kTile == which;
                    const bool col = moving && axis == 1 && x / kTile == which;
                    if (!row && !col)
                    {
                        f.at(x, y) = slidesAt(p, hue, x, y);
                        continue;
                    }
                    // Position along the moving line this pixel shows, Q8.
                    const int32_t u = int32_t(row ? x : y) * 256 - shift;
                    const auto i0 = uint8_t((u >> 8) & 15);
                    const auto i1 = uint8_t((i0 + 1) & 15);
                    const auto frac = uint8_t(u & 0xFF);
                    const CRGB a = row ? slidesAt(p, hue, i0, y) : slidesAt(p, hue, x, i0);
                    const CRGB b = row ? slidesAt(p, hue, i1, y) : slidesAt(p, hue, x, i1);
                    f.at(x, y) = blend(a, b, frac);
                }
        }

        CRGB slidesAt(const core::PaletteRef& p, uint8_t hue, uint8_t x, uint8_t y) const
        {
            if (inGap(x) || inGap(y)) return CRGB::Black;
            const uint8_t c = cell_[(y / kTile) * kGrid + x / kTile];
            return p(uint8_t(hue + c * 64));
        }

        // Fifteen: numbered by colour - tile i is a slice of the palette with
        // a little shading inside, so the solved puzzle is one smooth sweep.
        void drawFifteen(core::Frame& f, const core::PaletteRef& p, uint8_t hue, uint16_t t)
        {
            const uint8_t from = resting_ ? 0xFF : moveFrom();
            for (uint8_t y = 0; y < 16; ++y)
                for (uint8_t x = 0; x < 16; ++x)
                {
                    const uint8_t c = uint8_t((y / kTile) * kGrid + x / kTile);
                    f.at(x, y) = (c == from || tile_[c] == 0 || inGap(x) || inGap(y)) ? CRGB(3, 3, 5) : tileColour(p, hue, tile_[c], x, y);
                }
            if (resting_) return;
            // The moving tile, Wu-split along the axis it slides on.
            const uint8_t v = tile_[from];
            // One tile either way; three the other way is one across the joint.
            int32_t tx = int32_t(gap_ % kGrid) - from % kGrid;
            if (tx > 1) tx -= kGrid;
            if (tx < -1) tx += kGrid;
            const int32_t dx = tx * kTile * int32_t(t);
            const int32_t dy = (int32_t(gap_ / kGrid) - from / kGrid) * kTile * int32_t(t);
            for (uint8_t ly = 0; ly < kTile - 1; ++ly)
                for (uint8_t lx = 0; lx < kTile - 1; ++lx)
                {
                    const uint8_t sx = uint8_t((from % kGrid) * kTile + lx);
                    const uint8_t sy = uint8_t((from / kGrid) * kTile + ly);
                    const CRGB c = tileColour(p, hue, v, sx, sy);
                    const int32_t qx = int32_t(sx) * 256 + dx;
                    const int32_t qy = int32_t(sy) * 256 + dy;
                    const auto fx = uint16_t(qx & 0xFF);
                    const auto fy = uint16_t(qy & 0xFF);
                    core::plot(f, qx >> 8, qy >> 8, c, core::Blend::Over, uint16_t((256 - fx) * (256 - fy) >> 8));
                    core::plot(f, (qx >> 8) + 1, qy >> 8, c, core::Blend::Over, uint16_t(fx * (256 - fy) >> 8));
                    core::plot(f, qx >> 8, (qy >> 8) + 1, c, core::Blend::Over, uint16_t((256 - fx) * fy >> 8));
                    core::plot(f, (qx >> 8) + 1, (qy >> 8) + 1, c, core::Blend::Over, uint16_t(fx * fy >> 8));
                }
        }

        static CRGB tileColour(const core::PaletteRef& p, uint8_t hue, uint8_t v, uint8_t x, uint8_t y)
        {
            const uint8_t lx = x % kTile;
            const uint8_t ly = y % kTile;
            // Lit from the top left: a bevel, so tiles read as objects.
            return p(uint8_t(hue + v * 16), uint8_t(255 - (lx + (kTile - 2 - ly)) * 30));
        }

        // Lock: four rings, three pixels tall, each a band of colour with a
        // dark notch every four pixels so its spin is visible.
        void drawLock(core::Frame& f, const core::PaletteRef& p, uint8_t hue, uint16_t t)
        {
            const uint8_t active = move_ & 3;
            const int32_t spin = resting_ ? 0 : int32_t(int8_t(move_) >> 2) * int32_t(t);
            for (uint8_t y = 0; y < 16; ++y)
            {
                const uint8_t r = y / kTile;
                if (inGap(y))
                {
                    for (uint8_t x = 0; x < 16; ++x) f.at(x, y) = CRGB::Black;
                    continue;
                }
                const int32_t off = ring_[r] + (r == active ? spin : 0);
                const uint8_t ly = y % kTile;
                for (uint8_t x = 0; x < 16; ++x)
                {
                    const int32_t u = int32_t(x) * 256 - off;
                    const auto i0 = uint8_t((u >> 8) & 15);
                    const auto i1 = uint8_t((i0 + 1) & 15);
                    CRGB a = lockAt(p, hue, i0, ly);
                    CRGB b = lockAt(p, hue, i1, ly);
                    f.at(x, y) = blend(a, b, uint8_t(u & 0xFF));
                }
            }
        }

        static CRGB lockAt(const core::PaletteRef& p, uint8_t hue, uint8_t i, uint8_t ly)
        {
            // The middle row of a ring is brightest: it reads as a cylinder.
            const uint8_t bri = ly == 1 ? 255 : 150;
            if (i % 4 == 3) return p(uint8_t(hue + i * 16), uint8_t(bri / 6));
            return p(uint8_t(hue + i * 16), bri);
        }

        // Solved: a soft pulse of light over the finished picture.
        void glow(core::Frame& f) const
        {
            const auto k = uint8_t(core::tri8(uint16_t(uint32_t(restMs_) * 65535 / kRestMs)) / 3);
            for (uint16_t i = 0; i < f.count(); ++i) f[i] = blend(f[i], CRGB::White, scale8(k, f[i].getAverageLight()));
        }

        uint8_t cell_[kGrid * kGrid] = {};
        uint8_t tile_[kGrid * kGrid] = {};
        int16_t ring_[kGrid] = {}; // Q8 px
        uint8_t history_[kHistory] = {};
        core::Phase hue_;
        uint16_t moveMs_ = 500;
        uint16_t elapsed_ = 0;
        uint16_t restMs_ = 0;
        int16_t speedSeen_ = -1;
        uint8_t count_ = 0;
        uint8_t move_ = 0;
        uint8_t gap_ = 0;
        uint8_t prevGap_ = 0xFF;
        uint8_t undoFrom_ = 0;
        uint8_t modeSeen_ = 0;
        bool undoing_ = false;
        bool resting_ = true;
    };
}

REGISTER_EFFECT(Puzzle, "Головоломка", Geometry)
