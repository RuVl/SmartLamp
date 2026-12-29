// Fireflies over a night meadow, two ways.
//
// «Бегают» (the default): little lights of their own colours scurrying about,
// each nudged onto a slightly different heading every 300 ms, so they run
// rather than glide.
//
// «Мерцают»: soft glowing dots wandering slowly, each lighting up and dimming
// on its own slow rhythm.
//
// «Со шлейфом» draws the way each has just come as a tail that fades out. The
// tail is a list of past positions, not a fading frame: fading a dim ember by
// a percent a frame rounds down to nothing, and the night behind would have to
// be faded back in.
//
// The night is faint but never black: behind the shade a few dots on black
// look like a lamp that is off.
//
// The lamp is a cylinder (wrap left-right) with a floor and a ceiling.

#include <algorithm>

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kFlies = 16;
    constexpr uint8_t kTrail = 6; // past positions a firefly remembers

    struct Lighters final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(count, "Количество", 1, kFlies, 7);
        PARAM(trace, "Со шлейфом", core::Switch{true});
        // Rainbow by default: the running fireflies always had their own colours.
        PARAM(palette, "Палитра", core::Select{FSTR("Светлячки;Радуга"), 1});
        PARAM(mode, "Режим", core::Select{FSTR("Бегают;Мерцают"), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t i = 0; i < kFlies; ++i)
            {
                Fly& y = flies_[i];
                y.x = int16_t(random16(uint16_t(f.width() << 8)));
                y.y = int16_t(random16(256, uint16_t((f.height() - 1) << 8)));
                y.heading.from = y.heading.to = random16();
                y.blink = random16();
                y.rate = random8(13, 33); // one flash every 2..5 s
                // Round the wheel in even steps: seven random hues are often
                // four shades of one.
                y.hue = uint8_t(i * 37 + random8(24));
                y.pace = random8();
                y.flip = false;
                y.vx = int8_t(random8(40) - 20);
                y.vy = int8_t(random8(40) - 20);
                for (uint8_t j = 0; j < kTrail; ++j) remember(y, j);
            }
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const bool running = int(mode) == 0;
            if (int16_t(speed) != speedSeen_ || running != runningSeen_)
            {
                speedSeen_ = speed;
                runningSeen_ = running;
                // Q8 px/s. Running: of the fastest fly, 2.5 px/s at the
                // default. Wandering: the average one, a crawl of 1.5.
                const float pxPerS = running ? core::sliderMapF(speedSeen_, 0.8f, 16.0f) : core::sliderMapF(speedSeen_, 0.5f, 8.0f);
                fly_ = uint16_t(pxPerS * 256.0f);
                // A tail is a length, not a time: four pixels or so at any
                // speed. A runner covers about 0.6 of the fastest.
                stepMs_ = uint16_t((running ? 1130.0f : 670.0f) / pxPerS);
            }

            night(f, dtMs);

            // Positions are remembered at intervals; between them the whole
            // tail fades by the share of the interval gone, so it slides.
            trailMs_ += dtMs;
            const bool sample = trailMs_ >= stepMs_;
            if (sample) trailMs_ %= stepMs_;
            const auto gone = uint8_t((trailMs_ * 255) / stepMs_);

            nudgeMs_ = uint16_t(nudgeMs_ + dtMs);
            const bool nudge = nudgeMs_ >= 300;
            if (nudge) nudgeMs_ = uint16_t(nudgeMs_ % 300);

            const bool rainbow = int(palette) == 1;
            const auto n = uint8_t(count);
            for (uint8_t i = 0; i < n && i < kFlies; ++i)
            {
                Fly& y = flies_[i];
                if (sample)
                {
                    for (uint8_t j = kTrail - 1; j > 0; --j)
                    {
                        y.trail[j][0] = y.trail[j - 1][0];
                        y.trail[j][1] = y.trail[j - 1][1];
                    }
                    remember(y, 0);
                }
                if (running) run(f, y, dtMs, nudge);
                else wander(f, y, dtMs);

                y.blink = uint16_t(y.blink + dtMs * y.rate);
                // A runner only breathes; a wanderer flashes and goes down to
                // an ember until the next time.
                const uint8_t glow = running ? core::osc8(y.blink, 165, 255) : flash(y.blink);
                const CRGB c = (rainbow ? core::palette(0)(y.hue) : CRGB(CHSV(uint8_t(52 + (y.hue >> 3)), 220, 255))).nscale8(glow);
                if (trace.on())
                    for (uint8_t j = kTrail; j-- > 0;)
                    {
                        const auto left = uint8_t(((kTrail - j) * 256 - 1 - gone) / kTrail); // 255 at the fly, 0 at the tip
                        CRGB t = c;
                        t.nscale8(scale8(scale8(left, left), 120));
                        core::pointWu(f, y.trail[j][0] * 16, y.trail[j][1] * 16, t, core::Blend::Max);
                    }
                // The head a full pixel of light wherever it is between LEDs,
                // or it dims and flares as it runs.
                if (running) core::discWu(f, y.x, y.y, core::q8(0.9), c, core::Blend::Max);
                else dot(f, y.x, y.y, c);
            }
        }

    private:
        struct Fly
        {
            int16_t x; // Q8 px
            int16_t y;
            core::Drift heading; // «Мерцают»
            uint16_t blink; // flash phase
            uint8_t rate; // flash phase per ms
            uint8_t hue;
            uint8_t pace; // own speed, 0.6x..1.4x
            bool flip; // vertical part of the heading mirrored
            int8_t vx; // «Бегают»: velocity, 1/20 of the fastest
            int8_t vy;
            uint8_t trail[kTrail][2]; // 1/16 px, the latest first
        };

        static void remember(Fly& y, uint8_t j)
        {
            y.trail[j][0] = uint8_t(y.x >> 4);
            y.trail[j][1] = uint8_t(y.y >> 4);
        }

        // A dark sky over a meadow that is a little lighter, in patches that
        // drift round the lamp in a couple of minutes.
        void night(core::Frame& f, uint16_t dtMs)
        {
            const uint16_t t = mist_.advance(dtMs, 8);
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                const auto turn = uint16_t(x * (65536 / MATRIX_WIDTH));
                const uint8_t patch = uint8_t((core::osc8(uint16_t(turn + t), 0, 255) + core::osc8(uint16_t(turn * 2 - t * 3), 0, 255)) >> 1);
                for (uint8_t y = 0; y < f.height(); ++y)
                {
                    const uint8_t low = y < 6 ? uint8_t(6 - y) : 0; // the meadow
                    f.at(x, y) = CRGB(low / 4, uint8_t(1 + low / 2 + scale8(patch, low)), uint8_t(6 - low / 2));
                }
            }
        }

        void run(const core::Frame& f, Fly& y, uint16_t dtMs, bool nudge) const
        {
            if (nudge)
            {
                y.vx = int8_t(std::clamp(y.vx + int(random8(7)) - 3, -20, 20));
                y.vy = int8_t(std::clamp(y.vy + int(random8(7)) - 3, -20, 20));
            }
            y.y = int16_t(y.y + step(int32_t(fly_) * y.vy / 20, dtMs));
            turn(f, y, int32_t(fly_) * y.vx / 20, dtMs);
            const auto yMax = int16_t((f.height() - 1) << 8);
            if (y.y < 0)
            {
                y.y = 0;
                y.vy = int8_t(-y.vy);
            }
            if (y.y > yMax)
            {
                y.y = yMax;
                y.vy = int8_t(-y.vy);
            }
        }

        void wander(const core::Frame& f, Fly& y, uint16_t dtMs) const
        {
            // A new wandering direction every ~4 s, eased into.
            const uint16_t a = y.heading.advance(dtMs, 250);
            const int32_t v = (int32_t(fly_) * (160 + (y.pace * 192 >> 8))) >> 8; // 0.6x..1.4x
            int32_t vy = core::q8Sin(a, v);
            if (y.flip) vy = -vy;
            turn(f, y, core::q8Cos(a, v), dtMs);
            const int16_t yLo = 128;
            const auto yHi = int16_t(((f.height() - 1) << 8) - 128);
            y.y = int16_t(y.y + step(vy, dtMs));
            // Floor and ceiling: turn back by mirroring the vertical part of
            // the heading, which keeps the path smooth.
            if ((y.y < yLo && vy < 0) || (y.y > yHi && vy > 0)) y.flip = !y.flip;
            y.y = std::clamp(y.y, int16_t(0), int16_t(yHi + 128));
        }

        // Sideways there is no edge: on round the lamp.
        static void turn(const core::Frame& f, Fly& y, int32_t v, uint16_t dtMs)
        {
            y.x = int16_t((y.x + step(v, dtMs)) & ((f.width() << 8) - 1));
        }

        // Between flashes a firefly is a faint ember, not gone. The flash is a
        // smooth rise and fall over the first 60 % of the cycle.
        static constexpr uint8_t kEmber = 70;
        static constexpr uint16_t kFlashEnd = 39322;

        static uint8_t flash(uint16_t p)
        {
            if (p >= kFlashEnd) return kEmber;
            const auto q = uint16_t(uint32_t(p) * 65536u / kFlashEnd);
            return uint8_t(kEmber + scale8(core::wave8(uint16_t(q - 16384)), 255 - kEmber));
        }

        // Distance in Q8 px at `perSecond` Q8 px/s over dtMs, dithered so a
        // crawl of a few hundredths of a pixel a frame still moves.
        static int16_t step(int32_t perSecond, uint16_t dtMs)
        {
            const int32_t n = perSecond * dtMs;
            const int32_t r = random16(1000);
            return int16_t(n >= 0 ? (n + r) / 1000 : -((r - n) / 1000));
        }

        // A glowing dot: a small halo and a bright core. On 16x16 a wider
        // halo turns every firefly into a 4-5 px blob and hides its trail.
        static void dot(core::Frame& f, int16_t x, int16_t y, CRGB c)
        {
            CRGB halo = c;
            halo.nscale8_video(110);
            core::discWu(f, x, y, core::q8(1.0), halo, core::Blend::Max);
            // The core a touch hotter than the colour: whiter and brighter.
            CRGB hot = c;
            hot += CRGB(c.r / 2, c.g / 2, c.b / 2);
            core::discWu(f, x, y, core::q8(0.5), hot, core::Blend::Max);
        }

        Fly flies_[kFlies] = {};
        core::Phase mist_;
        uint32_t trailMs_ = 0;
        uint16_t fly_ = 0;
        uint16_t stepMs_ = 1;
        uint16_t nudgeMs_ = 0;
        int16_t speedSeen_ = -1;
        bool runningSeen_ = false;
    };
}

// store: Разноцветные огоньки бегают над ночным лугом и оставляют тающий след, а в режиме «Мерцают» медленно загораются и гаснут.
REGISTER_EFFECT(Lighters, "Светлячки", Scenes)
