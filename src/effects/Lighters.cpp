// Fireflies, two ways.
//
// «Бегают» (the default) is the lamp's original effect: sharp single-pixel
// dots of their own colour scurrying about, each nudged onto a slightly
// different heading every 300 ms, so they jitter and run rather than glide.
// With «Со шлейфом» they leave a short comet tail.
//
// «Мерцают»: soft glowing dots wandering slowly, each lighting up and dimming
// on its own slow rhythm; the trail blurs and lasts. Motion is subpixel
// (Wu-drawn discs) and headings wander smoothly.
//
// Both: the lamp is a cylinder (wrap left-right) with a floor and a ceiling.

#include <math.h>

#include <algorithm>

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kFlies = 16;

    struct Lighters final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(count, "Количество", 1, kFlies, 7);
        PARAM(trace, "Со шлейфом", core::Switch{false});
        // Rainbow by default: the running fireflies always had their own colours.
        PARAM(palette, "Палитра", core::Select{FSTR("Светлячки;Радуга"), 1});
        PARAM(mode, "Режим", core::Select{FSTR("Бегают;Мерцают"), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (Fly& y : flies_)
            {
                y.x = int16_t(random16(uint16_t(f.width() << 8)));
                y.y = int16_t(random16(256, uint16_t((f.height() - 1) << 8)));
                y.heading.from = y.heading.to = random16();
                y.blink = random16();
                y.rate = random8(13, 33); // one flash every 2..5 s
                y.hue = random8();
                y.pace = random8();
                y.flip = false;
                y.vx = int8_t(random8(40) - 20);
                y.vy = int8_t(random8(40) - 20);
            }
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (int(mode) == 0) run(f, dtMs);
            else flicker(f, dtMs);
        }

    private:
        // «Бегают». Speed is linear, as it always was: at 100 the fastest fly
        // covers ~20 px/s, at the default 40 about 8.
        void run(core::Frame& f, uint16_t dtMs)
        {
            // Fades a share proportional to the step: a tail of ~2-3 px.
            if (trace.on()) f.fade(uint8_t(dtMs > 127 ? 255 : dtMs * 2));
            else f.clear();

            nudgeMs_ = uint16_t(nudgeMs_ + dtMs);
            const bool nudge = nudgeMs_ >= 300;
            if (nudge) nudgeMs_ = uint16_t(nudgeMs_ % 300);

            const bool rainbow = int(palette) == 1;
            const int16_t xMax = int16_t(f.width() << 8);
            const int16_t yMax = int16_t((f.height() << 8) - 1);
            const int32_t gain = int32_t(speed);
            const auto n = uint8_t(count);

            for (uint8_t i = 0; i < n && i < kFlies; ++i)
            {
                Fly& y = flies_[i];
                if (nudge)
                {
                    y.vx = int8_t(std::clamp(y.vx + int(random8(7)) - 3, -20, 20));
                    y.vy = int8_t(std::clamp(y.vy + int(random8(7)) - 3, -20, 20));
                }
                // Q8 px: v * gain / 400 per ms. Dithered, so a slow fly at a
                // low speed still creeps instead of standing still.
                y.x = int16_t(y.x + runStep(int32_t(y.vx) * gain * dtMs));
                y.y = int16_t(y.y + runStep(int32_t(y.vy) * gain * dtMs));

                // Round the lamp horizontally, bounce off the floor and ceiling.
                while (y.x < 0) y.x = int16_t(y.x + xMax);
                while (y.x >= xMax) y.x = int16_t(y.x - xMax);
                if (y.y < 0) { y.y = 0; y.vy = int8_t(-y.vy); }
                if (y.y > yMax) { y.y = yMax; y.vy = int8_t(-y.vy); }

                const CRGB c = rainbow ? CRGB(CHSV(y.hue, 255, 255)) : CRGB(CHSV(uint8_t(52 + (y.hue >> 3)), 220, 255));
                f.at(uint8_t(y.x >> 8), uint8_t(y.y >> 8)) = c;
            }
        }

        static int16_t runStep(int32_t q8x400)
        {
            const int32_t r = random16(400);
            return int16_t(q8x400 >= 0 ? (q8x400 + r) / 400 : -((r - q8x400) / 400));
        }

        // «Мерцают».
        void flicker(core::Frame& f, uint16_t dtMs)
        {
            const int16_t sp = speed;
            if (sp != speedSeen_)
            {
                speedSeen_ = sp;
                // Average flight, Q8 px/s: a crawl at 1, 8 px/s at 100.
                const float pxPerSec = core::sliderMapF(sp, 0.5f, 8.0f);
                fly_ = uint16_t(pxPerSec * 256.0f);
                // The trail is a length, not a time: it fades to a tenth over
                // the ~8 px an average firefly covers, so it shows at a crawl
                // as well as at full speed (a time would hide a slow fly's
                // whole trail inside its own halo) - but never in under 1.5 s,
                // or a fast fly's dim ember leaves nothing to see.
                float tenthMs = 8.0f / pxPerSec * 1000.0f;
                if (tenthMs < 1500.0f) tenthMs = 1500.0f;
                const float k = 256.0f * (1.0f - powf(0.1f, float(kTraceStepMs) / tenthMs));
                traceFade_ = uint8_t(k < 2.0f ? 2.0f : (k > 255.0f ? 255.0f : k));
            }

            if (trace.on())
            {
                // Faded in steps of 64 ms, not every frame: fading a dim ember
                // by 1 % a frame rounds down to a whole level a frame, and the
                // trail would be gone in half a second.
                fadeMs_ = uint16_t(fadeMs_ + dtMs);
                while (fadeMs_ >= kTraceStepMs)
                {
                    fadeMs_ = uint16_t(fadeMs_ - kTraceStepMs);
                    f.fade(traceFade_);
                    core::blur2d(f, 10);
                }
            }
            else
            {
                f.clear();
            }

            const bool rainbow = int(palette) == 1;
            const int16_t xMax = int16_t(f.width() << 8);
            const int16_t yLo = 128;
            const int16_t yHi = int16_t(((f.height() - 1) << 8) - 128);
            const auto n = uint8_t(count);

            for (uint8_t i = 0; i < n && i < kFlies; ++i)
            {
                Fly& y = flies_[i];
                // A new wandering direction every ~4 s, eased into.
                const uint16_t a = y.heading.advance(dtMs, 250);
                const int32_t v = (int32_t(fly_) * (160 + (y.pace * 192 >> 8))) >> 8; // 0.6x..1.4x
                const int32_t vx = core::q8Cos(a, v);
                int32_t vy = core::q8Sin(a, v);
                if (y.flip) vy = -vy;
                y.x = int16_t(y.x + step(vx, dtMs));
                y.y = int16_t(y.y + step(vy, dtMs));

                if (y.x < 0) y.x = int16_t(y.x + xMax);
                if (y.x >= xMax) y.x = int16_t(y.x - xMax);
                // Floor and ceiling: turn back by mirroring the vertical part
                // of the heading, which keeps the path smooth.
                if ((y.y < yLo && vy < 0) || (y.y > yHi && vy > 0)) y.flip = !y.flip;

                // Flash: a smooth rise and fall over the first 60 % of the
                // cycle, then a faint ember until the next one.
                y.blink = uint16_t(y.blink + dtMs * y.rate);
                const uint16_t p = y.blink;
                const uint8_t glow = p < kFlashEnd ? uint8_t(kEmber + scale8(flash(p), 255 - kEmber)) : kEmber;
                const CRGB c = rainbow ? CRGB(CHSV(y.hue, 230, glow)) : CRGB(CHSV(uint8_t(52 + (y.hue >> 3)), 220, glow));
                dot(f, y.x, y.y, c);
            }
        }

        struct Fly
        {
            int16_t x; // Q8 px
            int16_t y;
            core::Drift heading;
            uint16_t blink; // flash phase
            uint8_t rate; // flash phase per ms
            uint8_t hue;
            uint8_t pace; // own speed, 0.6x..1.4x
            bool flip; // vertical part of the heading mirrored
            int8_t vx; // «Бегают»: velocity, Q8 px per 400 ms per speed step
            int8_t vy;
        };

        // Between flashes a firefly is a faint ember, not gone: a lamp of
        // mostly dark pixels in a dark room still shows where they are.
        static constexpr uint8_t kEmber = 70;
        static constexpr uint16_t kFlashEnd = 39322; // 60 % of the cycle
        static constexpr uint16_t kTraceStepMs = 64;

        // 0 at the start and end of the flash, 255 in the middle.
        static uint8_t flash(uint16_t p)
        {
            const auto q = uint16_t(uint32_t(p) * 65536u / kFlashEnd);
            return core::wave8(uint16_t(q - 16384));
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
        // discWu wraps x round the lamp, so a firefly crossing the joint is
        // drawn on both sides.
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
        uint16_t fly_ = 0;
        uint16_t fadeMs_ = 0;
        uint16_t nudgeMs_ = 0;
        uint8_t traceFade_ = 8;
        int16_t speedSeen_ = -1;
    };
}

REGISTER_EFFECT(Lighters, "Светлячки", Particles)
