// A lattice of coupled oscillators: every pixel is a clock that ticks round
// the colour wheel and pulls its neighbours towards its own phase. From
// random noise they self-organise into rotating spirals around "defects" -
// points the phase winds around - like the Belousov-Zhabotinsky reaction in
// a dish. Pairs of defects drift, meet and annihilate; when the dish has
// largely synchronised, a fresh pair of defects is planted and new spirals
// are born.
//
// This is a Kuramoto lattice rather than the discrete cyclic automaton the
// idea came from: on 16x16 the discrete one is either frozen or pixel noise,
// while a continuous phase gives smooth spirals at this size.
// Idea: SottNick's "Осциллятор", BZ cellular automata. Own implementation.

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
    static_assert(MATRIX_WIDTH == kN && MATRIX_HEIGHT == kN, "Oscillator assumes a 16x16 matrix");

    // A dish this synchronised for this long gets a new vortex pair; and one
    // anyway now and then, so a long-lived pattern does not run for ever.
    // 150 of 256 already catches one big uniform domain with a small pair
    // of spirals left in a corner.
    constexpr uint16_t kSyncOrder = 150; // of 256
    constexpr uint16_t kSyncMs = 3000;
    // A dish without a single defect is a plane wave or plain sync: either
    // way the whole lamp changes colour as one. The order parameter misses
    // a plane wave wrapped round the torus, so defects are counted too.
    constexpr uint16_t kQuietMs = 1500;
    constexpr uint16_t kLifetimeMs = 45000;

    // Diffusion of phase per step: 0.13 of a neighbour's difference (the
    // coupling sum is ~pi x the Laplacian, so 0.13 x 32768 / pi). Above 0.25
    // explicit Euler overshoots.
    constexpr int32_t kCouple = 1356;

    // «Спирали»: the dimmest point of an arm, of 255.
    constexpr uint8_t kArmFloor = 56;

    // A turn of the colour wheel per this many simulation steps.
    constexpr int32_t kStepsPerTurn = 48;

    struct Oscillator final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(twist, "Закрутка", 1, 100, 72);
        PARAM(mode, "Режим", core::Select{FSTR("Спирали;Волны"), 0});
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            shuffle();
        }

        // A fresh random dish. The future "Перемешать" button calls this.
        void shuffle()
        {
            for (auto& p : phase_) p = random16();
            sync_ = 0;
            quiet_ = 0;
            life_ = 0;
        }

        // Plant a pair of opposite defects 4 px apart: the phase winds once
        // round one and back round the other, which is guaranteed to emit
        // spirals (random noise mostly just re-synchronises). Far from the
        // pair the two windings cancel, so the field is set on a disc and
        // grows into whatever is around instead of replacing the picture.
        void drop()
        {
            const uint8_t cx = random8(kN);
            const uint8_t cy = random8(kN);
            const bool across = random8() & 1;
            const int8_t ox = across ? 2 : 0;
            const int8_t oy = across ? 0 : 2;
            const uint16_t base = phase_[cy * kN + cx];
            for (int8_t dy = -5; dy <= 5; ++dy)
                for (int8_t dx = -5; dx <= 5; ++dx)
                {
                    if (dx * dx + dy * dy > 25) continue;
                    // Half-pixel offset: no lattice point sits on a defect.
                    const int32_t x2 = 2 * dx + 1;
                    const int32_t y2 = 2 * dy + 1;
                    const auto wind = uint16_t(core::angle16(x2 - 2 * ox, y2 - 2 * oy) - core::angle16(x2 + 2 * ox, y2 + 2 * oy));
                    phase_[((cy + dy) & 15) * kN + ((cx + dx) & 15)] = uint16_t(base + wind);
                }
            sync_ = 0;
            quiet_ = 0;
            life_ = 0;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (int16_t(speed) != speedSeen_)
            {
                speedSeen_ = speed;
                // Simulation steps a second: 3 .. 40, so a spiral turns
                // once in 16 s at the slowest and almost once a second at full.
                rate_ = uint16_t(core::sliderMapF(speedSeen_, 3.0f, 40.0f) * 256.0f / 1000.0f * 256.0f); // Q16 steps per ms
            }
            // Phase lag of the coupling, 0.1 .. 1 rad: none gives still
            // pinwheels that pair off and vanish; a lag makes every defect
            // emit spiral waves, and the waves keep the defects apart.
            const auto lag = uint16_t(1000 + (int32_t(twist) - 1) * 9000 / 99);

            // Advance in sub-steps of at most one simulation step, so a
            // stalled frame does not blow the integration up.
            // The remainder below a Q8 step is kept, so slow speeds do not
            // round down.
            // «Волны» runs at 5/8 of the speed: a crest then passes any pixel
            // at most ~0.7 times a second, well under the 3 Hz flash limit.
            const uint32_t rate = int(mode) == 1 ? uint32_t(rate_) * 5 / 8 : rate_;
            const uint32_t q16 = uint32_t(dtMs > 200 ? 200 : dtMs) * rate + carry_; // Q16 steps
            carry_ = uint8_t(q16);
            uint32_t todo = q16 >> 8; // Q8 steps
            while (todo > 0)
            {
                const auto s = uint16_t(todo > 256 ? 256 : todo);
                step(s, lag);
                todo -= s;
            }

            const uint16_t order = measure();
            sync_ = order > kSyncOrder ? uint16_t(sync_ + dtMs) : 0;
            // Counting defects walks the whole dish; four times a second is
            // plenty against a 1.5 s threshold.
            probeMs_ = uint16_t(probeMs_ + dtMs);
            if (probeMs_ >= 250)
            {
                quiet_ = defects() == 0 ? uint16_t(quiet_ + probeMs_) : 0;
                probeMs_ = 0;
            }
            life_ = uint16_t(life_ + (dtMs > 1000 ? 1000 : dtMs));
            if (sync_ > kSyncMs || quiet_ > kQuietMs || life_ > kLifetimeMs) drop();
            draw(f, dtMs);
        }

    private:
        // A small fixed spread of natural frequencies (+-6 %), from a hash of
        // the pixel: defects then drift instead of sitting still.
        static int32_t detune(uint8_t i)
        {
            const auto h = uint8_t((i * 151u + 37u) ^ (i >> 3) * 97u);
            return int32_t(h) - 128;
        }

        // One explicit Euler step of `s`/256 of a simulation step: each phase
        // moves at its natural frequency plus the sum of sin(neighbour - self
        // + lag) over its four neighbours (Sakaguchi-Kuramoto). Rows needed
        // in their old form are copied: the one above (already overwritten)
        // and the first (wrap).
        void step(uint16_t s, uint16_t lag)
        {
            constexpr int32_t kOmega = 65536 / kStepsPerTurn;
            uint16_t above[kN];
            uint16_t here[kN];
            uint16_t first[kN];
            for (uint8_t x = 0; x < kN; ++x)
            {
                first[x] = phase_[x];
                above[x] = phase_[(kN - 1) * kN + x];
            }
            for (uint8_t y = 0; y < kN; ++y)
            {
                const uint16_t* below = y + 1 < kN ? &phase_[(y + 1) * kN] : first;
                for (uint8_t x = 0; x < kN; ++x) here[x] = phase_[y * kN + x];
                for (uint8_t x = 0; x < kN; ++x)
                {
                    const uint16_t p = here[x];
                    const int32_t pull = int32_t(core::isin16(uint16_t(above[x] - p + lag))) + core::isin16(uint16_t(below[x] - p + lag)) +
                                         core::isin16(uint16_t(here[(x + 15) & 15] - p + lag)) + core::isin16(uint16_t(here[(x + 1) & 15] - p + lag));
                    const auto i = uint8_t(y * kN + x);
                    const int32_t d = kOmega + ((kOmega * detune(i)) >> 11) + ((pull * kCouple) >> 15);
                    phase_[i] = uint16_t(p + ((d * s) >> 8));
                }
                for (uint8_t x = 0; x < kN; ++x) above[x] = here[x];
            }
        }

        // Phase defects: lattice squares the phase winds round. Spirals turn
        // round these and nothing else; a dish without one is synchronised
        // or a plane wave, however the order parameter reads.
        uint16_t defects() const
        {
            uint16_t n = 0;
            for (uint8_t y = 0; y < kN; ++y)
                for (uint8_t x = 0; x < kN; ++x)
                {
                    const uint8_t x1 = (x + 1) & 15;
                    const uint8_t y1 = (y + 1) & 15;
                    const uint16_t a = phase_[y * kN + x];
                    const uint16_t b = phase_[y * kN + x1];
                    const uint16_t c = phase_[y1 * kN + x1];
                    const uint16_t d = phase_[y1 * kN + x];
                    const int32_t w = int32_t(int16_t(b - a)) + int16_t(c - b) + int16_t(d - c) + int16_t(a - d);
                    if (w != 0) ++n;
                }
            return n;
        }

        // How synchronised the dish is, 0..256: the length of the mean of all
        // phases as unit vectors.
        uint16_t measure() const
        {
            int32_t sx = 0;
            int32_t sy = 0;
            for (const uint16_t p : phase_)
            {
                sx += core::icos16(p) >> 8;
                sy += core::isin16(p) >> 8;
            }
            return uint16_t(core::hypot32(sx, sy) >> 7); // at most 128 x 256, -> 0..256
        }

        void draw(core::Frame& f, uint16_t dtMs)
        {
            const core::PaletteRef p = core::palette(uint8_t(palette));
            const uint8_t hue = uint8_t(hue_.advance(dtMs, 15) >> 8);
            const bool waves = int(mode) == 1;
            const uint8_t ease = core::dtFade(dtMs, 90);
            for (uint8_t y = 0; y < kN; ++y)
                for (uint8_t x = 0; x < kN; ++x)
                {
                    const auto ph = uint8_t(phase_[y * kN + x] >> 8);
                    CRGB c;
                    if (!waves)
                    {
                        // Arms, not a wash: brightness follows the phase too,
                        // so each turn of a spiral is one bright arm over a
                        // dim one. A full-value palette everywhere was 0.77
                        // of white on average, the brightest decorative
                        // effect in the lamp.
                        const uint8_t b = core::icos8(ph);
                        c = p(uint8_t(ph + hue), uint8_t(kArmFloor + scale8(scale8(b, b), 255 - kArmFloor)));
                    }
                    else
                    {
                        // Only a narrow band of the cycle glows: thin bright
                        // wave fronts turning on a dark medium, the classic
                        // look of the reaction.
                        uint8_t b = core::icos8(ph);
                        b = scale8(b, b);
                        b = scale8(b, b);
                        b = scale8(b, b);
                        // A crest glows only where the phase changes from
                        // pixel to pixel, i.e. where there is a wave front.
                        // A synchronised patch would otherwise light up all
                        // at once, once a turn: a whole-panel flash.
                        b = scale8(b, front(x, y));
                        c = p(uint8_t(hue + (ph >> 2)), qadd8(b, 12));
                        // The very crest burns pale.
                        if (b > 200) c = blend(c, CRGB::White, uint8_t((b - 200) * 2));
                    }
                    nblend(f.at(x, y), c, ease);
                }
        }

        // 0..255: how steep the phase is here. A spiral arm 8 px wide is
        // ~8000 per pixel across both axes and counts as fully steep; a
        // nearly flat patch, whose crest would sweep it in a blink, stays dark.
        uint8_t front(uint8_t x, uint8_t y) const
        {
            const uint16_t p = phase_[y * kN + x];
            const auto gx = int16_t(phase_[y * kN + ((x + 1) & 15)] - p);
            const auto gy = int16_t(phase_[((y + 1) & 15) * kN + x] - p);
            const uint32_t g = uint32_t(gx < 0 ? -gx : gx) + uint32_t(gy < 0 ? -gy : gy);
            if (g <= 2560) return 0;
            const uint32_t v = (g - 2560) >> 4;
            return v > 255 ? 255 : uint8_t(v);
        }

        uint16_t phase_[kN * kN] = {};
        core::Phase hue_;
        uint16_t rate_ = 0;
        uint16_t sync_ = 0;
        uint16_t quiet_ = 0;
        uint16_t probeMs_ = 0;
        uint16_t life_ = 0;
        int16_t speedSeen_ = -1;
        uint8_t carry_ = 0;
    };
}

REGISTER_EFFECT(Oscillator, "Спиральные волны", Simulation)
