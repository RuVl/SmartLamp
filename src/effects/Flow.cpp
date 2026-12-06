// Flow: glowing particles drift along an invisible, slowly changing noise
// field and draw silky streamlines, like a wind map. Each particle reads the
// field's direction where it stands and moves that way; the field itself
// evolves, so the streams bend, merge and part. New particles enter where
// the current flows in, so they follow lanes across the matrix instead of
// popping up in the middle of nowhere.
//
// After Aurora's PatternFlowField (MIT), rewritten.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    constexpr uint8_t kMaxParticles = 32;
    constexpr int32_t kMargin = 2 * 256; // noise is sampled at x + margin, so a mote just off the edge reads its own field

    struct Mote
    {
        int16_t x, y;  // Q8 px
        uint16_t life; // ms left; respawns at 0, so nothing piles up in a sink of the field
    };

    struct Flow final : core::Effect
    {
        PARAM(count, "Частицы", 8, kMaxParticles, 12);
        PARAM(speed, "Скорость", 1, 100, 55);
        PARAM(scale, "Масштаб", 1, 100, 30);
        PARAM(change, "Изменчивость", 1, 100, 40);
        PARAM(tail, "Шлейф", 1, 100, 85);
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            fresh_ = true;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (speed != speedSeen_ || change != changeSeen_ || tail != tailSeen_)
            {
                speedSeen_ = speed;
                changeSeen_ = change;
                tailSeen_ = tail;
                pxPerSec_ = int32_t(core::sliderMapF(speedSeen_, 1.0f, 10.0f) * 256.0f);
                // Field evolution, noise units per ms in Q12: ~0.03 to ~1 cell
                // a second, fine enough that the slow end still differs.
                zRate_ = uint32_t(core::sliderMapF(changeSeen_, 0.008f, 0.25f) * 4096.0f + 0.5f);
                // Fade per 16 ms in Q4: down to 1/16 of a level, so 100 keeps
                // whole streamlines.
                fadeQ4_ = uint16_t(core::sliderMapF(int16_t(101 - tailSeen_), 8.0f, 320.0f));
            }
            // Noise units per pixel: small scale = big, lazy swirls.
            const auto sc = uint16_t(8 + (int32_t(scale) - 1) * 60 / 99);
            z_ += zRate_ * dtMs;
            const auto z = uint16_t(z_ >> 12);
            const uint8_t hue = uint8_t(hue_.advance(dtMs, 30) >> 8);
            const uint8_t w = f.width();
            const uint8_t h = f.height();

            // The fade accumulates in sixteenths of a level, so a long trail
            // fades by one level every few frames instead of not at all.
            fadeAcc_ += uint32_t(fadeQ4_) * dtMs / 16;
            if (fadeAcc_ >= 16)
            {
                const uint32_t whole = fadeAcc_ >> 4;
                f.fade(uint8_t(whole > 255 ? 255 : whole));
                fadeAcc_ &= 15;
            }

            const core::PaletteRef p = core::palette(uint8_t(palette));
            const uint8_t n = uint8_t(count);
            const uint16_t sim = dtMs > 50 ? 50 : dtMs;
            for (uint8_t i = 0; i < n && i < kMaxParticles; ++i)
            {
                Mote& m = motes_[i];
                if (fresh_ || m.life == 0)
                {
                    respawn(m, sc, z, w, h);
                    continue;
                }
                const uint8_t a = angle(m.x, m.y, sc, z);
                const int16_t ox = m.x;
                const int16_t oy = m.y;
                // One expression, so a slow mote keeps its exact heading
                // instead of being rounded to a few directions.
                m.x = int16_t(m.x + (int32_t(core::icos8(a)) - 128) * pxPerSec_ * sim / 128000);
                m.y = int16_t(m.y + (int32_t(core::isin8(a)) - 128) * pxPerSec_ * sim / 128000);

                const bool off = m.x < -256 || m.x > w * 256 || m.y < -256 || m.y > h * 256;
                if (off || m.life <= dtMs)
                {
                    m.life = 0;
                    continue;
                }
                m.life = uint16_t(m.life - dtMs);

                // Fade out before dying; births are at the edge, where a mote
                // appearing reads as flowing in.
                const uint8_t out = m.life < 600 ? uint8_t(m.life * 255 / 600) : 255;
                // Skip the dark end of a linear palette: an invisible mote.
                const uint8_t idx = uint8_t(48 + scale8(uint8_t(i * 21 + hue), 207));
                const CRGB c = p(idx, out);
                if (ox != m.x || oy != m.y) core::lineWu(f, ox, oy, m.x, m.y, c, core::Blend::Max);
                core::pointWu(f, m.x, m.y, c, core::Blend::Max);
            }
            fresh_ = false;
        }

    private:
        static constexpr uint16_t kLifeMin = 3000;
        static constexpr uint16_t kLifeSpan = 3000;

        // Twice the noise as the angle: inoise8 rarely leaves 40..215, and
        // doubling covers every direction.
        static uint8_t angle(int32_t x, int32_t y, uint16_t sc, uint16_t z)
        {
            const auto nx = uint16_t((x + kMargin) * sc / 256);
            const auto ny = uint16_t((y + kMargin) * sc / 256);
            return uint8_t(inoise8(nx, ny, z) * 2);
        }

        // A point on the edge where the field flows into the matrix, so the
        // mote travels across it along a lane. A few tries; if the field
        // flows out everywhere it tried, anywhere will do.
        static void respawn(Mote& m, uint16_t sc, uint16_t z, uint8_t w, uint8_t h)
        {
            for (uint8_t attempt = 0; attempt < 10; ++attempt)
            {
                const uint8_t side = random8(4);
                int32_t x, y;
                if (side < 2)
                {
                    x = int32_t(random16(uint16_t(w * 256))) - 128;
                    y = side == 0 ? -128 : h * 256 - 128;
                }
                else
                {
                    y = int32_t(random16(uint16_t(h * 256))) - 128;
                    x = side == 2 ? -128 : w * 256 - 128;
                }
                const uint8_t a = angle(x, y, sc, z);
                const int32_t vx = int32_t(core::icos8(a)) - 128;
                const int32_t vy = int32_t(core::isin8(a)) - 128;
                const bool inward = (side == 0 && vy > 60) || (side == 1 && vy < -60) || (side == 2 && vx > 60) ||
                                    (side == 3 && vx < -60);
                if (inward || attempt == 9)
                {
                    m.x = int16_t(x);
                    m.y = int16_t(y);
                    break;
                }
            }
            if (m.x < -128 || m.y < -128 || m.x > w * 256 || m.y > h * 256)
            {
                m.x = int16_t(random16(uint16_t(w * 256)));
                m.y = int16_t(random16(uint16_t(h * 256)));
            }
            m.life = uint16_t(kLifeMin + random16(kLifeSpan));
        }

        Mote motes_[kMaxParticles] = {};
        core::Phase hue_;
        uint32_t z_ = 0;
        uint32_t zRate_ = 1;
        uint32_t fadeAcc_ = 0;
        int32_t pxPerSec_ = 0;
        uint16_t fadeQ4_ = 32;
        int16_t speedSeen_ = -1;
        int16_t changeSeen_ = -1;
        int16_t tailSeen_ = -1;
        bool fresh_ = true;
    };
}

REGISTER_EFFECT(Flow, "Поток", Particles)
