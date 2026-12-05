// Soap film: iridescent colours swirling, folding and marbling into each
// other. Almost nothing is drawn: every frame each row of the old picture is
// dragged sideways by its own slowly changing noise value, then each column
// up or down, and what slides in at the edges is fresh paint. The drags of
// neighbouring rows differ only a little, so bands shear into swirls rather
// than tear.
//
// The picture that is dragged is a map of palette positions, not colours:
// resampling colours every frame averages red and cyan into grey and the
// film goes to mud in seconds, while a palette position blended with its
// neighbour is still a pure palette colour.
//
// Idea: WLED's Soap, FireLamp's EffectFlower (Stepko). Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Flash.h"
#include "core/FrameOps.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kSide = 16;

    // Mother-of-pearl: soft pastels that run into each other. Cyclic.
    const TProgmemRGBPalette16 kPearl FL_PROGMEM = {
        0xFF4090, 0xD040D0, 0x8048FF, 0x4070FF, 0x30A0E0, 0x30C0A0, 0x50D070, 0x90D040,
        0xD0C040, 0xFF9040, 0xFF6060, 0xE04CA0, 0xA058E0, 0x6080FF, 0x8070E0, 0xE05CA0};

    // An oil slick on a puddle: dark with thin bright interference bands.
    const TProgmemRGBPalette16 kOil FL_PROGMEM = {
        0x0C0418, 0x3A0870, 0x1830C0, 0x0070A0, 0x00804A, 0x305000, 0x907800, 0xC04010,
        0x900848, 0x400460, 0x0C0418, 0x081860, 0x00A0A0, 0x60A000, 0xD08000, 0x500830};

    struct Soap final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 35);
        PARAM(smooth, "Плавность", 1, 100, 50);
        PARAM(amp, "Смазывание", 1, 100, 50);
        PARAM(palette, "Палитра", core::Select{FSTR("Радуга;Перламутр;Масло"), 0});

        void begin(core::Frame& f) override
        {
            fresh_ = true;
            f.clear();
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (speed != speedSeen_ || amp != ampSeen_)
            {
                speedSeen_ = speed;
                ampSeen_ = amp;
                // A full turn of the noise in 16-bit phase units: ~0.1 to ~6
                // lattice cells a second.
                rate_ = int32_t(core::sliderMapF(speedSeen_, 0.4f, 25.0f) + 0.5f);
                // Drag at the strongest noise, Q8 px per 16 ms frame.
                drag_ = int16_t(core::sliderMapF(ampSeen_, 40.0f, 400.0f));
            }

            const uint16_t t = time_.advance(dtMs, rate_);
            const uint16_t hue = hue_.advance(dtMs, 9);
            // Smoothing of the per-line noise, as a time constant: what share
            // of the way to the new value one frame goes.
            const uint8_t follow = core::dtFade(dtMs, uint8_t(core::sliderMap(smooth, 200, 6)));

            const uint8_t w = f.width() < kSide ? f.width() : kSide;
            const uint8_t h = f.height() < kSide ? f.height() : kSide;
            if (fresh_)
            {
                for (uint8_t y = 0; y < h; ++y)
                    for (uint8_t x = 0; x < w; ++x)
                        idx_[y][x] = uint8_t(inoise8(uint16_t(x * 40), uint16_t(y * 40), t) * 3);
            }

            const int32_t scale = int32_t(drag_) * dtMs; // / (16 * 64) below
            for (uint8_t y = 0; y < h; ++y)
            {
                const uint8_t n = follow8(rowN_[y], inoise8(uint16_t(y * 30), t, 7000), follow);
                rowN_[y] = n;
                const auto d = core::Q8((int32_t(n) - 128) * scale / (16 * 64));
                drag(w, d, uint8_t(n * 3), [&](uint8_t x) -> uint8_t& { return idx_[y][x]; });
            }
            for (uint8_t x = 0; x < w; ++x)
            {
                const uint8_t n = follow8(colN_[x], inoise8(uint16_t(x * 30), t, 21000), follow);
                colN_[x] = n;
                const auto d = core::Q8((int32_t(n) - 128) * scale / (16 * 64));
                drag(h, d, uint8_t(~n * 3), [&](uint8_t y) -> uint8_t& { return idx_[y][x]; });
            }
            fresh_ = false;

            // The whole film also drifts slowly through the palette.
            const auto shift = uint8_t(hue >> 8);
            for (uint8_t y = 0; y < h; ++y)
                for (uint8_t x = 0; x < w; ++x) f.at(x, y) = colour(uint8_t(idx_[y][x] + shift));
            // Soften the staircase where a row was dragged past its neighbour.
            core::blur2d(f, 48);
        }

    private:
        CRGB colour(uint8_t index) const
        {
            switch (uint8_t(palette))
            {
            case 1: return ColorFromPalette(kPearl, index, 255, LINEARBLEND);
            case 2: return ColorFromPalette(kOil, index, 255, LINEARBLEND);
            default: return ColorFromPalette(RainbowColors_p, index, 255, LINEARBLEND);
            }
        }

        uint8_t follow8(uint8_t old, uint8_t target, uint8_t k) const
        {
            if (fresh_) return target;
            return uint8_t(old + ((int32_t(target) - old) * k + (target > old ? 255 : 0)) / 256);
        }

        // Moves a line of palette positions by d (Q8 px). Blending the two
        // source pixels with an eased weight instead of a linear one keeps the
        // bands crisp. Positions are on a circle: 250 and 6 are neighbours, and
        // the blend takes the short way round. What slides in from outside is
        // new paint, a run of the palette.
        template <typename At>
        static void drag(uint8_t n, core::Q8 d, uint8_t paint, At at)
        {
            uint8_t tmp[kSide];
            for (uint8_t i = 0; i < n; ++i) tmp[i] = at(i);
            const int32_t whole = core::q8Floor(d);
            const uint8_t frac = core::q8Frac(d);
            const int32_t wb = ease8InOutCubic(frac);
            auto src = [&](int32_t s) -> uint8_t {
                if (s >= 0 && s < n) return tmp[s];
                return uint8_t(paint + s * 9);
            };
            for (uint8_t i = 0; i < n; ++i)
            {
                const int32_t s = int32_t(i) - whole;
                const uint8_t a = src(s);
                const auto diff = int8_t(uint8_t(src(s - 1) - a));
                at(i) = uint8_t(a + (diff * wb + 128) / 256);
            }
        }

        core::Phase time_;
        core::Phase hue_;
        int32_t rate_ = 1;
        int16_t drag_ = 0;
        int16_t speedSeen_ = -1;
        int16_t ampSeen_ = -1;
        uint8_t idx_[kSide][kSide] = {};
        uint8_t rowN_[kSide] = {};
        uint8_t colN_[kSide] = {};
        bool fresh_ = true;
    };
}

REGISTER_EFFECT(Soap, "Мыльные разводы", Patterns)
