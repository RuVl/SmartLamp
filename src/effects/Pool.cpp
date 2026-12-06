// Pool: the bottom of a swimming pool on a sunny day - a blue that fills the
// lamp, crossed by a slowly wobbling net of bright caustic lines, the light
// the ripples on the surface focus onto the tiles.
//
// The net is the edges of a Voronoi diagram: a few points, one per cell of a
// coarse grid, each circling slowly round its own spot; a pixel is bright
// where its nearest and second-nearest points are almost equally far
// (F2 - F1 small). That is the usual cheap stand-in for real caustics, and on
// 16x16 it reads as the same picture. Idea: SottNick's «Бассейн» for
// GyverLamp, which played back a 25-frame 32x32 texture (and admitted a
// seam). Own code, procedural.
//
// The lamp is a cylinder: the grid has a whole number of cells round the lamp
// and distances go the short way (core::dxWrapQ8), so the net closes round it
// with no seam.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Fixed.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kW = MATRIX_WIDTH;
    constexpr uint8_t kH = MATRIX_HEIGHT;
    constexpr uint8_t kMaxNx = 4;                   // cells round the lamp at the smallest scale
    constexpr uint8_t kMaxNy = kH * kMaxNx / kW + 3; // rows of cells, with one spare above and below
    constexpr uint8_t kMaxPts = kMaxNx * kMaxNy;
    constexpr int32_t kSpan = int32_t(kW) * core::kQ8One; // once round the lamp, Q8
    constexpr int32_t kHalf = kSpan / 2;

    // Integer square root of v < 2^18, the same bit-pair method as
    // core::isqrt32 but starting at the top bit these distances can have:
    // core's spends half its time finding it, and this runs twice a pixel.
    inline uint16_t isqrt18(uint32_t v)
    {
        if (v >= (1u << 18)) v = (1u << 18) - 1;
        uint32_t res = 0;
        for (uint32_t bit = 1u << 16; bit != 0; bit >>= 2)
        {
            if (v >= res + bit)
            {
                v -= res + bit;
                res = (res >> 1) + bit;
            }
            else
            {
                res >>= 1;
            }
        }
        return uint16_t(res);
    }

    struct Pool final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 35);
        PARAM(size, "Ячейки", core::Select{FSTR("Мелкие;Средние;Крупные"), 1});
        PARAM(hue, "Оттенок", core::Hue{150});
        PARAM(glare, "Блики", 1, 100, 70);

        void begin(core::Frame& f) override
        {
            f.clear();
            field_ = 2;
            // Each point sits somewhere in its cell and circles at its own
            // pace: the fixed part of the pattern and its motion.
            for (Spot& s : spots_)
            {
                s.jx = int8_t(random8(200) - 100);
                s.jy = int8_t(random8(200) - 100);
                s.phase = random8();
                s.rate = uint8_t(random8(150, 255));
            }
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (dtMs > 100) dtMs = 100;
            const int16_t k = size;
            if (k != sizeSeen_)
            {
                sizeSeen_ = k;
                // Cells round the lamp. A whole number, or the net would not
                // close round the cylinder - hence a choice, not a slider.
                // 4 / 5.3 / 8 px cells: anything smaller is a speckle at
                // 16 px, not a net.
                nx_ = k <= 0 ? 4 : (k == 1 ? 3 : 2);
                cell_ = core::Q8((uint32_t(kW) << 8) / nx_);
                ny_ = uint8_t((uint32_t(kH) << 8) / uint32_t(cell_) + 3);
                if (ny_ > kMaxNy) ny_ = kMaxNy;
                invCell_ = uint32_t((65536u << 8) / uint32_t(cell_)); // 2^24 / cell
                field_ = 2; // the next frame paints every row
            }
            // Circling: 1 is a lazy 0.03 Hz, 100 a lively 0.6 Hz (for a spot
            // of average pace). The clock wraps freely; see placeSpots().
            clock_ += uint32_t(dtMs) * core::sliderMap(speed, 40, 800);
            // The whole net drifts slowly round the lamp, as if a breeze
            // carried the ripples: a turn in ~8 min at 1, ~35 s at 100.
            driftX_.advance(dtMs, int32_t(core::sliderMap(speed, 2, 28)));

            placeSpots();
            // Every other row a frame: the net moves a twentieth of a pixel a
            // frame at most, so a row refreshed at 30 Hz cannot be told from
            // one at 60, and the Voronoi search is the whole cost.
            paint(f, field_);
            field_ = field_ == 0 ? 1 : 0;
        }

    private:
        void placeSpots()
        {
            const uint32_t t = clock_;
            const core::Q8 orbit = cell_ / 4;
            const core::Q8 shift = core::Q8((uint32_t(driftX_.get()) * kW) >> 8);
            for (uint8_t j = 0; j < ny_; ++j)
                for (uint8_t i = 0; i < nx_; ++i)
                {
                    const Spot& s = spots_[j * kMaxNx + i];
                    // Own phase: the shared clock times the spot's rate. The
                    // product may wrap at 2^32; bits 12..27 do not care, so
                    // the angle stays continuous.
                    const auto a = uint16_t(uint16_t((t * s.rate) >> 12) + (uint16_t(s.phase) << 8));
                    // Odd rows are staggered by half a cell: a brick pattern
                    // hides the grid the points started from.
                    const core::Q8 cx = cell_ * i + ((j & 1) ? cell_ : cell_ / 2) + (cell_ * s.jx >> 8) +
                                        core::q8Cos(a, orbit);
                    // Row 0 of cells is one below the matrix.
                    const core::Q8 cy = cell_ * (j - 1) + cell_ / 2 + (cell_ * s.jy >> 8) + core::q8Sin(a, orbit);
                    Point& p = pts_[j * kMaxNx + i];
                    p.x = int16_t(core::wrapQ8(cx + shift));
                    p.y = int16_t(cy);
                }
        }

        // Paints rows of parity `field` (0 or 1), or all of them for 2.
        void paint(core::Frame& f, uint8_t field)
        {
            const uint8_t h = uint8_t(hue);
            const uint8_t g = uint8_t(core::sliderMap(glare, 60, 255));
            // The cell each column and row falls into, once per frame
            // rather than a division per pixel. Columns are shifted with the
            // drift, so the lookup follows the points.
            const core::Q8 shift = core::Q8((uint32_t(driftX_.get()) * kW) >> 8);
            uint8_t colCell[kW];
            uint8_t rowCell[kH];
            for (uint8_t x = 0; x < kW; ++x)
                colCell[x] = uint8_t((uint32_t(core::wrapQ8(core::q8(x) - shift)) * invCell_) >> 24);
            for (uint8_t y = 0; y < kH; ++y) rowCell[y] = uint8_t((uint32_t(core::q8(y) + cell_) * invCell_) >> 24);

            // The two colours the whole picture is made of, once a frame:
            // sunlit water (saturated, a little dark in the middle of a
            // cell) and the caustic line, washed towards white.
            const CRGB water = CHSV(h, 255, 160);
            const CRGB line = CHSV(h, uint8_t(255 - g), 255);

            // Distances in 1/16 px: plenty for a 16 px lamp, and the squares
            // stay small, so the square roots are short.
            constexpr int16_t kSpan4 = int16_t(kW) * 16;
            constexpr int16_t kHalf4 = kSpan4 / 2;
            for (uint8_t y = field == 1 ? 1 : 0; y < kH; y = uint8_t(y + (field == 2 ? 1 : 2)))
            {
                const auto py = int16_t(y * 16);
                for (uint8_t x = 0; x < kW; ++x)
                {
                    const auto px = int16_t(x * 16);
                    uint32_t d1 = UINT32_MAX;
                    uint32_t d2 = UINT32_MAX;
                    for (int8_t dj = -1; dj <= 1; ++dj)
                    {
                        const int16_t j = int16_t(rowCell[y] + dj);
                        if (j < 0 || j >= ny_) continue;
                        // With two cells round the lamp, one to the left is the
                        // one to the right: counting it twice would make d1 ==
                        // d2 and light the whole picture as a line.
                        for (int8_t di = -1; di <= (nx_ > 2 ? 1 : 0); ++di)
                        {
                            int16_t i = int16_t(colCell[x] + di);
                            if (i < 0) i = int16_t(i + nx_);
                            if (i >= nx_) i = int16_t(i - nx_);
                            const Point& p = pts_[j * kMaxNx + i];
                            // Both x are on the ring already, so one fold gives
                            // the short way round (no modulo per pixel).
                            int32_t dx = (p.x >> 4) - px;
                            if (dx > kHalf4) dx -= kSpan4;
                            else if (dx < -kHalf4) dx += kSpan4;
                            const int32_t dy = (p.y >> 4) - py;
                            const auto d = uint32_t(dx * dx + dy * dy);
                            if (d < d1)
                            {
                                d2 = d1;
                                d1 = d;
                            }
                            else if (d < d2)
                            {
                                d2 = d;
                            }
                        }
                    }
                    // How close the pixel is to the border between its two
                    // nearest points: 0 on the line, growing twice as fast
                    // as the distance from it, in 1/16 px.
                    const int32_t edge = int32_t(isqrt18(d2)) - int32_t(isqrt18(d1));
                    // Bright within ~0.7 px of the line, falling off as
                    // smoothstep: soft enough that a line between two pixel
                    // centres lights both instead of breaking into dots.
                    int32_t c = 256 - edge * 11;
                    if (c <= 0)
                    {
                        f.at(x, y) = water;
                        continue;
                    }
                    c = (c * c * (768 - 2 * c)) >> 16;
                    f.at(x, y) = blend(water, line, uint8_t(c > 255 ? 255 : c));
                }
            }
        }

        struct Spot
        {
            int8_t jx, jy; // fixed place in the cell, 256 = one cell (+-0.4)
            uint8_t phase; // where on its circle it starts
            uint8_t rate;  // circling speed, 255 = the shared rate
        };
        struct Point
        {
            int16_t x, y; // Q8; the matrix is 16 px, far inside int16
        };

        Spot spots_[kMaxPts] = {};
        Point pts_[kMaxPts] = {};
        uint32_t clock_ = 0;
        core::Phase driftX_;
        core::Q8 cell_ = core::q8(4);
        int16_t sizeSeen_ = -1;
        uint32_t invCell_ = (65536u << 8) / 1024u;
        uint8_t field_ = 2;
        uint8_t nx_ = 3;
        uint8_t ny_ = 6;
    };
}

REGISTER_EFFECT(Pool, "Бассейн", Water)
