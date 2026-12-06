// Paintball: coloured dots on sine paths, blurred into each other and faded
// together with the blur. After FastLED's "light balls" demo.
// Фризлы: eight dots whose x and y frequencies all differ a little, so they
// drift in and out of phase - a glowing ribbon tying itself in knots.
// Idea of both: FastLED demo sketches. Own implementation on the effect's
// clock: every oscillator is an accumulated Phase, never millis() x rate.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kDots = 8;

    struct Paintball final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 50);
        PARAM(blur, "Размытие", 1, 100, 60);
        PARAM(splash, "Брызнуть", core::Button{});
        PARAM(sym, "Симметрия", core::Switch{false});
        PARAM(mode, "Режим", core::Select{FSTR("Пейнтбол;Фризлы"), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            // Frizzles' dots start spread around their cycles, or the first
            // seconds would be one dot drawn eight times.
            for (uint8_t i = 0; i < kDots; ++i)
            {
                x_[i].set(uint16_t(i * 8192));
                y_[i].set(uint16_t(i * 5461));
            }
            // And the four balls start on four different colours.
            for (uint8_t i = 0; i < 4; ++i) hue_[i].set(uint16_t(i * 16384));
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const int16_t sp = speed;
            if (sp != speedSeen_)
            {
                speedSeen_ = sp;
                // Pace of every oscillator, x the demo's: 0.25x at 1, 2x at 100.
                pace_ = uint16_t(core::sliderMapF(sp, 0.25f, 2.0f) * 256.0f);
            }
            const int16_t bl = blur;
            if (bl != blurSeen_)
            {
                blurSeen_ = bl;
                // Crisp to soft: at 1 a short sharp trail (little blur, a
                // quick fade), at 100 long soft clouds (heavy blur, a slow
                // fade). The two move together, or the fade sets the look
                // whatever the blur says.
                blurAmount_ = uint8_t(core::sliderMap(bl, 6, 160));
                fade_ = uint8_t(16 - (bl - 1) * 16 / 99);
            }
            const bool mirror = sym.on();

            // One press, one splat of paint somewhere on the matrix; the blur
            // spreads it like the dots' own trails.
            if (splash.pressed())
            {
                const core::Q8 cx = core::q8(1) + core::Q8(random16(uint16_t((f.width() - 3) << 8)));
                const core::Q8 cy = core::q8(1) + core::Q8(random16(uint16_t((f.height() - 3) << 8)));
                const CRGB paint = CHSV(random8(), 220, 255);
                put(f, cx, cy, paint, mirror, true);
            }

            // The blur runs on a 16 ms tick, not once per frame: its strength
            // is per application, so a slow frame would otherwise smear less.
            blurMs_ = uint16_t(blurMs_ + dtMs);
            for (uint8_t n = 0; blurMs_ >= 16 && n < 4; ++n)
            {
                blurMs_ = uint16_t(blurMs_ - 16);
                core::blur2d(f, blurAmount_);
                // The demo drew whole pixels that clipped at white and so
                // shed light; Wu dots keep all of it, and a slow dot would
                // flood the lamp. A light fade keeps the balance.
                f.fade(fade_);
            }
            if (blurMs_ >= 16) blurMs_ = 0; // a long stall: skip the backlog

            const auto t = uint16_t((uint32_t(dtMs) * pace_ + carry_) >> 8);
            carry_ = uint8_t((uint32_t(dtMs) * pace_ + carry_) & 0xFF);
            const int m = int(mode);
            if (m != modeSeen_ || mirror != mirrorSeen_)
            {
                modeSeen_ = m;
                mirrorSeen_ = mirror;
                fresh_ = true; // other dots, other places: no streak from the old ones
            }
            if (m == 1) frizzles(f, t, mirror);
            else balls(f, t, mirror);
            fresh_ = false;
        }

    private:
        static constexpr core::Q8 kLo = core::q8(1);

        // Four blobs on the demo's beats (91, 109, 73, 123 BPM), each pair of
        // oscillators giving one blob's x and y, as in the original.
        void balls(core::Frame& f, uint16_t t, bool mirror)
        {
            const core::Q8 hiX = core::q8(f.width() - 2);
            const core::Q8 hiY = core::q8(f.height() - 2);
            const core::Q8 i = core::oscQ8(x_[0].advance(t, core::bpm(91)), kLo, hiX);
            const core::Q8 j = core::oscQ8(x_[1].advance(t, core::bpm(109)), kLo, hiY);
            const core::Q8 k = core::oscQ8(x_[2].advance(t, core::bpm(73)), kLo, hiX);
            const core::Q8 m = core::oscQ8(x_[3].advance(t, core::bpm(123)), kLo, hiY);
            // Each blob's hue drifts at its own pace.
            const auto h0 = uint8_t(hue_[0].advance(t, 134) >> 8);
            const auto h1 = uint8_t(hue_[1].advance(t, 95) >> 8);
            const auto h2 = uint8_t(hue_[2].advance(t, 53) >> 8);
            const auto h3 = uint8_t(hue_[3].advance(t, 40) >> 8);
            dot(f, 0, i, j, CHSV(h0, 200, 255), mirror);
            dot(f, 1, j, k, CHSV(h1, 200, 255), mirror);
            dot(f, 2, k, m, CHSV(h2, 200, 255), mirror);
            dot(f, 3, m, i, CHSV(h3, 200, 255), mirror);
        }

        // Dot i runs at 2 x (12 + i) BPM across and 2 x (15 + i) up, x the pace: the
        // ratios are all a little off, so the eight never repeat a figure.
        void frizzles(core::Frame& f, uint16_t t, bool mirror)
        {
            const core::Q8 hiX = core::q8(f.width() - 2);
            const core::Q8 hiY = core::q8(f.height() - 2);
            const auto base = uint8_t(hue_[0].advance(t, 60) >> 8);
            // Mirrored, eight ribbons would be thirty-two and wash the lamp
            // out: half of them, four times over, is still a busy knot.
            const uint8_t n = mirror ? kDots / 2 : kDots;
            for (uint8_t i = 0; i < n; ++i)
            {
                const core::Q8 x = core::oscQ8(x_[i].advance(t, core::bpm(12 + i) * 2), kLo, hiX);
                const core::Q8 y = core::oscQ8(y_[i].advance(t, core::bpm(15 + i) * 2), kLo, hiY);
                dot(f, i, x, y, CHSV(uint8_t(base + i * 32), 220, 255), mirror);
            }
        }

        // Dot `n` of the current mode. When it moved more than a pixel since
        // the last frame it is a Wu line from there, its light spread along
        // the line: a fast dot is a streak, not a row of beads.
        void dot(core::Frame& f, uint8_t n, core::Q8 x, core::Q8 y, CRGB c, bool mirror)
        {
            // Four copies of every dot would be four times the light: a
            // mirrored lamp floods to white without this.
            if (mirror) c.nscale8(80);
            const core::Q8 x0 = prevX_[n];
            const core::Q8 y0 = prevY_[n];
            prevX_[n] = int16_t(x);
            prevY_[n] = int16_t(y);
            const core::Q8 dx = x > x0 ? x - x0 : x0 - x;
            const core::Q8 dy = y > y0 ? y - y0 : y0 - y;
            const core::Q8 len = dx > dy ? dx : dy;
            if (fresh_ || len <= 256)
            {
                put(f, x, y, c, mirror);
                return;
            }
            c.nscale8(uint8_t((256 * 255) / len)); // the line adds light per pixel of length
            const core::Q8 w = core::q8(f.width() - 1);
            const core::Q8 h = core::q8(f.height() - 1);
            core::lineWu(f, x0, y0, x, y, c);
            if (!mirror) return;
            core::lineWu(f, w - x0, y0, w - x, y, c);
            core::lineWu(f, x0, h - y0, x, h - y, c);
            core::lineWu(f, w - x0, h - y0, w - x, h - y, c);
        }

        // A dot of paint, or a splat (a disc), once or in all four quadrants.
        static void put(core::Frame& f, core::Q8 x, core::Q8 y, CRGB c, bool mirror, bool big = false)
        {
            const core::Q8 w = core::q8(f.width() - 1);
            const core::Q8 h = core::q8(f.height() - 1);
            draw(f, x, y, c, big);
            if (!mirror) return;
            draw(f, w - x, y, c, big);
            draw(f, x, h - y, c, big);
            draw(f, w - x, h - y, c, big);
        }

        static void draw(core::Frame& f, core::Q8 x, core::Q8 y, CRGB c, bool big)
        {
            if (big) core::discWu(f, x, y, core::q8(1.6), c, core::Blend::Max);
            else core::pointWu(f, x, y, c, core::Blend::Add);
        }

        core::Phase x_[kDots];
        core::Phase y_[kDots];
        core::Phase hue_[4];
        int16_t prevX_[kDots] = {}; // Q8, where each dot was a frame ago
        int16_t prevY_[kDots] = {};
        int modeSeen_ = -1;
        bool mirrorSeen_ = false;
        bool fresh_ = true;
        uint16_t pace_ = 256; // Q8
        uint16_t blurMs_ = 0;
        int16_t speedSeen_ = -1;
        int16_t blurSeen_ = -1;
        uint8_t blurAmount_ = 38;
        uint8_t fade_ = 4;
        uint8_t carry_ = 0;
    };
}

REGISTER_EFFECT(Paintball, "Пейнтбол", Particles)
