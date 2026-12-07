// Jellyfish: one or two glowing jellies in the dark deep, with marine snow
// drifting past. The bell pulses - contracts, thrusts, relaxes, sinks - and
// four long tentacles trail behind with real inertia; a pulse of light runs
// down them on every contraction.
//
// The lamp is a cylinder: the jellies wander round it, taking the short way
// to where they head, and drift across the joint tentacles and all.
#include <FastLED.h>
#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Fixed.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    constexpr uint8_t kMaxJellies = 2;
    // Three strands about two pixels apart: four on a 5-px bell merge into a
    // solid block, which reads as a blob.
    constexpr uint8_t kTentacles = 3;
    // Free nodes per tentacle, one pixel apart: at 16x16 a jelly reads as
    // "small dome, long strands", so the strands are twice the bell's height.
    constexpr uint8_t kNodes = 6;
    constexpr uint8_t kSnow = 10;
    constexpr int32_t kSegment = 256; // one pixel between nodes, Q8
    constexpr float kRound = float(MATRIX_WIDTH);

    // dx the short way round the lamp.
    float dxF(float dx)
    {
        while (dx > kRound / 2) dx -= kRound;
        while (dx < -kRound / 2) dx += kRound;
        return dx;
    }

    float wrapF(float x)
    {
        while (x < 0.0f) x += kRound;
        while (x >= kRound) x -= kRound;
        return x;
    }

    struct Jelly
    {
        float x, y, vx, vy;    // bell opening centre, px and px/s
        uint16_t heading;      // 16384 = swimming straight up
        int8_t tx, ty;         // where it is wandering to
        uint16_t retargetMs;
        core::Phase pulse;
        int16_t node[kTentacles][kNodes][2]; // Q8 positions
        int16_t prev[kTentacles][kNodes][2]; // a frame ago: Verlet keeps velocity implicitly
    };

    struct Jellyfish final : core::Effect
    {
        PARAM(count, "Медузы", core::Select{FSTR("1;2"), 0});
        PARAM(rhythm, "Ритм", 1, 100, 40);
        PARAM(hue, "Оттенок", core::Hue{210}); // pink-magenta glows against the navy; violet does not

        void begin(core::Frame& f) override
        {
            for (uint8_t i = 0; i < kMaxJellies; ++i) spawn(jellies_[i], i);
            for (auto& s : snow_)
            {
                s[0] = int16_t(random16(16 * 256));
                s[1] = int16_t(random16(16 * 256));
            }
            (void)f;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const uint8_t n = uint8_t(count) + 1;
            // Contraction to contraction: 6 s at 1 (a drifting, resting
            // jelly), 1.2 s at 100 (one swimming hard); 2.6 s at the default.
            const auto rate = int32_t(core::sliderMapF(rhythm, 1000.0f / 6.0f, 1000.0f / 1.2f));

            background(f, dtMs);
            if (n == 2) keepApart(dtMs);
            for (uint8_t i = 0; i < n && i < kMaxJellies; ++i)
            {
                Jelly& j = jellies_[i];
                const uint16_t p = j.pulse.advance(dtMs, rate);
                const uint8_t c = contraction(p);
                swim(j, p, c, dtMs);
                const uint8_t h = uint8_t(uint8_t(hue) + i * 24);
                tentacles(f, j, c, p, dtMs, h);
                bell(f, j, c, h);
            }
        }

    private:
        static void spawn(Jelly& j, uint8_t i)
        {
            j.x = i == 0 ? 6.0f : 11.0f;
            j.y = i == 0 ? 9.0f : 11.0f;
            j.vx = j.vy = 0;
            j.heading = 16384;
            j.tx = int8_t(random8(16));
            j.ty = int8_t(random8(7, 11));
            j.retargetMs = 0;
            j.pulse.set(uint16_t(i * 30000));
            for (uint8_t t = 0; t < kTentacles; ++t)
                for (uint8_t k = 0; k < kNodes; ++k)
                {
                    const auto x = int16_t((j.x + float(t) * 2.4f - 2.4f) * 256.0f);
                    const auto y = int16_t((j.y - float(k + 1)) * 256.0f);
                    j.node[t][k][0] = j.prev[t][k][0] = x;
                    j.node[t][k][1] = j.prev[t][k][1] = y;
                }
        }

        // Two jellies drift apart rather than merging into one blob.
        void keepApart(uint16_t dtMs)
        {
            Jelly& a = jellies_[0];
            Jelly& b = jellies_[1];
            const float dx = dxF(b.x - a.x), dy = b.y - a.y;
            const float d2 = dx * dx + dy * dy;
            if (d2 > 49.0f || d2 < 0.01f) return;
            const float k = 3.0f * float(dtMs) / 1000.0f / d2 * 7.0f;
            a.vx -= dx * k;
            a.vy -= dy * k;
            b.vx += dx * k;
            b.vy += dy * k;
            // And they pick targets on their own sides.
            if (dxF(float(a.tx - b.tx)) * dx > 0)
                a.tx = int8_t(wrapF(a.x + (dx > 0 ? -1.0f : 1.0f) * float(random8(2, 6))));
        }

        // 0..255: a quick squeeze over the first quarter of the cycle, then a
        // slow release. Jellies swim by snapping shut and drifting open.
        static uint8_t contraction(uint16_t p)
        {
            if (p < 16384) return uint8_t(core::isin16(uint16_t(p)) >> 7); // 0 -> 255 over a quarter turn
            const uint32_t t = uint32_t(p - 16384) * 255 / 49152; // 0..255 through the release
            return ease8InOutQuad(uint8_t(255 - t));
        }

        void swim(Jelly& j, uint16_t p, uint8_t c, uint16_t dtMs) const
        {
            const float s = float(dtMs) / 1000.0f;
            // Wander: a new spot every few seconds or on arrival, anywhere
            // round the lamp; the height stays clear of the top and bottom so
            // the tentacles stay on the matrix.
            j.retargetMs = j.retargetMs > dtMs ? uint16_t(j.retargetMs - dtMs) : 0;
            const float ax = dxF(j.tx - j.x), ay = j.ty - j.y;
            if (j.retargetMs == 0 || ax * ax + ay * ay < 2.0f)
            {
                j.tx = int8_t(random8(16));
                j.ty = int8_t(random8(7, 11));
                j.retargetMs = uint16_t(5000 + random16(5000));
            }
            // Turn slowly towards the target (about 40 degrees a second), but
            // never more than ~25 degrees off upright: a jelly steers by
            // tilting, it does not swim upside down. Going down is sinking.
            uint16_t want = core::angle16(int32_t(dxF(j.tx - j.x) * 256.0f), int32_t((j.ty - j.y) * 256.0f));
            constexpr uint16_t kTilt = 4600;
            if (want > 49152) want = 16384 - kTilt;            // pointing down-right
            else if (want > 32768) want = 16384 + kTilt;        // down-left
            else if (want > 16384 + kTilt) want = 16384 + kTilt;
            else if (want < 16384 - kTilt) want = 16384 - kTilt;
            const auto diff = int16_t(want - j.heading);
            const auto maxTurn = int16_t(dtMs * 7);
            j.heading = uint16_t(j.heading + (diff > maxTurn ? maxTurn : (diff < -maxTurn ? -maxTurn : diff)));

            // Thrust only while the bell is closing.
            if (p < 16384)
            {
                const float push = 9.0f * float(c) / 255.0f * s;
                j.vx += push * float(core::icos16(j.heading)) / 32767.0f;
                j.vy += push * float(core::isin16(j.heading)) / 32767.0f;
            }
            // Water drag, and a slow sink when relaxed.
            const float drag = 1.0f - 1.6f * s;
            j.vx *= drag;
            j.vy = j.vy * drag - 0.25f * s;
            j.x += j.vx * s;
            j.y += j.vy * s;
            // Across the joint the whole jelly moves a turn back or on,
            // tentacles included, so the strands do not stretch round the
            // lamp after it. Drawing wraps x, so nothing jumps on screen.
            if (j.x < 0.0f || j.x >= kRound)
            {
                const float turn = j.x < 0.0f ? kRound : -kRound;
                j.x += turn;
                const auto q = int16_t(turn * 256.0f);
                for (uint8_t t = 0; t < kTentacles; ++t)
                    for (uint8_t k = 0; k < kNodes; ++k)
                    {
                        j.node[t][k][0] = int16_t(j.node[t][k][0] + q);
                        j.prev[t][k][0] = int16_t(j.prev[t][k][0] + q);
                    }
            }
            if (j.y < 6.5f) { j.y = 6.5f; j.vy = 0; }
            if (j.y > 11.5f) { j.y = 11.5f; j.vy = 0; } // the dome, up to 2.6 px tall, stays on the matrix
        }

        // Unit vectors of the bell: `dir` along the heading, `side` across it.
        struct Frame2
        {
            int32_t dx, dy; // Q15
        };

        static Frame2 dirOf(uint16_t heading) { return {core::sinFull(uint16_t(heading + 16384)), core::sinFull(heading)}; }

        void tentacles(core::Frame& f, Jelly& j, uint8_t c, uint16_t p, uint16_t dtMs, uint8_t h) const
        {
            const Frame2 d = dirOf(j.heading);
            const auto ox = int32_t(j.x * 256.0f), oy = int32_t(j.y * 256.0f);
            const int32_t rx = bellRx(c); // as in bell()
            // Verlet: keep 96 % of last frame's motion per 16 ms, plus a
            // little gravity and a pull opposite to the heading, so the
            // tentacles stream behind as the bell swims. Both scale with dt
            // (capped: past ~100 ms a step is a stall, not motion), and keep
            // never goes negative - that would reverse and amplify the motion.
            const int32_t dt = dtMs > 100 ? 100 : dtMs;
            const int32_t keep = 256 - (dt * 10 >> 4);
            const int32_t gx = -(d.dx >> 12) * dt / 16, gy = (-(d.dy >> 12) - 3) * dt / 16;
            // Light pulse position along the tentacle, in nodes (Q8): runs
            // from the rim to the tips during the first 60 % of the cycle.
            const int32_t pulsePos = p < 39321 ? int32_t(p) * (kNodes + 1) * 256 / 39321 : -512;
            for (uint8_t t = 0; t < kTentacles; ++t)
            {
                // Anchors spread along the rim, outer ones at the edge.
                const int32_t spread = (int32_t(t) - 1) * 7; // -7, 0, 7 eighths of the half-width
                const int32_t off = rx * spread / 8;
                // A slow wave runs down each strand so it undulates instead
                // of hanging like a rod; each strand has its own phase.
                const int32_t swayPhase = int32_t(p) * 2 + int32_t(t) * 21000;
                const int32_t axQ = ox + ((-d.dy * off) >> 15), ayQ = oy + ((d.dx * off) >> 15);
                for (uint8_t k = 0; k < kNodes; ++k)
                {
                    int32_t x = j.node[t][k][0], y = j.node[t][k][1];
                    const int32_t vx = ((x - j.prev[t][k][0]) * keep) >> 8;
                    const int32_t vy = ((y - j.prev[t][k][1]) * keep) >> 8;
                    j.prev[t][k][0] = int16_t(x);
                    j.prev[t][k][1] = int16_t(y);
                    const int32_t sway = (core::sinFull(uint16_t(swayPhase - k * 9000)) >> 14) * dt / 16; // up to 2 Q8 a step
                    j.node[t][k][0] = int16_t(x + vx + gx + ((-d.dy * sway) >> 15));
                    j.node[t][k][1] = int16_t(y + vy + gy + ((d.dx * sway) >> 15));
                }
                // Two passes of distance constraints, from the anchor down:
                // each node is pulled back to one pixel from its parent.
                for (uint8_t it = 0; it < 2; ++it)
                {
                    int32_t px = axQ, py = ayQ;
                    for (uint8_t k = 0; k < kNodes; ++k)
                    {
                        int32_t x = j.node[t][k][0], y = j.node[t][k][1];
                        const int32_t ddx = x - px, ddy = y - py;
                        const int32_t len = int32_t(core::hypot32(ddx, ddy));
                        if (len > 0)
                        {
                            x = px + ddx * kSegment / len;
                            y = py + ddy * kSegment / len;
                        }
                        j.node[t][k][0] = int16_t(x);
                        j.node[t][k][1] = int16_t(y);
                        px = x;
                        py = y;
                    }
                }
                // Draw: pale glowing strands, fading to the tips, brighter
                // where the pulse is. A Wu line spreads them over two pixels,
                // so they need to start bright to survive the lamp's gamma.
                int32_t px = axQ, py = ayQ;
                for (uint8_t k = 0; k < kNodes; ++k)
                {
                    const int32_t x = j.node[t][k][0], y = j.node[t][k][1];
                    const int32_t dist = abs(int32_t(k + 1) * 256 - pulsePos);
                    const int32_t boost = dist < 256 ? (256 - dist) * 55 >> 8 : 0;
                    // Dimmer than the bell, so the dome reads as the body
                    // and the strands as what trails behind it.
                    const auto v = uint8_t(190 - k * 24 + boost);
                    core::lineWu(f, px, py, x, y, CHSV(uint8_t(h + 16), 150, v), core::Blend::Add);
                    px = x;
                    py = y;
                }
            }
        }

        // Bell half-width and height, Q8: 3.1 x 2 px relaxed, 2.3 x 2.6 px
        // squeezed - a contraction big enough to see from across the room.
        static int32_t bellRx(uint8_t c) { return 800 - (c * 205 >> 8); }
        static int32_t bellRy(uint8_t c) { return 512 + (c * 160 >> 8); }

        // The bell: a half-ellipse dome on the heading axis, dark inside,
        // bright at the rim and along the opening. Integer per pixel over its
        // bounding box.
        static void bell(core::Frame& f, const Jelly& j, uint8_t c, uint8_t h)
        {
            const Frame2 d = dirOf(j.heading);
            const auto ox = int32_t(j.x * 256.0f), oy = int32_t(j.y * 256.0f);
            const int32_t rx = bellRx(c), ry = bellRy(c);
            const int32_t irx = (256 << 8) / rx, iry = (256 << 8) / ry;
            const uint8_t glow = uint8_t(225 + (c * 30 >> 8)); // a squeeze brightens it a little
            const int32_t x0 = core::q8Floor(ox) - 4, y0 = core::q8Floor(oy) - 4;
            for (int32_t py = y0; py <= y0 + 8; ++py)
                for (int32_t px = x0; px <= x0 + 8; ++px)
                {
                    if (py < 0 || py >= f.height()) continue;
                    const int32_t dx = core::q8(px) - ox, dy = core::q8(py) - oy;
                    const int32_t u = (dx * d.dx + dy * d.dy) >> 15; // along the heading
                    const int32_t w = (dy * d.dx - dx * d.dy) >> 15; // across
                    if (u < -96) continue;
                    const int32_t un = (u * iry) >> 8, wn = (w * irx) >> 8; // 256 = on the ellipse
                    const int32_t e = (un * un + wn * wn) >> 8;
                    if (e > 310) continue;
                    // A glowing dome: a bright pale rim over a lit, tinted
                    // body, a bright line along the opening and a glowing
                    // core. An outline over a dark body was lost at 16 px:
                    // the rim alone read as a crown of dots, not a bell.
                    int32_t a = e < 256 ? 110 : 0;
                    const int32_t rim = 300 - abs(e - 250) * 4;
                    if (rim > 0) a += rim;
                    if (e < 256)
                    {
                        const int32_t margin = 220 - abs(u) * 4;
                        if (margin > 0) a += margin;
                        if (e < 90 && u > 64) a += 90;
                    }
                    if (u < 0) a = a * (u + 96) / 96; // soft cut below the opening
                    if (a <= 0) continue;
                    const uint8_t sat = uint8_t(e > 200 || u < 64 ? 120 : 220); // pale glowing edges, tinted body
                    CRGB col = CHSV(h, sat, glow);
                    col.nscale8_video(uint8_t(a > 255 ? 255 : a));
                    f.at(uint8_t(core::wrapX(px)), uint8_t(py)) += col;
                }
        }

        // The deep: dark blue, a touch lighter above, and marine snow sinking.
        void background(core::Frame& f, uint16_t dtMs)
        {
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                const CRGB c(0, uint8_t(4 + y / 2), uint8_t(16 + y * 3 / 2));
                for (uint8_t x = 0; x < f.width(); ++x) f.at(x, y) = c;
            }
            drift_ = uint16_t(drift_ + dtMs * 5);
            for (uint8_t i = 0; i < kSnow; ++i)
            {
                int16_t* s = snow_[i];
                s[1] = int16_t(s[1] - ((dtMs * (40 + i * 6)) >> 7)); // 0.3-0.7 px/s
                if (s[1] < -128)
                {
                    s[1] = 16 * 256;
                    s[0] = int16_t(random16(16 * 256));
                }
                const core::Q8 x = s[0] + ((int32_t(core::isin8(uint8_t((drift_ >> 6) + i * 40))) - 128) >> 1);
                core::pointWu(f, x, s[1], CRGB(14, 16, 20), core::Blend::Add);
            }
        }

        Jelly jellies_[kMaxJellies];
        int16_t snow_[kSnow][2] = {};
        uint16_t drift_ = 0;
    };
}

REGISTER_EFFECT(Jellyfish, "Медузы", Water)
