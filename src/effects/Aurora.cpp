// Northern lights over a spruce forest: curtains with a sharp green lower hem
// that waves slowly, vertical rays rippling along them, fading up into
// magenta; stars behind, snow below. Every few minutes a substorm: brighter,
// faster, the hem flushes pink. «Вспышка» calls one up at once.
//
// Per column, not per pixel: the hem height and the ray brightness are one
// noise sample each per column (32 inoise8 a frame); every pixel is then a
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

    // Spruce silhouettes standing on the snow: one bit per column, rows 1..4
    // from the bottom, so they stand black under the hem rather than chop it
    // into speckle. x = 0 is the left.
    //   4 .#....#.......#.
    //   3 .#...###.....###
    //   2 ###..###..#...#.
    //   1 ###.#####.#..###
    constexpr uint8_t kForestRows = 4;
    const uint16_t kForest[kForestRows] CORE_PROGMEM = {0xE5F7, 0x44E7, 0xE0E2, 0x4042};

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
            // the lamp (70 noise units a column, 1/256 units) so it never
            // jumps.
            constexpr uint32_t kRayTurn = 70u * MATRIX_WIDTH * 256u;
            fast_ = (fast_ + ((uint32_t(rate_) * dtMs * boost) >> 8)) % kRayTurn;
            slow_ += (uint32_t(rate_) * dtMs * (256 + (boost - 256) / 3)) >> 10;
            twinkle_ += dtMs;

            const uint8_t w = f.width();
            const uint8_t h = f.height();
            const auto slow = uint16_t(slow_ >> 8);
            core::CylNoise hemRing, rayRing;
            hemRing.setup(22);
            rayRing.setup(70, uint16_t(fast_ * 8 / 35), 9000); // fast_ * 65536 / kRayTurn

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
                // waves slowly around row 4-5, just above the tree tops; the
                // rays are finer noise scrolling sideways, contrast-stretched
                // so dark gaps open between folds.
                const int32_t hem = core::q8(4.5) + (int16_t(inoise8(hemRing.u(x), hemRing.v(x), slow)) - 128) * 4;
                int16_t r = int16_t(inoise8(rayRing.u(x), rayRing.v(x), uint16_t(slow * 2)));
                r = int16_t((r - 90) * 3);
                if (r < 0) r = 0;
                if (r > 255) r = 255;
                const auto ray = uint8_t(r);
                // The hem never quite goes out: rays only modulate it, so it
                // stays one continuous waving line.
                const uint8_t level = scale8(uint8_t(80 + scale8(ray, 175)), gain);
                // A bright ray reaches higher: its height above the hem counts
                // for up to 2.5x less.
                const int32_t stretch = 96 + ray;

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
                        c = CRGB(CHSV(hue, 230, 255)).nscale8(lit);
                    }
                    else
                        c = CRGB(glow).nscale8(110); // the sky under the hem, lit by it: the trees' backdrop
                    if (y >= 3 && y <= 7) glow += CRGB(c).nscale8(24);

                    // Stars: a fixed hashed sky, each twinkling at its own pace,
                    // washed out where the aurora is bright.
                    if (y >= 3)
                    {
                        const uint8_t hsh = hash8(x, y);
                        if (hsh < 14)
                        {
                            const uint8_t tw = core::isin8(uint8_t((twinkle_ * (3 + (hsh & 3))) >> 5) + uint8_t(hsh * 37));
                            const uint8_t sv = scale8(uint8_t(20 + scale8(tw, 90)), uint8_t(255 - lit));
                            c += CRGB(sv, sv, qadd8(sv, sv >> 3));
                        }
                    }
                    // A faint night-sky gradient, so the trees have something to
                    // stand against even when the aurora is quiet.
                    if (y < 8) c += CRGB(0, uint8_t(8 - y), uint8_t((8 - y) * 2));

                    if (trees)
                    {
                        if (y >= 1 && y <= kForestRows && x < 16 && (pgmWord(&kForest[y - 1]) >> x & 1) != 0)
                            c = CRGB::Black;
                        else if (y == 0) c = CRGB(6, 8, 12) + glow; // snow, lit by the sky
                    }
                    f.at(x, y) = c;
                }
            }
        }

    private:
        // TODO(helpers): replace with a shared pgm word reader if one lands.
        static uint16_t pgmWord(const uint16_t* p)
        {
            const auto* b = reinterpret_cast<const uint8_t*>(p);
            return uint16_t(CORE_READ_BYTE(b) | (CORE_READ_BYTE(b + 1) << 8));
        }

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
            // Noise units x256 per ms: speed 1 drifts, 100 ripples quickly
            // but stays a curtain (~10 noise units a frame for the rays).
            rate_ = uint16_t(core::sliderMapF(s, 0.3f, 3.0f) * 200.0f);
            floor_ = uint8_t(100 + (155 * (a - 1)) / 99);
            meanStormS_ = uint16_t(core::sliderMapF(a, 600.0f, 30.0f));
        }

        // The button: a storm that swells in 1.5 s rather than 5, or, if
        // one is already fading, back to full from where it is now.
        void callStorm()
        {
            rise_ = 1500;
            if (stormClock_ == 0 || stormClock_ >= rise_ + kHoldMs)
                stormClock_ = uint32_t(storm_) * rise_ / 255 + 1;
        }

        // Substorms arrive at random (Poisson, mean `meanStormS_`), swell for
        // 5 s, hold 8 s and fade over 7 s.
        void substorm(uint16_t dtMs)
        {
            if (stormClock_ == 0)
            {
                // P(start this frame) = dt / mean.
                if (uint32_t(random16()) * meanStormS_ < uint32_t(dtMs) * 65)
                {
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

        static constexpr uint32_t kHoldMs = 8000;
        static constexpr uint32_t kFadeMs = 7000;

        uint32_t slow_ = 0;
        uint32_t fast_ = 0;
        uint32_t twinkle_ = 0;
        uint32_t stormClock_ = 0;
        uint16_t rate_ = 50;
        uint16_t meanStormS_ = 120;
        uint16_t rise_ = 5000;
        int16_t speedSeen_ = -1;
        int16_t activitySeen_ = -1;
        uint8_t storm_ = 0;
        uint8_t floor_ = 180;
    };
}

REGISTER_EFFECT(Aurora, "Северное сияние", Sky)
