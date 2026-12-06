// Neon sign: the lamp's text bent from glass tubes on a dark brick wall.
//
// The tubes are drawn twice: once in their pure colour and blurred - the glow
// they throw on the bricks around them - and once on top with white-hot
// cores. On start the letters strike one after another with the stutter of a
// cold tube; later, now and then, one letter misbehaves: it buzzes, flickers
// or dies for a moment. Text that fits the matrix stands still, longer text
// creeps past.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/Font.h"
#include "core/FrameOps.h"
#include "core/Registry.h"

namespace
{
    using core::Q8;

    constexpr const core::Font& kFont = core::kFont5x8;
    constexpr int16_t kTop = 11;          // capitals on rows 5..10
    constexpr uint8_t kGap = 10;          // between repeats of a scrolling text
    constexpr uint16_t kStrikeMs = 260;   // one letter's ignition stutter

    // Brightness of a cold tube striking, `t` ms into its ignition: a weak
    // flash, dark, a second try, a dip, then steady. Each phase lasts several
    // frames, so it reads as a stutter, not a strobe.
    uint8_t strike(uint16_t t)
    {
        if (t < 50) return 150;
        if (t < 120) return 0;
        if (t < 180) return 220;
        if (t < 230) return 60;
        return 255;
    }

    // Small deterministic hash, for per-letter delays and brick shades.
    uint8_t hash8(uint16_t v)
    {
        v ^= v << 7;
        v ^= v >> 9;
        v *= 0x2F5B;
        return uint8_t(v ^ (v >> 8));
    }

    struct NeonSign final : core::Effect
    {
        PARAM(text, "Текст", core::Text{});
        PARAM(color, "Неон", core::Color{0xFF2090});
        PARAM(color2, "Второй цвет", core::Color{0x20C0FF});
        PARAM(glitch, "Капризность", 1, 100, 30);
        PARAM(speed, "Скорость", 1, 100, 25);
        PARAM(wall, "Стена", core::Switch{true});

        void begin(core::Frame& f) override
        {
            f.clear();
            restart();
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (text.changed()) restart();
            const char* s = text.str();
            const uint16_t width = core::textWidth(kFont, s);

            if (age_ < 60000) age_ = uint16_t(age_ + dtMs);
            hum_ += dtMs;
            misbehave(dtMs);

            // Fits: centred and still. Longer: a slow ribbon.
            Q8 x0;
            uint32_t period = core::q8(int(width) + kGap);
            if (width <= f.width())
            {
                x0 = core::q8((f.width() - width) / 2);
                period = 0;
            }
            else
            {
                const float pxPerS = core::sliderMapF(speed, 1.5f, 15.0f);
                scroll_ += uint32_t(pxPerS * 256.0f * float(dtMs) / 1000.0f);
                if (scroll_ >= period) scroll_ -= period;
                x0 = -Q8(scroll_);
            }

            // Glow: the tubes in their own colour, blurred onto the wall.
            f.clear();
            tubes(f, s, x0, period, false);
            core::blur2d(f, 172);
            core::blur2d(f, 150);
            f.scale(150);   // the glow is light on bricks, dimmer than the tube
            if (wall.on()) bricks(f);
            // The tubes themselves, cores nearly white.
            visible_ = 0;
            tubes(f, s, x0, period, true);
        }

    private:
        void restart()
        {
            age_ = 0;
            scroll_ = 0;
            bad_ = 0xFF;
            // The first fault comes soon after the sign is lit, so the owner
            // sees what Капризность does; later ones at its own pace.
            nextBad_ = 2500 + core::sliderMap(glitch, 60000, 4000) / 3;
        }

