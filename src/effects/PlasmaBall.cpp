// Plasma globe: a white-violet core, crackling filaments wandering out to the
// glass, hot pink spots where they touch it, faint gas and a rim. Now and then
// a "finger" touches the glass and every filament swings over and fuses into
// one thick white-hot arc; «Палец» puts the owner's finger there instead.
//
// Filaments are polylines from the core to the rim, bent sideways by noise
// that is zero at both ends, so they stay anchored while they writhe. They
// repel each other, as the real ones do, which keeps them spread round the
// globe. Drawn twice: once dim and blurred (the glow in the gas), once sharp.
// Own implementation (idea: WLED Plasmaball, ORIG #5).

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/Fixed.h"
#include "core/Flash.h"
#include "core/Osc.h"
#include "core/Polar.h"
#include "core/Registry.h"

namespace
{
    // More than 8 on 16x16 is a tangle in which no filament reads.
    constexpr uint8_t kMaxFilaments = 8;
    constexpr uint8_t kPoints = 7; // per filament, core to glass
    constexpr core::Q8 kC = core::q8(7.5);
    constexpr core::Q8 kInner = core::q8(1.4);
    constexpr core::Q8 kOuter = core::q8(7.0);
    // sin(pi * k / 6): the sideways bend is zero at the core and at the glass.
    const uint8_t kEnvelope[kPoints] CORE_PROGMEM = {0, 128, 222, 255, 222, 128, 0};

    // Distance of point k from the centre, core to glass, evenly spaced.
    struct Radii
    {
        int16_t r[kPoints];
    };
    constexpr Radii makeRadii()
    {
        Radii t{};
        for (uint8_t k = 0; k < kPoints; ++k) t.r[k] = int16_t(kInner + ((kOuter - kInner) * k) / (kPoints - 1));
        return t;
    }
    alignas(4) const Radii kRadii CORE_PROGMEM = makeRadii();

    // FastLED's blur1d along one line given by its strip indices: a pixel
    // keeps 255 - amount and seeps amount/2 into each neighbour, in place.
    void blurLine(CRGB* px, const uint16_t* idx, uint8_t n, uint8_t keep, uint8_t seep)
    {
        uint8_t cr = 0, cg = 0, cb = 0; // what the previous pixel seeps on
        for (uint8_t i = 0; i < n; ++i)
        {
            CRGB& p = px[idx[i]];
            const uint8_t sr = scale8(p.r, seep), sg = scale8(p.g, seep), sb = scale8(p.b, seep);
            if (i > 0)
            {
                CRGB& q = px[idx[i - 1]];
                q.r = qadd8(q.r, sr);
                q.g = qadd8(q.g, sg);
                q.b = qadd8(q.b, sb);
            }
            p.r = qadd8(scale8(p.r, keep), cr);
            p.g = qadd8(scale8(p.g, keep), cg);
            p.b = qadd8(scale8(p.b, keep), cb);
            cr = sr;
            cg = sg;
            cb = sb;
        }
    }

    // core::blur2d, the same arithmetic, at a third of the cost: each line's
    // strip indices are looked up once instead of three at() calls per pixel,
    // and the colour maths is inline. It was 40 % of this effect's frame.
    // TODO(helpers): core::blur2d could do the same for every effect.
    void blurFrame(const core::Frame& f, fract8 amount)
    {
        constexpr uint8_t kLine = MATRIX_WIDTH > MATRIX_HEIGHT ? MATRIX_WIDTH : MATRIX_HEIGHT;
        const uint8_t keep = uint8_t(255 - amount);
        const uint8_t seep = uint8_t(amount >> 1);
        const uint8_t w = f.width() < kLine ? f.width() : kLine;
        const uint8_t h = f.height() < kLine ? f.height() : kLine;
        CRGB* px = f.raw();
        uint16_t idx[kLine];
        for (uint8_t y = 0; y < h; ++y)
        {
            for (uint8_t x = 0; x < w; ++x) idx[x] = f.xy(x, y);
            blurLine(px, idx, w, keep, seep);
        }
        for (uint8_t x = 0; x < w; ++x)
        {
            for (uint8_t y = 0; y < h; ++y) idx[y] = f.xy(x, y);
            blurLine(px, idx, h, keep, seep);
        }
    }

