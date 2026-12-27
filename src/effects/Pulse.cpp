// Pulse: rings swell from random points on the lamp, brightest at the rim
// with a faint glow inside that dies first, and fade away once they reach
// their size, while the next one is already growing somewhere else.
//
// Idea: SottNick's «Пульс», «Радужный пульс» and «Белый пульс» (after Stefan
// Petrick's PULSE, mod by PalPalych) - three variants of one effect, here a
// «Режим». Own implementation: the originals drew whole-pixel rings one radius
// per tick; these rings grow continuously and are shaded per pixel by
// distance. Flat filled discs, tried first, read as blobs: the originals'
// pulse is a ring.
//
// The lamp is a cylinder: a pulse may start anywhere round it, and its
// distances across the lamp go the short way (core::dxWrapQ8), so a disc near
// the joint is round on both sides of it.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Fixed.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    constexpr uint8_t kMaxPulses = 4;
    constexpr uint8_t kW = MATRIX_WIDTH;
    constexpr uint8_t kH = MATRIX_HEIGHT;

    struct Disc
    {
        core::Q8 x; // centre; x in 0..16 columns, wrapped
        core::Q8 y;
        core::Q8 r; // current radius; below zero the pulse is still waiting its turn
        core::Q8 size; // radius it grows to
        uint8_t hue;
    };

    struct Pulse final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 50);
        PARAM(mode, "Режим", core::Select{FSTR("Цветной;Радужный;Белый"), 0});
        PARAM(count, "Пульсов", 1, kMaxPulses, 2);
        PARAM(size, "Размер", core::Range{2, 8, 4, 7});

        void begin(core::Frame& f) override
        {
            f.clear();
            n_ = 0;
            hue_ = random8();
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (dtMs > 100) dtMs = 100; // a stalled frame should not finish a pulse at once
            const uint8_t n = uint8_t(count);
            if (n != n_) restart(n);

            // Radius growth, px/s. The originals stepped a pixel of radius
            // every 25..90 ms; the default is the calm end of that.
            const auto grow = core::Q8(core::sliderMapF(speed, 2.0f, 36.0f) * 256.0f);
            const uint16_t spin = spin_.advance(dtMs, 900);

            // The afterglow halves over half a pixel of growth whatever the
            // speed: a longer one fills a ring into a disc behind its rim.
            // 57 a frame at the default 8.4 px/s, 16 at speed 1. Capped, so a
            // fast ring still leaves a short trail and does not blink.
            const uint32_t glow = uint32_t(grow) / 40 + 3;
            f.fade(core::dtFade(dtMs, uint8_t(glow > 96 ? 96 : glow)));

            const int m = int(mode);
            for (uint8_t i = 0; i < n_; ++i)
            {
                Disc& d = discs_[i];
                d.r += (grow * dtMs) / 1000;
                if (d.r >= d.size)
                {
                    respawn(d);
                    continue;
                }
                if (d.r > 64) draw(f, d, m, uint8_t(spin >> 8));
            }
        }

    private:
        void restart(uint8_t n)
        {
            n_ = n;
            for (uint8_t i = 0; i < n_; ++i)
            {
                respawn(discs_[i]);
                // Staggered, so the pulses take turns rather than beat together.
                discs_[i].r = -core::Q8((uint32_t(discs_[i].size) * i) / n_);
            }
        }

        void respawn(Disc& d)
        {
            const uint8_t lo = size.lo();
            const uint8_t hi = size.hi();
            d.size = core::q8(int(lo)) + core::Q8(random16(uint16_t((hi - lo + 1) * 256)));
            d.x = core::Q8(random16(kW * 256));
            // Away from the top and the bottom, as in the originals, so most
            // of a disc is on the lamp.
            d.y = core::q8(3) + core::Q8(random16((kH - 6) * 256));
            d.r = 0;
            // Each pulse a new colour, a good step round the wheel from the
            // last so two in a row never look the same.
            hue_ = uint8_t(hue_ + 50 + random8(60));
            d.hue = hue_;
        }

        static void draw(core::Frame& f, const Disc& d, int m, uint8_t spin)
        {
            const core::Q8 r = d.r;
            // 65536 / r: the position within the disc (0..256) without a
            // division per pixel.
            const uint32_t inv = (uint32_t(1) << 24) / uint32_t(r);
            const uint32_t r2 = uint32_t(r) * uint32_t(r);
            // How far the pulse has grown, 0..255. The glow inside the ring
            // goes out as it grows - the middle dies first - and the ring
            // itself fades over the last half, so it does not stop dead.
            const auto age = uint8_t((uint32_t(r) * 255) / uint32_t(d.size));
            const uint8_t inside = scale8(22, uint8_t(255 - age)); // 9 % at the start: a third to the eye
            const uint8_t life = age < 128 ? 255 : uint8_t((255 - age) * 2);
            const CRGB solid = CHSV(d.hue, 255, 255);
            const int32_t y0 = core::q8Floor(d.y - r) + 1;
            const int32_t y1 = core::q8Floor(d.y + r);
            int32_t x0 = core::q8Floor(d.x - r) + 1;
            int32_t x1 = core::q8Floor(d.x + r);
            if (x1 - x0 >= kW) x1 = x0 + kW - 1; // a disc wider than the lamp: each column once
            for (int32_t y = y0 < 0 ? 0 : y0; y <= y1 && y < kH; ++y)
            {
                const core::Q8 dy = core::q8(int(y)) - d.y;
                for (int32_t xx = x0; xx <= x1; ++xx)
                {
                    const auto x = uint8_t(core::wrapX(xx));
                    const core::Q8 dx = core::dxWrapQ8(core::q8(int(x)) - d.x);
                    const auto d2 = uint32_t(dx * dx + dy * dy);
                    if (d2 >= r2) continue; // the bounding box's corners, before the root
                    const uint32_t dist = core::isqrt32(d2);
                    const auto t = uint8_t((dist * inv) >> 16); // 0 centre .. 255 rim
                    // In from the rim, Q8 px: a ring a pixel and a half wide
                    // whatever the radius - wider, and a pulse of radius 3 is
                    // all rim. Its outer edge is soft over 3/4 px, so it
                    // slides through the pixels instead of stepping.
                    const uint32_t in = uint32_t(r) - dist;
                    uint8_t ring;
                    if (in < 192)
                        ring = uint8_t(in * 4 / 3);
                    else if (in < 192 + 192)
                        ring = uint8_t(255 - ((in - 192) * (255 - inside)) / 192);
                    else
                        ring = inside;
                    const uint8_t bri = scale8(ring, life);
                    if (bri == 0) continue;
                    // Full colour, laid over what is there as much as the
                    // ring is bright there: over black that is the ring's
                    // brightness, over an older pulse the new ring covers it
                    // and melts into it inside. Adding or taking the maximum
                    // would mix two colours into a whitish one.
                    CRGB px;
                    if (m == 1)
                        // Rainbow: rings of colour from the centre out, turning.
                        px = CHSV(uint8_t(d.hue + spin - (dist >> 3)), 255, 255);
                    else if (m == 2)
                        // White: a white rim fading to colour inside.
                        px = CHSV(d.hue, uint8_t(255 - t), 255);
                    else
                        px = solid;
                    nblend(f.at(x, uint8_t(y)), px, bri);
                }
            }
        }

        Disc discs_[kMaxPulses] = {};
        core::Phase spin_;
        uint8_t n_ = 0;
        uint8_t hue_ = 0;
    };
}

REGISTER_EFFECT(Pulse, "Пульс", Geometry)
