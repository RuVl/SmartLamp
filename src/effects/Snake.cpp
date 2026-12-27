// A snake that plays itself: it chases apples, cuts corners when it is safe,
// grows, never dies, and fills the whole matrix. Then a rainbow
// runs along the body, it melts away cell by cell and a new snake hatches.
//
// Never dying comes from a Hamiltonian cycle - a closed path through every
// cell. A snake that only moves forward along it can never bite itself; one
// that takes shortcuts stays safe as long as each shortcut lands in the free
// stretch ahead of its head and short of its tail (John Tapsell's rule).
//
// The lamp is a cylinder: column 15 and column 0 are neighbours, the cycle
// runs round the lamp (see orderOf) and the snake crawls and cuts corners
// across the joint like anywhere else.
// Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"
#include "core/Trig.h"

// Plays whole games without drawing and checks every move: to a neighbour
// (round the joint included), never into the body, and every game ends with
// the matrix full. Returns the number of failures; `crossings` counts moves
// across the joint. For the host tests (test/test_snake).
int snakeSelfTest(uint16_t games, uint32_t& crossings);

namespace
{
    constexpr uint8_t kW = MATRIX_WIDTH;
    constexpr uint8_t kH = MATRIX_HEIGHT;
    constexpr uint16_t kCells = uint16_t(kW) * kH;
    // A uint8_t cell index and a 256-entry ring whose index wraps by itself.
    static_assert(kCells == 256, "Snake assumes a 16x16 matrix");
    // The cycle below snakes through rows in pairs; it closes only for an even height.
    static_assert(kH % 2 == 0, "Snake's Hamiltonian cycle needs an even height");

    constexpr uint8_t cellOf(uint8_t x, uint8_t y) { return uint8_t(y * kW + x); }
    constexpr uint8_t cellX(uint8_t c) { return uint8_t(c % kW); }
    constexpr uint8_t cellY(uint8_t c) { return uint8_t(c / kW); }

    // Position of a cell along the cycle: up one column (the spine), then row
    // by row from the top down through the other fifteen columns, alternating
    // direction, ending next to where it began. The rows run from spine + 1
    // round the lamp to spine - 1, so unless the spine stands by the joint
    // every row crosses it; each game picks its spine. A formula, so the
    // cycle costs no RAM.
    uint8_t orderOf(uint8_t c, uint8_t spine)
    {
        const auto x = uint8_t(core::wrapX(int32_t(cellX(c)) - spine));
        const uint8_t y = cellY(c);
        if (x == 0) return y;
        const uint8_t r = uint8_t(kH - 1 - y);
        const uint8_t along = (r & 1) == 0 ? uint8_t(x - 1) : uint8_t(kW - 1 - x);
        return uint8_t(kH + r * (kW - 1) + along);
    }

    uint8_t cellAt(uint8_t order, uint8_t spine)
    {
        if (order < kH) return cellOf(spine, order);
        const uint8_t k = uint8_t(order - kH);
        const uint8_t r = uint8_t(k / (kW - 1));
        const uint8_t j = uint8_t(k % (kW - 1));
        const uint8_t x = (r & 1) == 0 ? uint8_t(1 + j) : uint8_t(kW - 1 - j);
        return cellOf(uint8_t(core::wrapX(x + spine)), uint8_t(kH - 1 - r));
    }

    // Distance from column x to the front, the short way round (0..8): a
    // gradient by it reads the same on both sides of the joint.
    uint8_t fromFront(uint8_t x)
    {
        const int32_t d = core::dxWrap(int32_t(x) - kW / 2);
        return uint8_t(d < 0 ? -d : d);
    }

    struct Snake final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(shortcuts, "Срезать углы", core::Switch{true});
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            hatch();
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (int16_t(speed) != speedSeen_)
            {
                speedSeen_ = speed;
                stepMs_ = core::sliderMap(speedSeen_, 450, 30); // 2.2 .. 33 moves a second, 6 at the default
            }
            const uint8_t hue = uint8_t(hue_.advance(dtMs, 9) >> 8);