    struct PlasmaBall final : core::Effect
    {
        PARAM(count, "Разряды", 1, 100, 50);
        PARAM(nerve, "Нервность", 1, 100, 40);
        PARAM(hue, "Оттенок", core::Hue{200});
        PARAM(touch, "Касание", core::Switch{true});
        PARAM(finger, "Палец", core::Joystick{core::Joystick::Spring});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t i = 0; i < kMaxFilaments; ++i) spawn(fil_[i], uint16_t(i * (65536 / kMaxFilaments)));
            touchClock_ = 0;
            nextTouch_ = uint16_t(6000 + random16(8000));
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (dtMs > 60) dtMs = 60;
            configure();
            const uint8_t n = n_;

            // Noise clock for the writhing, and a faster one for the flicker.
            wiggle_ += uint32_t(wiggleRate_) * dtMs;
            flicker_ += uint32_t(dtMs) * 20;

            const bool touching = fingerDown(dtMs);
            steer(n, dtMs, touching);

            // Bend every filament once; both passes below draw the same
            // points. int16_t Q8 holds +-128 px, the globe is 16.
            int16_t pts[kMaxFilaments][kPoints][2];
            for (uint8_t i = 0; i < n; ++i) bend(i, pts[i]);
            // Segment colours at full value. CHSV at value v is exactly these
            // scaled by scale8_video(v, v), so each filament scales them
            // instead of converting HSV per segment.
            for (uint8_t k = 1; k < kPoints; ++k)
                seg_[k] = CHSV(uint8_t(uint8_t(hue) + k * 4), uint8_t(240 - k * 15), 255);

