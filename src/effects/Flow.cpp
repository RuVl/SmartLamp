// Flow: glowing particles drift along an invisible, slowly changing noise
// field and draw silky streamlines, like a wind map. Each particle reads the
// field's direction where it stands and moves that way; the field itself
// evolves, so the streams bend, merge and part.
//
// After Aurora's PatternFlowField (MIT), rewritten.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kMaxParticles = 32;

    struct Mote
    {
        int16_t x, y; // Q8 px
        uint8_t life; // respawns at 0, so nothing piles up in a sink of the field
    };

    struct Flow final : core::Effect
    {
        PARAM(count, "Частицы", 8, kMaxParticles, 16);
        PARAM(speed, "Скорость", 1, 100, 55);
        PARAM(scale, "Масштаб", 1, 100, 40);
        PARAM(change, "Изменчивость", 1, 100, 40);
        PARAM(tail, "Шлейф", 1, 100, 60);
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 8});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (Mote& m : motes_) respawn(m);
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (speed != speedSeen_ || change != changeSeen_ || tail != tailSeen_)
            {
                speedSeen_ = speed;
                changeSeen_ = change;
                tailSeen_ = tail;
                pxPerSec_ = uint16_t(core::sliderMapF(speedSeen_, 1.0f, 10.0f) * 256.0f);
                // Field evolution, in 16-bit noise phase (65536 = 256 cells).
                zRate_ = int32_t(core::sliderMapF(changeSeen_, 0.5f, 12.0f) + 0.5f);
                // Trails are a length, so faster motes may fade faster.
                fade_ = uint8_t(core::sliderMapF(int16_t(101 - tailSeen_), 1.0f, 20.0f) + 0.5f);
            }
            // Noise cells per pixel: small scale = big, lazy swirls.
            const auto sc = uint16_t(10 + (int32_t(scale) - 1) * 70 / 99);
            const uint16_t z = z_.advance(dtMs, zRate_);
            const uint8_t hue = uint8_t(hue_.advance(dtMs, 30) >> 8);

            f.fade(core::dtFade(dtMs, fade_));
            const core::PaletteRef p = core::palette(uint8_t(palette));
            const uint8_t n = uint8_t(count);
            const int32_t step = int32_t(pxPerSec_) * dtMs / 1000; // Q8 px this frame at full speed
            for (uint8_t i = 0; i < n && i < kMaxParticles; ++i)
            {
                Mote& m = motes_[i];
                // Twice the noise as the angle: inoise8 rarely leaves 40..215,
                // and doubling covers every direction.
                const uint8_t a = uint8_t(inoise8(uint16_t(m.x * sc / 256), uint16_t(m.y * sc / 256), z) * 2);
                const int16_t ox = m.x;
                const int16_t oy = m.y;
                m.x = int16_t(m.x + (int32_t(cos8(a)) - 128) * step / 128);
                m.y = int16_t(m.y + (int32_t(sin8(a)) - 128) * step / 128);

                // Life counts 60 fps frames.
                const uint8_t drop = uint8_t(dtMs > 4000 ? 255 : (dtMs + 8) / 16);
                const bool off = m.x < -256 || m.x > 16 * 256 || m.y < -256 || m.y > 16 * 256;
                if (off || m.life <= drop)
                {
                    respawn(m);
                    continue;
                }
                m.life = uint8_t(m.life - drop);

                // Fade in at birth and out at death, so respawning is not a pop.
                const uint8_t edge = m.life < 64 ? uint8_t(m.life * 4) : 255;
                const uint8_t born = m.life > 190 ? uint8_t((255 - m.life) * 4) : 255;
                const CRGB c = p(uint8_t(i * 8 + hue), scale8(edge, born));
                if (ox != m.x || oy != m.y) core::lineWu(f, ox, oy, m.x, m.y, c, core::Blend::Max);
                core::pointWu(f, m.x, m.y, c, core::Blend::Max);
            }
        }

    private:
        static void respawn(Mote& m)
        {
            m.x = int16_t(random16(16 * 256));
            m.y = int16_t(random16(16 * 256));
            m.life = random8(160, 255); // frames: 2.7..4.2 s
        }

        Mote motes_[kMaxParticles] = {};
        core::Phase z_;
        core::Phase hue_;
        int32_t zRate_ = 1;
        uint16_t pxPerSec_ = 0;
        int16_t speedSeen_ = -1;
        int16_t changeSeen_ = -1;
        int16_t tailSeen_ = -1;
        uint8_t fade_ = 8;
    };
}

REGISTER_EFFECT(Flow, "Поток", Particles)
