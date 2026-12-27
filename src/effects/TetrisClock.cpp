// Tetris clock: the digits are put together from falling pieces, one after
// another; when a digit changes, its pieces drop out of the bottom in turn and
// the next one is built in the empty place. Round the back a slow game goes on
// by itself: from the front only its glow moves on the sides of the lamp.
//
// A digit under way is not simulated: where every piece is follows from the
// time since the digit began, so a late frame or a jump of the clock cannot
// leave a piece astray.
//
// Digits are 3x7 with one dark column between them: see NixieClock.cpp for
// why this is what reads through the shade.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Env.h"
#include "core/Flash.h"
#include "core/Registry.h"

namespace
{
    using core::Q8;

    constexpr uint8_t kBlank = 0xFF;
    constexpr uint8_t kDash = 10;
    constexpr uint8_t kW = 3;
    constexpr uint8_t kH = 7;
    constexpr uint8_t kPieces = 5;      // at most, in one digit

    // Which piece each pixel of a digit belongs to, row by row from the top,
    // three bits a pixel, two bytes a row: 0 is empty, 1.. is the order the
    // pieces come down in. A piece may only land when nothing it has to
    // pass is already there, so the numbers grow upwards in every column.
    constexpr uint16_t row(uint8_t a, uint8_t b, uint8_t c) { return uint16_t(a << 6 | b << 3 | c); }
#define ROW(a, b, c) uint8_t(row(a, b, c) >> 8), uint8_t(row(a, b, c))
    const uint8_t kBuild[14][kH * 2] CORE_PROGMEM = {
        {ROW(4, 4, 4), ROW(3, 0, 4), ROW(3, 0, 2), ROW(3, 0, 2), ROW(3, 0, 2), ROW(1, 0, 2), ROW(1, 1, 1)},  // 0
        {ROW(0, 3, 0), ROW(3, 3, 0), ROW(0, 2, 0), ROW(0, 2, 0), ROW(0, 2, 0), ROW(0, 1, 0), ROW(1, 1, 1)},  // 1
        {ROW(4, 4, 4), ROW(0, 0, 3), ROW(0, 0, 3), ROW(2, 2, 3), ROW(2, 0, 0), ROW(1, 0, 0), ROW(1, 1, 1)},  // 2
        {ROW(4, 4, 4), ROW(0, 0, 4), ROW(0, 0, 2), ROW(3, 3, 2), ROW(0, 0, 2), ROW(0, 0, 1), ROW(1, 1, 1)},  // 3
        {ROW(4, 0, 3), ROW(4, 0, 3), ROW(2, 0, 3), ROW(2, 2, 1), ROW(0, 0, 1), ROW(0, 0, 1), ROW(0, 0, 1)},  // 4
        {ROW(4, 4, 4), ROW(3, 0, 0), ROW(3, 0, 0), ROW(3, 2, 2), ROW(0, 0, 2), ROW(0, 0, 1), ROW(1, 1, 1)},  // 5
        {ROW(4, 4, 4), ROW(3, 0, 0), ROW(3, 0, 0), ROW(3, 2, 2), ROW(3, 0, 2), ROW(1, 0, 2), ROW(1, 1, 1)},  // 6
        {ROW(3, 3, 3), ROW(0, 0, 2), ROW(0, 0, 2), ROW(0, 1, 2), ROW(0, 1, 0), ROW(0, 1, 0), ROW(0, 1, 0)},  // 7
        {ROW(5, 5, 5), ROW(3, 0, 4), ROW(3, 0, 4), ROW(3, 2, 2), ROW(3, 0, 2), ROW(1, 0, 2), ROW(1, 1, 1)},  // 8
        {ROW(4, 4, 4), ROW(3, 0, 2), ROW(3, 0, 2), ROW(3, 3, 2), ROW(0, 0, 2), ROW(0, 0, 1), ROW(1, 1, 1)},  // 9
        {ROW(0, 0, 0), ROW(0, 0, 0), ROW(0, 0, 0), ROW(1, 1, 1), ROW(0, 0, 0), ROW(0, 0, 0), ROW(0, 0, 0)},  // -
        {ROW(0, 0, 2), ROW(0, 2, 2), ROW(0, 0, 2), ROW(0, 0, 1), ROW(0, 0, 1), ROW(0, 0, 1), ROW(0, 0, 1)},  // 1, tens
        {ROW(3, 3, 3), ROW(0, 0, 3), ROW(0, 0, 2), ROW(0, 2, 2), ROW(0, 1, 0), ROW(0, 1, 0), ROW(1, 1, 1)},  // 2, tens
        {ROW(3, 3, 3), ROW(0, 3, 0), ROW(0, 2, 0), ROW(0, 2, 2), ROW(0, 0, 2), ROW(0, 0, 1), ROW(1, 1, 1)},  // 5, tens
    };
#undef ROW

