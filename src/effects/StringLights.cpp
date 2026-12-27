// Fairy lights: a string of bulbs wound round the lamp from the top down,
// sagging between its nails, each bulb living its own slow life.
//
// The bulbs behave like filament ones: a bulb that dims goes down through
// amber to a red ember, one that brightens turns paler. That, and not the
// brightness alone, is what makes it a warm string and not a row of LEDs.
//
// Moods: the painted bulbs of an old Soviet New Year tree, whose four colour
// circuits swell and sink in turn as they did on its relay box, only slowly;
// a plain warm string; and a wave of light running down the wire.
//
// The string has an upper and a lower end and just passes the joint, so there
// is nothing to close: each turn hangs a third of the lamp below the last.
// The wire itself is not drawn: through the shade it is only smudges between
// the bulbs, and their line already says where it goes.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Flash.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    using core::Q8;

    // The wire is wound round the lamp from the top down, so it has two ends
    // and no joint. Along it (Q8 columns, not folded) hang the bulbs.
    constexpr uint8_t kBulbs = 13;
    constexpr Q8 kStep = core::q8(3.5);   // half a step off per turn, so they hang like bricks
    constexpr int32_t kTurn = core::kCylWidth * 256;
    constexpr int32_t kSwag = kTurn / 2;  // two swags to a turn: the front shows one
    constexpr Q8 kNail = core::q8(3.0);

    constexpr uint16_t kOutMs = 9000;   // a bulb going out, staying dark and coming back

    enum Mood : uint8_t { Painted, Warm, Wave };

    // Painted bulbs, each as its bead and its halo: brick, amber, moss, dusty
    // blue. The bead is the filament seen through the lacquer, paler and
    // warmer than the glow the glass throws around; one colour for both looks
    // like a bare LED, whatever the colour.
    const uint8_t kPaint[4][2][3] CORE_PROGMEM = {
        {{240, 52, 12}, {92, 6, 1}},
        {{255, 130, 28}, {84, 30, 1}},
        {{150, 150, 28}, {24, 46, 3}},
        {{104, 104, 128}, {9, 20, 58}},
    };

    CRGB paint(uint8_t circuit, uint8_t part)
    {
        const uint8_t* p = kPaint[circuit][part];
        return CRGB(CORE_READ_BYTE(p), CORE_READ_BYTE(p + 1), CORE_READ_BYTE(p + 2));
    }

    uint8_t hash8(uint16_t v)
    {
        v ^= v << 7;
        v ^= v >> 9;
        v *= 0x2F5B;
        return uint8_t(v ^ (v >> 8));
    }

    // Filament light: an ember when low, pale warm white when full.
    CRGB filament(uint8_t level)
    {
        CRGB c = level < 128 ? blend(CRGB(150, 24, 0), CRGB(255, 96, 12), uint8_t(level * 2))
                             : blend(CRGB(255, 96, 12), CRGB(255, 130, 32), uint8_t((level - 128) * 2));
        return c.nscale8_video(level);
    }

    struct StringLights final : core::Effect
    {
        PARAM(mood, "Настроение", core::Select{FSTR("Старые лампочки;Тёплая;Бегущая волна"), 0});
        PARAM(speed, "Скорость", 1, 100, 40);

        void begin(core::Frame& f) override
        {
            f.clear();
            time_ = uint32_t(random16()) << 12;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const int16_t sp = speed;
            if (sp != speedSeen_)
            {
                speedSeen_ = sp;
                rate_ = core::sliderMap(sp, 14, 420);   // 64 is the pace the periods below are given for
            }
            time_ += uint32_t(rate_) * dtMs;

            const auto m = uint8_t(mood);
            f.clear();
            loose(dtMs);
            for (uint8_t i = 0; i < kBulbs; ++i) bulb(f, i, m);
        }

    private:
        // The phase of a cycle of rate every(seconds). Everything hangs on
        // one clock multiplied by whole rates, so it wraps without a jump.
        [[nodiscard]] uint16_t cycle(uint32_t rate, uint8_t start) const
        {
            return uint16_t((time_ * rate) >> 16) + uint16_t(start << 8);
        }
        static constexpr uint32_t every(uint32_t seconds) { return 67109u / seconds; }

        // Height of the wire `along` from its upper end: it steps down a third
        // of the lamp every turn and sags between the nails.
        static Q8 hang(Q8 along)
        {
            const int32_t t = along & (kSwag - 1);
            const int32_t dip = (t * (kSwag - t)) >> 12;                            // 0..256
            return core::q8(15.2) - along * 5 / 16 - dip * 5 / 2;
        }

        void bulb(const core::Frame& f, uint8_t i, uint8_t m) const
        {
            const uint8_t h = hash8(uint16_t(i * 37 + 11));
            // Two breaths of unrelated length: their sum never repeats and
            // no two bulbs share it.
            const uint8_t a = core::wave8(cycle(every(9) + h * 12u, h));
            const uint8_t b = core::wave8(cycle(every(23) + h * 5u, uint8_t(h * 3)));
            const auto life = uint8_t((a * 5u + b * 3u) >> 3);

            uint8_t level;
            CRGB c;
            CRGB halo;
            if (m == Painted)
            {
                // Not simply i & 3: that would hang one colour under another.
                const auto circuit = uint8_t((i * 5 / 4) & 3);
                const uint8_t turn = core::wave8(cycle(every(16), uint8_t(circuit * 64)));
                level = uint8_t(46 + scale8(turn, 160) + scale8(life, 49));
                if (i == 4 || i == 9) level = scale8(level, 150);   // old bulbs are never all alike
                level = dimmed(i, level);
                c = paint(circuit, 0).nscale8_video(level);
                halo = paint(circuit, 1).nscale8_video(level);
            }
            else
            {
                if (m == Wave)
                {
                    // Two waves of unrelated length and speed: the light
                    // gathers and thins out as it runs, and never repeats.
                    const uint8_t crest = core::wave8(uint16_t(cycle(every(14), 0) - i * (65536u / 9)));
                    const uint8_t swell = core::wave8(uint16_t(cycle(every(37), 0) - i * (65536u / 21)));
                    level = uint8_t(48 + scale8(scale8(crest, crest), uint8_t(110 + scale8(swell, 76))) + scale8(life, 20));
                }
                else
                    level = uint8_t(60 + scale8(life, 195));
                level = dimmed(i, level);
                c = filament(level);
                halo = CRGB(c).nscale8_video(64);
            }

            // The string stirs as if someone had just walked past.
            const Q8 along = Q8(i) * kStep + kStep / 2;
            const Q8 sway = core::q8Sin(cycle(every(7), uint8_t(i * 20)), 50);
            glow(f, kNail + along + sway, hang(along), c, halo);
        }

        // Now and then one bulb goes out, as if its contact were loose, and
        // comes back: three seconds down, three dark, three up.
        void loose(uint16_t dtMs)
        {
            outMs_ = outMs_ > dtMs ? uint16_t(outMs_ - dtMs) : 0;
            if (outMs_ > 0) return;
            outAt_ = kBulbs;
            restMs_ = restMs_ > dtMs ? uint16_t(restMs_ - dtMs) : 0;
            if (restMs_ > 0) return;
            restMs_ = random16(25000, 65000);
            outMs_ = kOutMs;
            outAt_ = random8(kBulbs);
        }

        [[nodiscard]] uint8_t dimmed(uint8_t i, uint8_t level) const
        {
            if (i != outAt_) return level;
            constexpr uint16_t third = kOutMs / 3;
            uint16_t t = 0;
            if (outMs_ > 2 * third) t = uint16_t(outMs_ - 2 * third);
            else if (outMs_ < third) t = uint16_t(third - outMs_);
            return scale8(level, ease8InOutCubic(uint8_t(uint32_t(t) * 255 / third)));
        }

        // A bulb: a bright bead and a halo two and a half pixels wide.
        static void glow(const core::Frame& f, Q8 x, Q8 y, CRGB c, CRGB halo)
        {
            const int32_t px = core::q8Round(x);
            const int32_t py = core::q8Round(y);
            for (int8_t dy = -2; dy <= 2; ++dy)
                for (int8_t dx = -2; dx <= 2; ++dx)
                {
                    const int32_t ex = core::q8(px + dx) - x;
                    const int32_t ey = core::q8(py + dy) - y;
                    const int32_t d2 = (ex * ex + ey * ey) >> 8;   // 256 = one pixel away
                    if (d2 >= 1600) continue;                      // 2.5 px
                    int32_t w = (1600 - d2) * 41 >> 8;             // 0..256
                    core::plot(f, px + dx, py + dy, halo, core::Blend::Max, uint16_t(w * w >> 8));
                    if (d2 >= 400) continue;                       // the bead: 1.25 px
                    w = (400 - d2) * 164 >> 8;
                    core::plot(f, px + dx, py + dy, c, core::Blend::Over, uint16_t(w * (512 - w) >> 8));
                }
        }

        uint32_t time_ = 0;
        uint16_t rate_ = 64;
        uint16_t restMs_ = 25000;
        uint16_t outMs_ = 0;
        uint8_t outAt_ = kBulbs;
        int16_t speedSeen_ = -1;
    };
}

REGISTER_EFFECT(StringLights, "Гирлянда", Light)
