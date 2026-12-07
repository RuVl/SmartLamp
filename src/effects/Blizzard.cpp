// Blizzard: flakes with tails blown sideways by a gusting wind. Or a starfall:
// rare shooting stars with long tails crossing a quiet night sky.
//
// Every flake is drawn as a Wu line from where it was a frame ago, so its
// streak is continuous at any speed; the tails are the frame fading behind
// it, dt-scaled and proportional to speed so «Шлейф» is a length on the
// matrix rather than a time.
//
// The lamp is a cylinder: flakes and shooting stars fly round it, their
// streaks drawn across the joint from the unwrapped position.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    constexpr uint8_t kFlakes = 24;
    constexpr uint8_t kStars = 6;

    struct Blizzard final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(density, "Плотность", 1, 100, 50);
        // 25: at 50 the tails merged into grey clumps that read as drifting
        // fog, not streaking flakes.
        PARAM(tail, "Шлейф", 0, 100, 25);
        // Where the wind blows from, and stays: sideways drift and an up- or
        // down-draft on top of the gusts. Centre leaves the wind to wander on its own.
        // The default is a strong slanting wind with a downdraft: at a centred
        // stick the blizzard reads as a plain snowfall half the time.
        PARAM(wind, "Ветер", core::Joystick{core::Joystick::Hold, 60, -20});
        PARAM(mode, "Режим", core::Select{FSTR("Метель;Звездопад"), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (Flake& k : flakes_) spawn(k, f, true);
            for (Flake& s : flakes_) s.wait = random16(4000); // stars: staggered first launch, ms
            sky_ = random8();
            // Start the wandering mean wind on one side, not at its calm centre.
            mean_.from = mean_.to = random8() & 1 ? random16(45875, 65535) : random16(0, 19661); // lean >= 0.64
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const bool stars = int(mode) == 1;
            if (stars != starMode_)
            {
                // The two modes share the particle pool; start it afresh.
                starMode_ = stars;
                begin(f);
            }
            configure(stars);
            f.fade(core::dtFade(dtMs, fade_));

            if (stars) starfall(f, dtMs);
            else blizzard(f, dtMs);
        }

    private:
        static constexpr core::Q8 kHead = core::q8(0.6);

        struct Flake
        {
            int16_t x; // Q8 px
            int16_t y;
            int8_t drift; // blizzard: own sideways tendency; stars: direction
            uint8_t hue;
            uint8_t bri;
            uint16_t wait; // stars: ms until launch, 0 = flying
        };

        void configure(bool stars)
        {
            const int16_t sp = speed;
            const int16_t tl = tail;
            if (sp == speedSeen_ && tl == tailSeen_ && stars == configuredStars_) return;
            speedSeen_ = sp;
            tailSeen_ = tl;
            configuredStars_ = stars;
            // Blizzard: fall 2..24 px/s. Stars fly 6..40 px/s.
            fall_ = uint16_t(core::sliderMapF(sp, stars ? 6.0f : 2.0f, stars ? 40.0f : 24.0f) * 256.0f);
            // Tail: fade per 16 ms frame at a reference speed, scaled with the
            // actual speed so the streak keeps its length. Stars' tails are
            // twice as long for the same setting.
            const float ref = stars ? 16.0f : 8.0f;
            float k = core::expMapF(tl, 0, 100, 120.0f, 5.0f) * (float(fall_) / 256.0f) / ref;
            if (stars) k *= 0.5f;
            fade_ = uint8_t(k < 2.0f ? 2.0f : (k > 200.0f ? 200.0f : k));
        }

        void blizzard(core::Frame& f, uint16_t dtMs)
        {
            // Wind, in proportion to the fall (a slow blizzard has slow wind):
            // a mean that wanders over ~20 s up to 1.25 x the fall either way,
            // so even a centred joystick blows the snow sideways for a while,
            // gusts on top (a new target every ~0.8 s, up to half the fall),
            // and whatever the joystick holds: at full tilt the snow flies
            // sideways faster than it falls.
            // The mean is pushed away from calm (m * (2 - |m|)): a blizzard
            // mostly blows one way or the other, and only passes through still.
            const int32_t m = int32_t(mean_.advance(dtMs, 50)) - 32768;
            const int32_t lean = m * (65536 - (m < 0 ? -m : m)) / 32768; // -32768..32768
            const int32_t mean = lean * int32_t(fall_) * 5 / 4 / 32768;
            const int32_t gust = mean + (int32_t(gust_.advance(dtMs, 1200)) - 32768) * int32_t(fall_) / 2 / 32768;
            const int8_t windX = wind.x();
            const int8_t windY = wind.y();
            const int32_t blow = gust + int32_t(windX) * (int32_t(fall_) + 4 * 256) / 100; // Q8 px/s
            // An updraft (stick up) slows the fall to a third, a downdraft
            // speeds it up by two thirds.
            const int32_t vy = int32_t(fall_) * (150 - windY) / 150;
            const uint8_t active = uint8_t(4 + (int(density) * (kFlakes - 4)) / 100);
            for (uint8_t i = 0; i < active; ++i)
            {
                Flake& k = flakes_[i];
                const int16_t x0 = k.x;
                const int16_t y0 = k.y;
                // Own drift +-1.5 px/s, light flakes (dim) blown harder and
                // falling slower. Flakes need to move apart: moving alike,
                // the ones that happen to start close stay together for
                // seconds and read as a drifting clump.
                const int32_t vx = blow * (384 - k.bri) / 256 + int32_t(k.drift) * 40;
                k.y = int16_t(k.y - move((vy * (128 + (k.bri >> 1))) >> 8, dtMs));
                // The streak runs to the unwrapped end; lineWu wraps it across
                // the joint, so a flake leaves no gap there.
                const int32_t x1 = int32_t(x0) + move(vx, dtMs);
                k.x = int16_t(core::wrapQ8(x1));
                if (k.y < -256 || k.y > int16_t((f.height() + 1) << 8))
                {
                    spawn(k, f, false);
                    continue;
                }

                const CRGB c = CHSV(k.hue, 40, scale8(k.bri, 200));
                core::lineWu(f, x0, y0, x1, k.y, c, core::Blend::Max);
                // A small soft disc, not a Wu dot: a dot between pixels is four
                // grey quarters, a flake should read as a speck of snow. The
                // head is brighter than its streak (215..255 against 110..200),
                // so each flake reads as a flake with a tail.
                const CRGB head = CHSV(k.hue, 30, uint8_t(160 + scale8(k.bri, 95)));
                core::discWu(f, k.x, k.y, kHead, head, core::Blend::Max);
            }
        }

        // Shooting stars: few at a time, each a bright head on a long Wu
        // streak, launched from the top or a side edge at random moments.
        void starfall(core::Frame& f, uint16_t dtMs)
        {
            drawSky(f);
            const int8_t windX = wind.x();
            // 1..6 stars in flight at most; the pause between launches shrinks
            // with density too.
            const uint8_t active = uint8_t(1 + (int(density) * (kStars - 1)) / 100);
            const auto pause = uint16_t(150 + (100 - int(density)) * 12); // ms: 0.15..1.35 s, waits up to 4x that

            for (uint8_t i = 0; i < active; ++i)
            {
                Flake& s = flakes_[i];
                if (s.wait)
                {
                    if (s.wait > dtMs) s.wait = uint16_t(s.wait - dtMs);
                    else
                    {
                        s.wait = 0;
                        launch(s, f, windX);
                    }
                    continue;
                }
                const int16_t x0 = s.x;
                const int16_t y0 = s.y;
                // Direction: drift is the sideways part per unit of fall, /64.
                const int32_t v = int32_t(fall_) * (160 + (s.bri >> 2)) >> 8;
                s.y = int16_t(s.y - move(v, dtMs));
                const int32_t x1 = int32_t(x0) + move(v * s.drift / 64, dtMs);
                s.x = int16_t(core::wrapQ8(x1));
                if (s.y < -512)
                {
                    s.wait = random16(pause, uint16_t(pause * 4));
                    continue;
                }
                // A bright tip on a thinner, dimmer streak: the line (and the
                // fading frame behind it) at 60 %, the head at full light.
                const CRGB c = CHSV(s.hue, 30, s.bri);
                core::lineWu(f, x0, y0, x1, s.y, CRGB(c).nscale8_video(153), core::Blend::Max);
                // One in five is a big one: a two-pixel head.
                if (s.bri == 255) core::discWu(f, s.x, s.y, core::q8(0.8), CRGB(255, 250, 230), core::Blend::Max);
                else core::discWu(f, s.x, s.y, core::q8(0.5), c, core::Blend::Max);
            }
        }

        void launch(Flake& s, core::Frame& f, int8_t windX)
        {
            // Mostly diagonal, leaning with the wind: drift is dx per dy, /64.
            int16_t d = int16_t(random8(24, 72)) * (random8() & 1 ? 1 : -1) + windX / 2;
            s.drift = int8_t(d < -100 ? -100 : (d > 100 ? 100 : d));
            // Start above the top, anywhere round the lamp: no side edge to
            // fly off, the star just goes round.
            s.x = int16_t(random16(uint16_t(f.width() << 8)));
            s.y = int16_t((f.height() << 8) + 256);
            s.bri = random8(5) == 0 ? 255 : random8(190, 250);
            s.hue = random8(2) ? random8(130, 170) : random8(20, 45); // cold or warm white
        }

        // A few faint fixed stars, so the starfall has a sky to cross.
        void drawSky(core::Frame& f)
        {
            for (uint8_t i = 0; i < 10; ++i)
            {
                const uint8_t h = uint8_t(sky_ + i * 97);
                const uint8_t x = uint8_t(core::isin8(h) * f.width() >> 8);
                const uint8_t y = uint8_t(core::icos8(uint8_t(h * 3 + 41)) * f.height() >> 8);
                const uint8_t v = uint8_t(10 + (i & 3) * 4);
                f.at(x, y) |= CRGB(v, v, uint8_t(v + 4)); // per-channel max: a tail passes over it
            }
        }

        // Distance in Q8 px covered at `perSecond` (Q8 px/s) in dtMs, dithered:
        // a slow drift of a fraction of a 1/256 px per frame still adds up
        // instead of truncating to nothing.
        static int16_t move(int32_t perSecond, uint16_t dtMs)
        {
            const int32_t n = perSecond * dtMs;
            const int32_t r = random16(1000);
            return int16_t(n >= 0 ? (n + r) / 1000 : -((r - n) / 1000));
        }

        void spawn(Flake& k, core::Frame& f, bool anywhere)
        {
            k.x = int16_t(random16(uint16_t(f.width() << 8)));
            k.y = anywhere ? int16_t(random16(uint16_t(f.height() << 8)))
                           : int16_t((f.height() << 8) + random8());
            k.drift = int8_t(random8(20) - 10);
            k.hue = random8(140, 200); // cold: cyan through blue
            k.bri = random8(140, 255); // near flakes brighter, faster, less blown
            k.wait = 0;
        }

        Flake flakes_[kFlakes] = {};
        core::Drift gust_;
        core::Drift mean_;
        uint16_t fall_ = 0; // Q8 px/s
        int16_t speedSeen_ = -1;
        int16_t tailSeen_ = -1;
        uint8_t fade_ = 16;
        uint8_t sky_ = 0;
        bool starMode_ = false;
        bool configuredStars_ = false;
    };
}

REGISTER_EFFECT(Blizzard, "Метель", Sky)
