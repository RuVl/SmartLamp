// Northern lights over a spruce forest: curtains with a sharp green lower hem
// that waves slowly, vertical rays rippling along them, fading up into
// magenta; stars behind, snow below. Every few minutes a substorm: brighter,
// faster, the hem flushes pink. «Вспышка» calls one up at once.
//
// Per column, not per pixel: the hem height and the ray brightness are one
// noise sample each per column (32 inoise16 a frame); every pixel is then a
// table lookup by its distance above the hem. Both are CylNoise rings, so
// the curtain closes round the lamp (the lamp is a cylinder); the rays
// scroll by turning their ring.
// Idea: WLED PolarLights / FireLamp. Own implementation.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Fixed.h"
#include "core/Flash.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    // Brightness of a curtain above its hem, per half pixel: the sharp bright
    // hem and a long glow upwards, the way aurora curtains look from below.
    const uint8_t kProfile[24] CORE_PROGMEM = {255, 200, 160, 135, 118, 105, 95, 86, 78, 70, 63, 56,
                                               50,  44,  38,  33,  28,  23,  18, 14, 10, 6,  3,  0};

    // Spruces on the snow, how many rows tall in each column. Through the
    // shade a one-column gap in a silhouette fills with light, so it is one
    // solid treeline, high at the sides of the front view and low in the
    // middle, where the curtain comes down to the snow.
    const uint8_t kForest[16] CORE_PROGMEM = {3, 2, 3, 5, 3, 2, 1, 1, 2, 1, 2, 4, 6, 4, 2, 2};

    // Colours as hues: the hem, and the top the curtain turns to from 2 px
    // above the hem to 8 px. Interpolating the hue rather than RGB keeps the
    // transition saturated: green to violet in RGB passes through grey.
    // The span is signed, so it also says which way round the wheel to go.
    // `gap` darkens the middle of the path instead: the red palette would
    // cross yellow, which at low brightness reads as olive, so it fades
    // through a dark band, as a real green-under-red aurora does.
    struct Hues
    {
        uint8_t hem;
        int8_t span;
        uint8_t gap;
    };
    const Hues kHues[3] CORE_PROGMEM = {
        {100, 105, 0},  // Классика: oxygen green into violet, through blue
        {96, -100, 255}, // Красное: green hem under a red top
        {175, 60, 0},   // Фиолетовое: blue-violet into pink
    };
    // The substorm hem: nitrogen pink, reached going up the wheel through
    // blue from every palette's hem.
    constexpr uint8_t kStormHue = 235;

    struct Aurora final : core::Effect
    {
        PARAM(speed, "Скорость", 1, 100, 35);
        PARAM(activity, "Активность", 1, 100, 60);
        PARAM(palette, "Цвета", core::Select{FSTR("Классика;Красное;Фиолетовое"), 0});
        PARAM(forest, "Лес", core::Switch{true});
        PARAM(flash, "Вспышка", core::Button{});

        void begin(core::Frame& f) override
        {
            f.clear();
            slow_ = uint32_t(random16()) << 8;
            fast_ = random16();
            storm_ = 0;
            stormClock_ = 0;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (dtMs > 100) dtMs = 100;
            configure();
            if (flash.pressed()) callStorm();
            substorm(dtMs);

            // A storm speeds the rays up 2.5x and the hem 1.5x.
            const uint32_t boost = 256 + ((uint32_t(storm_) * 384) >> 8);
            // The ray scroll is the ring's turn: kept within one turn round
            // the lamp (kRayStep noise units a column, 1/256 units) so it
            // never jumps.
            constexpr uint32_t kRayTurn = uint32_t(kRayStep) * MATRIX_WIDTH * 256u;
            fast_ = (fast_ + ((uint32_t(rate_) * dtMs * boost) >> 8)) % kRayTurn;
            slow_ += (uint32_t(rate_) * dtMs * (256 + (boost - 256) / 3)) >> 10;
            twinkle_ += dtMs;

            const uint8_t w = f.width();
            const uint8_t h = f.height();
            core::CylNoise hemRing, rayRing;
            hemRing.setup(44);
            rayRing.setup(kRayStep, uint16_t(fast_ / (kRayTurn >> 16)), 9000);

            const uint8_t gain = uint8_t(floor_ + ((uint16_t(255 - floor_) * storm_) >> 8));
            const uint8_t pal = uint8_t(palette) < 3 ? uint8_t(palette) : 0;
            const uint8_t hemHue = CORE_READ_BYTE(&kHues[pal].hem);
            const auto span = int16_t(int8_t(CORE_READ_BYTE(&kHues[pal].span)));
            const uint8_t gap = CORE_READ_BYTE(&kHues[pal].gap);
            // In a substorm the lower border turns pink. The hue walks there
            // up the wheel through blue; green and pink mixed in RGB give
            // grey-beige.
            const auto toPink = int16_t(uint8_t(kStormHue - hemHue));
            const uint8_t pink = scale8(storm_, 240);
            const bool trees = forest.on();

            for (uint8_t x = 0; x < w; ++x)
            {
                // Per column: where the hem is and how bright the ray. The hem
                // waves slowly between rows 4 and 8, above the tree tops; the
                // rays are finer noise scrolling sideways, contrast-stretched
                // so dark gaps open between folds.
                const int32_t hem = core::q8(5.8) + (((int32_t(inoise16(uint32_t(hemRing.u(x)) << 8, uint32_t(hemRing.v(x)) << 8, slow_)) - 32768) * 9) >> 8);
                // 16-bit noise: at this pace the 8-bit one, stretched three
                // times, would step the whole column.
                int32_t r = int32_t(inoise16(uint32_t(rayRing.u(x)) << 8, uint32_t(rayRing.v(x)) << 8, slow_ * 2) >> 4);
                r = ((r - (90 << 4)) * 3) >> 4;
                const auto ray = uint8_t(r < 0 ? 0 : (r > 255 ? 255 : r));
                // The hem never quite goes out: rays only modulate it, so it
                // stays one continuous waving line.
                const uint8_t level = scale8(uint8_t(80 + scale8(ray, 175)), gain);
                // A bright ray reaches higher: its height above the hem counts
                // for up to 5x less.
                const int32_t stretch = 56 + ray;

                const uint8_t tree = CORE_READ_BYTE(&kForest[x & 15]);

                CRGB glow = CRGB::Black; // aurora light near the horizon, for the snow
                for (uint8_t y = h; y-- > 0;)
                {
                    CRGB c = CRGB::Black;
                    uint8_t lit = 0;
                    const int32_t dy = core::q8(y) - hem; // Q8 above the hem
                    if (dy >= -256)
                    {
                        uint8_t a = 0;
                        if (dy < 0)
                            a = uint8_t((dy + 256) >> 1); // soft one-pixel lower edge
                        else
                        {
                            const int32_t d = (dy * 160) / stretch; // half pixels in the top 25 bits
                            const int32_t i = d >> 7;
                            if (i < 23)
                            {
                                const uint8_t p0 = CORE_READ_BYTE(&kProfile[i]);
                                const uint8_t p1 = CORE_READ_BYTE(&kProfile[i + 1]);
                                a = uint8_t(p0 + (((int16_t(p1) - p0) * int16_t((d & 127) << 1)) >> 8));
                            }
                        }
                        lit = scale8(a, level);
                        // Hem hue up to 3 px above the hem, top hue from 9 px.
                        const int32_t up = dy < core::q8(3) ? 0 : (dy > core::q8(9) ? core::q8(6) : dy - core::q8(3));
                        // A gap palette does not walk the hue at all: it jumps
                        // at the dark middle of the band, where nobody sees it.
                        auto hue = gap != 0 ? uint8_t(up < core::q8(3) ? hemHue : hemHue + span)
                                            : uint8_t(hemHue + (span * up) / core::q8(6));
                        if (pink != 0)
                        {
                            // Full at the hem, gone 2 px above it.
                            const int32_t near = dy < 0 ? 256 : (dy > core::q8(2) ? 0 : 256 - dy / 2);
                            hue = uint8_t(hue + ((toPink * ((pink * near) >> 8)) >> 8));
                        }
                        if (gap != 0)
                        {
                            // A triangle over the path, peaking half way.
                            const int32_t mid = up < core::q8(3) ? up : core::q8(6) - up;
                            lit = scale8(lit, uint8_t(255 - (gap * mid) / core::q8(3)));
                        }
                        // The top is a veil over the sky, not a second band as
                        // bright as the hem.
                        lit = scale8(lit, uint8_t(255 - (110 * up) / core::q8(6)));
                        c = CRGB(CHSV(hue, 225, 255)).nscale8(lit);
                    }
                    else
                        c = CRGB(glow).nscale8(110); // the sky under the hem, lit by it: the trees' backdrop
                    if (y >= 3 && y <= 7) glow += CRGB(c).nscale8(24);

                    // Stars: a fixed hashed sky, each twinkling at its own pace,
                    // washed out where the aurora is bright.
                    if (y >= 8)
                    {
                        const uint8_t hsh = hash8(x, y);
                        if (hsh < 14)
                        {
                            const uint8_t tw = core::isin8(uint8_t((twinkle_ * (3 + (hsh & 3))) >> 5) + uint8_t(hsh * 37));
                            const uint8_t sv = lit > 63 ? 0 : scale8(uint8_t(14 + scale8(tw, 60)), uint8_t(255 - lit * 4));
                            c += CRGB(sv, sv, qadd8(sv, sv >> 3));
                        }
                    }
                    // A faint night-sky gradient, so the trees have something to
                    // stand against even when the aurora is quiet.
                    if (y < 8) c += CRGB(0, uint8_t(8 - y), uint8_t((8 - y) * 2));

                    if (trees)
                    {
                        if (y >= 1 && y <= tree) c = CRGB::Black;
                        else if (y == 0) c = CRGB(6, 8, 12) + glow; // snow, lit by the sky
                    }
                    f.at(x, y) = c;
                }
            }
        }

    private:
        static uint8_t hash8(uint8_t x, uint8_t y)
        {
            uint16_t v = uint16_t(x * 131 + y * 251 + 7);
            v ^= v >> 5;
            v *= 2053;
            return uint8_t(v >> 7);
        }

        void configure()
        {
            const int16_t s = speed;
            const int16_t a = activity;
            if (s == speedSeen_ && a == activitySeen_) return;
            speedSeen_ = s;
            activitySeen_ = a;
            // Noise units x256 per ms: a ray crosses a column in 2 s at 1, in
            // 0.5 s at the middle, in 0.15 s at 100.
            rate_ = uint16_t(core::sliderMapF(s, 8.0f, 108.0f) + 0.5f);
            floor_ = uint8_t(100 + (155 * (a - 1)) / 99);
            meanStormS_ = uint16_t(core::sliderMapF(a, 600.0f, 30.0f));
            nextStorm();
        }

        // 0.3 .. 1.7 of the mean.
        void nextStorm() { untilStorm_ = uint32_t(meanStormS_) * random16(300, 1700); }

        // The button: a storm that swells in 1.5 s rather than 5, or, if
        // one is already on, to full from where it is now.
        void callStorm()
        {
            rise_ = 1500;
            stormClock_ = uint32_t(storm_) * rise_ / 255 + 1;
        }

        // Substorms arrive at random, `meanStormS_` apart on average, swell for
        // 5 s, hold 8 s and fade over 7 s. The wait is drawn once: a draw a
        // frame runs random16 through its short period, and the storms repeat.
        void substorm(uint16_t dtMs)
        {
            if (stormClock_ == 0)
            {
                if (untilStorm_ > dtMs) untilStorm_ -= dtMs;
                else
                {
                    nextStorm();
                    stormClock_ = 1;
                    rise_ = 5000;
                }
                storm_ = 0;
                return;
            }
            stormClock_ += dtMs;
            if (stormClock_ < rise_)
                storm_ = uint8_t(stormClock_ * 255 / rise_);
            else if (stormClock_ < rise_ + kHoldMs)
                storm_ = 255;
            else if (stormClock_ < rise_ + kHoldMs + kFadeMs)
                storm_ = uint8_t(255 - (stormClock_ - rise_ - kHoldMs) * 255 / kFadeMs);
            else
                stormClock_ = 0;
        }

        static constexpr uint16_t kRayStep = 64;
        static constexpr uint32_t kHoldMs = 8000;
        static constexpr uint32_t kFadeMs = 7000;

        uint32_t slow_ = 0;
        uint32_t fast_ = 0;
        uint32_t twinkle_ = 0;
        uint32_t stormClock_ = 0;
        uint32_t untilStorm_ = 0;
        uint16_t rate_ = 50;
        uint16_t meanStormS_ = 120;
        uint16_t rise_ = 5000;
        int16_t speedSeen_ = -1;
        int16_t activitySeen_ = -1;
        uint8_t storm_ = 0;
        uint8_t floor_ = 180;
    };
}

// store: Зелёные занавеси сияния медленно колышутся над заснеженным еловым лесом и раз в несколько минут разгораются ярче, с розовой каймой.
// store-version: 1
REGISTER_EFFECT(Aurora, "Северное сияние", Sky)
