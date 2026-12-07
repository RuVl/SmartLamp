// Confetti: crisp dots of colour pop up all over the lamp and fade away.
//
// The sliders are independent: «Плотность» is how many dots are lit at once,
// «Затухание» how long one lingers, «Скорость» the tempo of the whole thing
// (lifetime and birth rate together). The birth rate follows from the other
// three, so a faster or longer-lasting confetti is never denser by accident.
// A dot pops in over two frames, light adds up where dots overlap.

#include <FastLED.h>

#include <math.h>

#include "core/Curve.h"
#include "core/FrameOps.h"
#include "core/Registry.h"

namespace
{
    struct Sparkles final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 60);
        PARAM(density, "Плотность", 1, 30, 12);
        PARAM(fade, "Затухание", 5, 100, 40);
        PARAM(palette, "Палитра", core::Select{FSTR("Радуга;Тёплые;Холодные;Праздник"), 0});

        void render(core::Frame& f, uint16_t dtMs) override
        {
            configure();
            f.fade(core::dtFade(dtMs, fadePerFrame_));

            // Births: an accumulator in 1/1000 of a dot, so a rate of a few
            // dots a second still comes out right at 60 fps.
            born_ += uint32_t(perSecond_) * dtMs;
            while (born_ >= 1000000)
            {
                born_ -= 1000000;
                spawn(f);
            }
            attack(f, dtMs);
        }

    private:
        static constexpr uint8_t kRising = 24;
        static constexpr uint16_t kAttackMs = 32; // two frames

        struct Rising
        {
            uint8_t x;
            uint8_t y;
            uint8_t left; // share of the colour still to add, /255
            CRGB c;
        };

        void configure()
        {
            const int16_t sp = speed;
            const int16_t de = density;
            const int16_t fa = fade;
            if (sp == speedSeen_ && de == densitySeen_ && fa == fadeSeen_) return;
            speedSeen_ = sp;
            densitySeen_ = de;
            fadeSeen_ = fa;
            // Tempo 0.3x..2.5x; a dot lasts 2.5 s..0.3 s at 1x. Never shorter
            // than ~0.12 s: below that a dot is a blink, and many are a strobe.
            const float tempo = core::sliderMapF(sp, 0.3f, 2.5f);
            float lifeMs = core::expMapF(fa, 5, 100, 2500.0f, 300.0f) / tempo;
            if (lifeMs < 120.0f) lifeMs = 120.0f;
            // "Lit" means down to 1/16 of full brightness: per 16 ms frame the
            // fade keeps (1/16)^(16/life).
            const float keep = powf(1.0f / 16.0f, 16.0f / lifeMs);
            const long amount = lroundf((1.0f - keep) * 256.0f);
            fadePerFrame_ = uint8_t(amount < 1 ? 1 : (amount > 255 ? 255 : amount));
            // Dots alive at once, ten per step (overlaps make the lit share
            // lower: ~3 % of the lamp lit at 1, ~36 % at the default 12, ~64 % at 30),
            // divided by the lifetime: births per second, x1000.
            const float alive = 10.0f * float(de);
            perSecond_ = uint32_t(alive * 1000.0f * 1000.0f / lifeMs);
        }

        CRGB pick() const
        {
            switch (int(palette))
            {
            case 1: // reds, oranges, golds and a little pink
                return CHSV(uint8_t(random8(72) - 24), random8(200, 255), 255);
            case 2: // aqua through blue to violet
                return CHSV(random8(110, 200), random8(170, 255), 255);
            case 3: // a few bold party colours and a warm white
            {
                const uint8_t r = random8(6);
                if (r == 5) return CRGB(255, 220, 180);
                return CHSV(uint8_t(r == 0 ? 0 : r == 1 ? 40 : r == 2 ? 96 : r == 3 ? 160 : 210), 235, 255);
            }
            default: return CHSV(random8(), 255, 255);
            }
        }

        void spawn(core::Frame& f)
        {
            const Rising r{random8(f.width()), random8(f.height()), 255, pick()};
            for (Rising& s : rising_)
                if (s.left == 0)
                {
                    s = r;
                    return;
                }
            f.at(r.x, r.y) += r.c; // no room to ease it in: pop it at once
        }

        // Each new dot gets its colour added over kAttackMs: born dim, at full
        // brightness two frames later, then the frame fade takes it.
        void attack(core::Frame& f, uint16_t dtMs)
        {
            const uint8_t share = uint8_t(dtMs >= kAttackMs ? 255 : (dtMs * 255u) / kAttackMs);
            for (Rising& s : rising_)
            {
                if (s.left == 0) continue;
                const uint8_t now = share < s.left ? share : s.left;
                s.left = uint8_t(s.left - now);
                CRGB add = s.c;
                add.nscale8_video(now);
                f.at(s.x, s.y) += add;
            }
        }

        Rising rising_[kRising] = {};
        uint32_t born_ = 0;
        uint32_t perSecond_ = 0;
        int16_t speedSeen_ = -1;
        int16_t densitySeen_ = -1;
        int16_t fadeSeen_ = -1;
        uint8_t fadePerFrame_ = 16;
    };
}

REGISTER_EFFECT(Sparkles, "Конфетти", Particles)
