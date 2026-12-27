// Flag: a striped flag wrapped round the lamp, rippling in the wind. Waves
// run round the tube and slowly up it; where the cloth bends the stripes
// are pushed up or down, and the folds catch the light or fall into shadow.
// A slow noise on top makes the wind gusty, so no two ripples are alike.
//
// The cloth is horizontal stripes all the way round, and the waves fit the
// circumference a whole number of times, so the joint is just another fold.
// Flags whose design runs across (France, Italy) cannot close round a tube
// and are not offered; «Свои цвета» takes any three.
//
// Idea: FireLamp's «Флаги» (Stepko, kostyamat) and FieryLedLamp's «Флаг
// (Триколор)». Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Flash.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    constexpr uint8_t kSide = 16;
    constexpr uint8_t kFlags = 6; // before «Свои цвета»

    // Top, middle, bottom stripe, and where the two borders are (of 255,
    // from the top). A two-stripe flag repeats a colour.
    struct FlagDef
    {
        uint8_t rgb[3][3];
        uint8_t border[2];
    };

    const FlagDef kFlagDefs[kFlags] CORE_PROGMEM = {
        {{{255, 255, 255}, {0, 40, 255}, {255, 0, 0}}, {85, 170}},       // Россия
        {{{0, 70, 255}, {0, 70, 255}, {255, 200, 0}}, {128, 128}},       // Украина
        {{{230, 0, 10}, {230, 0, 10}, {0, 160, 30}}, {170, 170}},        // Беларусь
        {{{0, 0, 0}, {255, 0, 0}, {255, 190, 0}}, {85, 170}},            // Германия
        {{{255, 255, 255}, {255, 255, 255}, {230, 0, 40}}, {128, 128}},  // Польша
        {{{230, 0, 20}, {255, 200, 0}, {230, 0, 20}}, {64, 192}},        // Испания
    };

    struct Flag final : core::Effect
    {
        PARAM(flag, "Флаг", core::Select{FSTR("Россия;Украина;Беларусь;Германия;Польша;Испания;Свои цвета"), 0});
        PARAM(speed, "Скорость", 1, 100, 40);
        PARAM(wind, "Ветер", 1, 100, 60);
        PARAM(color1, "Верхняя полоса", core::Color{0xFFFFFF});
        PARAM(color2, "Средняя полоса", core::Color{0x0028FF});
        PARAM(color3, "Нижняя полоса", core::Color{0xFF0000});

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (speed != speedSeen_ || wind != windSeen_)
            {
                speedSeen_ = speed;
                windSeen_ = wind;
                // Waves a second past a point: 0.15 at 1, ~0.5 at 40, 1.6 at 100.
                rate_ = int32_t(core::sliderMapF(speedSeen_, 150.0f, 1600.0f));
                // Stripe displacement at the crest, Q8 px: a ripple at 1, a
                // flag in a gale at 100.
                amp_ = int32_t(core::sliderMapF(windSeen_, 0.3f, 2.6f) * 256.0f);
                // Shadow depth in the folds grows with the wind as well.
                depth_ = uint8_t(core::sliderMapF(windSeen_, 60.0f, 180.0f));
            }
            const uint16_t dt = dtMs > 100 ? 100 : dtMs;
            const uint16_t t = wave_.advance(dt, rate_);
            const uint16_t t2 = swell_.advance(dt, rate_ * 3 / 5);
            gust_ += uint32_t(rate_) * dt / 64; // noise time, wanders with the waves
            const auto g = uint16_t(gust_ >> 4);

            CRGB stripe[3];
            uint8_t border[2];
            load(stripe, border);

            const uint8_t w = f.width() < kSide ? f.width() : kSide;
            const uint8_t h = f.height() < kSide ? f.height() : kSide;
            ring_.setup(60, 0, g, uint16_t(g >> 1));
            const int32_t height = int32_t(h) << 8; // Q8
            for (uint8_t x = 0; x < w; ++x)
            {
                // Two waves round the lamp running one way and one, slower,
                // running the other; the gust noise scales them per column.
                const auto ax = uint16_t(x * (65536 / kSide));
                const uint8_t gust = inoise8(ring_.u(x), ring_.v(x));
                const int32_t a = amp_ * (64 + gust) >> 8; // 0.25..1.25 of the set wind
                for (uint8_t y = 0; y < h; ++y)
                {
                    // The waves lean up the lamp a little as they go round.
                    const auto p1 = uint16_t(2 * ax - t + y * 1200);
                    const auto p2 = uint16_t(ax + t2 + y * 700);
                    const int32_t s = core::isin16(p1) + (core::isin16(p2) >> 1); // -1.5..1.5 x 32768
                    const int32_t c = core::icos16(p1) + (core::icos16(p2) >> 1);

                    // Where on the cloth this LED looks: displaced up or down.
                    const int32_t v = (int32_t(y) << 8) + ((s * a) >> 15) + 128; // Q8, from the bottom
                    CRGB col = cloth(stripe, border, height - v, height);

                    // Light: the slope of the cloth, facing the light or away.
                    const int32_t lit = 255 - depth_ + ((c * depth_) >> 16); // ~255 - 1.75 depth .. 255
                    col.nscale8_video(uint8_t(lit < 40 ? 40 : (lit > 255 ? 255 : lit)));
                    f.at(x, y) = col;
                }
            }
        }

    private:
        void load(CRGB (&stripe)[3], uint8_t (&border)[2]) const
        {
            const auto which = uint8_t(flag);
            if (which >= kFlags)
            {
                stripe[0] = color1.rgb();
                stripe[1] = color2.rgb();
                stripe[2] = color3.rgb();
                border[0] = 85;
                border[1] = 170;
                return;
            }
            const auto* src = reinterpret_cast<const uint8_t*>(&kFlagDefs[which]);
            for (uint8_t i = 0; i < 3; ++i)
                stripe[i] = CRGB(CORE_READ_BYTE(src + i * 3), CORE_READ_BYTE(src + i * 3 + 1), CORE_READ_BYTE(src + i * 3 + 2));
            border[0] = CORE_READ_BYTE(src + 9);
            border[1] = CORE_READ_BYTE(src + 10);
        }

        // The colour of the cloth at depth d below its top edge (Q8 px),
        // borders blended over one LED so a stripe moving by a fraction of a
        // pixel moves smoothly.
        static CRGB cloth(const CRGB (&stripe)[3], const uint8_t (&border)[2], int32_t d, int32_t height)
        {
            const int32_t b0 = (height * border[0]) >> 8;
            const int32_t b1 = (height * border[1]) >> 8;
            CRGB c = d < b0 ? stripe[0] : (d < b1 ? stripe[1] : stripe[2]);
            // Within half an LED of a border: mix the two sides.
            const int32_t e0 = d - b0, e1 = d - b1;
            if (e0 > -128 && e0 < 128) c = blend(stripe[0], b0 == b1 ? stripe[2] : stripe[1], uint8_t(e0 + 128));
            else if (e1 > -128 && e1 < 128) c = blend(stripe[1], stripe[2], uint8_t(e1 + 128));
            return c;
        }

        core::CylNoise ring_;
        core::Phase wave_, swell_;
        uint32_t gust_ = 0;
        int32_t rate_ = 600;
        int32_t amp_ = 256;
        uint8_t depth_ = 90;
        int16_t speedSeen_ = -1;
        int16_t windSeen_ = -1;
    };
}

REGISTER_EFFECT(Flag, "Флаг", Patterns)