    // The tens stand at the edge of what is seen from the front, where their
    // left column all but disappears. 1, 2 and 5 have a form of their own
    // there, told from the other digits by the two columns that remain.
    constexpr uint8_t tens(uint8_t d) { return d == 1 ? 11 : d == 2 ? 12 : d == 5 ? 13 : d; }

    // Piece of pixel (x, r) of a digit, r from the top; 0 for none.
    uint8_t pieceAt(uint8_t glyph, uint8_t x, uint8_t r)
    {
        const uint8_t* p = &kBuild[glyph][r * 2];
        const uint16_t v = uint16_t(CORE_READ_BYTE(p) << 8 | CORE_READ_BYTE(p + 1));
        return uint8_t(v >> (6 - 3 * x) & 7);
    }

    uint8_t piecesOf(uint8_t glyph)
    {
        if (glyph == kBlank) return 0;
        uint8_t n = 0;
        for (uint8_t r = 0; r < kH; ++r)
            for (uint8_t x = 0; x < kW; ++x)
            {
                const uint8_t p = pieceAt(glyph, x, r);
                if (p > n) n = p;
            }
        return n;
    }

    constexpr uint8_t slotX(uint8_t i) { return (i & 1) ? 8 : 4; }
    constexpr uint8_t slotTop(uint8_t i) { return i < 2 ? 15 : 6; }

    // Columns 4..10 evened out: those in front are seen square on, those at
    // the sides edge on, and equal light there would drown the holes of the
    // digits here.
    const uint8_t kEven[7] CORE_PROGMEM = {255, 225, 190, 255, 180, 205, 255};

    constexpr uint8_t kColours = 6;
    const uint8_t kRgb[3][kColours][3] CORE_PROGMEM = {
        // Приглушённые: brick, ochre, dusty teal, sand, sage, clay rose
        {{235, 72, 28}, {230, 122, 18}, {52, 128, 104}, {225, 140, 66}, {138, 142, 40}, {208, 64, 56}},
        // Тёплые: from wine to honey
        {{205, 36, 18}, {240, 84, 10}, {235, 126, 16}, {230, 146, 52}, {200, 62, 40}, {245, 104, 36}},
        // Ночные: blues with one warm guest
        {{40, 80, 200}, {24, 116, 150}, {100, 74, 180}, {230, 110, 30}, {64, 110, 220}, {40, 126, 116}},
    };

    // A finished digit draws together: its colours lean towards one of them,
    // so it reads as a figure and not as a heap of bricks.
    const uint8_t kWhole[3][3] CORE_PROGMEM = {{255, 122, 34}, {255, 112, 24}, {80, 126, 225}};
    constexpr uint8_t kLean = 160;
    constexpr uint16_t kLeanMs = 2200;

    // How far a piece is above its place `left` ms before it lands: a steady
    // fall that is braked over the last kBrakeMs.
    constexpr uint16_t kBrakeMs = 420;
    Q8 heightOf(int32_t left, uint16_t speed)   // speed in Q8 px a second
    {
        if (left <= 0) return 0;
        if (left < kBrakeMs) return Q8(int64_t(left) * left * speed / (2000L * kBrakeMs));
        return Q8(int64_t(left - kBrakeMs / 2) * speed / 1000);
    }

