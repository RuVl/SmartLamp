// Nixie clock: hours over minutes in gas-discharge tubes.
//
// A lit cathode is a thin orange wire in a sheath of glowing neon; the gas
// round it carries a faint violet haze, and the brass and wood behind give the
// light back as a dim warmth. When a digit changes, its cathode does not
// switch off, it cools through deep red while the next one warms up behind it.
//
// The digits and their places are the front clock of core/Font.h.

#include <FastLED.h>

#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Env.h"
#include "core/Flash.h"
#include "core/Font.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    constexpr uint8_t kBlank = 0xFF;
    constexpr uint16_t kDissolveMs = 2600;
    constexpr uint16_t kStaggerMs = 450;

    // Corners a bent wire rounds off, by glyph of kDigits3x7: top left, top
    // right, bottom left, bottom right from the high bit. They glow at a
    // little over half.
    const uint8_t kRound[core::kDigits3x7.glyphs] CORE_PROGMEM = {
        0b1111, 0, 0b0100, 0b0101, 0, 0b0001, 0b1011, 0, 0b1111, 0b1101, 0, 0, 0b0100, 0b0001};
    constexpr uint8_t kCorner = 140;

    // The columns in front are seen square on, those at the sides edge on:
    // evened out a little, or the outer strokes of a digit fade first.
    const uint8_t kEven[MATRIX_WIDTH / 2] CORE_PROGMEM = {190, 205, 235, 255, 255, 255, 255, 255};

    constexpr uint8_t kMid = core::kFrontMid;

    // Per kind of tube: the lit cathode, the same cathode cooling, the haze
    // of the gas, the warmth behind.
    enum : uint8_t { kLit, kCool, kHaze, kRoom, kTones };
    constexpr uint8_t kKinds = 4;
    const uint8_t kRgb[kKinds][kTones][3] CORE_PROGMEM = {
        {{255, 92, 12}, {120, 8, 0}, {20, 5, 30}, {36, 11, 1}},     // Неон
        {{255, 140, 40}, {130, 24, 0}, {30, 9, 2}, {34, 13, 3}},   // Накал
        {{255, 40, 20}, {110, 0, 4}, {26, 2, 16}, {32, 6, 2}},     // Рубин
        {{40, 235, 150}, {0, 50, 60}, {2, 14, 26}, {26, 13, 4}},    // Зелёные
    };

    CRGB tone(uint8_t kind, uint8_t t)
    {
        const uint8_t* p = kRgb[kind < kKinds ? kind : 0][t];
        return CRGB(CORE_READ_BYTE(p), CORE_READ_BYTE(p + 1), CORE_READ_BYTE(p + 2));
    }

    struct NixieClock final : core::Effect
    {
        PARAM(tube, "Лампы", core::Select{FSTR("Неон;Накал;Рубин;Зелёные"), 0});
        PARAM(haze, "Дымка", 0, 100, 50);
        PARAM(h12, "12 часов", core::Switch{false});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (uint8_t i = 0; i < 4; ++i)
            {
                from_[i] = cur_[i] = kBlank;
                age_[i] = kDissolveMs;
            }
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const core::Clock& c = core::env().clock;
            uint8_t want[4];
            target(c, want);

            room(f, dtMs);
            const uint8_t breath = core::osc8(breath_.advance(dtMs, 170), 110, 230);
            for (uint8_t i = 4; i-- > 0;)
            {
                // A change during a dissolve waits for its end, so that no
                // digit is ever cut half way; and when several change, they go
                // one after another from the units, so the lamp never dims
                // as a whole.
                const bool queued = i < 3 && age_[i + 1] < kStaggerMs;
                if (want[i] != cur_[i] && age_[i] >= kDissolveMs && !queued)
                {
                    from_[i] = cur_[i];
                    cur_[i] = want[i];
                    age_[i] = 0;
                }
                const uint32_t a = uint32_t(age_[i]) + dtMs;
                age_[i] = uint16_t(a > kDissolveMs ? kDissolveMs : a);
                // Each tube has a slightly different, slowly wandering glow.
                uint8_t level = uint8_t(222 + (life_[i].advance(dtMs, 150u + 37u * i) >> 11));
                if (!c.valid) level = scale8(level, breath);
                tubeDigit(f, i, level);
            }
        }

    private:
        void target(const core::Clock& c, uint8_t out[4]) const
        {
            if (!c.valid)
            {
                for (uint8_t i = 0; i < 4; ++i) out[i] = core::kDigitDash;
                return;
            }
            uint8_t h = c.hour;
            if (h12.on()) h = uint8_t(h % 12 == 0 ? 12 : h % 12);
            out[0] = h12.on() && h < 10 ? kBlank : core::frontGlyph(0, uint8_t(h / 10));
            out[1] = uint8_t(h % 10);
            out[2] = core::frontGlyph(2, uint8_t(c.minute / 10));
            out[3] = uint8_t(c.minute % 10);
        }

        // The gas in front, the warmth behind: one passes into the other
        // round the lamp. Two slow waves, one going round and one going up,
        // keep the haze from standing still.
        void room(core::Frame& f, uint16_t dtMs)
        {
            const CRGB gas = tone(uint8_t(tube), kHaze).nscale8_video(uint8_t(int(haze) * 255 / 100));
            const CRGB wall = tone(uint8_t(tube), kRoom);
            const uint16_t round = uint16_t(round_.advance(dtMs, 23) + bend_.advance(dtMs, 45) / 2);
            const uint16_t rise = rise_.advance(dtMs, -31);
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                const int32_t dx = core::dxWrap(int32_t(x) - kMid);
                const auto d = uint8_t(dx < 0 ? -dx : dx);
                const uint8_t back = ease8InOutCubic(uint8_t(d * 31));   // 0 at the front, 248 at the back
                const uint8_t wx = core::osc8(uint16_t(round + x * 4096), 150, 255);
                for (uint8_t y = 0; y < f.height(); ++y)
                {
                    const uint8_t wy = core::osc8(uint16_t(rise + y * 3000 + x * 8192), 150, 255);
                    f.at(x, y) = blend(gas, wall, back).nscale8(scale8(wx, wy));
                }
            }
        }

        void tubeDigit(core::Frame& f, uint8_t i, uint8_t level)
        {
            const uint8_t t = uint8_t(uint32_t(age_[i]) * 255 / kDissolveMs);
            // They overlap widely: a gap between them would be a dark tube.
            const uint8_t in = t < 40 ? 0 : uint8_t(uint16_t(t - 40) * 255 / 215);
            const uint8_t out = t > 215 ? 0 : uint8_t(255 - uint16_t(t) * 255 / 215);
            cathode(f, i, from_[i], ease8InOutCubic(out), level);
            cathode(f, i, cur_[i], ease8InOutCubic(in), level);
        }

        void cathode(core::Frame& f, uint8_t i, uint8_t glyph, uint8_t heat, uint8_t level)
        {
            if (glyph == kBlank || heat == 0) return;
            // Colour does most of the cooling; the light goes only at the end.
            const CRGB c = blend(tone(uint8_t(tube), kCool), tone(uint8_t(tube), kLit), heat).nscale8(scale8(level, qadd8(heat, heat)));
            const uint8_t round = CORE_READ_BYTE(&kRound[glyph]);
            const core::DigitFont& font = core::kDigits3x7;
            for (uint8_t r = 0; r < font.height; ++r)
                for (uint8_t cx = 0; cx < font.width; ++cx)
                {
                    if (!core::digitPixel(font, glyph, cx, r)) continue;
                    const auto x = uint8_t(core::frontSlotX(i) + cx);
                    uint8_t v = CORE_READ_BYTE(&kEven[x < kMid ? kMid - 1 - x : x - kMid - 1]);
                    const bool topRow = r == 0;
                    if ((topRow || r == font.height - 1) && cx != 1 &&
                        (round >> ((topRow ? 2 : 0) + (cx == 0 ? 1 : 0)) & 1) != 0)
                        v = scale8(v, kCorner);
                    core::plot(f, x, core::frontSlotTop(i) - r, CRGB(c).nscale8(v), core::Blend::Max);
                }
        }

        core::Drift life_[4];
        core::Phase breath_;
        core::Phase round_;
        core::Phase rise_;
        core::Drift bend_;
        uint16_t age_[4] = {};
        uint8_t from_[4] = {};
        uint8_t cur_[4] = {};
    };
}

// store: Часы на газоразрядных лампах: тонкие оранжевые цифры в лёгкой дымке не переключаются, а остывают, пока за ними разгораются следующие.
REGISTER_EFFECT(NixieClock, "Ламповые часы", Text)