            switch (stage_)
            {
            case Stage::Play:
                // A stall of a second must not become 40 moves in one frame
                // of visible teleporting; the game just runs a bit behind.
                acc_ = uint16_t(acc_ + (dtMs > 250 ? 250 : dtMs));
                while (acc_ >= stepMs_ && stage_ == Stage::Play)
                {
                    acc_ = uint16_t(acc_ - stepMs_);
                    step();
                }
                if (stage_ == Stage::Play) drawGame(f, hue, dtMs);
                break;
            case Stage::Wave:
                timer_ = uint16_t(timer_ + dtMs);
                drawWave(f, hue);
                if (timer_ > kWaveMs) startMelt();
                break;
            case Stage::Melt:
                timer_ = uint16_t(timer_ + dtMs);
                drawMelt(f, dtMs);
                if (timer_ > kMeltMs) hatch();
                break;
            }
        }

    private:
        friend int ::snakeSelfTest(uint16_t games, uint32_t& crossings);

        enum class Stage : uint8_t { Play, Wave, Melt };

        static constexpr uint16_t kWaveMs = 3500;
        static constexpr uint16_t kMeltMs = 2500;
        // A snake long enough to light the lamp from the first second.
        static constexpr uint8_t kStartLength = 12;
        // Cells per apple: one is the classic, but then filling the matrix
        // takes half an hour and the finale is never seen. Four, and two in
        // the endgame where every apple is a long tour: a game at the
        // default speed is ~10 minutes.
        [[nodiscard]] uint8_t growth() const { return len_ < 224 ? 4 : 2; }
        // The background noise lives on a grid of 2-px cells, kGridW round
        // the lamp (the last one's right neighbour is the first) and kGridH
        // high, refreshed every few frames and stretched over the matrix: it
        // drifts at half a noise cell a second, nobody sees it update in steps.
        static constexpr uint8_t kGridW = kW / 2;
        static constexpr uint8_t kGridH = kH / 2 + 1;
        static constexpr uint8_t kFieldEvery = 4;

        [[nodiscard]] bool occupied(uint8_t c) const { return (occ_[c >> 3] >> (c & 7)) & 1; }
        void occupy(uint8_t c) { occ_[c >> 3] |= uint8_t(1 << (c & 7)); }
        void vacate(uint8_t c) { occ_[c >> 3] &= uint8_t(~(1 << (c & 7))); }

        [[nodiscard]] uint8_t head() const { return body_[head_]; }
        [[nodiscard]] uint8_t tail() const { return body_[uint8_t(head_ - (len_ - 1))]; }

        // Steps forward along the cycle from a to b.
        [[nodiscard]] uint8_t ahead(uint8_t a, uint8_t b) const { return uint8_t(orderOf(b, spine_) - orderOf(a, spine_)); }

        void hatch()
        {
            for (auto& b : occ_) b = 0;
            // Never by the joint (0): then the rows would stop short of it.
            spine_ = core::kWrapX ? uint8_t(1 + random8(kW - 1)) : 0;
            const uint8_t start = random8();
            len_ = kStartLength;
            head_ = uint8_t(kStartLength - 1);
            for (uint8_t i = 0; i < kStartLength; ++i)
            {
                body_[i] = cellAt(uint8_t(start + i), spine_);
                occupy(body_[i]);
            }
            grow_ = 0;
            acc_ = 0;
            stage_ = Stage::Play;
            placeApple();
            next_ = decide();
        }

        void placeApple()
        {
            // A random free cell: pick its rank among the free ones and count
            // up to it, so the end game (one free cell left) costs no retries.
            const uint16_t free = uint16_t(kCells - len_);
            if (free == 0) return;
            uint16_t k = random16(free);
            for (uint16_t c = 0; c < kCells; ++c)
            {
                if (occupied(uint8_t(c))) continue;
                if (k-- == 0)
                {
                    apple_ = uint8_t(c);
                    return;
                }
            }
        }

        // The cell the head moves to next.
        uint8_t decide() const
        {
            const uint8_t h = head();
            const uint8_t follow = cellAt(uint8_t(orderOf(h, spine_) + 1), spine_);
            if (!shortcuts.on()) return follow;

            // How far ahead along the cycle the head may jump: never past its
            // own tail (with room to grow), never past the apple, and not at
            // all in the last few dozen cells - there a shortcut
            // would leave holes it has to crawl the whole cycle to fill.
            const int16_t toTail = len_ == 1 ? 256 : int16_t(ahead(h, tail()));
            const int16_t toApple = int16_t(ahead(h, apple_));
            const int16_t freeCells = int16_t(kCells - len_);
            int16_t reach = int16_t(toTail - 4 - grow_);
            if (freeCells < int16_t(kCells / 8)) reach = 0;
            if (toApple < toTail && toApple < reach) reach = toApple;
            if (reach < 1) return follow;

            int16_t best = 0;
            uint8_t bestCell = follow;
            const uint8_t x = cellX(h);
            const uint8_t y = cellY(h);
            const int8_t dx[4] = {1, -1, 0, 0};
            const int8_t dy[4] = {0, 0, 1, -1};
            for (uint8_t i = 0; i < 4; ++i)
            {
                // Round the lamp, x has no ends; only the top and bottom do.
                const int32_t nx = core::wrapX(x + dx[i]);
                const int16_t ny = int16_t(y + dy[i]);
                if (nx < 0 || ny < 0 || nx >= kW || ny >= kH) continue;
                const uint8_t n = cellOf(uint8_t(nx), uint8_t(ny));
                if (occupied(n)) continue;
                const int16_t d = int16_t(ahead(h, n));
                if (d >= 1 && d <= reach && d > best)
                {
                    best = d;
                    bestCell = n;
                }
            }
            return bestCell;
        }

        void step()
        {
            const uint8_t n = next_;
            const bool eat = n == apple_;
            if (eat) grow_ = uint8_t(grow_ + growth());

            // The tail leaves first: moving into the cell it is leaving is legal.
            if (grow_ > 0) --grow_;
            else
            {
                vacate(tail());
                --len_;
            }
            head_ = uint8_t(head_ + 1);
            body_[head_] = n;
            occupy(n);
            ++len_;
            // Never grow more than the free stretch between head and tail
            // can absorb: while growing the tail stands still, and an apple
            // eaten close behind the tail would otherwise run the head into
            // it. Rare, and the snake just grows a little less.
            if (eat && len_ < kCells)
            {
                const uint8_t room = ahead(head(), tail());
                if (grow_ >= room) grow_ = uint8_t(room > 0 ? room - 1 : 0);
            }

            if (len_ >= kCells)
            {
                stage_ = Stage::Wave;
                timer_ = 0;
                return;
            }
            if (eat) placeApple();
            next_ = decide();
        }

        void drawGame(core::Frame& f, uint8_t hue, uint16_t dtMs)
        {
            const core::PaletteRef p = core::palette(uint8_t(palette));
            // A faint, slowly drifting field in the opposite colour: the
            // board reads as a place, and a young snake does not leave the
            // lamp dark. Much dimmer than the snake, or behind the shade the two are
            // one patchwork.
            const uint16_t z = field_.advance(dtMs, 2); // half a noise cell a second
            if (fieldTick_-- == 0)
            {
                fieldTick_ = kFieldEvery - 1;
                // Noise on a ring, so the field closes round the lamp. Built
                // on the stack: it is needed once every few frames.
                core::CylNoise ring;
                ring.setup(40);
                for (uint8_t gx = 0; gx < kGridW; ++gx)
                    for (uint8_t gy = 0; gy < kGridH; ++gy)
                        glow_[gy * kGridW + gx] = uint8_t(4 + (inoise8(ring.u(2 * gx), ring.v(2 * gx), uint16_t(gy * 80 + z)) >> 4)); // 4..19
            }
            for (uint8_t y = 0; y < kH; ++y)
            {
                const uint8_t* row = &glow_[(y >> 1) * kGridW];
                for (uint8_t x = 0; x < kW; ++x)
                {
                    const uint8_t gx = x >> 1;
                    const uint8_t gr = uint8_t((gx + 1) % kGridW);
                    // Bilinear on a 2-px cell: odd pixels are midpoints, the
                    // mean of two or four grid points.
                    const uint8_t ox = x & 1;
                    const uint8_t oy = y & 1;
                    const uint16_t v = uint16_t(row[gx] + (ox ? row[gr] : 0) + (oy ? row[kGridW + gx] : 0) + (ox & oy ? row[kGridW + gr] : 0));
                    const auto b = uint8_t(v >> (ox + oy));
                    f.at(x, y) = p(uint8_t(hue + 128 + fromFront(x) * 6 + y * 3), b);
                }
            }
            // Progress through the current move, 0..255: the next cell fades
            // in and the tail fades out, so a slow snake glides, not hops.
            const auto t = uint8_t((uint32_t(acc_) * 255) / stepMs_);
            const bool tailLeaves = grow_ == 0 && next_ != apple_;

            // The apple glows from red to white and back every two seconds:
            // whatever the palette, it never looks like a piece of the body.
            const uint8_t pulse = core::wave8(applePulse_.advance(dtMs, 450));
            f.at(cellX(apple_), cellY(apple_)) = blend(CRGB(255, 20, 10), CRGB(255, 200, 130), pulse);

            // Q8 of 255 / (len - 1), once a frame rather than a division per cell.
            const uint32_t perCell = (uint32_t(255) << 8) / (len_ > 1 ? len_ - 1 : 1);
            for (uint16_t i = 0; i < len_; ++i)
            {
                const uint8_t c = body_[uint8_t(head_ - i)];
                // Head to tail through a part of the palette - one creature, not
                // a rainbow of stripes - and dimmer towards the end, so the
                // direction of travel reads at a glance.
                const auto along = uint8_t((i * perCell) >> 8);
                CRGB col = p(uint8_t(hue + scale8(along, 56)), uint8_t(255 - scale8(along, 190)));
                if (i == len_ - 1 && tailLeaves && len_ > 1) col.nscale8(uint8_t(255 - t));
                if (i == 0) col = blend(col, CRGB::White, 70);
                f.at(cellX(c), cellY(c)) = col;
            }
            // The cell the head is about to enter.
            CRGB nh = blend(p(hue), CRGB::White, 70);
            nh.nscale8(t);
            CRGB& px = f.at(cellX(next_), cellY(next_));
            px = CRGB(qadd8(px.r, nh.r), qadd8(px.g, nh.g), qadd8(px.b, nh.b));
        }

        void drawWave(core::Frame& f, uint8_t hue)
        {
            // The finished snake fills the matrix; a rainbow runs from its
            // tail to its head, faster and brighter as the moment builds.
            const auto shift = uint8_t((uint32_t(timer_) * timer_) >> 15);
            for (uint16_t i = 0; i < len_; ++i)
            {
                const uint8_t c = body_[uint8_t(head_ - i)];
                const auto phase = uint8_t(i * 3 - shift);
                f.at(cellX(c), cellY(c)) = CHSV(uint8_t(hue + i * 2 - shift), 230, uint8_t(150 + scale8(core::isin8(phase), 105)));
            }
        }

        void startMelt()
        {
            // Every cell goes out at its own rate; the ring buffer is free now
            // and holds the rates.
            for (uint8_t& b : body_) b = uint8_t(2 + random8(6));
            stage_ = Stage::Melt;
            timer_ = 0;
        }

        void drawMelt(core::Frame& f, uint16_t dtMs)
        {
            for (uint16_t i = 0; i < kCells; ++i) f[i].fadeToBlackBy(core::dtFade(dtMs, body_[i]));
        }

        uint8_t body_[kCells] = {};
        uint8_t occ_[kCells / 8] = {};
        core::Phase hue_;
        core::Phase applePulse_;
        core::Phase field_;
        uint8_t glow_[kGridW * kGridH] = {};
        uint8_t fieldTick_ = 0;
        uint16_t len_ = 0;
        uint16_t acc_ = 0;
        uint16_t stepMs_ = 100;
        uint16_t timer_ = 0;
        int16_t speedSeen_ = -1;
        uint8_t head_ = 0;
        uint8_t next_ = 0;
        uint8_t apple_ = 0;
        uint8_t grow_ = 0;
        uint8_t spine_ = 0;
        Stage stage_ = Stage::Play;
    };
}

