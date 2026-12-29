// The whole matrix in one colour: slowly walking around the hue wheel,
// standing still on a colour the owner picked, or a soft gradient between two
// picked colours that slowly turns.
//
// The lamp is a cylinder: the gradient is a straight one through the tube,
// not across a flat panel. Its across-the-lamp part follows the cosine of
// the angle round the lamp, so when the axis lies sideways one colour faces
// the front and the other the back, and in between the boundary is the
// tilted ellipse a plane cuts through a tube - with no step at the joint.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    struct Colors final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 20);
        PARAM(saturation, "Насыщенность", 0, 100, 100);
        PARAM(mode, "Режим", core::Select{FSTR("Смена оттенков;Свой цвет;Градиент"), 0});
        PARAM(color, "Цвет", core::Color{0xFF8000});
        PARAM(color2, "Второй цвет", core::Color{0xFF1800});

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const int16_t sp = speed;
            if (sp != speedSeen_)
            {
                speedSeen_ = sp;
                // One turn of the wheel in ~5 min at 1, ~2.5 min at the default
                // 20, 40 s in the middle, 4 s at 100: a lamp that changes
                // colour while nobody looks, not a disco.
                rate_ = int32_t(core::sliderMapF(sp, 3.0f, 250.0f) + 0.5f);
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
        // ~4 min at the default speed.
        void gradient(core::Frame& f, uint16_t dtMs)
        {
            const uint16_t a = turn_.advance(dtMs, rate_ / 2 + 1);
            const int32_t c = core::sinFull(uint16_t(a + 16384));
            const int32_t s = core::sinFull(a);
            // Blended in HSV, not RGB: a straight RGB line between two far
            // hues (orange and blue, say) passes through grey. Hue goes
            // the short way round; 17 stops a frame, RGB-blended between.
            Hsv a0 = toHsv(color.rgb());
            Hsv a1 = toHsv(color2.rgb());
            // A grey or white end has no hue of its own: take the other's,
            // or the blend would sweep the wheel on the way.
            if (a0.s < 16) a0.h = a1.h;
            if (a1.s < 16) a1.h = a0.h;
            int dh = a1.h - a0.h;
            if (dh > 768) dh -= 1536;
            if (dh < -768) dh += 1536;
            CRGB stops[17];
            for (uint8_t i = 0; i < 17; ++i)
            {
                const int k = i * 16; // 0..256
                int hue = a0.h + dh * k / 256;
                if (hue < 0) hue += 1536;
                if (hue >= 1536) hue -= 1536;
                stops[i] = fromHsv(hue, a0.s + (a1.s - a0.s) * k / 256, a0.v + (a1.v - a0.v) * k / 256);
            }
            const int32_t w = f.width() - 1;
            const int32_t h = f.height() - 1;
            const int32_t perHalfPx = 255 * 65536 / (2 * w); // no division per pixel
            // Across the lamp, in the same half pixels as up it: -15 at the
            // joint to +15 on the front, by the cosine of the angle round.
            int32_t across[MATRIX_WIDTH];
            for (uint8_t x = 0; x < MATRIX_WIDTH; ++x)
                across[x] = -(w * core::icos16(uint16_t((2 * x + 1) * (65536 / (2 * MATRIX_WIDTH))))) >> 15;
            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    // Offset from the centre in half pixels, projected on the
                    // axis: -15..15 on 16x16 edge to edge, more in the corners.
                    const int32_t p = (across[x] * c + (2 * y - h) * s) >> 15;
                    int32_t t = 128 + ((p * perHalfPx) >> 16);
                    t = t < 0 ? 0 : (t > 255 ? 255 : t);
                    f.at(x, y) = blend(stops[t >> 4], stops[(t >> 4) + 1], uint8_t((t & 15) << 4));
                }
        }

        // Plain hexcone HSV, hue 0..1535 (six sectors of 256). Not FastLED's
        // rgb2hsv_approximate: that one returns hue 113 (green) for #FF8200.
        struct Hsv
        {
            int h, s, v;
        };

        static Hsv toHsv(CRGB c)
        {
            const int mx = c.r > c.g ? (c.r > c.b ? c.r : c.b) : (c.g > c.b ? c.g : c.b);
            const int mn = c.r < c.g ? (c.r < c.b ? c.r : c.b) : (c.g < c.b ? c.g : c.b);
            const int d = mx - mn;
            if (d == 0) return {0, 0, mx};
            int h;
            if (mx == c.r) h = (int(c.g) - c.b) * 256 / d;
            else if (mx == c.g) h = 512 + (int(c.b) - c.r) * 256 / d;
            else h = 1024 + (int(c.r) - c.g) * 256 / d;
            if (h < 0) h += 1536;
            return {h, d * 255 / mx, mx};
        }

        static CRGB fromHsv(int h, int s, int v)
        {
            const int f = h & 255;
            const auto p = uint8_t(v * (255 - s) / 255);
            const auto q = uint8_t(v * (65025 - s * f) / 65025);
            const auto t = uint8_t(v * (65025 - s * (255 - f)) / 65025);
            const auto w = uint8_t(v);
            switch (h >> 8)
            {
            case 0: return {w, t, p};
            case 1: return {q, w, p};
            case 2: return {p, w, t};
            case 3: return {p, q, w};
            case 4: return {t, p, w};
            default: return {w, p, q};
            }
        }

        core::Phase hue_;
        core::Phase turn_{0x40000000u}; // a quarter turn: colour at the bottom, the second at the top
        int32_t rate_ = 0;
        int16_t speedSeen_ = -1;
    };
}

// store: Вся лампа светится одним цветом и медленно проходит цветовой круг, стоит на выбранном оттенке или соединяет два ваших цвета.
REGISTER_EFFECT(Colors, "Смена цвета", Light)