            gas(f);
            // Glow: the filaments drawn dim, then smeared out into the gas.
            for (uint8_t i = 0; i < n; ++i) drawFilament(f, i, pts[i], 90, false);
            blurFrame(f, 90);
            // The filaments themselves, sharp, on top.
            for (uint8_t i = 0; i < n; ++i) drawFilament(f, i, pts[i], 255, true);
            core_(f, touching);
        }

    private:
        struct Filament
        {
            uint16_t theta; // direction from the core, 65536 = full turn
            int16_t omega;  // angular speed, units per 16 ms
            uint8_t bri;    // fades in after a re-strike, out before one
            uint8_t seed;   // its own slice of the noise field
            bool dying;     // going out, to strike again elsewhere
        };

        void configure()
        {
            const int16_t c = count;
            const int16_t v = nerve;
            if (c == countSeen_ && v == nerveSeen_) return;
            countSeen_ = c;
            nerveSeen_ = v;
            n_ = uint8_t(3 + ((c - 1) * (kMaxFilaments - 3) + 49) / 99);
            // Noise units x4096 per ms: 1 is a slow sway, 100 a nervous
            // crackle that still moves each bend by under a pixel a frame.
            // The x4096 keeps the slow end of the slider from rounding to
            // the same one or two whole steps.
            wiggleRate_ = uint16_t(core::sliderMapF(v, 0.3f, 4.0f) * 6.0f * 256.0f);
            amp_ = uint16_t(256 + (512 * (v - 1)) / 99); // Q8 px: 1..3
        }

        static void spawn(Filament& fl, uint16_t theta)
        {
            fl.theta = theta;
            fl.omega = 0;
            fl.bri = 0;
            fl.seed = random8();
            fl.dying = false;
        }

        // The finger on the glass. «Палец» pushed off centre puts it where it
        // points; centred, the auto finger rests on the glass for 3 s every
        // 15-25 s at a random place, if «Касание» is on.
        bool fingerDown(uint16_t dtMs)
        {
            const int8_t jx = finger.x();
            const int8_t jy = finger.y();
            bool down = false;
            if (int16_t(jx) * jx + int16_t(jy) * jy > 30 * 30)
            {
                fingerAngle_ = core::angle16(jx, jy);
                down = true;
                touchClock_ = 0; // the auto finger waits its full turn after
            }
            else if (touch.on())
            {
                touchClock_ += dtMs;
                down = touchClock_ >= nextTouch_ && touchClock_ < uint32_t(nextTouch_) + 3000;
                if (touchClock_ >= nextTouch_ && touchClock_ - dtMs < nextTouch_)
                    fingerAngle_ = random16();
                if (touchClock_ >= uint32_t(nextTouch_) + 3000)
                {
                    touchClock_ = 0;
                    nextTouch_ = uint16_t(15000 + random16(10000));
                }
            }
            else
                touchClock_ = 0;
            // The pull builds over ~300 ms and lets go as fast.
            const uint16_t step = uint16_t(dtMs * 255 / 300);
            grip_ = down ? uint8_t(grip_ + step > 255 ? 255 : grip_ + step) : uint8_t(grip_ > step ? grip_ - step : 0);
            return grip_ > 0;
        }

        void steer(uint8_t n, uint16_t dtMs, bool touching)
        {
            for (uint8_t i = 0; i < n; ++i)
            {
                Filament& fl = fil_[i];
                // A random walk of the angular speed, damped, plus a push away
                // from close neighbours: the filaments spread round the globe.
                int32_t push = int32_t(random8()) - 128;
                for (uint8_t j = 0; j < n; ++j)
                {
                    if (j == i) continue;
                    const auto d = int16_t(fl.theta - fil_[j].theta);
                    const int32_t ad = d < 0 ? -d : d;
                    if (ad < 9000) push += (d < 0 ? -1 : 1) * ((9000 - ad) >> 6);
                }
                int32_t om = fl.omega + ((push * dtMs) >> 6);
                om -= (om * int32_t(dtMs)) >> 6; // drag
                if (om > 400) om = 400;
                if (om < -400) om = -400;
                fl.omega = int16_t(om);
                fl.theta = uint16_t(fl.theta + ((om * dtMs) >> 4));

                // A touch drags every filament towards the finger, harder the
                // longer it rests there.
                if (touching)
                {
                    const auto d = int16_t(fingerAngle_ - fl.theta);
                    fl.theta = uint16_t(fl.theta + ((int32_t(d) * grip_ * dtMs) >> 15));
                }

                // Now and then one goes out, over ~80 ms rather than in one
                // frame, and strikes again elsewhere.
                if (!touching && !fl.dying && random16() < uint16_t(dtMs * 12)) fl.dying = true;
                const uint16_t out = uint16_t(dtMs * 3);
                if (fl.dying)
                {
                    if (fl.bri > out)
                        fl.bri = uint8_t(fl.bri - out);
                    else
                        spawn(fl, random16());
                }
                else if (fl.bri < 255)
                    fl.bri = uint8_t(fl.bri + dtMs * 2 > 255 ? 255 : fl.bri + dtMs * 2);
            }
        }

        // Faint violet gas inside the glass, a little brighter towards the
        // core, and the glass itself as a thin rim.
        void gas(core::Frame& f)
        {
            // Full-value colour scaled by hand: CHSV at a low value goes
            // through FastLED's dimming curve and comes out nearly black.
            const CRGB tint = CHSV(uint8_t(hue), 230, 255);
            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const uint8_t r = core::polarRadius(x, y); // 16 per px
                    uint8_t v = 0;
                    if (r < 120) v = uint8_t(8 + ((120 - r) >> 3));
                    // Rim at 7.5 px: a one-pixel tent.
                    const int16_t dr = int16_t(r) - 120;
                    const int16_t adr = dr < 0 ? -dr : dr;
                    if (adr < 16) v = qadd8(v, uint8_t((16 - adr) * 2));
                    f.at(x, y) = CRGB(scale8(tint.r, v), scale8(tint.g, v), scale8(tint.b, v));
                }
        }

        // The filament's points, core to glass, bent sideways by noise.
        void bend(uint8_t i, int16_t (&pt)[kPoints][2]) const
        {
            const Filament& fl = fil_[i];
            const auto t = uint16_t(wiggle_ >> 12);
            // q8Sin/q8Cos of theta and of the perpendicular, which is the same
            // pair swapped: one sine and one cosine per filament instead of
            // four per point, and 32-bit products (the 64-bit ones are a
            // library call on the LX106).
            const int32_t sn = core::sinFull(fl.theta);
            const int32_t cs = core::sinFull(uint16_t(fl.theta + 16384));
            for (uint8_t k = 0; k < kPoints; ++k)
            {
                const int32_t r = int16_t(FL_PGM_READ_WORD_NEAR(&kRadii.r[k]));
                const uint8_t env = CORE_READ_BYTE(&kEnvelope[k]);
                // Zero at the core and at the glass: no noise needed there.
                int32_t off = 0;
                if (env != 0)
                {
                    const int32_t wob = (int32_t(inoise8(uint16_t(fl.seed * 97 + k * 110), t, uint16_t(i * 1000))) - 128) * 2;
                    off = (wob * env * int32_t(amp_)) >> 15;
                }
                // The perpendicular is theta + 90 degrees: its cosine is
                // -sin(theta) and its sine cos(theta).
                pt[k][0] = int16_t(kC + ((r * cs) >> 15) + ((off * -sn) >> 15));
                pt[k][1] = int16_t(kC + ((r * sn) >> 15) + ((off * cs) >> 15));
            }
        }

        void drawFilament(core::Frame& f, uint8_t i, const int16_t (&pt)[kPoints][2], uint8_t level, bool sharp)
        {
            const Filament& fl = fil_[i];
            const uint8_t h = uint8_t(hue);
            // Smooth flicker, 70..100 %: random per frame would strobe.
            const uint8_t flick = uint8_t(180 + scale8(inoise8(uint16_t(i * 211), uint16_t(flicker_ >> 4)), 75));
            const uint8_t bri = scale8(scale8(flick, fl.bri), level);
            const uint8_t v = bri == 255 ? 255 : scale8_video(bri, bri);

            core::Q8 px = 0;
            core::Q8 py = 0;
            for (uint8_t k = 0; k < kPoints; ++k)
            {
                const core::Q8 x = pt[k][0];
                const core::Q8 y = pt[k][1];
                if (k > 0)
                {
                    // Violet at the core turning pink-white towards the glass.
                    const CRGB& full = seg_[k];
                    const CRGB c(scale8(full.r, v), scale8(full.g, v), scale8(full.b, v));
                    core::lineWu(f, px, py, x, y, c, core::Blend::Add);
                }
                px = x;
                py = y;
            }
            if (sharp)
            {
                // Where it touches the glass: a hot pink spot.
                core::discWu(f, px, py, core::q8(0.7), CHSV(uint8_t(h + 20), 120, scale8(bri, 230)), core::Blend::Add);
            }
        }

        // The electrode: a white-hot centre in a violet halo. Under a touch it
        // flares, and so does the spot on the glass under the finger.
        void core_(core::Frame& f, bool touching)
        {
            const uint8_t h = uint8_t(hue);
            const uint8_t flare = touching ? scale8(grip_, 80) : 0;
            core::discWu(f, kC, kC, core::q8(2.2), CHSV(h, 200, uint8_t(110 + flare)), core::Blend::Add);
            core::discWu(f, kC, kC, core::q8(1.1), CHSV(h, 60, 255), core::Blend::Add);
            if (touching)
            {
                const core::Q8 x = kC + core::q8Cos(fingerAngle_, core::q8(7.0));
                const core::Q8 y = kC + core::q8Sin(fingerAngle_, core::q8(7.0));
                core::discWu(f, x, y, core::q8(1.2), CHSV(uint8_t(h + 24), 80, grip_), core::Blend::Add);
            }
        }

        Filament fil_[kMaxFilaments] = {};
        CRGB seg_[kPoints]; // segment colours at full value, this frame
        uint32_t wiggle_ = 0;
        uint32_t flicker_ = 0;
        uint32_t touchClock_ = 0;
        uint16_t nextTouch_ = 10000;
        uint16_t fingerAngle_ = 0;
        uint16_t wiggleRate_ = 2560;
        uint16_t amp_ = 512;
        int16_t countSeen_ = -1;
        int16_t nerveSeen_ = -1;
        uint8_t n_ = 6;
        uint8_t grip_ = 0;
    };
}

REGISTER_EFFECT(PlasmaBall, "Плазменный шар", Light)
