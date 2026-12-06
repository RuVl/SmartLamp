// Conway's Game of Life and three relatives on a 16x16 torus. Newborn cells
// flash white and settle into colour, dying ones fade out. In "Племена" each
// cell inherits the average colour of its parents, so colour tribes grow,
// collide and blend. When the world settles into still lifes and blinkers, a
// meteor of fresh cells lands somewhere and stirs it up again - the picture
// never freezes and is never cut.
// Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Fixed.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"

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
    constexpr Rule kRules[] = {
        {bits(3), bits(2, 3)}, // Conway, B3/S23
        {bits(3, 6), bits(2, 3)}, // HighLife, B36/S23: replicators
        {bits(3, 6, 7, 8), bits(3, 4, 6, 7, 8)}, // Day & Night, B3678/S34678: blobs
        {bits(3), bits(2, 3)}, // Tribes: Conway with inherited colour
    };
    constexpr uint8_t kTribes = 3;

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
            seed(random8(kN), random8(kN), s, s, false);
        }

    private:
        [[nodiscard]] bool tribes() const { return ruleSeen_ == 3; }

        // The starting tribes hold vertical bands, so they meet head-on.
        uint8_t tribeHue(uint8_t x, uint8_t y) const
        {
            (void)y;
            return uint8_t(tribeBase_ + (x * kTribes / kN) * (256 / kTribes));
        }

        [[nodiscard]] bool alive(uint8_t x, uint8_t y) const { return (rows_[y & 15] >> (x & 15)) & 1; }

        // Random soup at the given density in a w x h box (wrapping), on top
        // of whatever lives there.
        void seed(uint8_t x0, uint8_t y0, uint8_t w, uint8_t h, bool whole)
        {
            const uint8_t chance = uint8_t(25 + (int32_t(density) - 1) * 130 / 99); // 10 .. 60 %
            // A meteor's tribe is roughly opposite to whoever lives at a
            // random spot: over time the board drifts to one colour, and a
            // look-alike newcomer would not stir it.
            const uint8_t hue = uint8_t(cell_[random8()] + 96 + random8(64));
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
                    // A meteor is a new tribe of its own colour.
                    cell_[i] = tribes() ? (whole ? tribeHue(x, y) : hue) : 1;
                }
        }

        void generation()
        {
            const Rule r = kRules[ruleSeen_ < 4 ? ruleSeen_ : 0];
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
            watch(changed, population);
        }

        // A newborn's hue: the circular mean of its living neighbours', so
        // red and blue parents make magenta, not green. A small mutation
        // keeps a tribe from becoming one flat colour.
        uint8_t inherit(uint8_t x, uint8_t y) const
        {
            int16_t sx = 0;
            int16_t sy = 0;
            for (int8_t dy = -1; dy <= 1; ++dy)
                for (int8_t dx = -1; dx <= 1; ++dx)
                {
                    if (dx == 0 && dy == 0) continue;
                    const auto nx = uint8_t((x + dx) & 15);
                    const auto ny = uint8_t((y + dy) & 15);
                    if (!alive(nx, ny)) continue;
                    const uint8_t h = cell_[ny * kN + nx];
                    sx = int16_t(sx + int16_t(cos8(h)) - 128);
                    sy = int16_t(sy + int16_t(sin8(h)) - 128);
                }
            if (sx == 0 && sy == 0) return random8();
            return uint8_t(core::angle8(sx, sy) + random8(5) - 2);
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
            if (population < 12 || boring_ > (repeat ? 12 : 25))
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
                        nblend(px, CRGB::Black, death);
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
                        if (c <= 1) target = blend(target, CRGB::White, 150);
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
    };
}

REGISTER_EFFECT(Life, "Жизнь", Simulation)