REGISTER_EFFECT(Snake, "Змейка", Simulation)

#ifdef PIO_UNIT_TESTING
int snakeSelfTest(uint16_t games, uint32_t& crossings)
{
    int failures = 0;
    crossings = 0;
    for (uint16_t g = 0; g < games; ++g)
    {
        Snake s;
        // Every other game follows the cycle only; the rest cut corners.
        s.shortcuts.set(g & 1);
        s.hatch();
        uint32_t moves = 0;
        // A game without shortcuts is ~256 laps of the cycle at most.
        while (s.stage_ == Snake::Stage::Play && moves < 200000u)
        {
            const uint8_t h = s.head();
            const uint8_t n = s.next_;
            const int32_t dx = core::dxWrap(int32_t(cellX(n)) - cellX(h));
            const int32_t dy = int32_t(cellY(n)) - cellY(h);
            if ((dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy) != 1) ++failures;
            // Into the body is legal only into the tail, and only when the
            // tail moves away this step (not growing, nothing eaten).
            const bool tailMoves = s.grow_ == 0 && n != s.apple_;
            if (s.occupied(n) && !(n == s.tail() && tailMoves)) ++failures;
            if ((cellX(h) == 0 && cellX(n) == kW - 1) || (cellX(h) == kW - 1 && cellX(n) == 0)) ++crossings;
            s.step();
            ++moves;
        }
        if (s.stage_ == Snake::Stage::Play || s.len_ != kCells) ++failures;
    }
    return failures;
}
#endif
