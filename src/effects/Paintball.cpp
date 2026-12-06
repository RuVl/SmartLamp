// Paintball: coloured dots blurred into each other and faded together with
// the blur. After FastLED's "light balls" demo.
// Фризлы: eight dots whose rates all differ a little, so they drift in and out
// of phase - a glowing ribbon tying itself in knots.
// Idea of both: FastLED demo sketches. Own implementation on the effect's
// clock: every oscillator is an accumulated Phase, never millis() x rate.
//
// The lamp is a tube, so the demos' Lissajous figures are rolled round it:
// a dot's x is an angle that goes round the lamp (one phase cycle = all 16
// columns, so the figure closes on itself), its y a sine. A dot never turns
// back at a side - there is none - it circles while it bobs.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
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
                // Pace of every oscillator. At the default, 1.7x: a blob goes
                // round the lamp in about five seconds and bobs once in three
                // or four, quick enough to leave a streak of paint. At 100, 5x:
                // busy, still a dot you can follow. At 1, 0.3x: a slow drift.
                // Two exponential halves, so the default sits where it looks
                // best rather than at the geometric middle of the ends.
                const float pace = sp <= 50 ? core::expMapF(sp, 1, 50, 0.3f, 1.7f)
                                            : core::expMapF(sp, 50, 100, 1.7f, 5.0f);
                pace_ = uint16_t(pace * 256.0f);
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
                const core::Q8 cx = core::Q8(random16(uint16_t(f.width() << 8)));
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

        // A phase as a column round the lamp, Q8: one cycle is all 16 columns.
        static core::Q8 column(uint16_t phase) { return core::Q8(phase >> 4); }

        // Four blobs. Their vertical rates keep the demo's ratios (91, 109,
        // 73, 123 BPM) at a fraction of its pace - the demo's dots crossed the
        // matrix twice a second, a dash, not a lamp. Two go round one way and
        // two the other, so they meet and mix their paint.
        void balls(core::Frame& f, uint16_t t, bool mirror)
        {
            const core::Q8 hiY = core::q8(f.height() - 2);
            // Rates in mHz: round the lamp, bobbing, and the hue drift. Spelled
            // out per blob rather than as tables, which would sit in DRAM.
            auto blob = [&](uint8_t b, int16_t round, int16_t bob, uint8_t hue)
            {
                const core::Q8 x = column(x_[2 * b].advance(t, round));
                const core::Q8 y = core::oscQ8(y_[2 * b].advance(t, bob), kLo, hiY);
                const auto h = uint8_t(hue_[b].advance(t, hue) >> 8);
                dot(f, b, x, y, CHSV(h, 200, 255), mirror);
            };
            blob(0, 113, 121, 134);
            blob(1, -97, 145, 95);
            blob(2, 83, 97, 53);
            blob(3, -131, 164, 40);
        }

        // Dot i goes round at (12 + i) x 6.7 mHz and bobs at (15 + i) x 6.7,
        // x the pace: the ratios are all a little off, so the eight never
        // repeat a figure.
        void frizzles(core::Frame& f, uint16_t t, bool mirror)
        {
            const core::Q8 hiY = core::q8(f.height() - 2);
            const auto base = uint8_t(hue_[0].advance(t, 60) >> 8);
            // Mirrored, eight ribbons would be thirty-two and wash the lamp
            // out: half of them, four times over, is still a busy knot.
            const uint8_t n = mirror ? kDots / 2 : kDots;
            for (uint8_t i = 0; i < n; ++i)
            {
                const core::Q8 x = column(x_[i].advance(t, (12 + i) * 20 / 3));
                const core::Q8 y = core::oscQ8(y_[i].advance(t, (15 + i) * 20 / 3), kLo, hiY);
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
            // Where the dot was, the short way round: across the joint the
            // streak is a step back, not the whole lamp.
            const core::Q8 x0 = x - core::dxWrapQ8(x - prevX_[n]);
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
        // x -> 15 - x is a mirror of the tube too: its axes are the front's
        // middle and the joint at the back, so both are symmetric and the
        // copies meet there instead of on a seam.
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
