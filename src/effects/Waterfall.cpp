// Waterfall: streams of water pour down the lamp from a bright, foaming lip
// and thin out before they reach the bottom. "Вверх" turns the same streams
// round, and with the "Огонь" colours that is the classic column fire
// (Fire2012) that older lamp firmwares called «Огонь 2012».
//
// Each column is a one-dimensional heat simulation in "distance from the
// source" coordinates: every step the column moves away from the source by
// about one and a half cells, loses a random bit of heat, and now and then
// gets a fresh splash at the source. Idea: Fire2012 by Mark Kriegsman, as the
// GyverLamp «Водопад» / «Водопад 4 в 1» used it. Own code.
//
// The lamp is a cylinder: columns are independent and identical, so the
// joint between column 15 and column 0 is just another pair of streams.
// The simulation runs on its own clock (a step every stepMs), and the frame
// eases towards the colours it gives, so a step never reads as a blink.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Flash.h"
#include "core/Palettes.h"
#include "core/Registry.h"

namespace
{
    // Own colour ramps, cold to hot, 4 stops at 0, 85, 170, 255.
    const uint8_t kWaterRgb[2][4][3] CORE_PROGMEM = {
        {{0, 0, 0}, {0, 30, 120}, {20, 130, 230}, {220, 245, 255}}, // Вода: deep blue to foam
        {{0, 0, 0}, {150, 10, 0}, {255, 120, 0}, {255, 240, 170}},  // Огонь: red to yellow-white
    };

