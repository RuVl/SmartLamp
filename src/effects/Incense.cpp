// Incense: a stick with a breathing orange tip; a thin laminar thread of
// smoke rises from it and a few pixels up starts to curl and break into
// wisps that dissolve towards the top. "Чернила" turns it upside down: drops
// of coloured ink fall into water and bloom downwards.
//
// Smoke is particles advected by curl noise - the curl of a noise field is
// divergence-free, so the particles swirl like a fluid instead of jittering.
// Each is a Wu dot on a slowly fading frame, so their trails merge into
// ribbons. Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/FrameOps.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kParticles = 48;
    constexpr uint8_t kStickX = 7;
    constexpr uint8_t kTipY = 3; // stick in rows 0..2, glowing tip in row 3

    struct Incense final : core::Effect
    {
        PARAM(turb, "Сквозняк", 1, 100, 55);
        PARAM(rate, "Густота", 1, 100, 50);
        PARAM(mode, "Режим", core::Select{FSTR("Благовония;Чернила"), 0});
        PARAM(hue, "Оттенок", core::Hue{150});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (Particle& p : parts_) p.age = 255;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (dtMs > 50) dtMs = 50;
            configure();
            const bool ink = uint8_t(mode) == 1;
            if (ink != inkSeen_)
            {
                inkSeen_ = ink;
                f.clear();
                for (Particle& p : parts_) p.age = 255;
                dropClock_ = 60000; // the first drop falls at once
            }
            flow_ += uint32_t(dtMs) * 3; // the air itself drifts slowly
            clock_ += dtMs;

            // Trails: fade a little, then add this frame's particles. Ink
            // lingers longer in water than smoke in air.
            f.fade(core::dtFade(dtMs, ink ? 6 : 8));
            // A touch of blur softens the ribbons into wisps and clouds.
            core::blur2d(f, ink ? 12 : 16);
            if (ink)
                dropInk(dtMs);
            else
                emitSmoke(dtMs);
            move(f, dtMs, ink);
            if (!ink) stick(f);
        }

    private:
        struct Particle
        {
            int16_t x, y; // Q8 px
            int8_t vx, vy; // own velocity, px/s x8 (ink drops are thrown, smoke is not)
            uint8_t age;   // 255 = free
            uint8_t hue;
        };

        void configure()
        {
            const int16_t t = turb;
            const int16_t r = rate;
            if (t == turbSeen_ && r == rateSeen_) return;
            turbSeen_ = t;
            rateSeen_ = r;
            turbAmp_ = uint16_t(51 + (461 * (t - 1)) / 99); // x256: 0.2 .. 2
            // "Густота" is what the eye sees as thicker smoke: more particles
            // (3..11 a second - 11 fills the pool for their 4.4 s life), a
            // wider thread and brighter wisps. Past the pool, more particles
            // would add nothing under Max.
            emitRate_ = uint16_t(core::sliderMapF(r, 3.0f, 11.0f) * 256.0f);
            spread_ = uint8_t(16 + (112 * (r - 1)) / 99); // half width at the tip, Q8 px: 0.06 .. 0.5
            smokeBri_ = uint8_t(170 + (85 * (r - 1)) / 99);
            dropEvery_ = uint16_t(core::sliderMapF(r, 4000.0f, 600.0f));
        }

        Particle* freeSlot()
        {
            for (Particle& p : parts_)
                if (p.age == 255) return &p;
            return nullptr;
        }

        void emitSmoke(uint16_t dtMs)
        {
            emitAcc_ += uint32_t(emitRate_) * dtMs;
            while (emitAcc_ >= 256000)
            {
                emitAcc_ -= 256000;
                Particle* p = freeSlot();
                if (p == nullptr) break;
                p->x = int16_t(core::q8(kStickX) + int16_t(random8(uint8_t(spread_ * 2))) - spread_);
                p->y = int16_t(core::q8(kTipY) + 64);
                p->vx = 0;
                p->vy = 0;
                p->age = 0;
                p->hue = uint8_t(hue);
            }
        }

        // A drop every 4..0.6 s by "Густота": a burst of particles at
        // a random place along the top, thrown down and spreading. Drops
        // vary around "Оттенок" so that neighbours differ.
        void dropInk(uint16_t dtMs)
        {
            dropClock_ += dtMs;
            if (dropClock_ < dropEvery_) return;
            dropClock_ = 0;
            const auto x0 = int16_t(core::q8(3) + random16(uint16_t(core::q8(10))));
            dropHue_ = uint8_t(uint8_t(hue) + random8(80) - 40);
            for (uint8_t i = 0; i < 20; ++i)
            {
                Particle* p = freeSlot();
                if (p == nullptr) break;
                p->x = int16_t(x0 + int16_t(random8(128)) - 64);
                p->y = int16_t(core::q8(15) + random8(128));
                p->vx = int8_t(int16_t(random8(64)) - 32);
                p->vy = int8_t(-24 - int16_t(random8(40)));
                p->age = 0;
                p->hue = uint8_t(dropHue_ + random8(16));
            }
        }

        void move(core::Frame& f, uint16_t dtMs, bool ink)
        {
            const auto t = uint16_t(flow_ >> 2);
            const uint8_t w = f.width();
            const uint8_t h = f.height();
            // Age per frame, with the remainder carried: smoke lives ~4.5 s,
            // ink ~8 s.
            ageAcc_ += uint16_t(dtMs * (ink ? 32 : 60));
            const auto ageStep = uint8_t(ageAcc_ >> 10);
            ageAcc_ &= 1023;
            for (Particle& p : parts_)
            {
                if (p.age == 255) continue;
                // Curl of a noise field: the derivative of the stream function
                // across the flow. Samples half a pixel either side.
                constexpr uint16_t kScale = 40; // noise units per px
                const auto nx = uint16_t((int32_t(p.x) * kScale) >> 8);
                const auto ny = uint16_t((int32_t(p.y) * kScale) >> 8);
                constexpr uint16_t kHalf = kScale; // one pixel either side
                const int16_t dpdy = int16_t(inoise8(nx, uint16_t(ny + kHalf), t)) - inoise8(nx, uint16_t(ny - kHalf), t);
                const int16_t dpdx = int16_t(inoise8(uint16_t(nx + kHalf), ny, t)) - inoise8(uint16_t(nx - kHalf), ny, t);

                // Laminar near the source, turbulent from ~2 px above it and
                // fully so by 7 px: a smoothstep of the distance travelled.
                int32_t above = ink ? (core::q8(15) - p.y) : (p.y - core::q8(kTipY));
                if (above < 0) above = 0;
                int32_t mix = ink ? 256 : (above < core::q8(2) ? 0 : (above > core::q8(7) ? 256 : ((above - core::q8(2)) * 256) / core::q8(5)));
                mix = (mix * mix * (768 - 2 * mix)) >> 16; // smoothstep, 0..256

                // Velocities in Q8 px per second.
                int32_t vx = (int32_t(dpdy) * 60 * int32_t(turbAmp_) >> 8) * mix >> 8;
                int32_t vy = (-int32_t(dpdx) * 60 * int32_t(turbAmp_) >> 8) * mix >> 8;
                vx += int32_t(p.vx) * 32;
                vy += int32_t(p.vy) * 32;
                // Buoyancy: smoke leaves the tip at ~3 px/s and slows to half
                // that as it mixes with the air.
                if (!ink) vy += core::q8(3) - ((core::q8(1.5) * mix) >> 8);
                else
                {
                    // Thrown ink slows in the water and then sinks gently.
                    p.vx = int8_t(p.vx - p.vx * int16_t(dtMs) / 200);
                    p.vy = int8_t(p.vy - (p.vy + 14) * int16_t(dtMs) / 300);
                }
                p.x = int16_t(p.x + (vx * dtMs) / 1000);
                p.y = int16_t(p.y + (vy * dtMs) / 1000);
                p.age = p.age + ageStep >= 255 ? 255 : uint8_t(p.age + ageStep);
                if (p.x < -256 || p.x > int16_t(core::q8(w)) || p.y < -256 || p.y > int16_t(core::q8(h))) p.age = 255;
                if (p.age == 255) continue;

                // Brightness falls as 1 - age^2: a particle stays bright for
                // most of its life and goes out near the end. Smoke is a
                // pale tint of the hue, ink is saturated.
                const uint8_t life = uint8_t(255 - scale8(p.age, p.age));
                const uint8_t bri = scale8(life, ink ? 220 : smokeBri_);
                const CRGB c = CHSV(p.hue, ink ? 230 : 55, 255);
                // Max, not Add: a slow particle redraws the same pixels every
                // frame, and adding would burn the thread out to white. The
                // fade behind it is what draws the ribbon.
                core::pointWu(f, p.x, p.y, CRGB(c).nscale8(bri), core::Blend::Max);
            }
        }

        // The stick and its tip, which breathes as the ember is fed by air.
        void stick(core::Frame& f)
        {
            const uint8_t n = inoise8(uint16_t(clock_ / 2), 4242);
            const uint8_t v = uint8_t(120 + scale8(n, 135));
            // The ember lights a warm patch of the wall around it - the only
            // light this effect gives a room. Max, so it sits under the smoke
            // without piling up frame after frame.
            for (int8_t dy = -5; dy <= 5; ++dy)
                for (int8_t dx = -5; dx <= 5; ++dx)
                {
                    const int8_t x = int8_t(kStickX + dx);
                    const int8_t y = int8_t(kTipY + dy);
                    if (x < 0 || y < 0 || x >= f.width() || y >= f.height()) continue;
                    const uint8_t d2 = uint8_t(dx * dx + dy * dy);
                    if (d2 > 28) continue;
                    const auto g = uint8_t((uint16_t(v) * 16) / (8 + d2 * 4) / 5);
                    CRGB& px = f.at(uint8_t(x), uint8_t(y));
                    const CRGB warm(g, uint8_t(g / 3), uint8_t(g / 16));
                    px.r = px.r > warm.r ? px.r : warm.r;
                    px.g = px.g > warm.g ? px.g : warm.g;
                    px.b = px.b > warm.b ? px.b : warm.b;
                }
            for (uint8_t y = 0; y < kTipY; ++y) f.at(kStickX, y) = CRGB(28, 10, 3);
            f.at(kStickX, kTipY) = CRGB(v, uint8_t(v / 4), 0);
        }

        Particle parts_[kParticles] = {};
        uint32_t flow_ = 0;
        uint32_t clock_ = 0;
        uint32_t emitAcc_ = 0;
        uint16_t dropClock_ = 0;
        uint16_t ageAcc_ = 0;
        uint16_t emitRate_ = 256;
        uint16_t dropEvery_ = 2000;
        uint16_t turbAmp_ = 256;
        int16_t turbSeen_ = -1;
        int16_t rateSeen_ = -1;
        uint8_t dropHue_ = 0;
        uint8_t spread_ = 20;
        uint8_t smokeBri_ = 200;
        bool inkSeen_ = false;
    };
}

REGISTER_EFFECT(Incense, "Благовония", Flame)
