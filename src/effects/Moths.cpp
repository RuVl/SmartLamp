// Moths: bright moths sitting on the lamp's glass, now and then taking off
// on a fluttering, looping flight round the tube and settling again. With
// «Лампа с мотыльками» the lamp itself glows a soft colour and the moths are
// dark shapes on it, as moths gather on a lit shade at night.
//
// A moth in flight keeps a heading that turns at a rate it changes every so
// often - loops one way, then the other - and its wings beat: its brightness
// (or, on the lit lamp, its shadow) pulses a few times a second. It flies
// through the joint of the tube and turns back from the top and the bottom.
// When its flight is over it lands where its position comes within an
// eighth of a pixel of a whole one, so it settles crisply on a single LED
// without a visible jump.
//
// Idea: SottNick's «Мотыльки» and «Лампа с мотыльками». Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Flash.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    constexpr uint8_t kMaxMoths = 32;

    struct Moth
    {
        int16_t x, y;     // Q8 px; x is folded round the lamp
        uint16_t heading; // 65536 = a full turn
        int16_t turn;     // heading change, units per 16 ms
        uint16_t timer;   // ms left of sitting, or of flying before it may land
        uint8_t pace;     // flight speed, of the slider's
        uint8_t hue;
        uint8_t flap;     // wing-beat phase offset
        bool flying;
    };

    struct Moths final : core::Effect
    {
        PARAM(mode, "Режим", core::Select{FSTR("Мотыльки;Лампа с мотыльками"), 0});
        PARAM(count, "Количество", 1, kMaxMoths, 20);
        PARAM(speed, "Скорость", 1, 100, 45);
        PARAM(color, "Цвет лампы", core::Color{0xFFB060});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (Moth& m : moths_)
            {
                m.x = int16_t(random8(f.width()) << 8);
                m.y = int16_t(random8(f.height()) << 8);
                m.hue = random8();
                m.flap = random8();
                m.flying = false;
                m.timer = random16(4000); // staggered, so they do not all take off at once
            }
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const int16_t sp = speed;
            if (sp != speedSeen_)
            {
                speedSeen_ = sp;
                // Flight, Q8 px a second for an average moth; and how long
                // things take, x256 (sitting, flying, turning change with it).
                fly_ = uint16_t(core::sliderMapF(sp, 1.2f, 12.0f) * 256.0f);
                tempo_ = uint16_t(core::sliderMapF(sp, 0.4f, 2.5f) * 256.0f);
            }
            const uint16_t dt = dtMs > 100 ? 100 : dtMs;
            const auto game = uint16_t((uint32_t(dt) * tempo_) >> 8); // the moths' own clock
            const uint16_t beat = flap_.advance(dt, 7000);           // wings, 7 beats a second

            const bool lamp = uint8_t(mode) == 1;
            if (lamp)
                f.fill(color.rgb());
            else
                f.fade(core::dtFade(dtMs, 150)); // a short blur behind a flying moth

            const uint8_t n = uint8_t(count) < kMaxMoths ? uint8_t(count) : kMaxMoths;
            const int32_t top = int32_t(f.height() - 1) << 8;
            for (uint8_t i = 0; i < n; ++i)
            {
                Moth& m = moths_[i];
                step(m, dt, game, top);

                // Wings: a moth in flight pulses between ~40 % and full; one
                // that sits is still.
                uint8_t bri = 255;
                if (m.flying) bri = core::osc8(uint16_t(beat + (m.flap << 8)), 90, 255);
                if (lamp)
                    shadow(f, m.x, m.y, bri);
                else
                {
                    // Twice a Wu dot's light: a moth between four LEDs would
                    // otherwise show as four quarter-bright ones.
                    const CRGB c = CHSV(m.hue, 230, bri);
                    core::pointWu(f, m.x, m.y, c);
                    core::pointWu(f, m.x, m.y, c);
                }
            }
        }

    private:
        void step(Moth& m, uint16_t dt, uint16_t game, int32_t top)
        {
            if (!m.flying)
            {
                if (m.timer > game)
                {
                    m.timer = uint16_t(m.timer - game);
                    return;
                }
                // Take off: a random heading, pace and loop.
                m.flying = true;
                m.heading = random16();
                m.pace = random8(110, 255);
                newTurn(m);
                m.timer = uint16_t(1500 + random16(4500));
                return;
            }

            // Fly: the heading turns, and every so often the turn changes -
            // tight loops, wide arcs, one way and the other.
            m.heading = uint16_t(m.heading + int32_t(m.turn) * game / 16);
            if (random8() < 6) newTurn(m);
            const int32_t v = (int32_t(fly_) * m.pace) >> 8; // Q8 px/s
            const auto dx = int32_t(int64_t(v) * core::icos16(m.heading) * dt / (32768 * 1000));
            const auto dy = int32_t(int64_t(v) * core::isin16(m.heading) * dt / (32768 * 1000));
            m.x = int16_t(core::wrapQ8(m.x + dx));
            int32_t y = m.y + dy;
            // Off the top or the bottom: back the way it came, mirrored.
            if (y < 0 || y > top)
            {
                y = y < 0 ? -y : 2 * top - y;
                m.heading = uint16_t(-int32_t(m.heading));
            }
            m.y = int16_t(y);

            if (m.timer > game)
            {
                m.timer = uint16_t(m.timer - game);
                return;
            }
            // Flight over: land on the next LED it passes close to.
            const uint8_t fx = core::q8Frac(m.x + 32), fy = core::q8Frac(m.y + 32);
            if (fx < 64 && fy < 64)
            {
                m.x = int16_t(core::wrapQ8((m.x + 128) & ~0xFF));
                m.y = int16_t((m.y + 128) & ~0xFF);
                m.flying = false;
                m.timer = uint16_t(800 + random16(4000));
            }
        }

        static void newTurn(Moth& m)
        {
            // Up to ~1.5 turns a second; tight loops are rarer than arcs.
            const int16_t r = int16_t(random8()) - 128;
            m.turn = int16_t((int32_t(r) * abs(r)) / 10);
        }

        // A dark moth on the lit lamp: the light it covers is taken away,
        // shared over the four LEDs round it as a Wu dot would share light.
        static void shadow(const core::Frame& f, core::Q8 x, core::Q8 y, uint8_t dark)
        {
            const uint8_t fx = core::q8Frac(x), fy = core::q8Frac(y);
            const int32_t x0 = core::q8Floor(x), y0 = core::q8Floor(y);
            const uint16_t w[4] = {uint16_t((256 - fx) * (256 - fy)), uint16_t(fx * (256 - fy)), uint16_t((256 - fx) * fy),
                                   uint16_t(fx * fy)};
            for (uint8_t k = 0; k < 4; ++k)
            {
                const int32_t yy = y0 + (k >> 1);
                if (yy < 0 || yy >= f.height()) continue;
                // Twice the share, as for a bright moth: a moth between LEDs
                // is still a dark spot, not four faint greys.
                const uint32_t share = (uint32_t(w[k]) * dark) >> 15;
                const auto cover = uint8_t(share > 255 ? 255 : share);
                CRGB& p = f.at(uint8_t(core::wrapX(x0 + (k & 1))), uint8_t(yy));
                p.nscale8(uint8_t(255 - cover));
            }
        }

        Moth moths_[kMaxMoths] = {};
        core::Phase flap_;
        uint16_t fly_ = 256;
        uint16_t tempo_ = 256;
        int16_t speedSeen_ = -1;
    };
}

REGISTER_EFFECT(Moths, "Мотыльки", Particles)
