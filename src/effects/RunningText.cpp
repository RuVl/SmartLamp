// Running text: the lamp's text slot, scrolling smoothly across the matrix.
//
// Every glyph column is drawn at a subpixel x and shared between the two LEDs
// it straddles (core/Font.h), so the text glides at any speed instead of
// hopping a whole LED at a time - on a 16-pixel screen that hop is what makes
// most tickers hard to read. The text repeats as a ribbon with a gap, and a
// fresh edit starts entering from the right edge of an empty screen.
//
// {время}, {дата} and {день} in the text are replaced with the time, the date
// and the day of the week from the lamp's clock as the text scrolls.
//
// The lamp is a cylinder: the text enters and leaves at the joint at the back
// (a column straddling it is shared between columns 15 and 0, its real
// neighbours), and everything behind the letters - the rainbow, the wash,
// the fire - closes round the lamp.

#include <stddef.h>

#include <FastLED.h>

#include "core/Curve.h"
#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Env.h"
#include "core/Font.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    using core::Q8;

    constexpr uint8_t kGap = 12;          // blank columns between repeats
    constexpr size_t kExpanded = 160;     // 64 bytes of text, tokens grown into words

    // ---- tokens ----

    // Russian month names in the genitive ("6 декабря") and weekday names,
    // ";"-separated, in flash.
    const char kMonths[] CORE_PROGMEM =
        "января;февраля;марта;апреля;мая;июня;июля;августа;сентября;октября;ноября;декабря";
    const char kWeekdays[] CORE_PROGMEM =
        "понедельник;вторник;среда;четверг;пятница;суббота;воскресенье";

    struct Out
    {
        char* p;
        char* end;
        void put(char c)
        {
            if (p < end) *p++ = c;
        }
        void number(uint8_t v, bool pad)
        {
            if (pad || v >= 10) put(char('0' + v / 10));
            put(char('0' + v % 10));
        }
        // The n-th ";"-separated item of a flash list.
        void item(const char* list, uint8_t n)
        {
            uint8_t i = 0;
            for (const char* s = list;; ++s)
            {
                const char c = char(CORE_READ_BYTE(s));
                if (c == 0) return;
                if (c == ';')
                {
                    if (i++ == n) return;
                    continue;
                }
                if (i == n) put(c);
            }
        }
    };

    // Tokens, in flash like every other string of an effect.
    const char kTokTime[] CORE_PROGMEM = "{время}";
    const char kTokDate[] CORE_PROGMEM = "{дата}";
    const char kTokDay[] CORE_PROGMEM = "{день}";

    // Length of the flash token if s starts with it, else 0.
    size_t match(const char* s, const char* token)
    {
        for (size_t n = 0;; ++n)
        {
            const char t = char(CORE_READ_BYTE(token + n));
            if (t == 0) return n;
            if (s[n] != t) return 0;
        }
    }

    // The text with its tokens replaced, cut at a character boundary if it
    // outgrows the buffer.
    void expand(const char* in, char* out, size_t cap, const core::Clock& c)
    {
        Out o{out, out + cap - 1};
        while (*in != 0)
        {
            size_t n = 0;
            if (*in == '{' && (n = match(in, kTokTime)) != 0)
            {
                if (c.valid)
                {
                    o.number(c.hour, true);
                    o.put(':');
                    o.number(c.minute, true);
                }
                else
                {
                    o.put('-');
                    o.put('-');
                    o.put(':');
                    o.put('-');
                    o.put('-');
                }
            }
            else if (*in == '{' && (n = match(in, kTokDate)) != 0)
            {
                if (c.valid)
                {
                    o.number(c.day, false);
                    o.put(' ');
                    o.item(kMonths, uint8_t(c.month - 1));
                }
            }
            else if (*in == '{' && (n = match(in, kTokDay)) != 0)
            {
                if (c.valid) o.item(kWeekdays, uint8_t(c.weekday - 1));
            }
            else
            {
                o.put(*in);
                n = 1;
            }
            in += n;
        }
        // A full buffer may have cut the last letter in half: drop the half.
        char* q = o.p;
        while (q > out && (uint8_t(q[-1]) & 0xC0) == 0x80) --q;
        if (q > out)
        {
            const auto lead = uint8_t(q[-1]);
            const ptrdiff_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
            if (o.p - (q - 1) < need) o.p = q - 1;
        }
        *o.p = 0;
    }

    // What an empty text slot shows: the time and the date, so the lamp is
    // never a dark wash with nothing on it.
    void fallback(char* out, size_t cap, const core::Clock& c)
    {
        Out o{out, out + cap - 1};
        if (c.valid)
        {
            o.number(c.hour, true);
            o.put(':');
            o.number(c.minute, true);
            o.put(' ');
            o.put(' ');
            o.number(c.day, false);
            o.put(' ');
            o.item(kMonths, uint8_t(c.month - 1));
        }
        else
        {
            o.put('-');
            o.put('-');
            o.put(':');
            o.put('-');
            o.put('-');
        }
        *o.p = 0;
    }

    // ---- fonts ----

    struct Face
    {
        const core::Font* font;
        uint8_t scaleY;
        int8_t top;        // frame row of the cell's top row, capitals centred
        int8_t capTop;     // frame row of the capitals' top row, so placed
        uint8_t lift;      // how far a wave or a hop may move a letter, in px x 4
        uint8_t fireDrop;  // rows the text sinks in Огонь, to leave the flames room
        bool thin;         // drawn with the bold strokes undone (Крупный)
    };

    // Обычный 6x10, Мелкий 5x8, Крупный 7x13 bold, Высокий 5x8 stretched x2.
    // The numbers in flash and the font picked by a conditional: a switch
    // returning Faces compiles to a 48-byte table in DRAM.
    const uint8_t kFaces[4][5] CORE_PROGMEM = {
        {1, 12, 11, 8, 3},   // scaleY, top, capTop, lift, fireDrop
        {1, 11, 10, 8, 3},
        {1, 13, 11, 5, 2},
        {2, 15, 13, 2, 0},
    };

    Face faceOf(uint8_t i)
    {
        if (i > 3) i = 0;
        const uint8_t* r = kFaces[i];
        const core::Font* font = i == 2 ? &core::kFont7x13B : (i == 0 ? &core::kFont6x10 : &core::kFont5x8);
        return {font, CORE_READ_BYTE(r), int8_t(CORE_READ_BYTE(r + 1)), int8_t(CORE_READ_BYTE(r + 2)),
                CORE_READ_BYTE(r + 3), CORE_READ_BYTE(r + 4), i == 2};
    }

    struct RunningText final : core::Effect
    {
        PARAM(text, "Текст", core::Text{});
        PARAM(speed, "Скорость", 1, 100, 50);
        PARAM(font, "Шрифт", core::Select{FSTR("Обычный;Мелкий;Крупный;Высокий"), 0});
        PARAM(fill, "Заливка", core::Select{FSTR("Цвет;Радуга;Буквы;Огонь;Блёстки"), 0});
        PARAM(motion, "Движение", core::Select{FSTR("Прямо;Волна;Прыжки"), 0});
        PARAM(color, "Цвет", core::Color{0xFFB050});
        PARAM(back, "Фон", core::Switch{true});

        void begin(core::Frame& f) override
        {
            f.clear();
            pos_ = 0;
            carry_ = 0;
            for (uint8_t& h : heat_) h = 0;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            // A new text starts over, entering from the right.
            if (text.changed()) pos_ = 0;

            char buf[kExpanded];
            expand(text.str(), buf, sizeof buf, core::env().clock);
            if (buf[0] == 0) fallback(buf, sizeof buf, core::env().clock);

            face_ = faceOf(uint8_t(font));
            const Face& face = face_;
            const uint16_t width = core::textWidth(*face.font, buf);

            // 2.5 px/s at 1 (a word every few seconds), 18 at 100 (about three
            // letters a second): a viewer reads through the ~8 columns that
            // face them, and faster than that a letter is in front for a
            // blink.
            const float pxPerS = core::sliderMapF(speed, 2.5f, 18.0f);
            // In 1/65536 px, the fraction carried over, so slow speeds are exact.
            carry_ += uint32_t(pxPerS * 65536.0f * float(dtMs) / 1000.0f);
            pos_ += carry_ >> 8;
            carry_ &= 0xFF;

            // Wrap once the first copy has left on the left; the ribbon repeats
            // every width + gap.
            const uint32_t period = core::q8(int(width) + kGap);
            const uint32_t enter = core::q8(f.width());
            if (pos_ >= enter + period) pos_ -= period;

            hue_.advance(dtMs, 120);
            wave_.advance(dtMs, uint8_t(motion) == 2 ? 750 : 500);
            noise_ += dtMs;
            mode_ = uint8_t(fill);
            color_ = color.rgb();
            motion_ = uint8_t(motion);
            if (mode_ == 3) face_.top = int8_t(face_.top - face_.fireDrop);

            f.clear();
            if (width > 0)
            {
                Q8 x = Q8(enter) - Q8(pos_);
                while (x < core::q8(f.width()))
                {
                    run(f, buf, x);
                    x += Q8(period);
                }
            }

            if (mode_ == 3) burn(f, dtMs);
            else if (back.on()) background(f);
        }

    private:
        // One copy of the text with its left edge at x.
        void run(const core::Frame& f, const char* s, Q8 x)
        {
            const core::Font& fnt = *face_.font;
            uint8_t index = 0;
            for (uint32_t cp = core::utf8Next(s); cp != 0; cp = core::utf8Next(s), ++index)
            {
                const uint8_t g = core::glyphOf(cp);
                const uint8_t w = core::glyphWidth(fnt, g);
                if (x + core::q8(w) > -core::q8(1) && x < core::q8(f.width())) glyph(f, g, w, x, index);
                x += core::q8(w + 1);
                if (x >= core::q8(f.width())) return;
            }
        }

        void glyph(const core::Frame& f, uint8_t g, uint8_t w, Q8 x, uint8_t index)
        {
            const core::Font& fnt = *face_.font;
            const Q8 amp = Q8(face_.lift) * 64;   // px x 4 -> Q8
            Q8 hop = 0;
            if (motion_ == 2)
            {
                // Letters hop one after another: each is in the air for a
                // third of the cycle, the next one an eighth of a cycle later.
                const auto u = uint16_t(wave_.get() - uint16_t(index * 8192u));
                if (u < 21845) hop = core::q8Sin(uint16_t(u + (u >> 1)), amp + amp / 2);
            }
            for (uint8_t col = 0; col < w; ++col)
            {
                uint16_t bits = core::glyphColumn(fnt, g, col);
                // The bold 7x13 is the regular one with every stroke doubled
                // rightwards; on 16 LEDs that fills the counters in and the
                // letters become blocks. A pixel whose right neighbour is lit
                // undoes the doubling: the thin 7x13 back.
                if (face_.thin) bits &= col + 1 < w ? core::glyphColumn(fnt, g, uint8_t(col + 1)) : 0;
                if (bits == 0) continue;
                const Q8 cx = x + core::q8(col);
                // core::plot wraps x round the lamp: a column past either
                // edge would land on the text at the other one. Only the
                // column straddling the joint is drawn, shared by 15 and 0.
                if (cx <= -core::q8(1) || cx >= core::q8(f.width())) continue;
                Q8 lift = hop;
                // A demoscene sine scroller: one wave per screen width.
                if (motion_ == 1) lift = core::q8Sin(uint16_t(wave_.get() + uint32_t(cx) * 16), amp);
                for (uint8_t row = 0; row < fnt.height; ++row)
                {
                    if ((bits >> row & 1) == 0) continue;
                    for (uint8_t k = 0; k < face_.scaleY; ++k)
                    {
                        const Q8 y = core::q8(face_.top - row * face_.scaleY - k) + lift;
                        dot(f, cx, y, index);
                    }
                }
            }
        }

        // One inked pixel of a glyph at a subpixel position, its light shared
        // between the LEDs it covers. Add: neighbouring columns' shares sum
        // back to the full colour.
        void dot(const core::Frame& f, Q8 x, Q8 y, uint8_t index)
        {
            const int32_t ix = core::q8Floor(x);
            const int32_t iy = core::q8Floor(y);
            const uint16_t fx = core::q8Frac(x);
            const uint16_t fy = core::q8Frac(y);
            const CRGB c = paint(int16_t(core::q8Round(x)), int16_t(core::q8Round(y)), index);
            if (fy == 0)
            {
                core::plot(f, ix, iy, c, core::Blend::Add, uint16_t(256 - fx));
                core::plot(f, ix + 1, iy, c, core::Blend::Add, fx);
                return;
            }
            core::plot(f, ix, iy, c, core::Blend::Add, uint16_t(((256 - fx) * (256 - fy)) >> 8));
            core::plot(f, ix + 1, iy, c, core::Blend::Add, uint16_t((fx * (256 - fy)) >> 8));
            core::plot(f, ix, iy + 1, c, core::Blend::Add, uint16_t(((256 - fx) * fy) >> 8));
            core::plot(f, ix + 1, iy + 1, c, core::Blend::Add, uint16_t((fx * fy) >> 8));
        }

        CRGB paint(int16_t x, int16_t y, uint8_t index) const
        {
            const auto drift = uint8_t(hue_.get() >> 8);
            switch (mode_)
            {
            case 1:   // a rainbow flowing across the screen, not stuck to the letters
                // Once round the wheel per turn of the lamp: no step at the joint.
                return CHSV(uint8_t(x * (256 / MATRIX_WIDTH) + y * 3 - drift), 255, 255);
            case 2:   // every letter its own colour
                return CHSV(uint8_t(index * 37 + drift), 240, 255);
            case 3:   // white mask: burn() turns it into fire
                return CRGB::White;
            case 4:
            {
                // Glitter: every screen point has its own slow clock, offset by
                // a hash; for a short part of its cycle the point swells white
                // and fades - over ~10 frames, so it twinkles, not strobes.
                // A hash, not noise: this runs for every inked dot.
                const auto h = uint8_t((x * 37 + y * 113) ^ (x * y * 29));
                const auto ph = uint8_t(h * 7 + uint8_t(noise_ / 5));
                if (ph >= 48) return color_;
                const uint8_t s = ph < 24 ? uint8_t(ph * 10) : uint8_t((48 - ph) * 10);
                return blend(color_, CRGB::White, s);
            }
            default:
                return color_;
            }
        }

        // A dim wash of the text's own colours behind it, slowly breathing, so
        // a dark room does not see a black lamp with a few letters on it.
        //
        // The wash is slow and soft, so noise is sampled on a grid (one node
        // every 4 px, 20 calls a frame instead of 256) and interpolated. Round
        // the lamp the grid is 4 nodes wide and closes into a ring (node 4 is
        // node 0), sampled from ring noise so the wash has no joint.
        void background(const core::Frame& f) const
        {
            constexpr uint8_t kNodes = MATRIX_WIDTH / 4;
            uint8_t grid[5][kNodes + 1];
            const auto z = uint16_t(noise_ / 4);
            core::CylNoise ring;
            ring.setup(30); // 120 between nodes 4 px apart, as on the flat grid
            for (uint8_t j = 0; j < 5; ++j)
            {
                for (uint8_t i = 0; i < kNodes; ++i)
                    grid[j][i] = inoise8(ring.u(uint8_t(i * 4)), ring.v(uint8_t(i * 4)), uint16_t(j * 120 + z));
                grid[j][kNodes] = grid[j][0];
            }
            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    CRGB& px = f.at(x, y);
                    const uint8_t m = px.r > px.g ? (px.r > px.b ? px.r : px.b) : (px.g > px.b ? px.g : px.b);
                    if (m >= 250) continue;
                    const uint8_t gx = x >> 2, gy = y >> 2, fx = uint8_t((x & 3) * 64), fy = uint8_t((y & 3) * 64);
                    const uint8_t top = lerp8by8(grid[gy][gx], grid[gy][gx + 1], fx);
                    const uint8_t bot = lerp8by8(grid[gy + 1][gx], grid[gy + 1][gx + 1], fx);
                    const uint8_t n = lerp8by8(top, bot, fy);
                    const uint8_t level = uint8_t(3 + scale8(n, 9));
                    // Glitter belongs on the letters; the wash takes the plain colour.
                    // Per-letter colours wash as the rainbow does: letter
                    // bands of the screen would meet at the joint in a step.
                    CRGB bg = mode_ == 4 ? color_ : (mode_ == 2 ? CHSV(uint8_t(x * (256 / MATRIX_WIDTH) + uint8_t(hue_.get() >> 8)), 240, 255) : paint(int16_t(x), int16_t(y), 0));
                    bg.nscale8_video(scale8(level, uint8_t(255 - m)));
                    px += bg;
                }
        }

        // Fire: the letters are the embers. Their pixels feed heat into a field
        // that rises, spreads sideways and cools; the letters stay white-hot
        // and flames lick up from them, trailing as the text moves.
        void burn(const core::Frame& f, uint16_t dtMs)
        {
            const uint8_t w = f.width();
            const uint8_t h = f.height();
            const int16_t capTop = int16_t(face_.capTop - face_.fireDrop);
            for (uint8_t y = 0; y < h; ++y)
                for (uint8_t x = 0; x < w; ++x)
                {
                    const uint8_t m = f.at(x, y).r;
                    uint8_t& heat = heat_[y * w + x];
                    if (m > heat) heat = m;
                }

            step_ += dtMs;
            while (step_ >= 20)
            {
                step_ -= 20;
                ++tick_;
                // Cooling noise, one 2D sample per 2x2 cell: 64 calls a step,
                // not 240 - the tongues are wider than a pixel anyway.
                // Ring noise, so the tongues close round the lamp; the old
                // sideways drift of the noise is a slow turn of the ring.
                uint8_t cool2[MATRIX_WIDTH / 2 + 1];
                core::CylNoise ring;
                ring.setup(70, uint16_t(tick_ * 176u));
                for (uint8_t y = uint8_t(h - 1); y >= 1; --y)
                {
                    if (y == h - 1 || (y & 1) == 1)
                        for (uint8_t i = 0; i < (w + 1) / 2; ++i)
                        {
                            const auto c = uint8_t(i * 2);
                            const uint8_t n = inoise8(ring.u(c), ring.v(c), uint16_t((y >> 1) * 100 - tick_ * 14));
                            const uint8_t spread = qsub8(n, 64);
                            cool2[i] = uint8_t(8 + scale8(qadd8(spread, spread), 80));
                        }
                    for (uint8_t x = 0; x < w; ++x)
                    {
                        const uint8_t* below = &heat_[(y - 1) * w];
                        // Heat spreads across the joint like anywhere else.
                        const uint16_t l = below[core::wrapX(x > 0 || core::kWrapX ? x - 1 : x)];
                        const uint16_t r = below[core::wrapX(x + 1 < w || core::kWrapX ? x + 1 : x)];
                        const uint16_t rise = uint16_t((below[x] * 2 + l + r) >> 2);
                        // Cooling from noise, not random8: tongues that waver
                        // over several frames instead of flickering per frame.
                        heat_[y * w + x] = qsub8(uint8_t(rise > 255 ? 255 : rise), cool2[x >> 1]);
                    }
                }
                for (uint8_t x = 0; x < w; ++x) heat_[x] = qsub8(heat_[x], 40);
            }

            for (uint8_t y = 0; y < h; ++y)
                for (uint8_t x = 0; x < w; ++x)
                {
                    const uint8_t m = f.at(x, y).r;
                    const uint8_t t = heat_[y * w + x];
                    // Only the letters are white-hot, so their shapes stand out
                    // of the fire; inside their band the fire is a dim glow, so
                    // the counters (the hole of an "о") stay dark.
                    const uint8_t band = int16_t(y) <= capTop ? 30 : 210;
                    CRGB c = HeatColor(scale8(t, band));
                    if (m > 0) c = blend(c, CRGB(255, 225, 150), m);
                    f.at(x, y) = c;
                }
        }

        uint32_t pos_ = 0;           // Q8 px scrolled since the text entered
        uint32_t noise_ = 0;
        uint32_t carry_ = 0;         // 1/65536 px not yet in pos_
        core::Phase hue_;
        core::Phase wave_;
        Face face_ = faceOf(0);
        CRGB color_;
        uint16_t step_ = 0;
        uint16_t tick_ = 0;
        uint8_t mode_ = 0;
        uint8_t motion_ = 0;
        uint8_t heat_[MATRIX_WIDTH * MATRIX_HEIGHT] = {};
    };
}

REGISTER_EFFECT(RunningText, "Бегущая строка", Text)
