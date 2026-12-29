// Neon sign: the lamp's text bent from glass tubes on a dark brick wall.
//
// The tubes are drawn twice: once in their pure colour and blurred - the glow
// they throw on the bricks around them - and once on top a little
// hotter. Not white ones, as in a photograph of neon: behind the shade
// a white core is all one sees, and the sign loses its colour. The glow is
// kept faint and a scrolling text gets 2-px letter gaps: a 5x8 letter has 1-px
// counters, and a strong glow fills them in. On start the letters strike one
// after another with the stutter of a cold tube; later, now and then, one
// letter misbehaves: it buzzes, flickers or dies for a moment. Text that fits
// the front stands still, longer text creeps past.
// «Размер» picks the letters; «Авто» is 5x8 for a text that fits and 6x10
// for one that scrolls. There is no bold 7x13: in the glow its counters fill
// in and the letters turn into blocks.
//
// The lamp is a cylinder and a viewer sees about ten columns of it. A still
// sign must fit those, centred on the front - a wider one would wrap round
// the tube and meet itself at the back - so anything wider scrolls: it runs
// from the joint at the back round the front and back into it (core/Font
// clips text there). The brick wall closes round the lamp.

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Draw.h"
#include "core/Font.h"
#include "core/FrameOps.h"
#include "core/Noise.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    using core::Q8;

    // «Авто»: text that fits stands still in 5x8; a longer one scrolls in
    // 6x10, whose lowercase letters are a row taller and keep their counters
    // open. The tops put every font's capitals round the middle row.
    constexpr int16_t kTopSmall = 11;     // 5x8 capitals on rows 5..10
    constexpr int16_t kTopLarge = 12;     // 6x10 capitals on rows 5..11
    enum Size : uint8_t { kAuto, kSmall, kMedium };
    constexpr uint8_t kFront = 10;        // columns a viewer sees: the widest still sign
    constexpr uint8_t kGap = 10;          // between repeats of a scrolling text
    constexpr uint16_t kStrikeMs = 260;   // one letter's ignition stutter

    // What the sign says while the text slot is empty.
    const char kPlaceholder[] CORE_PROGMEM = "ОТКРЫТО";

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
        PARAM(size, "Размер", core::Select{FSTR("Авто;Мелкий;Средний"), kAuto});

        void begin(core::Frame& f) override
        {
            f.clear();
            restart();
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (text.changed()) restart();
            const char* s = text.str();
            char placeholder[sizeof kPlaceholder];
            if (*s == 0)
            {
                for (size_t i = 0; i < sizeof kPlaceholder; ++i)
                    placeholder[i] = char(CORE_READ_BYTE(&kPlaceholder[i]));
                s = placeholder;
            }
            const uint16_t width = layout(s, kFront);

            if (age_ < 60000) age_ = uint16_t(age_ + dtMs);
            hum_ += dtMs;
            misbehave(dtMs);

            // Fits the front: centred and still. Longer: a slow ribbon.
            Q8 x0;
            uint32_t period = core::q8(int(width) + kGap);
            if (width <= kFront)
            {
                x0 = core::q8((f.width() - width) / 2);
                period = 0;
            }
            else
            {
                const float pxPerS = core::sliderMapF(speed, 1.2f, 12.0f);
                carry_ += uint32_t(pxPerS * 65536.0f * float(dtMs) / 1000.0f);   // 1/65536 px
                scroll_ += carry_ >> 8;
                carry_ &= 0xFF;
                // Modulo, not minus: a smaller size shortens the period at once.
                if (scroll_ >= period) scroll_ %= period;
                x0 = -Q8(scroll_);
            }

            // Glow: the tubes in their own colour, blurred onto the wall.
            f.clear();
            tubes(f, s, x0, period, false);
            core::blur2d(f, 172);
            f.scale(60);    // light on bricks, well below the tube, so gaps stay dark
            if (wall.on()) bricks(f);
            // The tubes themselves.
            visible_ = 0;
            tubes(f, s, x0, period, true);
        }

    private:
        // Picks the font and the letter gap for `s`; returns its width. A
        // scrolling text gets 2-px gaps (the glow fills a 1-px gap in); a
        // still one keeps them if it then still fits, else closes up to 1.
        uint16_t layout(const char* s, uint8_t w)
        {
            const auto sz = uint8_t(size);
            if (sz == kAuto)
            {
                font_ = &core::kFont5x8;
                top_ = kTopSmall;
                spacing_ = 1;
                const uint16_t small = core::textWidth(*font_, s, spacing_);
                if (small <= w) return small;
                font_ = &core::kFont6x10;
                top_ = kTopLarge;
                spacing_ = 2;
                return core::textWidth(*font_, s, spacing_);
            }
            font_ = sz == kSmall ? &core::kFont5x8 : &core::kFont6x10;
            top_ = sz == kSmall ? kTopSmall : kTopLarge;
            spacing_ = 2;
            const uint16_t loose = core::textWidth(*font_, s, spacing_);
            if (loose <= w) return loose;
            const uint16_t tight = core::textWidth(*font_, s, 1);
            if (tight > w) return loose;
            spacing_ = 1;
            return tight;
        }

        void restart()
        {
            age_ = 0;
            scroll_ = 0;
            carry_ = 0;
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
            const uint8_t hum = uint8_t(235 + scale8(core::noise8(uint16_t(hum_ / 3), 7), 20));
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
                    const core::Font& font = *font_;
                    const uint8_t w = core::glyphWidth(font, g);
                    if (g == core::kGlyphSpace) ++word;
                    if (gx + core::q8(w) > 0 && gx < core::q8(f.width()))
                    {
                        if (cores && g != core::kGlyphSpace && letter < 32) visible_ |= uint32_t(1) << letter;
                        const uint8_t lv = scale8(level(letter), hum);
                        if (lv > 0)
                        {
                            CRGB c = (word & 1) ? c2 : c1;
                            if (cores) c = blend(c, CRGB(255, 190, 120), 80);
                            c.nscale8_video(lv);
                            core::drawGlyph(f, font, g, gx, top_, c, 1, core::Blend::Add);
                        }
                    }
                    gx += core::q8(w + spacing_);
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
            case 0:   // a buzz: the letter wavers, a little over once a second
                return uint8_t(150 + scale8(core::isin8(uint8_t(badAge_ / 3)), 105));
            case 1:   // flickers: four short drop-outs in 2.2 s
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
            // visible_ holds the first 32 letters only; a longer text just
            // has well-behaved letters after the 32nd.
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
                    // Two bricks a course round the lamp: the one across the
                    // joint is one brick, in one shade.
                    const uint8_t brick = uint8_t(((x + course * 4) % 16) / 8 + course * 5);
                    const uint8_t shade = uint8_t(14 + hash8(brick) % 10);
                    px += CRGB(shade, uint8_t(shade * 2 / 5), uint8_t(shade / 4));
                }
            }
        }

        uint32_t scroll_ = 0;   // Q8 px
        uint32_t carry_ = 0;    // 1/65536 px not yet in scroll_
        uint32_t hum_ = 0;
        uint16_t age_ = 0;      // ms since the sign was switched on, saturating
        uint32_t nextBad_ = 0;  // ms until the next letter acts up
        uint16_t badAge_ = 0;
        uint8_t bad_ = 0xFF;    // the misbehaving letter, 0xFF for none
        uint8_t badKind_ = 0;
        const core::Font* font_ = &core::kFont5x8;
        int16_t top_ = kTopSmall;
        uint8_t spacing_ = 1;
        uint32_t visible_ = 0;  // letters on screen in the last frame, a bit each
    };
}

// store: Ваш текст из стеклянных трубок на кирпичной стене: буквы загораются с дрожью холодного неона, и время от времени одна из них капризничает.
REGISTER_EFFECT(NeonSign, "Неоновая вывеска", Text)
