// Flow: glowing particles drift along an invisible, slowly changing noise
// field and draw silky streamlines, like a wind map. Each particle reads the
// field's direction where it stands and moves that way; the field itself
// evolves, so the streams bend, merge and part. New particles enter where
// the current flows in, so they follow lanes across the matrix instead of
// popping up in the middle of nowhere.
//
// The lamp is a tube: the field is noise sampled on a ring (column x is an
// angle), so it is continuous across the joint, and a mote that crosses it
// comes back on the other side. Motes enter and leave only at the top and
// the bottom; one that has to start elsewhere fades in.
//
// «Вихри пламени» and «Разноцветные вихри» are SottNick's whirls on the same
// field: faster motes with shorter streaks, born on the bottom rim, in flame
// colours or coloured by the way they fly.
//
// After Aurora's PatternFlowField (MIT), rewritten.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Flash.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Palettes.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    constexpr uint8_t kMaxParticles = 32;
    constexpr int32_t kMargin = 2 * 256;
    constexpr uint8_t kFirePalette = 6; // «Огонь» in core/Palettes // noise is sampled at y + margin, so a mote just off the edge reads its own field

    struct Mote
    {
        int16_t x, y;  // Q8 px
        uint16_t life; // ms left; respawns at 0, so nothing piles up in a sink of the field
        uint8_t in;    // fade-in, 0..255: a mote born away from an edge does not pop up
    };

    struct Flow final : core::Effect
    {
        PARAM(count, "Частицы", 8, kMaxParticles, 12);
        PARAM(speed, "Скорость", 1, 100, 55);
        PARAM(scale, "Масштаб", 1, 100, 30);
        PARAM(change, "Изменчивость", 1, 100, 40);
        PARAM(tail, "Шлейф", 1, 100, 85);
        PARAM(palette, "Палитра", core::Select{core::paletteOptions(), 0});
        PARAM(mode, "Режим", core::Select{FSTR("Поток;Вихри пламени;Разноцветные вихри"), 1});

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
                // Field evolution, noise units per ms in Q12: ~0.04 to ~2.3
                // cells a second. Up to 1 cell a second the streams bent so
                // slowly that the whole slider looked the same for a minute.
                zRate_ = uint32_t(core::sliderMapF(changeSeen_, 0.01f, 0.6f) * 4096.0f + 0.5f);
                // Fade per 16 ms in Q4: down to 1/16 of a level, so 100 keeps
                // whole streamlines.
                fadeQ4_ = uint16_t(core::sliderMapF(int16_t(101 - tailSeen_), 8.0f, 320.0f));
            }
            // Noise units per pixel: small scale = big, lazy swirls (a third
            // of a noise cell round the lamp: near-parallel lanes), large =
            // tight eddies (seven cells round).
            const auto sc = uint16_t(6 + (int32_t(scale) - 1) * 114 / 99);
            z_ += zRate_ * dtMs;
            const auto z = uint16_t(z_ >> 12);
            const uint8_t hue = uint8_t(hue_.advance(dtMs, 30) >> 8);
            const uint8_t w = f.width();
            const uint8_t h = f.height();
            const uint8_t md = uint8_t(mode);
            const bool whirl = md != 0;
            // Whirls: motes four times as fast, streaks fading six times as
            // fast, so a streak is about as long as a flow's, but lively.
            const int32_t pace = whirl ? pxPerSec_ * 4 : pxPerSec_;

            // The fade accumulates in sixteenths of a level, so a long trail
            // fades by one level every few frames instead of not at all.
            fadeAcc_ += uint32_t(fadeQ4_) * (whirl ? 6u : 1u) * dtMs / 16;
            if (fadeAcc_ >= 16)
            {
                const uint32_t whole = fadeAcc_ >> 4;
                f.fade(uint8_t(whole > 255 ? 255 : whole));
                fadeAcc_ &= 15;
            }

            // Flame whirls draw from the fire palette, whatever is chosen.
            const core::PaletteRef p = core::palette(md == 1 ? kFirePalette : uint8_t(palette));
            const uint8_t n = uint8_t(count);
            const uint16_t sim = dtMs > 50 ? 50 : dtMs;
            for (uint8_t i = 0; i < n && i < kMaxParticles; ++i)
            {
                Mote& m = motes_[i];
                if (fresh_ || m.life == 0)
                {
                    respawn(m, w, h, whirl);
                    continue;
                }
                const uint8_t a = angle(m.x, m.y, sc, z, whirl);
                const int16_t ox = m.x;
                const int16_t oy = m.y;
                // One expression, so a slow mote keeps its exact heading
                // instead of being rounded to a few directions.
                m.x = int16_t(core::wrapQ8(m.x + (int32_t(core::icos8(a)) - 128) * pace * sim / 128000));
                m.y = int16_t(m.y + (int32_t(core::isin8(a)) - 128) * pace * sim / 128000);

                const bool off = m.y < -256 || m.y > h * 256;
                if (off || m.life <= dtMs)
                {
                    m.life = 0;
                    continue;
                }
                m.life = uint16_t(m.life - dtMs);

                // Fade out before dying; births are at the edge, where a mote
                // appearing reads as flowing in.
                uint8_t out = m.life < 600 ? uint8_t(m.life * 255 / 600) : 255;
                m.in = uint8_t(m.in > 255 - dtMs / 2 ? 255 : m.in + dtMs / 2); // ~0.5 s
                if (m.in < out) out = m.in;
                // Skip the dark end of a linear palette: an invisible mote.
                uint8_t idx = uint8_t(48 + scale8(uint8_t(i * 21 + hue), 207));
                // Whirls are coloured by the way they fly: flame from deep
                // red to yellow, the multicoloured ones round the palette.
                if (md == 1) idx = uint8_t(90 + scale8(a, 150));
                if (md == 2) idx = uint8_t(a + hue);
                const CRGB c = p(idx, out);
                // From where it was, the short way round the joint.
                const int16_t sx = int16_t(m.x - core::dxWrapQ8(m.x - ox));
                if (sx != m.x || oy != m.y) core::lineWu(f, sx, oy, m.x, m.y, c, core::Blend::Max);
                core::pointWu(f, m.x, m.y, c, core::Blend::Max);
            }
            fresh_ = false;
        }

    private:
        static constexpr uint16_t kLifeMin = 3000;
        static constexpr uint16_t kLifeSpan = 3000;

        // Twice the noise as the angle: inoise8 rarely leaves 40..215, and
        // doubling covers every direction. x is an angle round the lamp: the
        // ring in the noise plane has a circumference of 16 columns x sc, so
        // neighbouring columns are sc apart as on a flat field, and the
        // circle's centre drifts with time instead of a third axis.
        // (core::CylNoise does the same per whole column; a mote needs it at
        // its subpixel x.) A whirl takes the noise once, turned so that its
        // middle points up: inoise8 crowds round 128, so whirls mostly rise
        // and curl, as the original's flames did.
        static uint8_t angle(int32_t x, int32_t y, uint16_t sc, uint16_t z, bool whirl)
        {
            const auto turn = uint16_t(core::wrapQ8(x) << 4); // 16 columns = 65536
            const int32_t radius = int32_t(uint32_t(core::kCylWidth) * sc * 10430u >> 16);
            const auto nu = uint16_t(32768 + z + ((radius * core::icos16(turn)) >> 15));
            const auto nv = uint16_t(32768 + (z >> 1) + ((radius * core::isin16(turn)) >> 15));
            const auto ny = uint16_t((y + kMargin) * sc / 256);
            const uint8_t n = inoise8(nu, nv, ny);
            return whirl ? uint8_t(n - 64) : uint8_t(n * 2);
        }

        // Anywhere round the lamp, faded in: a tube has no side for the
        // current to come in from, and edge births only at the top and the
        // bottom crowd the rims with motes crawling along them. Whirls are
        // the exception: born on the bottom rim, as the original's were, fast
        // enough to leave it at once, and faded in quicker.
        static void respawn(Mote& m, uint8_t w, uint8_t h, bool whirl)
        {
            m.x = int16_t(random16(uint16_t(w * 256)));
            m.y = whirl ? int16_t(0) : int16_t(random16(uint16_t(h * 256)));
            m.in = whirl ? 160 : 0;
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
