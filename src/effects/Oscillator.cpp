// A lattice of coupled oscillators: every pixel is a clock that ticks round
// the colour wheel and pulls its neighbours towards its own phase. From
// random noise they self-organise into rotating spirals around "defects" -
// points the phase winds around - like the Belousov-Zhabotinsky reaction in
// a dish. Pairs of defects drift, meet and annihilate; when the dish has all
// but synchronised, a drop of fresh noise lands and new spirals are born.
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

namespace
{
    constexpr uint8_t kN = 16;
    static_assert(MATRIX_WIDTH == kN && MATRIX_HEIGHT == kN, "Oscillator assumes a 16x16 matrix");

    // A dish this synchronised for this long gets a drop; and one anyway now
    // and then, so a long-lived pattern does not run for ever.
    constexpr uint16_t kSyncOrder = 220; // of 256
    constexpr uint16_t kSyncMs = 2500;
    constexpr uint16_t kLifetimeMs = 45000;

    // Diffusion of phase per step: 0.13 of a neighbour's difference (the
    // coupling sum is ~pi x the Laplacian, so 0.13 x 32768 / pi). Above 0.25
    // explicit Euler overshoots.
    constexpr int32_t kCouple = 1356;

    // A turn of the colour wheel per this many simulation steps.
    constexpr int32_t kStepsPerTurn = 48;

    struct Oscillator final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(twist, "Закрутка", 1, 100, 25);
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
            life_ = 0;
        }

        // A drop of noise in a small disc: new defects are born there and
        // their spirals grow into whatever is around, instead of the whole
        // picture being replaced.
        void drop()
        {
            const uint8_t cx = random8(kN);
            const uint8_t cy = random8(kN);
            for (int8_t dy = -4; dy <= 4; ++dy)
                for (int8_t dx = -4; dx <= 4; ++dx)
                {
                    if (dx * dx + dy * dy > 16) continue;
                    phase_[((cy + dy) & 15) * kN + ((cx + dx) & 15)] = random16();
                }
            sync_ = 0;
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
            uint32_t todo = (uint32_t(dtMs > 200 ? 200 : dtMs) * rate_) >> 8; // Q8 steps
            while (todo > 0)
            {
                const auto s = uint16_t(todo > 256 ? 256 : todo);
                step(s, lag);
                todo -= s;
            }

            const uint16_t order = measure();
            sync_ = order > kSyncOrder ? uint16_t(sync_ + dtMs) : 0;
            life_ = uint16_t(life_ + (dtMs > 1000 ? 1000 : dtMs));
            if (sync_ > kSyncMs || life_ > kLifetimeMs) drop();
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
        // + lag) over its four neighbours (Sakaguchi-Kuramoto). Rows needed in their old form are
        // copied: the one above (already overwritten) and the first (wrap).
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
                    const int32_t pull = int32_t(sin16(uint16_t(above[x] - p + lag))) + sin16(uint16_t(below[x] - p + lag)) +
                                         sin16(uint16_t(here[(x + 15) & 15] - p + lag)) + sin16(uint16_t(here[(x + 1) & 15] - p + lag));
                    const auto i = uint8_t(y * kN + x);
                    const int32_t d = kOmega + ((kOmega * detune(i)) >> 11) + ((pull * kCouple) >> 15);
                    phase_[i] = uint16_t(p + ((d * s) >> 8));
                }
                for (uint8_t x = 0; x < kN; ++x) above[x] = here[x];
            }
        }

        // How synchronised the dish is, 0..256: the length of the mean of all
        // phases as unit vectors.
        uint16_t measure() const
        {
            int32_t sx = 0;
            int32_t sy = 0;
            for (const uint16_t p : phase_)
            {
                sx += cos16(p) >> 8;
                sy += sin16(p) >> 8;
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
                    if (!waves) c = p(uint8_t(ph + hue));
                    else
                    {
                        // Only a narrow band of the cycle glows: thin bright
                        // wave fronts turning on a dark medium, the classic
                        // look of the reaction.
                        uint8_t b = cos8(ph);
                        b = scale8(b, b);
                        b = scale8(b, b);
                        b = scale8(b, b);
                        c = p(uint8_t(hue + (ph >> 2)), qadd8(b, 12));
                        // The very crest burns pale.
                        if (b > 200) c = blend(c, CRGB::White, uint8_t((b - 200) * 2));
                    }
                    nblend(f.at(x, y), c, ease);
                }
        }

        uint16_t phase_[kN * kN] = {};
        core::Phase hue_;
        uint16_t rate_ = 0;
        uint16_t sync_ = 0;
        uint16_t life_ = 0;
        int16_t speedSeen_ = -1;
    };
}

REGISTER_EFFECT(Oscillator, "Осциллятор", Simulation)
