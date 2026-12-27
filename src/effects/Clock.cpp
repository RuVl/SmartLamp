// Clock: hours over minutes, read from across the room.
//
// Four layouts share one engine: four digit slots that know what they show
// and what they showed, so a changing digit can crossfade, roll like an
// odometer or have its pixels glide into the new shape. A digit changes when
// the time it shows changes, never "at :00" - an NTP correction that jumps
// the clock simply plays one more transition.
//
// Until the lamp knows the time (no WiFi yet, access-point mode) it shows
// dashes breathing and, in the ring layout, a comet circling as if
// searching; the first sync then morphs the dashes into the time.
//
// The lamp is a cylinder and only about eight columns face a viewer, so every
// layout keeps what must be read within columns 3..12. The seconds ring is
// the matrix border: its top and bottom rows go round the lamp and its two
// sides stand together at the back, so from the front it reads as a dial -
// twelve at the top, six at the bottom - and the comet goes round behind for
// the quarters in between; it is decoration, the digits carry the time.
// «Строка» needs all sixteen columns, so the whole line turns slowly round
// the lamp and every part of it passes the front.

#include <FastLED.h>

#include "core/Draw.h"
#include "core/Env.h"
#include "core/Font.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    using core::Q8;

    constexpr uint8_t kBlank = 0xFF;      // a slot with nothing in it (12 h, "9:05")
    constexpr uint16_t kTransitionMs = 650;

    // «Строка» turns one column every kLineStepMs; the step itself is a short
    // eased glide, so the digits are crisp almost all the time.
    constexpr uint16_t kLineStepMs = 1500;
    constexpr uint16_t kLineGlideMs = 250;

    // Tall digits for «Крупные», narrow enough that two of them and a gap
    // fit the front (columns 3..12). One byte per row, leftmost column in
    // the highest bit, like the shared digit fonts.
    const uint8_t kDigits4x7Rows[] CORE_PROGMEM = {
        0b0110, 0b1001, 0b1001, 0b1001, 0b1001, 0b1001, 0b0110,  // 0
        0b0010, 0b0110, 0b0010, 0b0010, 0b0010, 0b0010, 0b0111,  // 1
        0b0110, 0b1001, 0b0001, 0b0010, 0b0100, 0b1000, 0b1111,  // 2
        0b1110, 0b0001, 0b0001, 0b0110, 0b0001, 0b0001, 0b1110,  // 3
        0b1001, 0b1001, 0b1001, 0b1111, 0b0001, 0b0001, 0b0001,  // 4 (open top, as in 4x5)
        0b1111, 0b1000, 0b1110, 0b0001, 0b0001, 0b1001, 0b0110,  // 5
        0b0110, 0b1000, 0b1000, 0b1110, 0b1001, 0b1001, 0b0110,  // 6
        0b1111, 0b0001, 0b0001, 0b0010, 0b0100, 0b0100, 0b0100,  // 7
        0b0110, 0b1001, 0b1001, 0b0110, 0b1001, 0b1001, 0b0110,  // 8
        0b0110, 0b1001, 0b1001, 0b0111, 0b0001, 0b0001, 0b0110,  // 9
        0b0000, 0b0000, 0b0000, 0b1111, 0b0000, 0b0000, 0b0000,  // -
    };
    constexpr core::DigitFont kDigits4x7{kDigits4x7Rows, 4, 7};

    // The 60 border pixels of the 16x16 matrix, clockwise from the top
    // centre: a minute has exactly one pixel per second.
    void perimeter60(uint8_t i, uint8_t& x, uint8_t& y)
    {
        i %= 60;
        if (i < 8) { x = uint8_t(8 + i); y = 15; return; }           // top, right half
        if (i < 23) { x = 15; y = uint8_t(14 - (i - 8)); return; }   // right side, down
        if (i < 38) { x = uint8_t(14 - (i - 23)); y = 0; return; }   // bottom, leftwards
        if (i < 53) { x = 0; y = uint8_t(1 + (i - 38)); return; }    // left side, up
        x = uint8_t(1 + (i - 53)); y = 15;                            // top, left half
    }

    // Smoothstep on 0..256.
    uint16_t ease(uint16_t t)
    {
        const uint32_t s = uint32_t(t) * t * (768 - 2 * t);
        return uint16_t(s >> 16);
    }

    struct Clock final : core::Effect
    {
        PARAM(layout, "Вид", core::Select{FSTR("Кольцо;Крупные;Строка;Двоичные"), 0});
        PARAM(transition, "Смена цифр", core::Select{FSTR("Плавно;Барабан;Морф"), 2});
        PARAM(fill, "Заливка", core::Select{FSTR("Цвет;Радуга;Переливы"), 0});
        PARAM(h12, "12 часов", core::Switch{false});
        PARAM(color, "Цифры", core::Color{0xFFC060});
        PARAM(ring, "Секунды", core::Color{0x2080FF});

        void begin(core::Frame& f) override
        {
            f.clear();
            // Start from dashes, so the time arrives with a transition.
            for (uint8_t i = 0; i < 4; ++i)
            {
                from_[i] = cur_[i] = core::kDigitDash;
                age_[i] = kTransitionMs;
            }
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const core::Clock& c = core::env().clock;
            hue_ += uint16_t(dtMs) * 4;               // rainbow drift, ~16 s a turn
            noise_ += uint32_t(dtMs) * 3;
            const uint16_t breath = breath_.advance(dtMs, 250);
            if (!c.valid) search_ = uint16_t((search_ + dtMs) % 4000);  // the "searching" comet's 4 s lap

            digits_ = color.rgb();
            accent_ = ring.rgb();
            mode_ = uint8_t(fill);

            uint8_t want[4];
            target(c, want);
            for (uint8_t i = 0; i < 4; ++i)
            {
                if (want[i] != cur_[i])
                {
                    from_[i] = cur_[i];
                    cur_[i] = want[i];
                    age_[i] = 0;
                }
                const uint32_t a = uint32_t(age_[i]) + dtMs;
                age_[i] = uint16_t(a > kTransitionMs ? kTransitionMs : a);
            }

            // Breathing dashes say "I do not know the time" without blinking.
            level_ = c.valid ? 255 : core::osc8(breath, 60, 200);

            f.clear();
            shift_ = 0;
            switch (uint8_t(layout))
            {
            case 1:
                drawSlots(f, kDigits4x7, 3, 9, 15, 6);
                drawSecondsDot(f, c);
                break;
            case 2:
                turnLine(dtMs);
                drawLine(f, c);
                break;
            case 3:
                drawBinary(f, c, dtMs);
                break;
            default:
                drawRing(f, c);
                drawSlots(f, core::kDigits4x5, 3, 9, 13, 6);
                break;
            }
        }

    private:
        // The four digits the clock should show now.
        void target(const core::Clock& c, uint8_t out[4]) const
        {
            if (!c.valid)
            {
                for (uint8_t i = 0; i < 4; ++i) out[i] = core::kDigitDash;
                return;
            }
            uint8_t h = c.hour;
            bool blankTens = false;
            if (h12.on())
            {
                h = uint8_t(h % 12 == 0 ? 12 : h % 12);
                blankTens = h < 10;   // "9:05", the way a 12-hour clock reads
            }
            out[0] = blankTens ? kBlank : uint8_t(h / 10);
            out[1] = uint8_t(h % 10);
            out[2] = uint8_t(c.minute / 10);
            out[3] = uint8_t(c.minute % 10);
        }

        // ---- colour ----

        CRGB paint(int16_t x, int16_t y) const
        {
            switch (mode_)
            {
            case 1:   // a slow diagonal rainbow
                return CHSV(uint8_t((x + y) * 6 + (hue_ >> 8)), 230, 255);
            case 2:   // the two picked colours flowing into each other
            {
                const uint8_t n = inoise8(uint16_t(x * 45), uint16_t(y * 45), uint16_t(noise_ >> 4));
                // inoise8 rarely leaves 50..200: stretch that to the full mix.
                const uint8_t t = qsub8(n, 50);
                return blend(digits_, accent_, qadd8(t, t));
            }
            default:
                return digits_;
            }
        }

        CRGB ringPaint(uint8_t index) const
        {
            if (mode_ == 1) return CHSV(uint8_t(index * 4 + (hue_ >> 8)), 230, 255);
            return accent_;
        }

        static CRGB dim(CRGB c, uint8_t level)
        {
            return c.nscale8_video(level);
        }

        // ---- digits ----

        void drawSlots(const core::Frame& f, const core::DigitFont& font, uint8_t xLeft, uint8_t xRight,
                       uint8_t topHours, uint8_t topMinutes)
        {
            const uint8_t xs[4] = {xLeft, xRight, xLeft, xRight};
            const uint8_t tops[4] = {topHours, topHours, topMinutes, topMinutes};
            for (uint8_t i = 0; i < 4; ++i) drawSlot(f, font, i, xs[i], tops[i]);
        }

        void drawSlot(const core::Frame& f, const core::DigitFont& font, uint8_t i, int16_t x0, int16_t top)
        {
            const uint16_t p = ease(uint16_t((uint32_t(age_[i]) * 256) / kTransitionMs));
            const uint8_t from = from_[i];
            const uint8_t to = cur_[i];
            if (p >= 256 || from == to)
            {
                glyph(f, font, to, x0, top, 0, level_, top);
                return;
            }
            switch (uint8_t(transition))
            {
            case 1:   // odometer: the old digit rolls up and out, the new one in from below
            {
                const Q8 o = Q8((uint32_t(font.height + 1) * 256 * p) >> 8);
                glyph(f, font, from, x0, top, o, level_, top);
                glyph(f, font, to, x0, top, o - core::q8(font.height + 1), level_, top);
                break;
            }
            case 2:
                morph(f, font, from, to, x0, top, p);
                break;
            default:  // crossfade
                glyph(f, font, from, x0, top, 0, scale8(level_, uint8_t(255 - (p > 255 ? 255 : p))), top);
                glyph(f, font, to, x0, top, 0, scale8(level_, uint8_t(p > 255 ? 255 : p)), top);
                break;
            }
        }

        // A digit shifted up by `lift` (Q8 rows), clipped to its own cell so
        // the odometer roll does not spill into the neighbouring row of digits.
        void glyph(const core::Frame& f, const core::DigitFont& font, uint8_t g, int16_t x0, int16_t top,
                   Q8 lift, uint8_t level, int16_t cellTop)
        {
            if (g == kBlank || level == 0) return;
            const int16_t cellBottom = int16_t(cellTop - font.height + 1);
            for (uint8_t r = 0; r < font.height; ++r)
                for (uint8_t cx = 0; cx < font.width; ++cx)
                {
                    if (!core::digitPixel(font, g, cx, r)) continue;
                    const Q8 y = core::q8(top - r) + lift;
                    const int32_t yi = core::q8Floor(y);
                    const uint8_t fr = core::q8Frac(y);
                    const Q8 x = core::q8(x0 + cx) + shift_;
                    const CRGB c = dim(paint(int16_t(core::q8Round(x)), int16_t(yi)), level);
                    if (yi >= cellBottom && yi <= cellTop)
                        plotX(f, x, yi, c, uint16_t(256 - fr));
                    if (fr != 0 && yi + 1 >= cellBottom && yi + 1 <= cellTop)
                        plotX(f, x, yi + 1, c, fr);
                }
        }

        // A pixel at a fractional column (the turning «Строка»), split
        // between its two columns. With no shift it is a plain plot.
        static void plotX(const core::Frame& f, Q8 x, int32_t y, CRGB c, uint16_t cover = 256)
        {
            const int32_t xi = core::q8Floor(x);
            const uint8_t fx = core::q8Frac(x);
            core::plot(f, xi, y, c, core::Blend::Add, uint16_t((uint32_t(cover) * (256 - fx)) >> 8));
            if (fx != 0) core::plot(f, xi + 1, y, c, core::Blend::Add, uint16_t((uint32_t(cover) * fx) >> 8));
        }

        // «Строка» turns leftwards one column per kLineStepMs, gliding over
        // the last kLineGlideMs of each step: a full turn in 24 s.
        void turnLine(uint16_t dtMs)
        {
            constexpr uint32_t kTurnMs = uint32_t(kLineStepMs) * MATRIX_WIDTH;
            lineMs_ = uint16_t((uint32_t(lineMs_) + dtMs) % kTurnMs);
            const uint16_t step = lineMs_ / kLineStepMs;
            const uint16_t within = lineMs_ % kLineStepMs;
            constexpr uint16_t kHold = kLineStepMs - kLineGlideMs;
            const uint16_t glide = within < kHold ? 0 : ease(uint16_t(uint32_t(within - kHold) * 256 / kLineGlideMs));
            shift_ = -(core::q8(step) + Q8(glide > 256 ? 256 : glide));
        }

        // Every lit pixel of the new digit flies in from the nearest lit pixel
        // of the old one; old pixels nobody claimed fly to their nearest new
        // pixel. Pixels split and merge, and the shape flows into the next.
        void morph(const core::Frame& f, const core::DigitFont& font, uint8_t from, uint8_t to,
                   int16_t x0, int16_t top, uint16_t p)
        {
            uint8_t ax[35], ay[35], bx[35], by[35];
            uint8_t na = collect(font, from, ax, ay);
            const uint8_t nb = collect(font, to, bx, by);
            if (na == 0 || nb == 0)
            {
                // Nothing to fly from or to (a blank 12-hour slot): fade instead.
                glyph(f, font, from, x0, top, 0, scale8(level_, uint8_t(255 - (p > 255 ? 255 : p))), top);
                glyph(f, font, to, x0, top, 0, scale8(level_, uint8_t(p > 255 ? 255 : p)), top);
                return;
            }
            uint64_t claimed = 0;
            for (uint8_t j = 0; j < nb; ++j)
            {
                const uint8_t i = nearest(bx[j], by[j], ax, ay, na);
                claimed |= uint64_t(1) << i;
                flyer(f, x0, top, ax[i], ay[i], bx[j], by[j], p);
            }
            for (uint8_t i = 0; i < na; ++i)
            {
                if (claimed >> i & 1) continue;
                const uint8_t j = nearest(ax[i], ay[i], bx, by, nb);
                flyer(f, x0, top, ax[i], ay[i], bx[j], by[j], p);
            }
        }

        static uint8_t collect(const core::DigitFont& font, uint8_t g, uint8_t* xs, uint8_t* ys)
        {
            uint8_t n = 0;
            if (g == kBlank) return 0;
            for (uint8_t r = 0; r < font.height; ++r)
                for (uint8_t cx = 0; cx < font.width; ++cx)
                    if (core::digitPixel(font, g, cx, r) && n < 35)
                    {
                        xs[n] = cx;
                        ys[n] = r;
                        ++n;
                    }
            return n;
        }

        static uint8_t nearest(uint8_t x, uint8_t y, const uint8_t* xs, const uint8_t* ys, uint8_t n)
        {
            uint8_t best = 0;
            uint16_t bestD = 0xFFFF;
            for (uint8_t i = 0; i < n; ++i)
            {
                const int16_t dx = int16_t(xs[i]) - x;
                const int16_t dy = int16_t(ys[i]) - y;
                const auto d = uint16_t(dx * dx + dy * dy);
                if (d < bestD)
                {
                    bestD = d;
                    best = i;
                }
            }
            return best;
        }

        void flyer(const core::Frame& f, int16_t x0, int16_t top, uint8_t ax, uint8_t ay, uint8_t bx, uint8_t by,
                   uint16_t p)
        {
            const Q8 x = core::q8Lerp(core::q8(x0 + ax), core::q8(x0 + bx), p) + shift_;
            const Q8 y = core::q8Lerp(core::q8(top - ay), core::q8(top - by), p);
            const CRGB c = dim(paint(int16_t(core::q8Round(x)), int16_t(core::q8Round(y))), level_);
            // Max: two pixels merging into one must not burn it to white.
            core::pointWu(f, x, y, c, core::Blend::Max);
        }

        // ---- layouts ----

        // Seconds as a comet on the border, a dim dial of twelve marks under it.
        void drawRing(const core::Frame& f, const core::Clock& c)
        {
            for (uint8_t i = 0; i < 60; i += 5)
            {
                uint8_t x, y;
                perimeter60(i, x, y);
                core::plot(f, x, y, dim(ringPaint(i), i % 15 == 0 ? 50 : 26), core::Blend::Max);
            }
            // Position in pixels along the border, Q8. Before the first sync
            // the comet circles every four seconds: searching, not telling.
            const Q8 pos = c.valid ? Q8(c.second) * 256 + Q8(uint32_t(c.ms) * 256 / 1000)
                                   : Q8((uint32_t(search_) * 60 * 256) / 4000);
            const uint8_t level = c.valid ? 255 : 110;
            constexpr int16_t kTail = 7;
            const int16_t head = int16_t(core::q8Floor(pos));
            for (int16_t i = int16_t(head - kTail); i <= head + 1; ++i)
            {
                const Q8 d = pos - core::q8(i);   // how far behind the head, Q8
                uint16_t bri;
                if (d < 0)
                    bri = uint16_t(256 + d);       // the leading pixel, anti-aliased
                else
                {
                    const int32_t t = core::q8(kTail) - d;
                    if (t <= 0) continue;
                    const uint32_t u = uint32_t(t) * 256 / uint32_t(core::q8(kTail));
                    bri = uint16_t((u * u) >> 8);  // quadratic fade: a tail, not a bar
                }
                const uint8_t idx = uint8_t((i + 120) % 60);
                uint8_t x, y;
                perimeter60(idx, x, y);
                const uint8_t b = uint8_t(bri > 255 ? 255 : bri);
                core::plot(f, x, y, dim(ringPaint(idx), scale8(b, level)), core::Blend::Max);
            }
        }

        // Large layout: a dot glides along the gap between the rows once
        // round the lamp a minute - through the joint at :00, past the front
        // at :30 - so it never jumps back.
        void drawSecondsDot(const core::Frame& f, const core::Clock& c)
        {
            if (!c.valid) return;
            const uint32_t ms = uint32_t(c.second) * 1000 + c.ms;
            const Q8 x = Q8(ms * f.width() * 256 / 60000) - core::q8(0.5);
            core::pointWu(f, x, core::q8(7.5), dim(ringPaint(uint8_t(c.second)), 150), core::Blend::Max);
        }

        // HH:MM in 3x5 on top, the date below, the day of the week as a dot.
        void drawLine(const core::Frame& f, const core::Clock& c)
        {
            drawSlotsLine(f);
            // The colon sits between columns 7 and 8 (16 has no middle
            // column) and blinks softly with the seconds.
            const uint8_t colon = c.valid ? core::osc8(uint16_t(uint32_t(c.ms) * 65536 / 1000 + 16384), 40, 255)
                                          : level_;
            core::pointWu(f, core::q8(7.5) + shift_, core::q8(12), dim(paint(7, 12), colon), core::Blend::Add);
            core::pointWu(f, core::q8(7.5) + shift_, core::q8(10), dim(paint(7, 10), colon), core::Blend::Add);
            if (!c.valid) return;

            const uint8_t dateLevel = 150;
            const uint8_t date[4] = {uint8_t(c.day / 10), uint8_t(c.day % 10), uint8_t(c.month / 10),
                                     uint8_t(c.month % 10)};
            const uint8_t xs[4] = {0, 4, 9, 13};
            for (uint8_t i = 0; i < 4; ++i)
                for (uint8_t r = 0; r < 5; ++r)
                    for (uint8_t cx = 0; cx < 3; ++cx)
                        if (core::digitPixel(core::kDigits3x5, date[i], cx, r))
                            plotX(f, core::q8(xs[i] + cx) + shift_, 6 - r,
                                  dim(accent(xs[i] + cx, 6 - r), dateLevel));
            core::pointWu(f, core::q8(7.5) + shift_, core::q8(2), dim(accent(7, 2), dateLevel), core::Blend::Add);

            // Monday .. Sunday as seven dots along the bottom, today lit.
            for (uint8_t d = 1; d <= 7; ++d)
            {
                const auto x = uint8_t(d * 2);
                plotX(f, core::q8(x) + shift_, 0, dim(accent(x, 0), d == c.weekday ? 220 : 20));
            }
        }

        void drawSlotsLine(const core::Frame& f)
        {
            const uint8_t xs[4] = {0, 4, 9, 13};
            for (uint8_t i = 0; i < 4; ++i) drawSlot(f, core::kDigits3x5, i, xs[i], 13);
        }

        CRGB accent(int16_t x, int16_t y) const
        {
            return mode_ == 1 ? paint(x, y) : accent_;
        }

        // Binary: six columns (tens and units of hours, minutes, seconds),
        // four bits each from the bottom. All three pairs face the front:
        // columns 3-4, 7-8 and 11-12, two dark columns between pairs. Within
        // a pair the tens are dimmer than the units, so two lit bits side by
        // side still read as two. Unlit bits stay faintly visible so the
        // grid reads; bits ease on and off instead of blinking.
        void drawBinary(const core::Frame& f, const core::Clock& c, uint16_t dtMs)
        {
            uint8_t hour = c.hour;
            if (h12.on()) hour = uint8_t(hour % 12 == 0 ? 12 : hour % 12);
            const uint8_t v[6] = {uint8_t(hour / 10), uint8_t(hour % 10), uint8_t(c.minute / 10),
                                  uint8_t(c.minute % 10), uint8_t(c.second / 10), uint8_t(c.second % 10)};
            const uint8_t step = uint8_t(dtMs > 127 ? 255 : dtMs * 2);   // ~130 ms on or off
            for (uint8_t col = 0; col < 6; ++col)
            {
                const uint8_t x = uint8_t(3 + (col / 2) * 4 + col % 2);
                for (uint8_t b = 0; b < 4; ++b)
                {
                    uint8_t& lv = bits_[col * 4 + b];
                    const uint8_t want = c.valid ? ((v[col] >> b & 1) ? 255 : 0) : 0;
                    if (want > lv) lv = qadd8(lv, step);
                    else if (want < lv) lv = qsub8(lv, step);
                    const uint8_t y0 = uint8_t(1 + b * 4);
                    // Tens dimmer than units: they stand right next to them.
                    const uint8_t peak = col % 2 == 0 ? 140 : 255;
                    const uint8_t floor = c.valid ? 10 : scale8(level_, 40);
                    const uint8_t bri = uint8_t(floor + scale8(lv, uint8_t(peak - floor)));
                    for (uint8_t dy = 0; dy < 3; ++dy)
                    {
                        const uint8_t y = uint8_t(y0 + dy);
                        const CRGB base = col >= 4 ? accent(x, y) : paint(x, y);
                        core::plot(f, x, y, dim(base, bri), core::Blend::Over);
                    }
                }
            }
        }

        core::Phase breath_;
        uint32_t noise_ = 0;
        uint16_t hue_ = 0;
        uint16_t search_ = 0;
        uint16_t lineMs_ = 0;
        Q8 shift_ = 0;   // «Строка»'s turn round the lamp, Q8 columns; 0 for the rest
        uint16_t age_[4] = {};
        uint8_t from_[4] = {};
        uint8_t cur_[4] = {};
        uint8_t bits_[24] = {};
        CRGB digits_;
        CRGB accent_;
        uint8_t level_ = 255;
        uint8_t mode_ = 0;
    };
}

REGISTER_EFFECT(Clock, "Часы", Text)
