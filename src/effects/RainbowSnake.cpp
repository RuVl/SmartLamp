// Rainbow snake and its family: bright emitters paint into a frame that is
// never cleared, and every frame the whole picture is dragged - each row
// sideways by its own noise value, then each column up or down by its own.
// Neighbouring rows and columns are dragged by different amounts, so what an
// emitter paints is pulled out into wriggling rainbow ribbons; a fade keeps
// the ribbons short or lets them wind across the whole lamp.
//
// Modes are the emitters: six points of turning colour that the whole
// picture streams away from round the lamp (the snake), one comet in the
// middle (rainbow or one colour), two or three comets circling, a row of
// flame-coloured emitters across the middle (soaring fire) or along the top,
// dragged downwards (crown fire).
//
// The snake is Petrick's MultipleStream8: there the picture also scrolls a
// fixed distance every frame and keeps 230/256 of itself, so each dot of the
// grid draws a ribbon that the noise bends. Without the scroll, and fading to
// 96/256 a frame, the dots stayed a lattice of confetti that never made a
// ribbon.
//
// The lamp is a tube: rows are dragged round it (what leaves column 15 comes
// back at column 0), and the column drags come from noise sampled on a ring,
// so the joint is just another column. Columns are not wrapped - top and
// bottom are real edges, and paint dragged over them is gone. The snake's
// emitters repeat every 8 columns, so they close round the lamp.
//
// Idea: Stefan Petrick's NoiseSmearing as SottNick's «Радужный змей»,
// «Комета», «Две/Три кометы», «Парящий/Верховой огонь». Own implementation.

