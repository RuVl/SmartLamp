// A maze that builds and solves itself: a bright head digs the corridors, a
// rainbow floods them breadth-first from the entrance, the shortest way out
// lights up and a spark runs it; then the walls crumble and it starts over.
// Own implementation (recursive backtracker, Aldous-Broder, layered BFS).
//
// The maze is drawn on the cylinder: the corridors go round the lamp, through
// the joint like anywhere else, and the way out leads from the entrance at
// the bottom of the back to the exit at the top of the front.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kW = MATRIX_WIDTH;
    constexpr uint8_t kH = MATRIX_HEIGHT;
    static_assert(uint16_t(kW) * kH == 256, "Maze assumes a 16x16 matrix");

    // Rooms sit on even pixels, walls between them on odd ones: an 8x8 maze.
    // Round the lamp that is exact - column 15 is the wall between the last
    // room and the first - and the top row stays wall. (On a flat panel the
    // last column is the outer wall.)
    constexpr uint8_t kRooms = 8;
    constexpr uint8_t kRoomCount = kRooms * kRooms;
    static_assert(kW == 2 * kRooms, "rooms and walls must close round the lamp");
    // The exit: top row, half way round from the entrance (room 0, the
    // bottom of column 0, by the joint) - on the front of the lamp.
    constexpr uint8_t kExit = (kRooms - 1) * kRooms + (core::kWrapX ? kRooms / 2 : kRooms - 1);

    // Column x + d, round the lamp; -1 off a flat panel's side.
    int16_t sideX(uint8_t x, int8_t d)
    {
        const int32_t nx = core::wrapX(int32_t(x) + d);
        return nx < 0 || nx >= kW ? int16_t(-1) : int16_t(nx);
    }

    // What a pixel of the map is.
    constexpr uint8_t kWall = 0;
    constexpr uint8_t kOpen = 1; // carved, finished with
    constexpr uint8_t kTrail = 2; // carved, still on the digger's way back
    constexpr uint8_t kFlood = 3; // flooded: kFlood + distance from the entrance
    constexpr uint8_t kGone = 255; // a wall that has crumbled

    constexpr uint8_t px(uint8_t room) { return uint8_t((room % kRooms) * 2); }
    constexpr uint8_t py(uint8_t room) { return uint8_t((room / kRooms) * 2); }

    struct Maze final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(algo, "Алгоритм", core::Select{FSTR("Возврат;Случайный путь"), 0});
        PARAM(runner, "Бегун", core::Switch{true});
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            restart();
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (int16_t(speed) != speedSeen_)
            {
                speedSeen_ = speed;
                stepMs_ = core::sliderMap(speedSeen_, 200, 8); // 5 .. 120 steps a second
            }
            // The two diggers keep different state: a switch mid-dig starts over.
            if (uint8_t(algo) != algoSeen_ && stage_ == Stage::Carve) restart();
            algoSeen_ = uint8_t(algo);

            acc_ = uint16_t(acc_ + (dtMs > 500 ? 500 : dtMs));
            while (acc_ >= stepMs_)
            {
                acc_ = uint16_t(acc_ - stepMs_);
                step();
            }
            // Fixed-length moments (the runner, the pause, the crumble) run on
            // time, scaled by speed so a fast maze does not linger.
            timer_ = uint16_t(timer_ + dtMs);
            draw(f, dtMs);
        }

        // Wall colour; the future colour picker "Стены" sets it.
        CRGB wallColor = CRGB(10, 12, 30);

    private:
        enum class Stage : uint8_t { Carve, Flood, Path, Run, Crumble };

        static constexpr uint8_t kHoldSteps = 12;

        void restart()
        {
            for (auto& m : map_) m = kWall;
            for (auto& b : path_) b = 0;
            depth_ = 0;
            visited_ = 1;
            head_ = 0;
            open(head_);
            if (uint8_t(algo) == 0) stack_[depth_++] = head_;
            stage_ = Stage::Carve;
            timer_ = 0;
        }

        uint8_t& at(uint8_t x, uint8_t y) { return map_[uint16_t(y) * kW + x]; }
        void open(uint8_t room) { at(px(room), py(room)) = uint8_t(algo) == 0 ? kTrail : kOpen; }
        [[nodiscard]] bool visited(uint8_t room) { return at(px(room), py(room)) != kWall; }

        // Up to four neighbouring rooms, in random order of picking.
        uint8_t neighbours(uint8_t room, uint8_t* out, bool onlyNew)
        {
            const uint8_t rx = room % kRooms;
            const uint8_t ry = room / kRooms;
            const uint8_t row = uint8_t(ry * kRooms);
            uint8_t n = 0;
            // Round the lamp the first and the last room of a row are neighbours.
            if (rx > 0 || core::kWrapX) out[n++] = uint8_t(row + (rx + kRooms - 1) % kRooms);
            if (rx + 1 < kRooms || core::kWrapX) out[n++] = uint8_t(row + (rx + 1) % kRooms);
            if (ry > 0) out[n++] = uint8_t(room - kRooms);
            if (ry + 1 < kRooms) out[n++] = uint8_t(room + kRooms);
            if (!onlyNew) return n;
            uint8_t k = 0;
            for (uint8_t i = 0; i < n; ++i)
                if (!visited(out[i])) out[k++] = out[i];
            return k;
        }

        void knock(uint8_t a, uint8_t b, uint8_t code)
        {
            // Half way the short way round: rooms 7 and 0 share column 15.
            const int32_t dx = core::dxWrap(int32_t(px(b)) - px(a)) / 2;
            at(uint8_t(core::wrapX(px(a) + dx)), uint8_t((py(a) + py(b)) / 2)) = code;
        }

        void step()
        {
            switch (stage_)
            {
            case Stage::Carve:
                if (uint8_t(algo) == 0) carveBacktrack();
                else carveRandomWalk();
                break;
            case Stage::Flood:
                flood();
                break;
            case Stage::Path:
                // Light the way out pixel by pixel, then hold it a moment.
                if (shown_ < exitDist_ + kHoldSteps) ++shown_;
                else nextStage(runner.on() ? Stage::Run : Stage::Crumble);
                break;
            case Stage::Run:
            case Stage::Crumble:
                break;
            }
        }

        void carveBacktrack()
        {
            if (depth_ == 0)
            {
                startFlood();
                return;
            }
            const uint8_t room = stack_[depth_ - 1];
            uint8_t next[4];
            const uint8_t n = neighbours(room, next, true);
            if (n == 0)
            {
                // Dead end: back up one room, and the corridor behind the
                // digger turns from "being dug" to "done".
                --depth_;
                at(px(room), py(room)) = kOpen;
                if (depth_ > 0) knock(stack_[depth_ - 1], room, kOpen);
                head_ = depth_ > 0 ? stack_[depth_ - 1] : room;
                return;
            }
            const uint8_t to = next[random8(n)];
            knock(room, to, kTrail);
            open(to);
            stack_[depth_++] = to;
            head_ = to;
        }

        void carveRandomWalk()
        {
            // Aldous-Broder: walk at random, and knock a wall only on entering
            // a room never seen before. Uniform over all mazes, and slow to
            // find the last rooms - so walking over old ground is cheap here,
            // and cheaper the more of the maze is dug: the digger visibly
            // hurries instead of wandering for half a minute.
            const uint8_t budget = uint8_t(4 + visited_ / 3);
            for (uint8_t moves = 0; moves < budget; ++moves)
            {
                if (visited_ >= kRoomCount)
                {
                    startFlood();
                    return;
                }
                uint8_t next[4];
                const uint8_t n = neighbours(head_, next, false);
                const uint8_t to = next[random8(n)];
                const bool fresh = !visited(to);
                if (fresh)
                {
                    knock(head_, to, kOpen);
                    open(to);
                    ++visited_;
                }
                head_ = to;
                if (fresh) return;
            }
        }

        void startFlood()
        {
            // Every open pixel becomes plain open; the entrance is distance 0.
            for (auto& m : map_)
                if (m != kWall) m = kOpen;
            at(0, 0) = kFlood;
            dist_ = 0;
            nextStage(Stage::Flood);
        }

        void flood()
        {
            // One ring of the breadth-first search per step: every open pixel
            // next to the current ring joins the next one. A scan of the map,
            // not a queue - 256 checks, and no memory for a frontier.
            bool grew = false;
            const uint8_t ring = uint8_t(kFlood + dist_);
            for (uint8_t y = 0; y < kH; ++y)
                for (uint8_t x = 0; x < kW; ++x)
                {
                    if (at(x, y) != ring) continue;
                    const int8_t dx[4] = {1, -1, 0, 0};
                    const int8_t dy[4] = {0, 0, 1, -1};
                    for (uint8_t i = 0; i < 4; ++i)
                    {
                        const int16_t nx = sideX(x, dx[i]);
                        const int16_t ny = int16_t(y + dy[i]);
                        if (nx < 0 || ny < 0 || ny >= kH) continue;
                        uint8_t& m = at(uint8_t(nx), uint8_t(ny));
                        if (m == kOpen)
                        {
                            m = uint8_t(ring + 1);
                            grew = true;
                        }
                    }
                }
            if (grew)
            {
                ++dist_;
                return;
            }
            markPath();
        }

        void markPath()
        {
            // From the exit walk back to the entrance by always stepping to
            // a neighbour one closer.
            uint8_t x = px(kExit);
            uint8_t y = py(kExit);
            exitDist_ = uint8_t(at(x, y) - kFlood);
            for (;;)
            {
                const uint16_t i = uint16_t(y) * kW + x;
                path_[i >> 3] |= uint8_t(1 << (i & 7));
                const uint8_t d = at(x, y);
                if (d == kFlood) break;
                const int16_t l = sideX(x, -1);
                const int16_t r = sideX(x, 1);
                if (l >= 0 && at(uint8_t(l), y) == d - 1) x = uint8_t(l);
                else if (r >= 0 && at(uint8_t(r), y) == d - 1) x = uint8_t(r);
                else if (y > 0 && at(x, uint8_t(y - 1)) == d - 1) --y;
                else if (y + 1 < kH && at(x, uint8_t(y + 1)) == d - 1) ++y;
                else break; // cannot happen in a connected maze; never loop
            }
            shown_ = 0;
            nextStage(Stage::Path);
        }

        void nextStage(Stage s)
        {
            stage_ = s;
            timer_ = 0;
            acc_ = 0;
        }

        [[nodiscard]] bool onPath(uint16_t i) const { return (path_[i >> 3] >> (i & 7)) & 1; }

        // The path pixel at distance d from the entrance, in Q8 coordinates.
        void pathPoint(uint8_t d, core::Q8& qx, core::Q8& qy)
        {
            for (uint16_t i = 0; i < 256; ++i)
                if (onPath(i) && map_[i] == kFlood + d)
                {
                    qx = core::q8(int(i % kW));
                    qy = core::q8(int(i / kW));
                    return;
                }
        }

        void draw(core::Frame& f, uint16_t dtMs)
        {
            const core::PaletteRef p = core::palette(uint8_t(palette));
            const uint8_t hue = uint8_t(hue_.advance(dtMs, 30) >> 8);
            const uint8_t ease = core::dtFade(dtMs, 40);
            // Seconds-long moments shrink with speed, within reason.
            const uint16_t moment = uint16_t(stepMs_ * 30 < 1200 ? 1200 : (stepMs_ * 30 > 3500 ? 3500 : stepMs_ * 30));

            uint8_t dim = 255;
            if (stage_ == Stage::Crumble)
            {
                // Walls drop out a few at a time and the rest dims away; then
                // a new block of stone appears and the digging begins again.
                const uint16_t t = timer_ > moment ? moment : timer_;
                dim = uint8_t(255 - (uint32_t(t) * 255) / moment);
                for (uint8_t k = 0; k < 3; ++k)
                {
                    uint8_t& m = map_[random8()];
                    if (m == kWall) m = kGone;
                }
                if (timer_ >= moment + 400) restart();
            }

            for (uint8_t y = 0; y < kH; ++y)
                for (uint8_t x = 0; x < kW; ++x)
                {
                    const uint16_t i = uint16_t(y) * kW + x;
                    const uint8_t m = map_[i];
                    CRGB c;
                    if (m == kWall) c = wallColor;
                    else if (m == kGone) c = CRGB::Black;
                    else if (m == kOpen) c = stage_ == Stage::Carve ? p(uint8_t(hue + 40), 70) : p(uint8_t(hue + 40), 40);
                    else if (m == kTrail) c = p(hue, 200);
                    else
                    {
                        const uint8_t d = uint8_t(m - kFlood);
                        const bool lit = stage_ >= Stage::Path && onPath(i) && d <= shown_;
                        // Once the way out shows, the flood steps back.
                        c = p(uint8_t(hue + d * 4), stage_ >= Stage::Path ? 110 : 255);
                        if (lit) c = blend(p(uint8_t(hue + d * 4)), CRGB::White, 170);
                    }
                    if (dim != 255) c.nscale8(dim);
                    nblend(f.at(x, y), c, ease);
                }

            if (stage_ == Stage::Carve)
            {
                // The digger: white, drawn straight, so it leads the fade-in.
                f.at(px(head_), py(head_)) = CRGB(255, 255, 230);
            }
            else if (stage_ == Stage::Run)
            {
                // The spark runs the way out at about 12 pixels a second,
                // faster with speed, then the walls go.
                const uint32_t pos = (uint32_t(timer_) * (8 + (1000 / stepMs_))) * 256 / 1000;
                const uint32_t end = uint32_t(exitDist_) << 8;
                const uint32_t s = pos < end ? pos : end;
                core::Q8 x0 = 0, y0 = 0, x1 = 0, y1 = 0;
                pathPoint(uint8_t(s >> 8), x0, y0);
                pathPoint(uint8_t((s >> 8) < exitDist_ ? (s >> 8) + 1 : exitDist_), x1, y1);
                const auto t = uint16_t(s & 0xFF);
                // Across the joint the next pixel is one step on, not the
                // width of the lamp back (discWu wraps x).
                x1 = x0 + core::dxWrapQ8(x1 - x0);
                core::discWu(f, core::q8Lerp(x0, x1, t), core::q8Lerp(y0, y1, t), core::q8(0.8), CRGB(255, 255, 255), core::Blend::Max);
                if (pos >= end + 256 * 4) nextStage(Stage::Crumble);
            }
        }

        uint8_t map_[256] = {};
        uint8_t path_[32] = {};
        uint8_t stack_[kRoomCount] = {};
        core::Phase hue_;
        uint16_t acc_ = 0;
        uint16_t stepMs_ = 100;
        uint16_t timer_ = 0;
        int16_t speedSeen_ = -1;
        uint8_t depth_ = 0;
        uint8_t visited_ = 0;
        uint8_t head_ = 0;
        uint8_t dist_ = 0;
        uint8_t exitDist_ = 0;
        uint8_t shown_ = 0;
        uint8_t algoSeen_ = 0;
        Stage stage_ = Stage::Carve;
    };
}

REGISTER_EFFECT(Maze, "Лабиринт", Simulation)
