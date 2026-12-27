// A wireframe cube tumbling in 3D while it glides around the lamp - round
// and round it, through the joint as anywhere else, since a tube has no side
// walls - bouncing off the top and bottom and changing colour on every
// bounce. Twelve anti-aliased
// edges, the near ones bright and the far ones dim and shifted in hue, so the
// depth reads even on 16x16.
//
// All integer: rotation in Q15 from core::isin16, vertices and the projection
// in Q8, eight divisions a frame for the perspective.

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
    struct Cube final : core::Effect
    {
        // Keys and ranges are those of the flat square this effect used to
        // be, so an owner's saved settings keep their meaning.
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(size, "Размер", 1, 5, 3);
        PARAM(trail, "Шлейф", core::Switch{false});

        void begin(core::Frame& f) override
        {
            f.clear();
            cx_ = core::q8(f.width() - 1) / 2;
            cy_ = core::q8(f.height() - 1) / 2;
            // A heading well away from the axes, so it visits the whole lamp.
            dx_ = int16_t(random8(90, 166));
            dy_ = int16_t(random8(90, 166));
            if (random8() & 1) dx_ = int16_t(-dx_);
            if (random8() & 1) dy_ = int16_t(-dy_);
            hue_ = target_ = uint8_t(random8(9) * 28);
            // Start already turned, so the first frame is a cube and not a square.
            rx_.acc = 0x15000000u;
            ry_.acc = 0x2A000000u;
            rz_.acc = 0x0C000000u;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const int16_t sp = speed;
            if (sp != speedSeen_)
            {
                speedSeen_ = sp;
                // Glide, Q8 px/s: 0.5 px/s at 1, ~1.6 at the default, 10 at 100.
                // Slower than the old square: a 10 px cube has 6 px to roam.
                pace_ = core::sliderMap(sp, 128, 2560);
                // Tumble, mHz on the fastest axis: a turn in 33 s at 1, 9 s at
                // the default, 1.3 s at 100.
                spin_ = core::sliderMap(sp, 30, 750);
            }

            // Three incommensurate rates, so the tumble never repeats exactly.
            const uint16_t ax = rx_.advance(dtMs, int32_t(spin_));
            const uint16_t ay = ry_.advance(dtMs, int32_t(spin_) * 7 / 10);
            const uint16_t az = rz_.advance(dtMs, int32_t(spin_) * 9 / 20);

            // Half an edge: 2 px at size 1 up to 4 px at 5; ~10 px across at 3.
            const int32_t h = 384 + int32_t(uint8_t(size)) * 128;
            project(h, ax, ay, az);

            int32_t minY = INT32_MAX, maxY = INT32_MIN;
            for (uint8_t i = 0; i < 8; ++i)
            {
                minY = py_[i] < minY ? py_[i] : minY;
                maxY = py_[i] > maxY ? py_[i] : maxY;
            }

            // Round the lamp it just goes on; the lines wrap at the joint.
            cx_ = core::wrapQ8(cx_ + move(int32_t(dx_) * pace_ / 181, dtMs));
            cy_ += move(int32_t(dy_) * pace_ / 181, dtMs);
            // The extent changes as the cube turns, so the top and bottom are
            // checked against the projected corners every frame.
            bounce(cy_, dy_, -minY, core::q8(f.height() - 1) - maxY);

            // The new colour after a bounce blends in over ~0.3 s instead of
            // switching in one frame.
            hueMs_ = uint16_t(hueMs_ + dtMs);
            while (hueMs_ >= 4 && hue_ != target_)
            {
                hueMs_ = uint16_t(hueMs_ - 4);
                hue_ = uint8_t(hue_ + (int8_t(target_ - hue_) > 0 ? 1 : -1));
            }
            if (hue_ == target_) hueMs_ = 0;

            if (trail.on())
            {
                // A ghost of the last quarter second or so, shorter when faster
                // so it stays a trail and does not fill the cube in.
                f.fade(core::dtFade(dtMs, uint8_t(14 + pace_ / 64)));
            }
            else
            {
                f.clear();
            }

            // Depth runs -R..R with R = h * sqrt(3); far edges are dim and
            // drift towards the next hue, near ones are full colour.
            const int32_t r = h * 443 / 256;
            const core::Blend mode = trail.on() ? core::Blend::Max : core::Blend::Add;
            // Vertex i sits at (bit0, bit1, bit2) of i mapped to -h/+h, so an
            // edge joins i to i with one more bit set: 3 axes x 4 = 12 edges.
            for (uint8_t bit = 1; bit < 8; bit = uint8_t(bit << 1))
            {
                for (uint8_t a = 0; a < 8; ++a)
                {
                    if (a & bit) continue;
                    const uint8_t b = uint8_t(a | bit);
                    const int32_t z = (pz_[a] + pz_[b]) / 2; // + is towards the viewer
                    int32_t t = (z + r) * 255 / (2 * r);
                    t = t < 0 ? 0 : (t > 255 ? 255 : t);
                    const CHSV c(uint8_t(hue_ + 64 - t / 4), uint8_t(255 - t / 5), uint8_t(60 + t * 195 / 255));
                    // Add lights the corners where three edges meet; over a
                    // trail it would pile up to white, so there it is Max.
                    core::lineWu(f, cx_ + px_[a], cy_ + py_[a], cx_ + px_[b], cy_ + py_[b], c, mode);
                }
            }
        }

    private:
        // Rotates the unit cube scaled by h and projects it in perspective
        // onto px_/py_ (Q8 offsets from the centre), keeping depth in pz_.
        void project(int32_t h, uint16_t ax, uint16_t ay, uint16_t az)
        {
            const int32_t sx = core::isin16(ax), cxa = core::icos16(ax);
            const int32_t sy = core::isin16(ay), cya = core::icos16(ay);
            const int32_t sz = core::isin16(az), cza = core::icos16(az);
            // Camera at 7 half-edges: near corners ~1.3x, far ~0.8x, enough to
            // read as solid without the far face shrinking to a dot.
            const int32_t d = h * 7;
            for (uint8_t i = 0; i < 8; ++i)
            {
                int32_t x = (i & 1) ? h : -h;
                int32_t y = (i & 2) ? h : -h;
                int32_t z = (i & 4) ? h : -h;
                // Rz, then Ry, then Rx; Q15 sines, so >> 15.
                int32_t t = (x * cza - y * sz) >> 15;
                y = (x * sz + y * cza) >> 15;
                x = t;
                t = (x * cya + z * sy) >> 15;
                z = (z * cya - x * sy) >> 15;
                x = t;
                t = (y * cxa - z * sx) >> 15;
                z = (y * sx + z * cxa) >> 15;
                y = t;
                const int32_t k = (d << 8) / (d - z); // Q8 scale
                px_[i] = (x * k) >> 8;
                py_[i] = (y * k) >> 8;
                pz_[i] = z;
            }
        }

        // Q8 px at `perSecond` Q8 px/s over dtMs, dithered so a crawl adds up.
        static int32_t move(int32_t perSecond, uint16_t dtMs)
        {
            const int32_t d = perSecond * dtMs;
            const int32_t r = random16(1000);
            return d >= 0 ? (d + r) / 1000 : -((r - d) / 1000);
        }

        // Keeps the centre within [lo, hi], turning back at the top or the
        // bottom. When the cube is taller than the lamp (size 5 at its
        // tallest) it just centres.
        void bounce(int32_t& pos, int16_t& dir, int32_t lo, int32_t hi)
        {
            if (lo > hi)
            {
                pos = (lo + hi) / 2;
                return;
            }
            if (pos < lo)
            {
                pos = lo;
                if (dir < 0) { dir = int16_t(-dir); recolour(); }
            }
            else if (pos > hi)
            {
                pos = hi;
                if (dir > 0) { dir = int16_t(-dir); recolour(); }
            }
        }

        // One of nine evenly spaced hues, never the same one again.
        void recolour()
        {
            uint8_t h;
            do h = uint8_t(random8(9) * 28); while (h == target_);
            target_ = h;
        }

        core::Phase rx_, ry_, rz_;
        core::Q8 cx_ = 0; // centre
        core::Q8 cy_ = 0;
        core::Q8 px_[8] = {}; // projected corners, relative to the centre
        core::Q8 py_[8] = {};
        int32_t pz_[8] = {};
        int16_t dx_ = 0; // direction, |dx|, |dy| ~ 90..166
        int16_t dy_ = 0;
        uint16_t pace_ = 0;
        uint16_t spin_ = 0;
        uint16_t hueMs_ = 0;
        int16_t speedSeen_ = -1;
        uint8_t hue_ = 0;
        uint8_t target_ = 0;
    };
}

REGISTER_EFFECT(Cube, "Блуждающий кубик", Geometry)