#include <math.h>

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
    // Noise units between neighbouring rows/columns, and how far the noise
    // moves in one original frame - the look of the drag field.
    constexpr uint16_t kNoiseStep = 31;
    constexpr uint32_t kNoisePerFrameQ8 = 3000; // inoise8 units x 256
    constexpr uint16_t kDragMs = 33;

    // Per mode: the original frame period (ms), the fade per original frame
    // (keep, of 256), the drag amplitude across and along, the constant drag
    // (Q8 px per original frame, content moving towards +x / +y), the noise
    // pace (Q8 of the standard one) and whether to blur. Stored in flash.
    struct ModeDef
    {
        uint8_t periodMs;
        uint8_t keep;
        uint8_t ampX, ampY;
        int16_t biasX, biasY;
        uint8_t pace;
        uint8_t blur;
    };

    enum Mode : uint8_t { Snake, Comet, MonoComet, TwoComets, ThreeComets, SoaringFire, CrownFire, kModes };

    const ModeDef kModesDef[kModes] CORE_PROGMEM = {
        {60, 230, 1, 2, 280, 0, 255, 0},  // snake: ribbons streaming round the lamp, wriggling up and down
        {36, 254, 7, 7, 0, 0, 128, 0},    // comet: one long streak whirled round
        {40, 254, 7, 7, 0, 0, 128, 0},    // one-colour comet
        {55, 218, 3, 3, -84, 0, 255, 0},  // two comets, drifting round the lamp
        {55, 236, 2, 2, 0, -84, 255, 0},  // three comets, sinking
        {48, 224, 3, 3, 0, 0, 255, 20},   // soaring fire
        {56, 224, 2, 2, 0, -256, 255, 20} // crown fire: dragged down from the top
    };

    ModeDef modeDef(uint8_t m)
    {
        ModeDef d;
        const auto* src = reinterpret_cast<const uint8_t*>(&kModesDef[m < kModes ? m : 0]);
        auto* dst = reinterpret_cast<uint8_t*>(&d);
        for (uint8_t i = 0; i < sizeof(ModeDef); ++i) dst[i] = CORE_READ_BYTE(src + i);
        return d;
    }

    // Moves a line of n pixels by d (Q8) towards higher indices, blending
    // neighbours. On a ring what leaves one end comes in at the other; on a
    // segment black comes in.
    // TODO(helpers): core::shiftRow/shiftColumn do this through Frame::at()
    // with a modulo per pixel (a ROM division on the lamp); this one folds
    // the source index once per line.
    template <typename At>
    void smear(uint8_t n, int32_t d, bool wrap, At at)
    {
        CRGB tmp[kSide];
        for (uint8_t i = 0; i < n; ++i) tmp[i] = at(i);
        const int32_t whole = d >> 8; // floor
        const uint16_t frac = uint16_t(d & 255);
        const uint16_t keep = uint16_t(256 - frac);
        int32_t s = -whole; // source of pixel 0
        if (wrap)
        {
            while (s < 0) s += n;
            while (s >= n) s -= n;
        }
        for (uint8_t i = 0; i < n; ++i, ++s)
        {
            if (wrap && s == n) s = 0;
            // Pixel i is (1 - frac) of tmp[s] and frac of tmp[s - 1].
            const int32_t sb = s - 1;
            CRGB a = CRGB::Black;
            CRGB b = CRGB::Black;
            if (s >= 0 && s < n) a = tmp[s];
            if (wrap)
                b = tmp[sb < 0 ? n - 1 : sb];
            else if (sb >= 0 && sb < n)
                b = tmp[sb];
            if (frac == 0)
            {
                at(i) = a;
                continue;
            }
            at(i) = CRGB(uint8_t((a.r * keep + b.r * frac) >> 8), uint8_t((a.g * keep + b.g * frac) >> 8),
                         uint8_t((a.b * keep + b.b * frac) >> 8));
        }
    }

    // FastLED's blur1d over one line, in place: a pixel keeps 255 - amount
    // and seeps amount/2 into each neighbour; on a ring the ends seep into
    // each other too.
    // TODO(helpers): core::blur2d goes through Frame::at() three times per
    // pixel and out-of-line CRGB maths; at a step's peak it was half the cost.
    template <typename At>
    void blurLine(uint8_t n, uint8_t amount, bool ring, At at)
    {
        const uint8_t keep = uint8_t(255 - amount), seep = uint8_t(amount >> 1);
        CRGB first = at(0);
        first.nscale8(seep);
        CRGB carry = CRGB::Black;
        for (uint8_t i = 0; i < n; ++i)
        {
            CRGB& p = at(i);
            CRGB part = p;
            part.nscale8(seep);
            p.nscale8(keep);
            p += carry;
            if (i > 0) at(uint8_t(i - 1)) += part;
            carry = part;
        }
        if (ring)
        {
            at(0) += carry;
            at(uint8_t(n - 1)) += first;
        }
    }

    struct RainbowSnake final : core::Effect
    {
        PARAM(mode, "Режим",
              core::Select{FSTR("Радужный змей;Комета;Одноцветная комета;Две кометы;Три кометы;"
                                "Парящий огонь;Верховой огонь"),
                           0});
        PARAM(speed, "Скорость", 1, 100, 50);
        PARAM(tail, "Шлейф", 1, 100, 50);
        PARAM(amp, "Размах", 1, 100, 50);
        PARAM(color, "Цвет кометы", core::Color{0x4000FF}); // «Одноцветная комета» only

        void begin(core::Frame& f) override
        {
            f.clear();
            nx_ = uint32_t(random16()) << 8;
            ny_ = uint32_t(random16()) << 8;
            nz_ = uint32_t(random16()) << 8;
            modeSeen_ = -1;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const auto m = uint8_t(mode);
            if (m != modeSeen_ || speed != speedSeen_ || tail != tailSeen_ || amp != ampSeen_) configure(m);

            const uint16_t dt = dtMs > 50 ? 50 : dtMs; // after a stall, resume rather than leap
            const uint8_t w = f.width() < kSide ? f.width() : kSide;
            const uint8_t h = f.height() < kSide ? f.height() : kSide;
            CRGB* px = f.raw();

            // The original's frame - fade, paint, drag the rows, drag the
            // columns - runs as a step ~30 times a second whatever the frame
            // rate, its amounts scaled by the time it covers. Resampling by a
            // fraction blurs a line a little; split into small steps at 60
            // fps, a drag blurred the ribbons several times as much as the
            // original's one step and they dissolved before they got long.
            // Paint is dragged in the step it is laid, as in the original:
            // paint left undragged for a frame blinked against the dragged.
            dragMs_ = uint16_t(dragMs_ + dt);
            if (dragMs_ < kDragMs) return;
            const float sd = float(dragMs_) / periodMs_; // original frames this step covers

            f.scale(uint8_t(255.0f * expf(logKeep_ * sd) + 0.5f));
            if (def_.blur) blur(f, w, h, uint8_t(def_.blur * sd + 0.5f));
            // Pixels the flow carries paint past in one step, beyond the
            // first: at high speed the snake's emitters lay a dash this long,
            // or their ribbons break up into dots.
            const auto run = uint8_t(def_.biasX > 0 ? int32_t(def_.biasX * sd) >> 8 : 0);
            emit(f, dragMs_, w, h, run);
            dragMs_ = 0;

            const auto adv = uint32_t(kNoisePerFrameQ8 * def_.pace / 255 * sd * 256.0f);
            nx_ += adv;
            ny_ += adv;
            nz_ += adv;
            const auto tx = uint16_t(nx_ >> 16), ty = uint16_t(ny_ >> 16), tz = uint16_t(nz_ >> 16);
            // Q8 px per noise unit off centre: the original drags
            // 2 * amplitude / 256 px per unit per frame.
            const auto kx = int32_t(2.0f * def_.ampX * ampMul_ * sd * 256.0f);
            const auto ky = int32_t(2.0f * def_.ampY * ampMul_ * sd * 256.0f);
            const auto bx = int32_t(def_.biasX * sd);
            const auto by = int32_t(def_.biasY * sd);

            for (uint8_t y = 0; y < h; ++y)
            {
                // Rows are rings: what leaves column 15 comes back at 0.
                const int32_t n = int32_t(inoise8(uint16_t(y * kNoiseStep + ty), uint16_t(tz + tx))) - 128;
                const int32_t d = ((n * kx) >> 8) + bx;
                if (d != 0) smear(w, d, core::kWrapX, [&](uint8_t x) -> CRGB& { return px[f.xy(x, y)]; });
            }
            // Columns: noise on a ring round the lamp, so column 15 is
            // column 0's neighbour in the noise too; the ring's centre
            // wanders with the same clock.
            ring_.setup(kNoiseStep, 0, tx, uint16_t(ty + 20000));
            for (uint8_t x = 0; x < w; ++x)
            {
                const int32_t n = int32_t(inoise8(ring_.u(x), ring_.v(x), uint16_t(tz + 40000))) - 128;
                const int32_t d = ((n * ky) >> 8) + by;
                if (d != 0) smear(h, d, false, [&](uint8_t y) -> CRGB& { return px[f.xy(x, y)]; });
            }
        }

    private:
        void configure(uint8_t m)
        {
            if (m != modeSeen_)
            {
                modeSeen_ = m;
                def_ = modeDef(m);
            }
            speedSeen_ = speed;
            tailSeen_ = tail;
            ampSeen_ = amp;
            // Speed runs the original in slow or fast motion: 1 is a third of
            // its pace, 100 three times.
            const float pace = core::sliderMapF(speedSeen_, 0.3f, 3.0f);
            periodMs_ = def_.periodMs / pace;
            time_ = pace;
            // "Шлейф" raises what each original frame keeps to a power: 50 is
            // the original, 1 fades four times as fast, 100 a quarter as fast.
            const float take = core::sliderMapF(int16_t(101 - tailSeen_), 0.25f, 4.0f);
            logKeep_ = logf(def_.keep / 256.0f) * take;
            ampMul_ = core::sliderMapF(ampSeen_, 0.35f, 2.0f) * (1.0f / 0.837f); // 50 -> 1.0
        }

        // Adds c to pixel (x, y), x round the lamp, clipped at top and bottom.
        static void add(const core::Frame& f, int32_t x, int32_t y, CRGB c)
        {
            if (y < 0 || y >= f.height()) return;
            f.at(uint8_t(core::wrapX(x)), uint8_t(y)) += c;
        }

        static void block(const core::Frame& f, int32_t x, int32_t y, CRGB c)
        {
            add(f, x, y, c);
            add(f, x + 1, y, c);
            add(f, x, y + 1, c);
            add(f, x + 1, y + 1, c);
        }

        void emit(const core::Frame& f, uint16_t dtMs, uint8_t w, uint8_t h, uint8_t run)
        {
            const auto dt = uint16_t(dtMs * time_ + 0.5f);
            const uint8_t cx = uint8_t(w / 2 - 1), cy = uint8_t(h / 2 - 1);
            // An if-chain, not a switch: a dense switch becomes a jump table,
            // and on the lamp tables of constants sit in RAM.
            const int16_t m = modeSeen_;
            if (m == Snake)
            {
                // Three rows of two points, staggered, every 8 columns. Each
                // turns through the rainbow in 2.5 s, so a ribbon is a
                // rainbow along its length.
                const auto hue = uint8_t(hue_.advance(dt, 400) >> 8);
                for (uint8_t row = 0; row < 3; ++row)
                {
                    const int32_t y = 3 + row * 5;
                    for (uint8_t k = 0; k < 2; ++k)
                    {
                        const int32_t x = 1 + k * 8 + (row & 1) * 4;
                        const CRGB c = CHSV(uint8_t(hue + row * 61 + k * 113), 255, 255);
                        for (uint8_t j = 0; j <= run; ++j) add(f, x + j, y, c);
                    }
                }
            }
            else if (m == Comet)
                block(f, cx, cy, CHSV(uint8_t(hue_.advance(dt, 280) >> 8), 255, 255));
            else if (m == MonoComet)
                block(f, cx, cy, color.rgb());
            else if (m == TwoComets)
            {
                // A yellow one on a circle, a red one on a figure of eight.
                const uint16_t a = pa_.advance(dt, 390);
                add(f, cx + px(core::q8Sin(a, kBig)), cy + px(core::q8Cos(a, kBig)), CHSV(43, 255, 255));
                const uint16_t b = pb_.advance(dt, 85);
                const uint16_t c = pc_.advance(dt, 260);
                add(f, cx + px(core::q8Sin(b, kSmall)), cy + px(core::q8Cos(c, kSmall)), CHSV(0, 255, 255));
            }
            else if (m == ThreeComets)
            {
                const uint16_t a = pa_.advance(dt, 390);
                const uint16_t b = pb_.advance(dt, 430);
                const uint16_t c = pc_.advance(dt, 560);
                add(f, cx + px(core::q8Sin(a, kBig)), cy + px(core::q8Cos(b, kBig)), CHSV(171, 255, 255));
                add(f, cx + px(core::q8Sin(a, kSmall)), cy + px(core::q8Cos(c, kSmall)), CHSV(0, 255, 255));
                add(f, cx, cy, CHSV(43, 255, 255));
            }
            else if (m == SoaringFire)
            {
                // Four emitters round the middle row, red to orange.
                for (uint8_t k = 0; k < 4; ++k) add(f, 1 + k * 4, cy, CHSV(uint8_t(2 + k * 8), 255, 255));
            }
            else // CrownFire: every other column along the top
            {
                for (uint8_t k = 0; k < w / 2; ++k) add(f, 1 + k * 2, h - 1, CHSV(uint8_t(2 + (k & 3) * 7), 255, 255));
            }
        }

        static void blur(const core::Frame& f, uint8_t w, uint8_t h, uint8_t amount)
        {
            if (amount == 0) return;
            CRGB* px = f.raw();
            for (uint8_t y = 0; y < h; ++y)
                blurLine(w, amount, core::kWrapX, [&](uint8_t x) -> CRGB& { return px[f.xy(x, y)]; });
            for (uint8_t x = 0; x < w; ++x)
                blurLine(h, amount, false, [&](uint8_t y) -> CRGB& { return px[f.xy(x, y)]; });
        }

        static constexpr core::Q8 kBig = core::q8(5.5);
        static constexpr core::Q8 kSmall = core::q8(3.5);
        static int32_t px(core::Q8 v) { return (v + 128) >> 8; }

        core::CylNoise ring_;
        uint16_t dragMs_ = 0;
        ModeDef def_ = {};
        uint32_t nx_ = 0, ny_ = 0, nz_ = 0; // noise position, Q16 of inoise8 units
        core::Phase hue_, pa_, pb_, pc_;
        float periodMs_ = 50.0f;
        float time_ = 1.0f;
        float logKeep_ = -0.1f;
        float ampMul_ = 1.0f;
        int16_t modeSeen_ = -1;
        int16_t speedSeen_ = -1;
        int16_t tailSeen_ = -1;
        int16_t ampSeen_ = -1;
    };
}

REGISTER_EFFECT(RainbowSnake, "Радужный змей", Blends)
