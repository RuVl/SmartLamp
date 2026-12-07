// Snakes: several rainbow snakes wander about the lamp on their own, each at
// its own pace, turning left or right at random. Their bodies run through
// the colours from head to tail and add up where two snakes cross.
//
// Not to be confused with «Змейка» (Симуляции), a single snake that plays
// the snake game: these have no apples, no goal and no walls.
//
// Idea: SottNick's «Змейки». Own implementation: the body is a short history
// of cells, and the snake glides between cells - the cell ahead fades in as
// the tail end fades out - instead of jumping a whole pixel each step.
//
// The lamp is a tube: a snake crawls round it through the joint. The top and
// the bottom are real edges (the original wrapped them too, which on a tube
// would be a jump), so a snake heading at one turns aside along it.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMaxSnakes = 8;
    constexpr uint8_t kMaxLen = 16; // history kept; a power of two for the ring index
    constexpr uint8_t kW = MATRIX_WIDTH;
    constexpr uint8_t kH = MATRIX_HEIGHT;
    static_assert(kW <= 16 && kH <= 16, "a cell is packed into one byte");

    // Direction: 0 up, 1 right, 2 down, 3 left; +1 is a right turn. As
    // arithmetic, not a table: a const array indexed at run time would sit
    // in RAM on the board.
    constexpr int8_t dirX(uint8_t d) { return d == 1 ? 1 : (d == 3 ? -1 : 0); }
    constexpr int8_t dirY(uint8_t d) { return d == 0 ? 1 : (d == 2 ? -1 : 0); }

    constexpr uint8_t cell(uint8_t x, uint8_t y) { return uint8_t((y << 4) | x); }
    constexpr uint8_t cellX(uint8_t c) { return uint8_t(c & 15); }
    constexpr uint8_t cellY(uint8_t c) { return uint8_t(c >> 4); }

    struct Snake
    {
        uint8_t body[kMaxLen]; // ring of cells, body[head] is the head
        uint8_t head;
        uint8_t next;          // the cell it is gliding into
        uint8_t dir;
        uint8_t hue;
        uint8_t pace;          // its own speed, 128..255 of the slider's
        uint16_t progress;     // how far into `next`, 0..65535
    };

    struct Snakes final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(count, "Количество", 1, kMaxSnakes, 4);
        PARAM(length, "Длина", 3, kMaxLen - 1, 8);

        void begin(core::Frame& f) override
        {
            f.clear();
            n_ = 0;
            grow();
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (uint8_t(count) != n_) grow();
            if (speed != speedSeen_)
            {
                speedSeen_ = speed;
                // Cells a second for an average snake: 1.2 slow .. 16 quick.
                rate_ = uint16_t(core::sliderMapF(speedSeen_, 1.2f, 16.0f) * 65.536f); // /65536 per ms
            }
            const uint8_t len = uint8_t(length);
            const uint16_t dt = dtMs > 100 ? 100 : dtMs;

            f.clear();
            for (uint8_t i = 0; i < n_; ++i)
            {
                Snake& s = snakes_[i];
                uint32_t p = s.progress + ((uint32_t(rate_) * s.pace >> 7) * dt);
                // A slow frame may owe more than one step.
                while (p >= 65536)
                {
                    p -= 65536;
                    advance(s);
                }
                s.progress = uint16_t(p);
                draw(f, s, len);
            }
        }

    private:
        void grow()
        {
            const uint8_t want = uint8_t(count);
            for (uint8_t i = n_; i < want; ++i) hatch(snakes_[i], i);
            n_ = want;
        }

        // A new snake lies stretched out along a row, heading round the lamp,
        // on its own row so a handful do not start on top of each other.
        static void hatch(Snake& s, uint8_t i)
        {
            const uint8_t y = uint8_t((i * 5 + 2 + random8(3)) % kH);
            const uint8_t x0 = random8(kW);
            s.dir = random8(2) != 0 ? 1 : 3;
            s.head = kMaxLen - 1;
            for (uint8_t k = 0; k < kMaxLen; ++k)
            {
                // body[kMaxLen - 1] is the head; further back is further behind.
                const int8_t back = int8_t(kMaxLen - 1 - k);
                s.body[k] = cell(uint8_t(core::wrapX(x0 - dirX(s.dir) * back)), y);
            }
            s.hue = uint8_t(i * 73 + random8(32));
            s.pace = uint8_t(128 + random8(128));
            s.progress = uint16_t(random16());
            s.next = ahead(s);
        }

        // Where the snake goes from its head: now and then a turn, and a turn
        // aside when the way ahead is the top or the bottom of the lamp.
        static uint8_t ahead(Snake& s)
        {
            const uint8_t h = s.body[s.head];
            uint8_t d = s.dir;
            if (random8(9) == 0) d = uint8_t((d + (random8(2) != 0 ? 1 : 3)) & 3);
            const int8_t ny = int8_t(cellY(h) + dirY(d));
            if (ny < 0 || ny >= int8_t(kH))
            {
                // Along the edge: on as it was if it already ran along it (a
                // turn into the edge is dropped, never a U-turn into its own
                // body), either way if it came head-on.
                d = (s.dir & 1) != 0 ? s.dir : (random8(2) != 0 ? 1 : 3);
            }
            s.dir = d;
            const auto nx = uint8_t(core::wrapX(cellX(h) + dirX(d)));
            return cell(nx, uint8_t(cellY(h) + dirY(d)));
        }

        static void advance(Snake& s)
        {
            s.head = uint8_t((s.head + 1) & (kMaxLen - 1));
            s.body[s.head] = s.next;
            s.next = ahead(s);
        }

        // The cell ahead fades in with the progress, the last cell of the
        // tail fades out with it, so the snake glides. The colour runs along
        // the body and slides with it too.
        static void draw(core::Frame& f, const Snake& s, uint8_t len)
        {
            const uint8_t frac = uint8_t(s.progress >> 8);
            constexpr uint8_t kHueStep = 14;   // colour change per segment
            const uint8_t slide = uint8_t((uint16_t(frac) * kHueStep) >> 8);
            put(f, s.next, CHSV(uint8_t(s.hue - slide + kHueStep), 255, frac));
            for (uint8_t m = 0; m < len; ++m)
            {
                const uint8_t c = s.body[(s.head - m) & (kMaxLen - 1)];
                // Bright head, a body that dims a little towards the tail.
                uint8_t v = uint8_t(255 - (uint16_t(m) * 110) / len);
                if (m == len - 1) v = scale8(v, uint8_t(255 - frac));
                put(f, c, CHSV(uint8_t(s.hue - slide - m * kHueStep), 255, v));
            }
        }

        static void put(core::Frame& f, uint8_t c, CRGB col)
        {
            core::plot(f, cellX(c), cellY(c), col, core::Blend::Add);
        }

        Snake snakes_[kMaxSnakes] = {};
        int16_t speedSeen_ = -1;
        uint16_t rate_ = 300;
        uint8_t n_ = 0;
    };
}

REGISTER_EFFECT(Snakes, "Змейки", Simulation)
