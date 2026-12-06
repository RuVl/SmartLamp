// The whole matrix in one colour: slowly walking around the hue wheel,
// standing still on a colour the owner picked, or a soft gradient between two
// picked colours that slowly turns.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    struct Colors final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 20);
        PARAM(saturation, "Насыщенность", 0, 100, 100);
        PARAM(mode, "Режим", core::Select{FSTR("Смена оттенков;Свой цвет;Градиент"), 0});
        PARAM(color, "Цвет", core::Color{0xFF8000});
        PARAM(color2, "Второй цвет", core::Color{0x2040FF});

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const int16_t sp = speed;
            if (sp != speedSeen_)
            {
                speedSeen_ = sp;
                // One turn of the wheel in ~100 s at 1, ~47 s at the default
                // 20, 2 s at 100: a lamp that changes colour, not a disco.
                rate_ = int32_t(core::sliderMapF(sp, 10.0f, 500.0f) + 0.5f);
            }

            switch (int(mode))
            {
            case 1:
                // The picked colour as it is: the picker already chose hue and
                // saturation, and a still colour has no speed.
                f.fill(color.rgb());
                break;
            case 2: gradient(f, dtMs); break;
            default: cycle(f, dtMs); break;
            }
        }

    private:
        void cycle(core::Frame& f, uint16_t dtMs)
        {
            const uint16_t h = hue_.advance(dtMs, rate_);
            const auto sat = uint8_t((int(saturation) * 255) / 100);
            // A whole lamp in one colour shows every 1/256 step of an 8-bit
            // hue as a tiny jump; blending the two neighbours makes it 16-bit.
            const auto h8 = uint8_t(h >> 8);
            f.fill(blend(CRGB(CHSV(h8, sat, 255)), CRGB(CHSV(uint8_t(h8 + 1), sat, 255)), uint8_t(h)));
        }

        // Colour to second colour across the matrix, the axis turning once in
        // ~1.5 min at the default speed.
        void gradient(core::Frame& f, uint16_t dtMs)
        {
            const uint16_t a = turn_.advance(dtMs, rate_ / 2 + 1);
            const int32_t c = core::sinFull(uint16_t(a + 16384));
            const int32_t s = core::sinFull(a);
            const CRGB from = color.rgb();
            const CRGB to = color2.rgb();
            const int32_t w = f.width() - 1;
            const int32_t h = f.height() - 1;
            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    // Offset from the centre in half pixels, projected on the
                    // axis: -15..15 on 16x16 edge to edge, more in the corners.
                    const int32_t p = ((2 * x - w) * c + (2 * y - h) * s) >> 15;
                    int32_t t = 128 + p * 255 / (2 * w);
                    t = t < 0 ? 0 : (t > 255 ? 255 : t);
                    f.at(x, y) = blend(from, to, uint8_t(t));
                }
        }

        core::Phase hue_;
        core::Phase turn_{0x40000000u}; // a quarter turn: colour at the bottom, the second at the top
        int32_t rate_ = 0;
        int16_t speedSeen_ = -1;
    };
}

REGISTER_EFFECT(Colors, "Смена цвета", Light)
