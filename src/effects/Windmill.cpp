// A windmill in a field at the end of the day, turning because there is wind.
//
// One wind does everything: it lies down and gets up over a minute or so, the
// sails turn slower and faster with it, and the corn bends in waves that go
// round the lamp at the same moment. The miller's window is lit; late in the
// evening he puts the light out and later lights it again.
// Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Flash.h"
#include "core/Noise.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    using core::Q8;

    constexpr Q8 kAxis = core::q8(7.5);
    constexpr Q8 kHub = core::q8(10.0);
    constexpr uint8_t kTop = 10;       // the last full row of the tower

    // Sky at the top, at the horizon, clouds, corn, corn in the gust, sails, tower.
    constexpr uint8_t kMoods = 3;
    constexpr uint8_t kTones = 7;
    const uint8_t kRgb[kMoods][kTones][3] CORE_PROGMEM = {
        {{3, 4, 22}, {34, 9, 12}, {40, 10, 14}, {26, 12, 0}, {140, 70, 5}, {245, 156, 80}, {80, 30, 8}},   // Закат
        {{1, 2, 12}, {4, 9, 28}, {8, 12, 30}, {4, 9, 8}, {30, 44, 34}, {150, 136, 130}, {40, 32, 40}},     // Ночь
        {{6, 14, 36}, {24, 24, 34}, {40, 32, 40}, {16, 24, 2}, {100, 100, 10}, {240, 180, 120}, {110, 62, 34}}, // Утро
    };

    struct Windmill final : core::Effect
    {
        PARAM(mood, "Время", core::Select{FSTR("Закат;Ночь;Утро"), 0});
        PARAM(wind, "Ветер", 1, 100, 40);

        void begin(core::Frame& f) override
        {
            f.clear();
            turn_.set(5000);
            clouds_ = uint32_t(random16()) << 8;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const int16_t w = wind;
            if (w != windSeen_)
            {
                windSeen_ = w;
                rate_ = core::sliderMap(w, 40, 700);    // 128 or so by default
            }
            mood_ = uint8_t(mood) < kMoods ? uint8_t(mood) : 0;
            // The sails are heavy: they follow the wind, they do not jump to it.
            blow_ = uint8_t(gust_.advance(dtMs, 60) >> 8);
            turn_.advance(dtMs, -int32_t(rate_) * (60 + blow_) / 900);
            gustAt_.advance(dtMs, int32_t(rate_) * (100 + blow_) / 300);
            clouds_ += uint32_t(dtMs) * rate_;

            sky(f);
            field(f);
            tower(f, dtMs);
            sails(f);
        }

    private:
        [[nodiscard]] CRGB tone(uint8_t which) const
        {
            const uint8_t* p = kRgb[mood_][which];
            return core::rgb(CORE_READ_BYTE(p), CORE_READ_BYTE(p + 1), CORE_READ_BYTE(p + 2));
        }

        void sky(const core::Frame& f)
        {
            const CRGB top = tone(0);
            const CRGB low = tone(1);
            const CRGB cloud = tone(2);
            const auto t = uint16_t(clouds_ >> 13);
            const auto t4 = uint16_t(clouds_ >> 15);
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                const uint16_t u = uint16_t(core::isin8(uint8_t(x * 16)) + t);
                const uint16_t v = core::icos8(uint8_t(x * 16));
                for (uint8_t y = 3; y < f.height(); ++y)
                {
                    CRGB c = blend(low, top, uint8_t(y > 13 ? 255 : (y - 3) * 25));
                    // Long flat clouds: the noise is four times as tall as wide.
                    const uint8_t n = core::noise8(u, v, uint16_t(y * 70 + t4));
                    if (n > 130) nblend(c, cloud, uint8_t(n > 200 ? 210 : (n - 130) * 3));
                    f.at(x, y) = c;
                }
            }
        }

        void field(const core::Frame& f) const
        {
            const CRGB corn = tone(3);
            const CRGB lit = tone(4);
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                const uint8_t g = core::wave8(uint16_t(x * 4096 - gustAt_.get()));
                const uint8_t g2 = core::wave8(uint16_t(x * 8192 - gustAt_.get() * 3));
                const uint8_t gust = scale8(scale8(g, g), uint8_t(120 + blow_ / 2));
                const Q8 h = 800 + core::isin8(uint8_t(x * 96)) / 3 - gust / 2;
                for (uint8_t y = 0; core::q8(y) < h; ++y)
                {
                    const Q8 in = h - core::q8(y);
                    CRGB c = corn;
                    c.nscale8(uint8_t(130 + y * 40));
                    nblend(c, lit, scale8(uint8_t(scale8(gust, 200) + g2 / 8), uint8_t(60 + y * 60)));
                    core::plot(f, x, y, c, core::Blend::Over, uint16_t(in > 256 ? 256 : in));
                }
            }
        }

        void tower(const core::Frame& f, uint16_t dtMs)
        {
            const CRGB wall = tone(6);
            for (uint8_t y = 2; y <= kTop + 1; ++y)
            {
                // 2.4 px either side at the foot, 1.5 under the cap.
                const Q8 half = y > kTop ? 260 : 640 - y * 27;
                for (uint8_t x = 4; x <= 11; ++x)
                {
                    const Q8 off = core::q8(x) - kAxis;
                    const Q8 cover = half + 128 - (off < 0 ? -off : off);
                    if (cover <= 0) continue;
                    CRGB c = wall;
                    // The light of the sky on its left side.
                    if (off < 0) c += CRGB(wall).nscale8(uint8_t(-off / 4));
                    core::plot(f, x, y, c, core::Blend::Over, uint16_t(cover > 256 ? 256 : cover));
                }
            }
            // The window: out for a while every few minutes.
            const uint16_t at = lamp_.advance(dtMs, 4);
            const uint8_t s = core::wave8(at + 16384);
            const uint8_t on = s < 30 ? 0 : (s > 60 ? 255 : uint8_t((s - 30) * 8));
            CRGB c = core::rgb(255, 122, 16);
            c.nscale8(on);
            for (uint8_t x = 7; x <= 8; ++x)
                for (uint8_t y = 4; y <= 5; ++y) core::plot(f, x, y, c, core::Blend::Max);
        }

        // All four in one pass: a pixel is turned into the frame of the sails
        // and then by quarters until it lies on the one that points along +u.
        // The angle stays 16 bits wide: in 8 (core::leafWu) a slow turn ticks.
        void sails(const core::Frame& f) const
        {
            const CRGB cloth = tone(5);
            CRGB spar = cloth;
            spar.nscale8(130);
            const int32_t c = core::icos16(turn_.get());
            const int32_t s = core::isin16(turn_.get());
            for (uint8_t y = 4; y < f.height(); ++y)
                for (uint8_t x = 1; x <= 14; ++x)
                {
                    const Q8 dx = core::q8(x) - kAxis;
                    const Q8 dy = core::q8(y) - kHub;
                    Q8 u = (dx * c + dy * s) >> 15;
                    Q8 w = (dy * c - dx * s) >> 15;
                    for (uint8_t q = 0; q < 3 && (u < w || u < -w); ++q)
                    {
                        const Q8 t = u;
                        u = w;
                        w = -t;
                    }
                    // The spar runs along w = 0, the cloth hangs on one side
                    // of it and starts a little way out from the hub.
                    const Q8 out = core::q8(5.6) - u;
                    if (out <= 0) continue;
                    Q8 cover = w + 200;                          // the edge of the spar
                    const Q8 far = core::q8(1.75) - w;           // the edge of the cloth
                    const Q8 bare = 200 - w + (u > 200 ? (u - 200) : 0);   // no cloth at the hub
                    if (far < cover) cover = far;
                    if (bare < cover) cover = bare;
                    if (out < cover) cover = out;
                    if (cover <= 0) continue;
                    const CRGB p = w >= 128 ? cloth : (w <= 0 ? spar : blend(spar, cloth, uint8_t(w * 2)));
                    core::plot(f, x, y, p, core::Blend::Over, uint16_t(cover > 256 ? 256 : cover));
                }
            core::discWu(f, kAxis, kHub, core::q8(0.9), spar, core::Blend::Over);
        }

        core::Drift gust_;
        core::Phase turn_;
        core::Phase gustAt_;
        core::Phase lamp_;
        uint32_t clouds_ = 0;
        int16_t windSeen_ = -1;
        uint16_t rate_ = 128;
        uint8_t blow_ = 0;
        uint8_t mood_ = 0;
    };
}

// store: Ветряная мельница в поле на закате: ветер то стихает, то разгоняется, и с ним крылья и колосья.
// store-version: 1
REGISTER_EFFECT(Windmill, "Мельница", Scenes)