        // Draws every visible copy of the text.
        void tubes(const core::Frame& f, const char* s, Q8 x0, uint32_t period, bool cores)
        {
            const CRGB c1 = color.rgb();
            const CRGB c2 = color2.rgb();
            // A slow, faint hum of the whole sign: alive, not static.
            const uint8_t hum = uint8_t(235 + scale8(inoise8(uint16_t(hum_ / 3), 7), 20));
            Q8 x = x0;
            do
            {
                const char* p = s;
                uint8_t letter = 0;
                uint8_t word = 0;
                Q8 gx = x;
                for (uint32_t cp = core::utf8Next(p); cp != 0; cp = core::utf8Next(p), ++letter)
                {
                    const uint8_t g = core::glyphOf(cp);
                    const uint8_t w = core::glyphWidth(kFont, g);
                    if (g == core::kGlyphSpace) ++word;
                    if (gx + core::q8(w) > 0 && gx < core::q8(f.width()))
                    {
                        if (cores && g != core::kGlyphSpace && letter < 32) visible_ |= uint32_t(1) << letter;
                        const uint8_t lv = scale8(level(letter), hum);
                        if (lv > 0)
                        {
                            CRGB c = (word & 1) ? c2 : c1;
                            if (cores) c = blend(c, CRGB::White, 110);
                            c.nscale8_video(lv);
                            core::drawGlyph(f, kFont, g, gx, kTop, c, 1, core::Blend::Add);
                        }
                    }
                    gx += core::q8(w + 1);
                }
                x += Q8(period);
            } while (period != 0 && x < core::q8(f.width()));
        }

        // Brightness of letter i now: its ignition, then its mood.
        uint8_t level(uint8_t i) const
        {
            const uint16_t start = uint16_t(i * 180 + hash8(i) % 120 + 200);
            if (age_ < start) return 0;
            if (age_ < start + kStrikeMs) return strike(uint16_t(age_ - start));
            if (i != bad_) return 255;
            switch (badKind_)
            {
            case 0:   // a buzz: the letter wavers at a few hertz
                return uint8_t(150 + scale8(sin8(uint8_t(badAge_ / 3)), 105));
            case 1:   // flickers: two drop-outs
                return (badAge_ % 700) < 90 ? 20 : 255;
            default:  // dead for a while, then strikes again
                if (badAge_ < 1800) return 0;
                return strike(uint16_t(badAge_ - 1800 < kStrikeMs ? badAge_ - 1800 : kStrikeMs));
            }
        }

        // Picks a letter to misbehave now and then. Капризность 1 is a sign
        // that never fails; 100 has one letter acting up every few seconds.
        void misbehave(uint16_t dtMs)
        {
            if (bad_ != 0xFF)
            {
                badAge_ = uint16_t(badAge_ + dtMs);
                if (badAge_ >= 2200)
                {
                    bad_ = 0xFF;
                    // Mean pause: a minute at 2, four seconds at 100.
                    const uint16_t mean = core::sliderMap(glitch, 60000, 4000);
                    nextBad_ = mean / 2 + random16(mean);
                }
                return;
            }
            if (glitch <= 1 || visible_ == 0) return;
            if (nextBad_ > dtMs)
            {
                nextBad_ -= dtMs;
                return;
            }
            // Only a letter in sight: a fault off-screen is a fault nobody sees.
            uint8_t n = 0;
            for (uint32_t v = visible_; v != 0; v &= v - 1) ++n;
            uint8_t pick = random8(n);
            for (uint8_t i = 0; i < 32; ++i)
                if ((visible_ >> i & 1) && pick-- == 0)
                {
                    bad_ = i;
                    break;
                }
            badKind_ = random8(3);
            badAge_ = 0;
        }

        // Courses of 3-pixel-high bricks with 1-pixel mortar, offset every
        // other course. The bricks catch the glow; the mortar stays darker.
        static void bricks(const core::Frame& f)
        {
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                const uint8_t course = y / 4;
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    CRGB& px = f.at(x, y);
                    const bool mortar = y % 4 == 3 || (x + course * 4) % 8 == 7;
                    if (mortar)
                    {
                        px.nscale8(110);
                        px += CRGB(3, 2, 2);
                        continue;
                    }
                    const uint8_t brick = uint8_t((x + course * 4) / 8 + course * 5);
                    const uint8_t shade = uint8_t(14 + hash8(brick) % 10);
                    px += CRGB(shade, uint8_t(shade * 2 / 5), uint8_t(shade / 4));
                }
            }
        }

        uint32_t scroll_ = 0;   // Q8 px
        uint32_t hum_ = 0;
        uint16_t age_ = 0;      // ms since the sign was switched on, saturating
        uint32_t nextBad_ = 0;  // ms until the next letter acts up
        uint16_t badAge_ = 0;
        uint8_t bad_ = 0xFF;    // the misbehaving letter, 0xFF for none
        uint8_t badKind_ = 0;
        uint32_t visible_ = 0;  // letters on screen in the last frame, a bit each
    };
}

REGISTER_EFFECT(NeonSign, "Неоновая вывеска", Text)
