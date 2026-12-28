// Hourglass: amber sand trickles through the neck of a glass and runs out in
// exactly the minutes set - a real timer. The button turns the glass over;
// when the top is empty the glass pulses (or turns itself over).
#include <FastLED.h>

#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kW = MATRIX_WIDTH;
    constexpr uint8_t kH = MATRIX_HEIGHT;
    constexpr uint8_t kStrata = 5;
    constexpr uint8_t kNeckTop = 8; // a grain leaving this row is past the neck
    constexpr uint16_t kFlipMs = 600;
    constexpr uint16_t kStepMs = 30;

    // Inner half-width of the glass in each row: cells 8 - n .. 7 + n are
    // inside, 0 is a cap. Both chambers narrow by one cell a row towards a
    // two-cell neck, so every grain can slide down to it, and the shape is the
    // same upside down, so turning the glass over is mirroring the grid.
    // At most 4: the glass is inside columns 4..11 and its walls on 3 and 12,
    // so the whole silhouette faces the front of the lamp.
    //
    // Arithmetic rather than a switch: GCC turns a dense switch of constants
    // into a lookup table, and on the ESP8266 that table sits in DRAM.
    uint8_t halfWidth(int8_t y)
    {
        if (y < 1 || y > 14) return 0;
        const auto fromNeck = uint8_t(y <= 7 ? 7 - y : y - 8);
        return uint8_t(fromNeck >= 3 ? 4 : fromNeck + 1);
    }

    bool inside(int8_t x, int8_t y)
    {
        if (x < 0 || y < 0 || x >= kW || y >= kH) return false;
        const uint8_t n = halfWidth(y);
        return x >= 8 - n && x <= 7 + n;
    }

    // The glass itself: every cell outside that touches the inside.
    bool wall(int8_t x, int8_t y)
    {
        if (inside(x, y)) return false;
        for (int8_t dy = -1; dy <= 1; ++dy)
            for (int8_t dx = -1; dx <= 1; ++dx)
                if (inside(int8_t(x + dx), int8_t(y + dy))) return true;
        return false;
    }

    struct Hourglass final : core::Effect
    {
        PARAM(minutes, "Время, мин", 1, 60, 5);
        PARAM(sand, "Песок", core::Color{0xFFB040});
        PARAM(glass, "Стекло", core::Color{0x203050});
        PARAM(flip, "Перевернуть", core::Button{});
        PARAM(pulse, "Ждать в конце", core::Switch{true});

        void begin(core::Frame& f) override
        {
            f.clear();
            // Fill the top chamber from the neck up, a stratum per row.
            total_ = 0;
            for (int8_t y = 9; y < kH && total_ < kGrains; ++y)
                for (int8_t x = 0; x < kW && total_ < kGrains; ++x)
                    if (inside(x, y))
                    {
                        cell(x, y) = uint8_t(1 + ((y - 9) % kStrata));
                        ++total_;
                    }
            minutesSeen_ = minutes;
            above_ = total_;
            retime();
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (flip.pressed() && flipMs_ == 0) flipMs_ = 1;
            if (int16_t(minutes) != minutesSeen_)
            {
                minutesSeen_ = minutes;
                retime();
            }
            palette();

            if (flipMs_ > 0)
            {
                flipMs_ = uint16_t(flipMs_ + dtMs);
                if (flipMs_ < kFlipMs)
                {
                    drawTurning(f);
                    return;
                }
                turnOver();
            }

            run(dtMs);
            draw(f, dtMs);
        }

    private:
        // Rows 9..13 of the top chamber exactly (4 + 6 + 8 + 8 + 8): a flat
        // top with a row of air above it.
        static constexpr uint8_t kGrains = 34;

        uint8_t& cell(int8_t x, int8_t y) { return grid_[(uint16_t(y) * kW) + uint8_t(x)]; }

        [[nodiscard]] uint32_t durationMs() const { return uint32_t(minutesSeen_) * 60000UL; }

        // The time left is the share of the sand still above the neck: a glass
        // turned over half-way runs for as long as it has already run.
        void retime()
        {
            remaining_ = total_ == 0 ? 0 : uint32_t((uint64_t(durationMs()) * above_) / total_);
            interval_ = above_ == 0 ? 0 : remaining_ / above_;
            gateMs_ = 0;
            doneMs_ = 0;
        }

        void run(uint16_t dtMs)
        {
            if (above_ > 0)
            {
                remaining_ = remaining_ > dtMs ? remaining_ - dtMs : 0;
                gateMs_ += dtMs;
            }
            else
            {
                doneMs_ = doneMs_ > 60000 ? doneMs_ : doneMs_ + dtMs;
                if (!pulse.on() && doneMs_ > 3000) flipMs_ = 1;
            }
            stepAcc_ = uint16_t(stepAcc_ + dtMs);
            if (stepAcc_ > 4 * kStepMs) stepAcc_ = 4 * kStepMs;
            while (stepAcc_ >= kStepMs)
            {
                stepAcc_ = uint16_t(stepAcc_ - kStepMs);
                step();
            }
        }

        // One step of falling sand, bottom row first, each row in a random
        // direction so neither side of a heap is favoured.
        void step()
        {
            for (int8_t y = 1; y < kH; ++y)
            {
                const bool rev = random8() & 1;
                for (int8_t i = 0; i < kW; ++i)
                {
                    const int8_t x = rev ? int8_t(kW - 1 - i) : i;
                    if (cell(x, y) == 0) continue;
                    if (fall(x, y, x)) continue;
                    const int8_t side = (random8() & 1) ? 1 : -1;
                    if (!fall(x, y, int8_t(x + side))) fall(x, y, int8_t(x - side));
                }
            }
        }

        bool fall(int8_t x, int8_t y, int8_t nx)
        {
            const int8_t ny = int8_t(y - 1);
            if (!inside(nx, ny) || cell(nx, ny) != 0) return false;
            if (y == kNeckTop)
            {
                // The neck lets one grain through per interval. The interval
                // is the time left over the grains left, recomputed after each
                // one, so a late grain makes the next ones come sooner and the
                // last one still falls on time.
                if (above_ == 0 || gateMs_ < interval_) return false;
                --above_;
                gateMs_ = 0;
                interval_ = above_ == 0 ? 0 : remaining_ / above_;
            }
            cell(nx, ny) = cell(x, y);
            cell(x, y) = 0;
            return true;
        }

        void turnOver()
        {
            flipMs_ = 0;
            for (uint16_t i = 0; i < kCells / 2; ++i)
            {
                const uint8_t t = grid_[i];
                grid_[i] = grid_[kCells - 1 - i];
                grid_[kCells - 1 - i] = t;
            }
            above_ = 0;
            for (int8_t y = kNeckTop; y < kH; ++y)
                for (int8_t x = 0; x < kW; ++x)
                    if (cell(x, y) != 0) ++above_;
            retime();
        }

        // Strata: the sand colour, then browner, paler, deeper and in between.
        // Channels are scaled unevenly - blue and green more than red - because
        // darker sand is browner: a plain darker yellow reads as olive green.
        void palette()
        {
            const CRGB base = sand.rgb();
            strata_[0] = base;
            strata_[1] = CRGB(scale8(base.r, 215), scale8(base.g, 150), scale8(base.b, 110));
            strata_[2] = blend(base, CRGB(255, 240, 210), 70);
            strata_[3] = CRGB(scale8(base.r, 170), scale8(base.g, 105), scale8(base.b, 70));
            strata_[4] = CRGB(scale8(base.r, 245), scale8(base.g, 200), scale8(base.b, 150));
        }

        // What the glass shows at grid cell (x, y): sand, glass, or the faint
        // tint of empty glass.
        CRGB look(int8_t x, int8_t y, uint8_t glow)
        {
            if (x < 0 || y < 0 || x >= kW || y >= kH) return CRGB::Black;
            if (inside(x, y))
            {
                const uint8_t c = cell(x, y);
                if (c == 0) return glassTint();
                CRGB k = strata_[(c - 1) % kStrata];
                // The grain waiting at the neck warms up as its moment nears:
                // even an hour-long glass shows it is running.
                if (y == kNeckTop && above_ > 0 && interval_ > 0)
                {
                    const uint32_t p = gateMs_ >= interval_ ? 255 : (gateMs_ * 255) / interval_;
                    k = blend(k, CRGB(255, 240, 200), uint8_t(p / 3));
                }
                if (glow) k = blend(k, CRGB(255, 230, 180), scale8(glow, 70));
                return k;
            }
            if (!wall(x, y)) return CRGB::Black;
            CRGB g = glass.rgb();
            // A highlight down the left of the glass reads as a curved surface.
            if (x < 8) g = blend(g, CRGB::White, 28);
            // Done: the glass glows with the colour of the sand.
            if (glow) g = blend(g, strata_[0], scale8(glow, 150));
            return g;
        }

        [[nodiscard]] CRGB glassTint() const
        {
            CRGB g = glass.rgb();
            g.nscale8(28);
            return g;
        }

        // Pulse once the top has run out: about one breath a second.
        uint8_t doneGlow(uint16_t dtMs)
        {
            if (above_ > 0 || doneMs_ < 600 || !pulse.on()) return 0;
            const uint16_t a = beat_.advance(dtMs, 900);
            return core::wave8(uint16_t(a - 16384));
        }

        void draw(core::Frame& f, uint16_t dtMs)
        {
            const uint8_t glow = doneGlow(dtMs);
            // A grain that moves fades across in a frame or two instead of hopping.
            const uint8_t k = uint8_t(dtMs >= 21 ? 255 : dtMs * 12);
            for (int8_t y = 0; y < kH; ++y)
                for (int8_t x = 0; x < kW; ++x)
                    nblend(f.at(uint8_t(x), uint8_t(y)), look(x, y, glow), k);
        }

        // The glass turning over: every pixel looks up where it was before the
        // turn by rotating back about the centre.
        void drawTurning(core::Frame& f)
        {
            // Smoothstep: the turn starts and stops gently.
            const uint32_t t = (uint32_t(flipMs_) << 16) / kFlipMs;
            const uint32_t s = uint32_t((uint64_t(t) * t * ((3ULL << 16) - 2 * t)) >> 32);
            const auto angle = uint16_t(s >> 1); // up to half a turn
            const int32_t c = core::sinFull(uint16_t(angle + 16384));
            const int32_t sn = core::sinFull(angle);
            for (int8_t y = 0; y < kH; ++y)
                for (int8_t x = 0; x < kW; ++x)
                {
                    // Pixel centres about (7.5, 7.5) in half pixels, rotated by -angle.
                    const int32_t dx = 2 * x - 15;
                    const int32_t dy = 2 * y - 15;
                    const int32_t rx = (dx * c + dy * sn) >> 15;
                    const int32_t ry = (-dx * sn + dy * c) >> 15;
                    const auto sx = int8_t((rx + 15 + 1) >> 1);
                    const auto sy = int8_t((ry + 15 + 1) >> 1);
                    f.at(uint8_t(x), uint8_t(y)) = look(sx, sy, 0);
                }
        }

        static constexpr uint16_t kCells = uint16_t(kW) * kH;
        uint8_t grid_[kCells] = {};
        CRGB strata_[kStrata];
        core::Phase beat_;
        uint32_t remaining_ = 0;
        uint32_t interval_ = 0;
        uint32_t gateMs_ = 0;
        uint16_t doneMs_ = 0;
        uint16_t flipMs_ = 0;
        uint16_t stepAcc_ = 0;
        int16_t minutesSeen_ = -1;
        uint8_t total_ = 0;
        uint8_t above_ = 0;
    };
}

// store: Янтарный песок пересыпается ровно за столько минут, сколько вы задали; часы переворачиваются кнопкой.
REGISTER_EFFECT(Hourglass, "Песочные часы", Text)