    // ---- the game at the back ----
    constexpr uint8_t kFieldX = 12;             // its first column
    constexpr uint8_t kFieldW = 7;              // round to column 2
    constexpr uint8_t kFieldH = MATRIX_HEIGHT;
    constexpr uint8_t kFull = 11;               // rows of stack before it is let go
    constexpr uint16_t kFadeMs = 1800;
    constexpr uint16_t kSinkMs = 1200;

    // The seven tetrominoes, four cells of (x, y) nibbles each.
    const uint8_t kTetro[7][4] CORE_PROGMEM = {
        {0x00, 0x10, 0x20, 0x30}, {0x00, 0x10, 0x01, 0x11}, {0x00, 0x10, 0x20, 0x11}, {0x00, 0x10, 0x20, 0x01},
        {0x00, 0x10, 0x20, 0x21}, {0x00, 0x10, 0x11, 0x21}, {0x01, 0x11, 0x10, 0x20},
    };

    struct Cells
    {
        uint8_t x[4], y[4];
        uint8_t w;
    };

    Cells turned(uint8_t type, uint8_t rot)
    {
        Cells c{};
        int8_t xs[4], ys[4], mx = 9, my = 9, wx = 0;
        for (uint8_t i = 0; i < 4; ++i)
        {
            const uint8_t v = CORE_READ_BYTE(&kTetro[type][i]);
            auto x = int8_t(v >> 4);
            auto y = int8_t(v & 15);
            for (uint8_t r = 0; r < rot; ++r)
            {
                const int8_t t = x;
                x = int8_t(-y);
                y = t;
            }
            xs[i] = x;
            ys[i] = y;
            if (x < mx) mx = x;
            if (y < my) my = y;
        }
        for (uint8_t i = 0; i < 4; ++i)
        {
            c.x[i] = uint8_t(xs[i] - mx);
            c.y[i] = uint8_t(ys[i] - my);
            if (c.x[i] > wx) wx = int8_t(c.x[i]);
        }
        c.w = uint8_t(wx + 1);
        return c;
    }