    struct Waterfall final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 45);
        PARAM(length, "Длина струй", 1, 100, 55);
        PARAM(density, "Плотность", 1, 100, 50);
        PARAM(variant, "Вариант", core::Select{FSTR("Вода;Цветная вода;Лава;Огонь;Небо;Лес;Радуга;Сияние"), 0});
        PARAM(hue, "Оттенок", core::Hue{140});
        PARAM(dir, "Направление", core::Select{FSTR("Вниз;Вверх"), 0});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (auto& col : heat_)
                for (uint8_t& h : col) h = 0;
            acc_ = 0;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (dtMs > 200) dtMs = 200; // a stall must not run dozens of steps at once
            configure();

            // A fixed-period simulation: the slider sets how often a step
            // happens, not how far one goes, so a late frame just runs two.
            acc_ += dtMs;
            while (acc_ >= stepMs_)
            {
                acc_ = uint16_t(acc_ - stepMs_);
                step();
            }
            draw(f, dtMs);
        }

    private:
        void configure()
        {
            const int16_t s = speed;
            const int16_t l = length;
            const int16_t v = variant;
            const int16_t h = hue;
            if (s == speedSeen_ && l == lengthSeen_ && v == variantSeen_ && h == hueSeen_) return;
            speedSeen_ = s;
            lengthSeen_ = l;
            variantSeen_ = v;
            hueSeen_ = h;
            // 1: a step every 150 ms - a slow trickle; 100: every 12 ms, a
            // torrent that still reads as separate streams.
            stepMs_ = core::sliderMap(s, 150, 12);
            // Longest streams lose up to 12 a step and mostly reach the far end; the
            // shortest lose up to 90 and die a few cells from the lip.
            coolMax_ = uint8_t(core::sliderMap(int16_t(101 - l), 12, 90));
            buildPalette(uint8_t(v), uint8_t(h));
        }

        void buildPalette(uint8_t which, uint8_t tint)
        {
            // Palettes that do not start black get their dark end from the
            // brightness ramp in draw(), so the background stays dark.
            dimTail_ = true;
            if (which == 0 || which == 3)
            {
                const uint8_t k = which == 0 ? 0 : 1;
                CRGB stop[4];
                for (uint8_t i = 0; i < 4; ++i)
                    stop[i] = CRGB(CORE_READ_BYTE(&kWaterRgb[k][i][0]), CORE_READ_BYTE(&kWaterRgb[k][i][1]),
                                   CORE_READ_BYTE(&kWaterRgb[k][i][2]));
                for (uint8_t e = 0; e < 16; ++e)
                {
                    const uint8_t at = uint8_t(e * 17);
                    const uint8_t i = at >= 170 ? 2 : (at >= 85 ? 1 : 0);
                    pal_[e] = blend(stop[i], stop[i + 1], uint8_t((at - i * 85) * 3));
                }
                dimTail_ = false;
                return;
            }
            if (which == 1)
            {
                // Water of any colour: the tint, washing out to white foam.
                // The foam is the plain water's, read from flash: a CRGB
                // literal here would be a constant in RAM.
                const CRGB stop[4] = {CRGB::Black, CHSV(tint, 255, 200), CHSV(tint, 150, 255),
                                      CRGB(CORE_READ_BYTE(&kWaterRgb[0][3][0]), CORE_READ_BYTE(&kWaterRgb[0][3][1]),
                                           CORE_READ_BYTE(&kWaterRgb[0][3][2]))};
                for (uint8_t e = 0; e < 16; ++e)
                {
                    const uint8_t at = uint8_t(e * 17);
                    const uint8_t i = at >= 170 ? 2 : (at >= 85 ? 1 : 0);
                    pal_[e] = blend(stop[i], stop[i + 1], uint8_t((at - i * 85) * 3));
                }
                dimTail_ = false;
                return;
            }
            // The rest come from the shared catalogue: Лава, Облака, Лес,
            // Радуга, Сияние.
            uint8_t cat = 0;
            if (which == 2) cat = 3;
            else if (which == 4) cat = 4;
            else if (which == 5) cat = 5;
            else if (which == 6) cat = 0;
            else cat = 8;
            pal_ = core::palette(cat).colors();
        }

        // One simulation step for every column.
        void step()
        {
            const uint8_t cool = coolMax_;
            const uint8_t chance = uint8_t(core::sliderMap(density, 25, 220));
            for (auto& col : heat_)
            {
                // Away from the source: each cell takes a third of the cell
                // just behind it and two thirds of the one behind that, so the
                // water travels ~1.5 cells a step and smears a little.
                for (uint8_t k = kLen - 1; k >= 2; --k)
                    col[k] = uint8_t((uint16_t(col[k - 1]) + 2u * col[k - 2]) / 3u);
                for (uint8_t k = 0; k < kLen; ++k) col[k] = qsub8(col[k], random8(cool));
                // A fresh gush at the lip.
                if (random8() < chance)
                {
                    const uint8_t at = random8(2);
                    col[at] = qadd8(col[at], random8(150, 255));
                }
            }
        }

        void draw(core::Frame& f, uint16_t dtMs)
        {
            const bool up = int(dir) == 1;
            const uint8_t h = f.height();
            // The frame follows the simulation instead of jumping to it: a cell
            // that cools by 50 in one step fades over a few frames.
            uint16_t k = uint16_t((uint32_t(110) * dtMs) >> 4);
            if (k > 255) k = 255;
            for (uint8_t x = 0; x < kWidth; ++x)
            {
                const uint8_t* col = heat_[x];
                for (uint8_t i = 0; i < kLen; ++i)
                {
                    const uint8_t heat = col[i];
                    // 240, not 255: the top of a wrapping palette is next to its start.
                    const uint8_t idx = scale8(heat, 240);
                    const uint8_t bri = dimTail_ ? (heat >= 85 ? 255 : uint8_t(heat * 3)) : 255;
                    const CRGB c = ColorFromPalette(pal_, idx, bri, LINEARBLEND_NOWRAP);
                    const uint8_t y = up ? i : uint8_t(h - 1 - i);
                    nblend(f.at(x, y), c, uint8_t(k));
                }
            }
        }

        static constexpr uint8_t kWidth = MATRIX_WIDTH;
        static constexpr uint8_t kLen = MATRIX_HEIGHT;
        uint8_t heat_[kWidth][kLen] = {};
        CRGBPalette16 pal_;
        uint16_t acc_ = 0;
        uint16_t stepMs_ = 40;
        int16_t speedSeen_ = -1;
        int16_t lengthSeen_ = -1;
        int16_t variantSeen_ = -1;
        int16_t hueSeen_ = -1;
        uint8_t coolMax_ = 20;
        bool dimTail_ = false;
    };
}

REGISTER_EFFECT(Waterfall, "Водопад", Water)
