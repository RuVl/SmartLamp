// Sand: layered coloured grains in a tube. Gravity slowly turns, the pile
// avalanches and the strata fold over each other; hold the joystick and you
// are gravity. "Драже" pours bright grains from the top into a heap, opens the
// floor when it is full and lets it run out. Poured full by the button, the
// folding sand lets the surplus out the same way.
//
// The lamp is a cylinder, and the sand is in it: a floor and a ceiling, but
// no side walls. Gravity's sideways part tips the tube over towards one side:
// round the surface the sand runs to that lowest side from both directions,
// through the joint, and piles there, so the floor of sand turns into a wave
// round the lamp, thick on the low side and thin on the high one, like water
// in a tilted glass. Seen from the front it pours against the lamp's side as
// it poured against the box's wall.
#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Fixed.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kW = MATRIX_WIDTH;
    constexpr uint8_t kH = MATRIX_HEIGHT;
    constexpr uint16_t kCells = uint16_t(kW) * kH;

    // Strata colours for "Пустыня" and "Мрамор". 16 entries in flash, like the
    // shared catalogue: neighbouring entries differ, so strata stay apart. Marble
    // is warm stone with grey veins, not black on white. No cream in the desert: on the strip it is white, and once the strata have
    // mixed the sand looks like static.
    const TProgmemRGBPalette16 kDesert FL_PROGMEM = {
        0xA03008, 0xF0A030, 0xD06810, 0x702004, 0xE88C20, 0xB84808, 0xFFB448, 0x883006,
        0xE07818, 0x982C06, 0xF8A838, 0xC05808, 0x782404, 0xF09828, 0xA83C08, 0xD87C1C,
    };
    const TProgmemRGBPalette16 kMarble FL_PROGMEM = {
        0xC08850, 0x485470, 0xB06C50, 0x685C6C, 0xD09458, 0x4C6078, 0xA86058, 0x745860,
        0xB88454, 0x445070, 0xC47C50, 0x6C5C74, 0xB88C60, 0x505C7C, 0xB07050, 0x5C647C,
    };

    // Eight gravity directions, counter-clockwise from +x in steps of 45 degrees,
    // the same turn as angle16. Neither a const table nor a dense switch of
    // constants (GCC may make that a lookup table): both would sit in DRAM on
    // the ESP8266. These ranges compile to compares - check `nm` for CSWTCH.
    int8_t dirX(uint8_t d)
    {
        switch (d & 7)
        {
        case 0: case 1: case 7: return 1;
        case 3: case 4: case 5: return -1;
        default: return 0;
        }
    }

    int8_t dirY(uint8_t d)
    {
        switch (d & 7)
        {
        case 1: case 2: case 3: return 1;
        case 5: case 6: case 7: return -1;
        default: return 0;
        }
    }

    constexpr uint8_t kMaxGrains = 230;

    struct Sand final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 50);
        PARAM(amount, "Количество", 1, 100, 50);
        PARAM(mode, "Режим", core::Select{FSTR("Кинетический;Драже"), 0});
        PARAM(palette, "Палитра", core::Select{FSTR("Пустыня;Радуга;Мрамор;Свой"), 0});
        PARAM(color, "Цвет для палитры «Свой»", core::Color{0x40A0FF});
        PARAM(tilt, "Наклон", core::Joystick{core::Joystick::Hold});
        PARAM(pour, "Насыпать", core::Button{});

        void begin(core::Frame& f) override
        {
            f.clear();
            // Gravity starts a little past the floor, so the first avalanche comes
            // within seconds rather than after a quarter turn.
            spin_.set(49152 + 5500);
            reset();
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (int16_t(amount) != amountSeen_ || int16_t(mode) != modeSeen_) reset();
            if (pour.pressed())
            {
                pending_ = uint8_t(pending_ + 20 > 60 ? 60 : pending_ + 20);
                pourColour_ = nextColour();
            }

            const uint16_t magPct = steer(dtMs);

            // Steps of the automaton: 8 a second at 1 (a lazy trickle), 60 at 100.
            // A gentle tilt of the joystick runs it slower, like a box barely
            // off level.
            const uint32_t stepMs = uint32_t(core::sliderMap(speed, 125, 16)) * 100 / magPct;
            acc_ += dtMs;
            // After a stall, catch up a few steps at most, not a burst.
            if (acc_ > stepMs * 4) acc_ = uint16_t(stepMs * 4);
            while (acc_ >= stepMs)
            {
                acc_ = uint16_t(acc_ - stepMs);
                step();
            }

            draw(f, dtMs);
        }

    private:
        // Grain count for "Количество": 30..200 of the 256 cells.
        [[nodiscard]] uint8_t target() const { return uint8_t(30 + (int(amount) - 1) * 170 / 99); }

        [[nodiscard]] bool dragee() const { return modeSeen_ == 1; }

        // A grain is one byte: the high nibble picks one of 16 colours, the low
        // one (1..15, never 0 - that is an empty cell) a shade of it, so a
        // stratum is one colour in slightly different grains and two strata
        // never blur into an in-between colour.
        uint8_t nextColour()
        {
            // A stride of 3..5 entries keeps neighbouring strata apart.
            colour_ = uint8_t((colour_ + 3 + random8(3)) & 15);
            return uint8_t(colour_ << 4);
        }

        static uint8_t grain(uint8_t colour) { return uint8_t(colour | (1 + random8(15))); }

        void reset()
        {
            amountSeen_ = amount;
            modeSeen_ = mode;
            for (uint8_t& c : grid_) c = 0;
            count_ = 0;
            pending_ = 0;
            draining_ = false;
            if (dragee()) return;
            // Strata from the floor up, a row each, every grain of a row a
            // slightly different shade of the row's colour.
            const uint8_t n = target();
            colour_ = random8(16);
            for (uint8_t y = 0; y < kH && count_ < n; ++y)
            {
                const uint8_t band = nextColour();
                const uint8_t left = uint8_t(n - count_);
                // A partial top row sits in the middle, not against one wall.
                const uint8_t x0 = left >= kW ? 0 : uint8_t((kW - left) / 2);
                const uint8_t x1 = left >= kW ? kW : uint8_t(x0 + left);
                for (uint8_t x = x0; x < x1; ++x)
                {
                    cell(x, y) = grain(band);
                    ++count_;
                }
            }
        }

        uint8_t& cell(uint8_t x, uint8_t y) { return grid_[(uint16_t(y) * kW) + x]; }

        // Updates the gravity vector (gx_, gy_, -100..100) and returns how
        // strong it is, in percent of a full tilt.
        uint16_t steer(uint16_t dtMs)
        {
            const int8_t jx = tilt.x();
            const int8_t jy = tilt.y();
            const bool manual = int16_t(jx) * jx + int16_t(jy) * jy > 20 * 20;
            int16_t tx = 0;
            int16_t ty = -100;
            if (manual)
            {
                tx = jx;
                ty = jy;
                // Hand back to the automatic turn from where the stick left it.
                spin_.set(core::angle16(jx, jy));
            }
            else if (!dragee())
            {
                // One turn in ~2 minutes at the default speed, from ~5.5 to ~1.
                const uint16_t a = spin_.advance(dtMs, int32_t(core::sliderMap(speed, 3, 18)));
                tx = int16_t(core::sinFull(uint16_t(a + 16384)) / 328);
                ty = int16_t(core::sinFull(a) / 328);
            }
            // A quarter-second low-pass: a flick of the stick swings gravity
            // round instead of snapping it.
            const int32_t k = dtMs >= 250 ? 256 : int32_t(dtMs) * 256 / 250;
            gx_ = int16_t(gx_ + ((int32_t(tx) * 64 - gx_) * k >> 8));
            gy_ = int16_t(gy_ + ((int32_t(ty) * 64 - gy_) * k >> 8));
            if (!manual) return 100;
            const uint32_t mag = core::hypot32(gx_, gy_) / 64;
            return uint16_t(mag < 30 ? 30 : (mag > 100 ? 100 : mag));
        }

        void step()
        {
            // Gravity between two of the eight directions is dithered: each step
            // picks one of the two, in proportion to how close it is. Over many
            // steps the pile settles at the slope in between.
            const uint8_t d = dither(gx_, gy_);

            // Each column's own pull (direction, and the chance to move this
            // step): on a flat panel all the same, round the lamp the tube's.
            uint8_t dir[kW];
            uint8_t pull[kW];
            // Where gravity is more down than sideways, a grain with nothing
            // under it falls plumb. Left to the dithered direction it would
            // step aside in mid-air whenever gravity is a little off.
            const uint8_t plumb = gy_ > 0 ? 2 : 6;
            bool falls[kW];
            for (uint8_t x = 0; x < kW; ++x)
            {
                dir[x] = d;
                pull[x] = 255;
                falls[x] = abs(gy_) >= abs(gx_);
                if (!core::kWrapX) continue;
                // The joystick's x tips the lamp sideways. Round the tube that
                // pull is along the surface only where the surface faces the
                // viewer; on the side facing the pull it is zero, behind it is
                // reversed. So the sand runs round to the lowest side from both
                // ways and piles there - from the front it looks like the box
                // with a wall on that side, and nothing marks the joint.
                const int32_t c = core::icos16(uint16_t(x * (65536 / kW) + 32768 / kW - 32768)); // 1 at the front, 7.5
                const auto cx = int16_t((int32_t(gx_) * c) >> 15);
                const uint32_t mag = core::hypot32(cx, gy_) / 64; // 0..100
                dir[x] = dither(cx, gy_);
                falls[x] = abs(gy_) >= abs(cx);
                // Weak pull, slow creep; none at all and nothing moves.
                pull[x] = uint8_t(mag < 6 ? 0 : (mag >= 100 ? 255 : mag * 255 / 100));
            }
            // A grain that cannot fall straight slides aside only now and
            // then: avalanches roll down a slope instead of teleporting.
            // (Not a slider: it barely shows, and Sand already has the
            // largest panel page of the catalogue - docs/memory.md.)
            constexpr uint8_t flowP = 170;

            // Cells nearest the floor first, so a grain mostly moves into a
            // row (column) that has already had its turn and a falling column
            // moves together. Along the floor the order alternates at random,
            // or every pile would lean the same way. Round the lamp it goes
            // by rows from wherever the tube's floor or ceiling is, each row
            // from a random column (a ring has no first one), and a grain
            // that moved is marked so none moves twice in a step.
            for (uint8_t& m : moved_) m = 0;
            const int8_t gx = dirX(d);
            const int8_t gy = core::kWrapX ? int8_t(gy_ > 0 ? 1 : -1) : dirY(d);
            const bool byRow = gy != 0;
            const uint8_t start = core::kWrapX ? random8(kW) : 0;
            for (uint8_t o = 0; o < 16; ++o)
            {
                const uint8_t outer = byRow ? (gy < 0 ? o : uint8_t(15 - o)) : (gx < 0 ? o : uint8_t(15 - o));
                const int8_t across = byRow ? gx : gy;
                const bool rev = across > 0 || (across == 0 && (random8() & 1));
                for (uint8_t i = 0; i < 16; ++i)
                {
                    uint8_t inner = rev ? uint8_t(15 - i) : i;
                    if (byRow) inner = uint8_t(core::wrapX(inner + start));
                    const uint8_t x = byRow ? inner : outer;
                    const uint8_t y = byRow ? outer : inner;
                    if (cell(x, y) == 0 || wasMoved(x, y)) continue;
                    if (pull[x] != 255 && random8() >= pull[x]) continue;
                    const uint8_t dx = dir[x];
                    if (falls[x] && move(x, y, plumb, true)) continue;
                    if (!(falls[x] && dx == plumb) && move(x, y, dx, true)) continue;
                    const bool left = random8() & 1;
                    const uint8_t a = uint8_t((dx + (left ? 1 : 7)) & 7);
                    const uint8_t b = uint8_t((dx + (left ? 7 : 1)) & 7);
                    if (random8() < flowP && move(x, y, a, false)) continue;
                    if (random8() < flowP) move(x, y, b, false);
                }
            }
            feed(d);
        }

        // One of the eight directions for a gravity vector, dithered between
        // the two either side of it.
        static uint8_t dither(int16_t x, int16_t y)
        {
            const uint16_t angle = core::angle16(x, y);
            auto d = uint8_t(angle >> 13);
            if ((random16() & 0x1FFF) < (angle & 0x1FFF)) d = uint8_t((d + 1) & 7);
            return d;
        }

        bool move(uint8_t x, uint8_t y, uint8_t d, bool primary)
        {
            // No side walls round the lamp: x goes on through the joint.
            const auto nx = int8_t(core::wrapX(x + dirX(d)));
            const int8_t ny = int8_t(y + dirY(d));
            if (nx < 0 || ny < 0 || nx >= kW || ny >= kH)
            {
                // The open floor: a grain that falls straight into it leaves
                // the box - one in twelve a step, or the whole heap would be
                // gone in half a second.
                if (!draining_ || !primary || random8() >= 21) return false;
                cell(x, y) = 0;
                --count_;
                return true;
            }
            uint8_t& to = cell(uint8_t(nx), uint8_t(ny));
            if (to != 0) return false;
            to = cell(x, y);
            cell(x, y) = 0;
            markMoved(uint8_t(nx), uint8_t(ny));
            return true;
        }

        [[nodiscard]] bool wasMoved(uint8_t x, uint8_t y) const
        {
            const uint16_t i = uint16_t(y) * kW + x;
            return (moved_[i >> 3] >> (i & 7)) & 1;
        }

        void markMoved(uint8_t x, uint8_t y)
        {
            const uint16_t i = uint16_t(y) * kW + x;
            moved_[i >> 3] = uint8_t(moved_[i >> 3] | (1 << (i & 7)));
        }

        // New grains: the button's pour, and in "Драже" the steady stream.
        void feed(uint8_t d)
        {
            if (draining_)
            {
                // Close the floor once most of the heap has run out; the folding
                // sand keeps what it is meant to have.
                if (count_ <= (dragee() ? target() / 4 : target())) draining_ = false;
            }
            else if (dragee())
            {
                if ((++tick_ & 7) == 0)
                {
                    if (count_ >= target() || !drop(d, grain(nextColour()))) draining_ = true;
                }
            }
            // Pours stop short of a solid box (nothing could move) and keep
            // the grain count well inside its byte. Full, it opens the floor.
            if (pending_ > 0 && !draining_)
            {
                if (count_ < kMaxGrains && drop(d, grain(pourColour_))) --pending_;
                else
                {
                    pending_ = 0;
                    draining_ = true;
                }
            }
        }

        // One grain at the wall opposite gravity, near its middle. Round the
        // lamp the only walls are the floor and the ceiling: the grain comes
        // in at the front, at the top or bottom - or half way up when gravity
        // lies flat and rolls everything round.
        bool drop(uint8_t d, uint8_t colour)
        {
            const uint8_t up = uint8_t((d + 4) & 7);
            const int8_t ux = core::kWrapX ? 0 : dirX(up);
            const int8_t uy = dirY(up);
            for (uint8_t attempt = 0; attempt < 4; ++attempt)
            {
                const int8_t off = int8_t(random8(5)) - 2;
                // On the far wall, shifted along it by off.
                int8_t x = int8_t(ux > 0 ? kW - 1 : (ux < 0 ? 0 : 7 + (random8() & 1) + (uy != 0 ? off : 0)));
                int8_t y = int8_t(uy > 0 ? kH - 1 : (uy < 0 ? 0 : 7 + (random8() & 1) + (ux != 0 ? off : 0)));
                // A diagonal gravity: the far corner, spread along the diagonal.
                if (ux != 0 && uy != 0)
                {
                    x = int8_t(x - ux * (off < 0 ? -off : 0));
                    y = int8_t(y - uy * (off > 0 ? off : 0));
                }
                uint8_t& c = cell(uint8_t(x), uint8_t(y));
                if (c != 0) continue;
                c = colour;
                ++count_;
                return true;
            }
            return false;
        }

        [[nodiscard]] static CRGB shade(uint8_t c, uint8_t pal, CRGB own)
        {
            const uint8_t entry = c >> 4;
            const uint8_t dim = uint8_t(255 - ((c & 15) * 3)); // 210..252
            CRGB k;
            switch (pal)
            {
            case 1: k = core::palette(0)(uint8_t(entry * 16)); break;
            case 2: k = ColorFromPalette(kMarble, uint8_t(entry * 16), 255, NOBLEND); break;
            case 3:
                // The owner's colour in light and dark strata: brightness and
                // a touch of white vary with the entry.
                k = own;
                k.nscale8_video(uint8_t(80 + ((entry * 7) & 15) * 11));
                if (entry & 4) k = blend(k, CRGB::White, 64);
                break;
            default: k = ColorFromPalette(kDesert, uint8_t(entry * 16), 255, NOBLEND); break;
            }
            k.nscale8_video(dim);
            return k;
        }

        void draw(core::Frame& f, uint16_t dtMs)
        {
            const uint8_t pal = uint8_t(palette);
            const CRGB own = color.rgb();
            // A grain that moves fades across in about the time of a step or
            // two instead of hopping: the sand flows rather than flickers.
            const uint8_t k = uint8_t(dtMs >= 51 ? 255 : dtMs * 5);
            for (uint8_t y = 0; y < kH; ++y)
                for (uint8_t x = 0; x < kW; ++x)
                {
                    const uint8_t c = cell(x, y);
                    CRGB& px = f.at(x, y);
                    // Scaled, not blended: a blend this slow stops a level or
                    // two short of black.
                    if (c == 0) px.nscale8(uint8_t(255 - k));
                    else nblend(px, shade(c, pal, own), k);
                }
        }

        uint8_t grid_[kCells] = {};
        uint8_t moved_[kCells / 8] = {};
        core::Phase spin_;
        int16_t gx_ = 0;
        int16_t gy_ = -6400;
        int16_t amountSeen_ = -1;
        int16_t modeSeen_ = -1;
        uint16_t acc_ = 0;
        uint8_t count_ = 0;
        uint8_t pending_ = 0;
        uint8_t pourColour_ = 0;
        uint8_t colour_ = 0;
        uint8_t tick_ = 0;
        bool draining_ = false;
    };
}

REGISTER_EFFECT(Sand, "Песок", Simulation)
