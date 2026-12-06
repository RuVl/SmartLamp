// Picasso: coloured points drift over the lamp and are joined by lines - in
// pairs, as one broken line, or as circles - on a canvas that is blurred every
// tick, so the strokes smear into a painterly wash of colour. Every twenty
// seconds each point picks a new colour and slides to it.
//
// «Геометрический вальс» is a mode here: four points on Lissajous paths, every
// one joined to every other, grey dots at the corners - a tetrahedron that
// keeps turning itself inside out.
//
// Ideas: SottNick's «Пикассо» (after FireLamp's EffectPicasso by obliterator)
// and FireLamp's «Геометрический вальс» (ldirko's F_lying). Own
// implementation.
//
// The lamp is a tube. On a flat panel the points bounced off four walls; here
// they bounce off the top and the bottom only, and swing round the lamp on
// sines within one turn of it, a turn that itself slowly revolves. A line
// joins its two points the way they actually lie - never the short way round,
// which would flip to the other side of the lamp the moment two points came
// half a turn apart - and the drawing carries it through the joint.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/Flash.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMaxPoints = 12;
    constexpr uint8_t kW = MATRIX_WIDTH;
    constexpr uint8_t kH = MATRIX_HEIGHT;
    constexpr core::Q8 kTop = core::q8(kH - 1);
    constexpr uint32_t kRecolourMs = 20000;
    // Half the swing round the lamp: a point covers all but the last column.
    constexpr core::Q8 kSwing = core::q8((MATRIX_WIDTH - 1) / 2.0);

    struct Point
    {
        core::Phase xs; // swing round the lamp
        core::Phase ys; // the waltz's vertical swing
        int16_t rate; // mHz of the swing round, signed
        int16_t y; // Q8
        int16_t vy; // Q8 px per second at pace 1
        uint8_t hue;
        uint8_t target;
    };

    // The waltz's rates in 5 mHz at pace 1: the original's 18, 23, 27, 31 and
    // 20, 26, 15, 27 beats a minute, all a little off each other, so the
    // figure never repeats.
    const uint8_t kWaltzX[4] CORE_PROGMEM = {60, 77, 90, 103};
    const uint8_t kWaltzY[4] CORE_PROGMEM = {67, 87, 50, 90};
    // Its six edges, every corner to every other: (from << 2) | to.
    const uint8_t kEdges[6] CORE_PROGMEM = {0 << 2 | 1, 1 << 2 | 2, 1 << 2 | 3, 2 << 2 | 3, 2 << 2 | 0, 3 << 2 | 0};

    struct Picasso final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 45);
        PARAM(count, "Точки", 2, kMaxPoints, 8);
        PARAM(blur, "Размытие", 1, 100, 60);
        PARAM(mode, "Режим", core::Select{FSTR("Линии;Ломаная;Круги;Геометрический вальс"), 0});
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t i = 0; i < kMaxPoints; ++i) scatter(points_[i], i);
            for (uint8_t i = 0; i < 4; ++i)
            {
                points_[i].ys.set(uint16_t(i * 21845));
            }
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (dtMs > 100) dtMs = 100;
            if (speed != speedSeen_)
            {
                speedSeen_ = speed;
                pace_ = uint16_t(core::sliderMapF(speedSeen_, 0.2f, 4.0f) * 256.0f);
            }
            if (blur != blurSeen_)
            {
                blurSeen_ = blur;
                // Per 33 ms tick (see below): from a crisp stroke to a smear.
                blurAmount_ = uint8_t(core::sliderMap(blurSeen_, 16, 180));
            }
            const int m = int(mode);
            if (m != modeSeen_)
            {
                modeSeen_ = m;
                f.clear();
            }

            const auto t = uint16_t((uint32_t(dtMs) * pace_) >> 8); // ms of pace-1 time
            const uint8_t n = uint8_t(count);
            if (m == 3) advanceWaltz(t);
            else move(t, n);
            recolour(dtMs);
            const auto hue = uint8_t(hue_.advance(t, 40) >> 8);

            // The canvas: lines only smear (with a faint fade, or the blur,
            // which loses light only at the top and the bottom, fills the
            // tube); the other modes fade fast and leave short trails.
            const uint8_t fade = m == 0 ? 6 : (m == 3 ? uint8_t(core::sliderMap(blurSeen_, 60, 8)) : 40);
            f.fade(core::dtFade(dtMs, fade));
            // blur2d is most of the frame's cost; on a 33 ms tick it costs
            // half and the wash looks the same.
            blurMs_ = uint16_t(blurMs_ + dtMs);
            if (blurMs_ >= 33)
            {
                blurMs_ = blurMs_ >= 99 ? 0 : uint16_t(blurMs_ - 33);
                // The waltz keeps its lines crisp: a light blur, as in the
                // original.
                core::blur2d(f, m == 3 ? uint8_t(blurAmount_ >> 2) : blurAmount_);
            }

            const core::PaletteRef p = core::palette(uint8_t(palette));
            const core::Q8 turn = core::Q8((uint32_t(turn_.advance(t, 15)) * kW) >> 8);
            if (m == 3)
            {
                waltz(f, p, hue, turn);
                return;
            }
            core::Q8 xs[kMaxPoints];
            for (uint8_t i = 0; i < n; ++i)
                xs[i] = turn + kSwing + core::q8Sin(points_[i].xs.get(), kSwing);
            if (m == 1)
            {
                for (uint8_t i = 0; i + 1 < n; ++i)
                    core::lineWu(f, xs[i], points_[i].y, xs[i + 1], points_[i + 1].y, p(points_[i].hue), core::Blend::Max);
                return;
            }
            for (uint8_t i = 0; i + 1 < n; i += 2)
            {
                const Point& a = points_[i];
                const Point& b = points_[i + 1];
                if (m == 0)
                {
                    core::lineWu(f, xs[i], a.y, xs[i + 1], b.y, p(a.hue), core::Blend::Max);
                    continue;
                }
                // A circle round one point of the pair, as wide as half the
                // way to the other.
                core::Q8 r = core::Q8(core::hypot32(xs[i + 1] - xs[i], b.y - a.y) / 2);
                if (r < core::q8(1)) r = core::q8(1);
                if (r > core::q8(6)) r = core::q8(6);
                core::circleWu(f, xs[i], a.y, r, p(a.hue), core::Blend::Max);
            }
        }

    private:
        static void scatter(Point& pt, uint8_t i)
        {
            pt.xs.set(random16());
            // 0.05..0.12 Hz round, either way: the swing crosses the lamp in
            // four to ten seconds at pace 1.
            pt.rate = int16_t((50 + random8(70)) * ((i & 1) ? -1 : 1));
            pt.y = int16_t(random16(kTop));
            // 1.5..4 px a second up or down.
            pt.vy = int16_t((384 + random16(640)) * (random8() & 1 ? -1 : 1));
            pt.hue = uint8_t(i * 37 + random8(16));
            pt.target = pt.hue;
        }

        void move(uint16_t t, uint8_t n)
        {
            for (uint8_t i = 0; i < n; ++i)
            {
                Point& pt = points_[i];
                pt.xs.advance(t, pt.rate);
                int32_t y = pt.y + (int32_t(pt.vy) * t) / 1000;
                // Off the top and the bottom - the lamp's only edges.
                if (y < 0)
                {
                    y = -y;
                    pt.vy = int16_t(-pt.vy);
                }
                else if (y > kTop)
                {
                    y = 2 * kTop - y;
                    pt.vy = int16_t(-pt.vy);
                }
                pt.y = int16_t(y);
            }
        }

        // Every twenty seconds a new colour for every point, reached over
        // about two seconds the short way round the colour wheel.
        void recolour(uint16_t dtMs)
        {
            recolourMs_ += dtMs;
            if (recolourMs_ >= kRecolourMs)
            {
                recolourMs_ = 0;
                // Spread round the wheel from a random start, so the
                // strokes never all come out in two colours.
                const uint8_t base = random8();
                for (uint8_t i = 0; i < kMaxPoints; ++i) points_[i].target = uint8_t(base + i * 37 + random8(16));
            }
            glideMs_ = uint16_t(glideMs_ + dtMs);
            while (glideMs_ >= 8)
            {
                glideMs_ = uint16_t(glideMs_ - 8);
                for (auto& pt : points_)
                {
                    const auto d = int8_t(pt.target - pt.hue);
                    if (d > 0) ++pt.hue;
                    else if (d < 0) --pt.hue;
                }
            }
        }

        void waltz(core::Frame& f, const core::PaletteRef& p, uint8_t hue, core::Q8 turn)
        {
            // Like the other modes, the figure swings within one turn of the
            // lamp, so it is as wide as the original's square panel.
            constexpr core::Q8 kLo = core::q8(0.5);
            constexpr core::Q8 kHi = core::q8(kH - 1.5);
            core::Q8 x[4];
            core::Q8 y[4];
            for (uint8_t i = 0; i < 4; ++i)
            {
                x[i] = turn + kSwing + core::q8Sin(points_[i].xs.get(), kSwing);
                y[i] = core::oscQ8(points_[i].ys.get(), kLo, kHi);
            }
            for (uint8_t e = 0; e < 6; ++e)
            {
                const uint8_t ab = CORE_READ_BYTE(&kEdges[e]);
                const uint8_t a = ab >> 2;
                const uint8_t b = ab & 3;
                core::lineWu(f, x[a], y[a], x[b], y[b], p(uint8_t(hue + e * 32), 200), core::Blend::Over);
            }
            for (uint8_t i = 0; i < 4; ++i) core::pointWu(f, x[i], y[i], CRGB(60, 60, 60));
        }

        // The waltz's own swings, kept on the first four points' phases.
        void advanceWaltz(uint16_t t)
        {
            for (uint8_t i = 0; i < 4; ++i)
            {
                points_[i].xs.advance(t, int32_t(CORE_READ_BYTE(&kWaltzX[i])) * 5);
                points_[i].ys.advance(t, int32_t(CORE_READ_BYTE(&kWaltzY[i])) * 5);
            }
        }

        Point points_[kMaxPoints] = {};
        core::Phase hue_;
        core::Phase turn_;
        uint32_t recolourMs_ = 0;
        int16_t speedSeen_ = -1;
        int16_t blurSeen_ = -1;
        int modeSeen_ = -1;
        uint16_t pace_ = 256; // Q8
        uint16_t blurMs_ = 0;
        uint16_t glideMs_ = 0;
        uint8_t blurAmount_ = 80;
    };
}

REGISTER_EFFECT(Picasso, "Пикассо", Geometry)