    struct TetrisClock final : core::Effect
    {
        PARAM(colours, "Цвета", core::Select{FSTR("Приглушённые;Тёплые;Ночные"), 0});
        PARAM(speed, "Скорость", 1, 100, 45);
        PARAM(game, "Игра сзади", core::Switch{true});
        PARAM(h12, "12 часов", core::Switch{false});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t i = 0; i < 4; ++i)
            {
                old_[i] = now_[i] = kBlank;
                out_[i] = 0xFFFF;
                in_[i] = 0xFFFF;
            }
            for (uint32_t& r : field_) r = 0;
            clearing_ = 0;
            fade_ = 0;
            sink_ = 0;
            nextPiece();
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            // "Скорость" runs the whole film slower or faster rather than
            // changing any fall in it: a piece in the air does not jump when
            // the slider moves.
            const uint32_t t = uint32_t(dtMs) * core::sliderMap(speed, 110, 900) + rest_;
            rest_ = uint8_t(t);
            const auto filmMs = uint16_t(t >> 8);
            f.clear();
            if (game.on()) play(f, filmMs);
            clock(f, filmMs);
        }

    private:
        CRGB colour(uint8_t i) const
        {
            const uint8_t set = uint8_t(colours) < 3 ? uint8_t(colours) : 0;
            const uint8_t* p = kRgb[set][i % kColours];
            return CRGB(CORE_READ_BYTE(p), CORE_READ_BYTE(p + 1), CORE_READ_BYTE(p + 2));
        }

        CRGB pieceColour(uint8_t i, uint8_t g, uint8_t p, uint8_t lean) const
        {
            const uint8_t set = uint8_t(colours) < 3 ? uint8_t(colours) : 0;
            const uint8_t* w = kWhole[set];
            return blend(colour(uint8_t(p + i * 2 + g)),
                         CRGB(CORE_READ_BYTE(w), CORE_READ_BYTE(w + 1), CORE_READ_BYTE(w + 2)), lean);
        }

        // ---- the clock ----

        void target(const core::Clock& c, uint8_t out[4]) const
        {
            if (!c.valid)
            {
                for (uint8_t i = 0; i < 4; ++i) out[i] = kDash;
                return;
            }
            uint8_t h = c.hour;
            if (h12.on()) h = uint8_t(h % 12 == 0 ? 12 : h % 12);
            out[0] = h12.on() && h < 10 ? kBlank : tens(uint8_t(h / 10));
            out[1] = uint8_t(h % 10);
            out[2] = tens(uint8_t(c.minute / 10));
            out[3] = uint8_t(c.minute % 10);
        }

        // ms from the launch of a piece to its landing in slot i: it starts
        // wholly above the lamp.
        static uint32_t fallMs(uint8_t i)
        {
            const uint32_t rows = uint32_t(MATRIX_HEIGHT - slotTop(i) + kH);
            return rows * 256u * 1000u / kFall + kBrakeMs / 2;
        }

        static uint32_t outMs(uint8_t glyph) { return uint32_t(piecesOf(glyph)) * kLetGoMs + 900; }

        void clock(core::Frame& f, uint16_t dtMs)
        {
            uint8_t want[4];
            target(core::env().clock, want);
            bool busy = false;      // an earlier digit is still sending pieces
            bool leaving = false;   // an earlier digit has only begun to go
            for (uint8_t i = 0; i < 4; ++i)
            {
                const uint32_t built = uint32_t(piecesOf(now_[i])) * kEveryMs + fallMs(i);
                if (want[i] != now_[i])
                {
                    if (in_[i] >= built)
                    {
                        old_[i] = now_[i];
                        now_[i] = want[i];
                        out_[i] = 0;
                        in_[i] = 0;
                    }
                    else if (in_[i] == 0)
                        now_[i] = want[i];   // not begun yet: build the right one
                }
                // Several digits let go one after another, or the lamp would
                // go dark at once.
                if (!leaving)
                {
                    const uint32_t o = uint32_t(out_[i]) + dtMs;
                    out_[i] = uint16_t(o > 0xFFFF ? 0xFFFF : o);
                }
                leaving = out_[i] < kNextGoesMs;
                if (out_[i] >= outMs(old_[i]) && !busy)
                {
                    const uint32_t a = uint32_t(in_[i]) + dtMs;
                    in_[i] = uint16_t(a > 0xFFFF ? 0xFFFF : a);
                }
                if (in_[i] < uint32_t(piecesOf(now_[i])) * kEveryMs) busy = true;
                leave(f, i);
                arrive(f, i, false);
            }
            // What is in place goes on top: pieces pass behind it.
            for (uint8_t i = 0; i < 4; ++i) arrive(f, i, true);
        }

        void arrive(core::Frame& f, uint8_t i, bool placed)
        {
            const uint8_t g = now_[i];
            if (g == kBlank || in_[i] == 0) return;
            const uint32_t flight = fallMs(i);
            const uint8_t n = piecesOf(g);
            const int32_t done = int32_t(in_[i]) - int32_t(n - 1) * kEveryMs - int32_t(flight);
            const uint8_t lean = done <= 0 ? 0
                                           : scale8(kLean, ease8InOutCubic(uint8_t(done >= kLeanMs ? 255 : done * 255 / kLeanMs)));
            for (uint8_t p = 1; p <= n; ++p)
            {
                const int32_t t = int32_t(in_[i]) - int32_t(p - 1) * kEveryMs;
                if (t <= 0) break;
                const Q8 up = heightOf(int32_t(flight) - t, kFall);
                if ((up == 0) == placed) piece(f, i, g, p, up, lean);
            }
        }

        // The old digit lets go from the bottom, piece by piece.
        void leave(core::Frame& f, uint8_t i)
        {
            const uint8_t g = old_[i];
            if (g == kBlank || out_[i] >= outMs(g)) return;
            for (uint8_t p = 1; p <= piecesOf(g); ++p)
            {
                int32_t t = int32_t(out_[i]) - int32_t(p - 1) * kLetGoMs;
                if (t < 0) t = 0;
                piece(f, i, g, p, -Q8(t * t / 220), kLean);
            }
        }

        // Passing the other pair of digits a piece is dimmed, so that the
        // time stays readable while the rest is built.
        uint8_t depth(uint8_t i, int32_t y) const
        {
            if (i < 2) return y > 7 ? 255 : 70;
            return y < 8 ? 255 : 70;
        }

        void piece(core::Frame& f, uint8_t i, uint8_t g, uint8_t p, Q8 up, uint8_t lean)
        {
            const CRGB c = pieceColour(i, g, p, lean);
            for (uint8_t x = 0; x < kW; ++x)
            {
                const uint8_t even = CORE_READ_BYTE(&kEven[slotX(i) - 4 + x]);
                for (uint8_t r = 0; r < kH; ++r)
                {
                    if (pieceAt(g, x, r) != p) continue;
                    const Q8 y = core::q8(slotTop(i) - r) + up;
                    const int32_t yi = core::q8Floor(y);
                    const uint8_t fr = core::q8Frac(y);
                    const auto mode = up == 0 ? core::Blend::Over : core::Blend::Add;
                    core::plot(f, slotX(i) + x, yi, CRGB(c).nscale8(scale8(even, depth(i, yi))), mode, uint16_t(256 - fr));
                    if (fr != 0) core::plot(f, slotX(i) + x, yi + 1, CRGB(c).nscale8(scale8(even, depth(i, yi + 1))), mode, fr);
                }
            }
        }

        // ---- the game ----

        uint8_t cell(uint8_t x, uint8_t y) const { return uint8_t(field_[y] >> (3 * x) & 7); }

        // The row the piece comes to rest on when dropped in this column.
        uint8_t restingRow(const Cells& c, uint8_t at) const
        {
            uint8_t y = 0;
            for (uint8_t i = 0; i < 4; ++i)
                for (uint8_t r = 0; r < kFieldH; ++r)
                    if (cell(uint8_t(at + c.x[i]), r) != 0 && r + 1 > y + c.y[i]) y = uint8_t(r + 1 - c.y[i]);
            return y;
        }

        // Picks the next piece and the place it fits best: low, and over as
        // few holes as possible.
        void nextPiece()
        {
            type_ = random8(7);
            int16_t best = 32767;
            for (uint8_t rot = 0; rot < 4; ++rot)
            {
                const Cells c = turned(type_, rot);
                for (uint8_t at = 0; at + c.w <= kFieldW; ++at)
                {
                    const uint8_t y = restingRow(c, at);
                    auto score = int16_t(random8(3));
                    for (uint8_t i = 0; i < 4; ++i)
                    {
                        score = int16_t(score + (y + c.y[i]) * 4);
                        for (int8_t b = int8_t(y + c.y[i] - 1); b >= 0; --b)
                        {
                            bool own = false;
                            for (uint8_t k = 0; k < 4; ++k) own |= c.x[k] == c.x[i] && y + c.y[k] == b;
                            if (own || cell(uint8_t(at + c.x[i]), uint8_t(b)) != 0) break;
                            score = int16_t(score + 14);
                        }
                    }
                    if (score >= best) continue;
                    best = score;
                    rot_ = rot;
                    at_ = at;
                    floor_ = y;
                }
            }
            dropMs_ = 0;
        }

        void land()
        {
            const Cells c = turned(type_, rot_);
            uint8_t top = 0;
            for (uint8_t i = 0; i < 4; ++i)
            {
                const auto y = uint8_t(floor_ + c.y[i]);
                if (y >= kFieldH) continue;
                field_[y] |= uint32_t(1 + type_ % kColours) << (3 * (at_ + c.x[i]));
                if (y > top) top = y;
            }
            clearing_ = 0;
            for (uint8_t y = 0; y < kFieldH; ++y)
            {
                bool full = true;
                for (uint8_t x = 0; x < kFieldW; ++x) full &= cell(x, y) != 0;
                if (full) clearing_ |= uint16_t(1u << y);
            }
            // Piled up: the whole stack melts and a new game begins.
            if (clearing_ == 0 && top >= kFull) clearing_ = 0xFFFF;
            fade_ = 0;
        }

        void collapse()
        {
            uint8_t to = 0;
            for (uint8_t y = 0; y < kFieldH; ++y)
            {
                if (clearing_ >> y & 1) continue;
                field_[to] = field_[y];
                sunk_[to] = uint8_t(y - to);
                ++to;
            }
            for (; to < kFieldH; ++to)
            {
                field_[to] = 0;
                sunk_[to] = 0;
            }
            clearing_ = 0;
            sink_ = kSinkMs;
        }

        void play(core::Frame& f, uint16_t dtMs)
        {
            constexpr uint16_t kGameFall = 420;   // Q8 px a second
            const uint32_t flight = uint32_t(kFieldH - floor_) * 256u * 1000u / kGameFall + kBrakeMs / 2;
            Q8 up = 0;
            if (clearing_ != 0)
            {
                fade_ = uint16_t(fade_ + dtMs);
                if (fade_ >= kFadeMs) collapse();
                if (clearing_ == 0) nextPiece();
            }
            else if (sink_ != 0)
                sink_ = sink_ > dtMs ? uint16_t(sink_ - dtMs) : 0;
            else
            {
                dropMs_ += dtMs;
                up = heightOf(int32_t(flight) - int32_t(dropMs_), kGameFall);
                if (dropMs_ >= flight)
                {
                    land();
                    if (clearing_ == 0)
                    {
                        nextPiece();
                        up = core::q8(kFieldH);
                    }
                }
            }

            const uint8_t left = clearing_ == 0 ? 255 : ease8InOutCubic(uint8_t(255 - uint32_t(fade_) * 255 / kFadeMs));
            const uint8_t slide = ease8InOutCubic(uint8_t(uint32_t(sink_) * 255 / kSinkMs));
            for (uint8_t y = 0; y < kFieldH; ++y)
            {
                if (field_[y] == 0) continue;
                const uint8_t v = clearing_ >> y & 1 ? scale8(kGameLevel, left) : kGameLevel;
                const Q8 lift = sink_ == 0 ? 0 : Q8(sunk_[y]) * slide;
                for (uint8_t x = 0; x < kFieldW; ++x)
                    if (const uint8_t k = cell(x, y)) block(f, x, core::q8(y) + lift, k, v);
            }
            if (clearing_ != 0 || sink_ != 0) return;
            const Cells c = turned(type_, rot_);
            for (uint8_t i = 0; i < 4; ++i)
                block(f, uint8_t(at_ + c.x[i]), core::q8(floor_ + c.y[i]) + up, uint8_t(1 + type_ % kColours), kGameLevel);
        }

        void block(core::Frame& f, uint8_t x, Q8 y, uint8_t k, uint8_t v)
        {
            const CRGB c = colour(uint8_t(k - 1)).nscale8(v);
            const int32_t yi = core::q8Floor(y);
            const uint8_t fr = core::q8Frac(y);
            core::plot(f, core::wrapX(kFieldX + x), yi, c, core::Blend::Add, uint16_t(256 - fr));
            if (fr != 0) core::plot(f, core::wrapX(kFieldX + x), yi + 1, c, core::Blend::Add, fr);
        }

        static constexpr uint16_t kFall = 1300;      // Q8 px a second
        static constexpr uint16_t kEveryMs = 1100;   // between pieces
        static constexpr uint16_t kLetGoMs = 260;
        static constexpr uint16_t kNextGoesMs = 700;
        static constexpr uint8_t kGameLevel = 110;

        uint32_t field_[kFieldH] = {};   // three bits a cell: 0 empty, 1.. a colour
        uint32_t dropMs_ = 0;
        uint16_t out_[4] = {};           // ms since the old digit began to go
        uint16_t in_[4] = {};            // ms since the new one began to come
        uint16_t clearing_ = 0;          // rows on their way out, a bit each
        uint16_t fade_ = 0;
        uint16_t sink_ = 0;
        uint8_t sunk_[kFieldH] = {};     // rows a line has still to come down
        uint8_t old_[4] = {};
        uint8_t now_[4] = {};
        uint8_t rest_ = 0;               // film time below a millisecond
        uint8_t type_ = 0;
        uint8_t rot_ = 0;
        uint8_t at_ = 0;
        uint8_t floor_ = 0;
    };
}

REGISTER_EFFECT(TetrisClock, "Тетрис-часы", Text)
