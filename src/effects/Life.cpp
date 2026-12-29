// Conway's Game of Life and three relatives on a 16x16 torus. Newborn cells
// flash white and settle into colour, dying ones fade out. In "Племена" each
// cell takes the colour of most of its parents, so colour tribes grow and
// fight over borders; when one tribe has taken over, two rival ones land.
// When the world settles into still lifes and blinkers, a meteor of fresh
// cells lands somewhere and stirs it up again - the picture never freezes
// and is never cut.
// Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Fixed.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    constexpr uint8_t kN = 16;
    static_assert(MATRIX_WIDTH == kN && MATRIX_HEIGHT == kN, "Life keeps a row in a uint16_t");

    // Birth and survival as bit masks over the neighbour count 0..8.
    struct Rule
    {
        uint16_t born;
        uint16_t survive;
    };
    constexpr uint16_t bits(uint8_t a, uint8_t b = 9, uint8_t c = 9, uint8_t d = 9, uint8_t e = 9)
    {
        return uint16_t((1u << a | 1u << b | 1u << c | 1u << d | 1u << e) & 0x1FF);
    }
    // A switch, not a table: a runtime-indexed constexpr array would sit in
    // DRAM.
    Rule ruleOf(uint8_t i)
    {
        switch (i)
        {
        case 1: return {bits(3, 6), bits(2, 3)}; // HighLife, B36/S23: replicators
        case 2: return {bits(3, 6, 7, 8), bits(3, 4, 6, 7, 8)}; // Day & Night, B3678/S34678: blobs
        default: return {bits(3), bits(2, 3)}; // Conway, B3/S23; Tribes is Conway with inherited colour
        }
    }
    constexpr uint8_t kDayNight = 2;
    constexpr uint8_t kTribes = 3;
    // A tribe holding this share of the living (of 256) for this many
    // generations has won; rivals land.
    constexpr uint8_t kWonShare = 166;
    constexpr uint8_t kWonGenerations = 20;

    struct Life final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 45);
        PARAM(rule, "Правила", core::Select{FSTR("Конвей;HighLife;День и ночь;Племена"), 3});
        PARAM(density, "Плотность", 1, 100, 35);
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (auto& r : rows_) r = 0;
            ruleSeen_ = uint8_t(rule);
            seed(0, 0, kN, kN, true);
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (int16_t(speed) != speedSeen_)
            {
                speedSeen_ = speed;
                // 1 .. 12 generations a second: faster than that a blinker is
                // a strobe light, and the eye loses the patterns anyway.
                stepMs_ = core::sliderMap(speedSeen_, 1000, 85);
            }
            if (uint8_t(rule) != ruleSeen_)
            {
                // Ages and hues mean different things per rule: recolour the
                // living cells rather than wiping the board.
                ruleSeen_ = uint8_t(rule);
                for (uint16_t i = 0; i < 256; ++i) cell_[i] = tribes() ? tribeHue(uint8_t(i % kN), uint8_t(i / kN)) : 8;
            }

            acc_ = uint16_t(acc_ + (dtMs > 1000 ? 1000 : dtMs));
            if (acc_ >= stepMs_)
            {
                // One generation per frame at most: a stall is lost time, not
                // a burst of generations that would read as a cut.
                acc_ = uint16_t(acc_ >= 2 * stepMs_ ? 0 : acc_ - stepMs_);
                generation();
            }
            draw(f, dtMs);
        }

        // Drops fresh cells into the world. The future "Засеять" button calls
        // this; until then stagnation does.
        void meteor()
        {
            const uint8_t s = uint8_t(5 + random8(3));
            // One at a time: the order of draws within a call is the compiler's
            // choice, and the store's preview is built by another compiler.
            const uint8_t y = random8(kN);
            const uint8_t x = random8(kN);
            seed(x, y, s, s, false);
            won_ = 0;
        }

    private:
        [[nodiscard]] bool tribes() const { return ruleSeen_ == kTribes; }

        // The starting tribes hold vertical bands, so they meet head-on.
        uint8_t tribeHue(uint8_t x, uint8_t y) const
        {
            (void)y;
            return uint8_t(tribeBase_ + (x * 3 / kN) * (256 / 3));
        }

        [[nodiscard]] bool alive(uint8_t x, uint8_t y) const { return (rows_[y & 15] >> (x & 15)) & 1; }

        // Random soup at the given density in a w x h box (wrapping), on top
        // of whatever lives there.
        void seed(uint8_t x0, uint8_t y0, uint8_t w, uint8_t h, bool whole)
        {
            uint8_t chance = uint8_t(25 + (int32_t(density) - 1) * 130 / 99); // 10 .. 60 %
            // Day & Night needs about half the board alive to start, or it
            // collapses into a few blobs.
            if (whole && ruleSeen_ == kDayNight && chance < 128) chance = 128;
            // A meteor in Tribes is two rival tribes, a third of the wheel
            // either side of the one that rules the board, landing as the
            // two halves of the splash: they fight each other as well as
            // the old tribe, so no single newcomer takes over next.
            const uint8_t dom = dominant_;
            const bool across = random8() & 1;
            if (whole) tribeBase_ = random8();
            for (uint8_t dy = 0; dy < h; ++dy)
                for (uint8_t dx = 0; dx < w; ++dx)
                {
                    const uint8_t x = uint8_t((x0 + dx) & 15);
                    const uint8_t y = uint8_t((y0 + dy) & 15);
                    // A round splash, not a square one.
                    if (!whole)
                    {
                        const int8_t cx = int8_t(2 * dx - (w - 1));
                        const int8_t cy = int8_t(2 * dy - (h - 1));
                        if (cx * cx + cy * cy > w * w) continue;
                    }
                    if (random8() >= (whole ? chance : uint8_t(chance + 40))) continue;
                    rows_[y] = uint16_t(rows_[y] | (1u << x));
                    const uint16_t i = uint16_t(y * kN + x);
                    uint8_t c = 1;
                    if (tribes()) c = whole ? tribeHue(x, y) : uint8_t(dom + ((across ? 2 * dx < w : 2 * dy < h) ? 85 : 171) + random8(9) - 4);
                    cell_[i] = c;
                }
        }

        void generation()
        {
            const Rule r = ruleOf(ruleSeen_);
            uint16_t next[kN];
            uint16_t changed = 0;
            uint16_t population = 0;
            for (uint8_t y = 0; y < kN; ++y)
            {
                next[y] = 0;
                const uint16_t up = rows_[(y + 1) & 15];
                const uint16_t mid = rows_[y];
                const uint16_t dn = rows_[(y + 15) & 15];
                for (uint8_t x = 0; x < kN; ++x)
                {
                    const uint8_t l = uint8_t((x + 15) & 15);
                    const uint8_t rr = uint8_t((x + 1) & 15);
                    const uint8_t n = uint8_t(((up >> l) & 1) + ((up >> x) & 1) + ((up >> rr) & 1) + ((mid >> l) & 1) +
                                              ((mid >> rr) & 1) + ((dn >> l) & 1) + ((dn >> x) & 1) + ((dn >> rr) & 1));
                    const bool was = (mid >> x) & 1;
                    const bool now = was ? (r.survive >> n) & 1 : (r.born >> n) & 1;
                    if (!now) continue;
                    next[y] = uint16_t(next[y] | (1u << x));
                    ++population;
                    uint8_t& c = cell_[y * kN + x];
                    if (was)
                    {
                        if (!tribes() && c < 255) ++c; // age
                        continue;
                    }
                    c = tribes() ? inherit(x, y) : 1;
                }
            }
            for (uint8_t y = 0; y < kN; ++y)
            {
                changed = uint16_t(changed + __builtin_popcount(uint16_t(rows_[y] ^ next[y])));
                rows_[y] = next[y];
            }
            if (tribes()) census(population);
            watch(changed, population);
        }

        // Which tribe rules the board, and for how long: the living hues in
        // sixteen sectors of the wheel, and the busiest window of three, so
        // a tribe on a sector border still counts as one.
        void census(uint16_t population)
        {
            uint16_t sector[16] = {};
            for (uint8_t y = 0; y < kN; ++y)
                for (uint8_t x = 0; x < kN; ++x)
                    if (alive(x, y)) ++sector[cell_[y * kN + x] >> 4];
            uint16_t most = 0;
            uint8_t best = 0;
            for (uint8_t i = 0; i < 16; ++i)
            {
                const uint16_t w = uint16_t(sector[i] + sector[(i + 1) & 15] + sector[(i + 2) & 15]);
                if (w > most)
                {
                    most = w;
                    best = i;
                }
            }
            dominant_ = uint8_t((best + 1) << 4) + 8;
            const bool won = population > 0 && uint32_t(most) * 256 >= uint32_t(population) * kWonShare;
            won_ = won ? uint8_t(won_ < 255 ? won_ + 1 : 255) : 0;
        }

        // A newborn's hue: that of the majority of its parents (B3 always
        // has three), plus a small mutation. Averaging would blend tribes
        // into each other and, generation by generation, into one colour;
        // a majority keeps them crisp and lets the border between them move.
        uint8_t inherit(uint8_t x, uint8_t y) const
        {
            // Three are used. Zeroing three bytes GCC copies them from a
            // constant, zeroing four is one store.
            uint8_t h[4] = {};
            uint8_t n = 0;
            for (int8_t dy = -1; dy <= 1 && n < 3; ++dy)
                for (int8_t dx = -1; dx <= 1 && n < 3; ++dx)
                {
                    if (dx == 0 && dy == 0) continue;
                    const auto nx = uint8_t((x + dx) & 15);
                    const auto ny = uint8_t((y + dy) & 15);
                    if (alive(nx, ny)) h[n++] = cell_[ny * kN + nx];
                }
            const auto near = [](uint8_t a, uint8_t b) { return uint8_t(a - b + 24) <= 48; };
            uint8_t pick = h[random8(n == 0 ? 1 : n)];
            if (n == 3)
            {
                if (near(h[0], h[1]) || near(h[0], h[2])) pick = h[0];
                else if (near(h[1], h[2])) pick = h[1];
            }
            return uint8_t(pick + random8(9) - 4);
        }

        // Stagnation: the board repeats a recent state (still lifes,
        // blinkers - periods up to 4), or almost nothing changes for a while
        // (a lone glider), or almost nobody is left. Then a meteor.
        void watch(uint16_t changed, uint16_t population)
        {
            uint16_t h = 0x9E37;
            for (uint8_t y = 0; y < kN; ++y) h = uint16_t((h ^ rows_[y]) * 0x2F1u + y);
            bool repeat = false;
            for (uint8_t i = 0; i < 4; ++i) repeat = repeat || hist_[i] == h;
            for (uint8_t i = 3; i > 0; --i) hist_[i] = hist_[i - 1];
            hist_[0] = h;

            if (repeat || changed <= 8) ++boring_;
            else if (boring_ > 0) --boring_;
            // A repeating board waits a few generations so the eye sees it
            // settle; a nearly empty one gets help sooner.
            if (population < 12 || boring_ > (repeat ? 12 : 25) || won_ > kWonGenerations)
            {
                meteor();
                if (population < 20) meteor();
                boring_ = 0;
            }
        }

        void draw(core::Frame& f, uint16_t dtMs)
        {
            const core::PaletteRef p = core::palette(uint8_t(palette));
            const uint8_t drift = uint8_t(drift_.advance(dtMs, 15) >> 8);
            const uint8_t birth = core::dtFade(dtMs, 40);
            const uint8_t death = core::dtFade(dtMs, 14);
            for (uint8_t y = 0; y < kN; ++y)
                for (uint8_t x = 0; x < kN; ++x)
                {
                    CRGB& px = f.at(x, y);
                    if (!alive(x, y))
                    {
                        // The dead fade slowly: a ghost of where life was.
                        px.nscale8(uint8_t(255 - death));
                        continue;
                    }
                    const uint8_t c = cell_[y * kN + x];
                    CRGB target;
                    if (tribes()) target = p(c);
                    else
                    {
                        // Colour by age; a newborn flashes pale for one
                        // generation (pure white would whiten the whole
                        // board - in busy Life most cells are young).
                        target = p(uint8_t(drift + (c > 24 ? 24 : c) * 7));
                        if (c <= 1) target = blend(target, CRGB::White, 100);
                    }
                    nblend(px, target, birth);
                }
        }

        uint16_t rows_[kN] = {};
        uint8_t cell_[kN * kN] = {}; // age, or hue in Tribes
        uint16_t hist_[4] = {};
        core::Phase drift_;
        uint16_t acc_ = 0;
        uint16_t stepMs_ = 200;
        int16_t speedSeen_ = -1;
        uint8_t ruleSeen_ = 3;
        uint8_t boring_ = 0;
        uint8_t tribeBase_ = 0;
        uint8_t dominant_ = 0;
        uint8_t won_ = 0;
    };
}

// store: Клетки игры «Жизнь» рождаются, спорят за место и гаснут, а когда всё замирает, прилетает метеор и снова их будит.
REGISTER_EFFECT(Life, "Жизнь", Simulation)
