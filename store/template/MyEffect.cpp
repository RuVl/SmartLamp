// Evening mist: soft banks of warm fog drift round the lamp and rise a little,
// thicker at the foot. A template for an effect of your own - copy it to
// store/community/<Name>.cpp and change what it draws (docs/store-authors.md).

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Noise.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    // Everything an effect has lives in its struct: 768 bytes for all of it,
    // parameters included. No globals, no heap.
    struct Mist final : core::Effect
    {
        // One line is a slider in the panel, a setting in the lamp's memory and
        // an MQTT topic. The field's name is the key: renaming it loses what
        // owners have set.
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(color, "Цвет", core::Color{0xFF8A30});

        void render(core::Frame& f, uint16_t dtMs) override
        {
            // Time comes as milliseconds, not as frames: a busy lamp draws fewer
            // of them, and the mist must not slow down.
            const int32_t rate = core::sliderMap(speed, 2, 40); // mHz
            const uint16_t turn = turn_.advance(dtMs, rate);
            rise_ += uint32_t(dtMs) * uint32_t(rate);

            // The lamp is a cylinder. Noise taken on a ring has no joint between
            // column 15 and column 0.
            ring_.setup(38, turn);
            const auto rise = uint16_t(rise_ >> 8);
            const CRGB fog = color.rgb();

            for (uint8_t y = 0; y < f.height(); ++y)
            {
                // Thick at the foot, gone at the top.
                const auto thick = uint8_t(255 - y * 12);
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const uint8_t n = core::noise8(ring_.u(x), ring_.v(x), uint16_t(y * 30 - rise));
                    CRGB c = fog;
                    c.nscale8(scale8(ease8InOutQuad(n), thick));
                    f.at(x, y) = c;
                }
            }
        }

    private:
        core::Phase turn_;
        core::CylNoise ring_;
        uint32_t rise_ = 0;
    };
}

// store: Тёплый туман стелется у подножия лампы, медленно обходит её кругом и редеет кверху.
// store-version: 1
// store-author: Имя Автора
REGISTER_EFFECT(Mist, "Вечерний туман", Blends)
