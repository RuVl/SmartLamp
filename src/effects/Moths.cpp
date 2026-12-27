// Moths: a swarm of bright moths on the lamp's glass. Each one sits on an LED
// until, now and then, it takes off on a looping flight - the heading turns
// steadily one way, so it flies in rounded loops - with its wings beating,
// and lands again the moment it passes right over an LED. With «Лампа с
// мотыльками» the lamp itself glows and the moths are dark shapes on it.
//
// This is SottNick's «Мотыльки» / «Лампа с мотыльками» (FieryLedLamp,
// butterflysRoutine), step by step: the same take-off draw, flight length,
// turn and landing rule, the same random wing flicker and the same short
// ghost behind a flying moth. Ported to integers, run on the original's own
// 15 ms tick whatever the lamp's frame rate, and round the tube with a period
// of 16 columns (the original folded x at 15).

#include <FastLED.h>

#include "core/Draw.h"
#include "core/Flash.h"
#include "core/Registry.h"

namespace
{
    // The original's trackingOBJECT_MAX_COUNT on a 16-wide matrix, and its
    // default «Масштаб» of 87 capped to it.
    constexpr uint8_t kMaxMoths = 48;
    constexpr uint16_t kTickMs = 15; // LOW_DELAY_TICK
    // Positions are Q12 px: x in 16 bits is then exactly once round the
    // 16-column lamp and wraps by itself, and a moth costs 12 bytes, which
    // is what lets 48 of them fit the arena.
    constexpr int32_t kOne = 1 << 12;
    static_assert(MATRIX_WIDTH == 16, "Moths wraps x by uint16 overflow");

    struct Moth
    {
        uint16_t x, y; // Q12 px
        // Velocity in the original's units (1.0 .. 6.0 a component), Q8; one
        // tick moves the moth by it times speed / 2048.
        int16_t vx, vy;
        int16_t shift; // how much the velocity turns a tick, Q8
        uint8_t hue;
        // 255 = sitting. A moth in flight starts at 220..243 and counts up
        // once per round of the swarm; at 255 it lands wherever it is.
        uint8_t state;
    };

    int16_t abs16(int16_t v) { return v < 0 ? int16_t(-v) : v; }

    struct Moths final : core::Effect
    {
        PARAM(mode, "Режим", core::Select{FSTR("Мотыльки;Лампа с мотыльками"), 0});
        PARAM(count, "Количество", 1, kMaxMoths, kMaxMoths);
        PARAM(speed, "Скорость", 1, 100, 21);
        PARAM(wings, "Крылья", core::Switch{true});
        PARAM(color, "Цвет лампы", core::Color{0xFFB060});

        void begin(core::Frame& f) override
        {
            f.clear();
            for (Moth& m : moths_)
            {
                m.x = uint16_t(random8(f.width()) * kOne);
                m.y = uint16_t(random8(f.height()) * kOne);
                m.vx = m.vy = m.shift = 0;
                m.hue = random8();
                m.state = 255;
            }
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            // The original's Speed 1..255; 21 on the slider is its default 53.
            const int32_t s = 2 + (int32_t(speed) - 1) * 253 / 99;
            const bool lamp = uint8_t(mode) == 1;
            // The lamp mode keeps the original's 20 (BUTTERFLY_FIX_COUNT): any
            // more and the lamp is more shadow than light.
            const uint8_t n = lamp && uint8_t(count) > 20 ? 20 : uint8_t(count);
            const bool beat = wings.on();

            // A stall replays at most half a second of ticks.
            acc_ = uint16_t(acc_ + (dtMs > 500 ? 500 : dtMs));
            while (acc_ >= kTickMs)
            {
                acc_ = uint16_t(acc_ - kTickMs);
                tick(f, n, s, lamp, beat);
            }
            if (lamp)
            {
                // The moths were drawn as light; the lamp is the inverse: its
                // colour where nothing is, dark where a moth sits.
                const CRGB c = color.rgb();
                for (uint8_t y = 0; y < f.height(); ++y)
                    for (uint8_t x = 0; x < f.width(); ++x)
                    {
                        CRGB& p = f.at(x, y);
                        CRGB out = c;
                        out.nscale8(uint8_t(255 - p.r));
                        p = out;
                    }
            }
        }

    private:
        void tick(core::Frame& f, uint8_t n, int32_t s, bool lamp, bool beat)
        {
            // The coloured moths with wings leave a faint ghost (dimAll(35)
            // keeps 35/255); everything else starts from black. The lamp mode
            // inverts afterwards, so its buffer is rebuilt every tick too.
            if (beat && !lamp)
                for (uint16_t i = 0; i < f.count(); ++i) f.raw()[i].nscale8(35);
            else
                f.clear();

            if (++step_ >= n) step_ = 0;
            const int32_t hi = int32_t(f.height() - 1) * kOne;
            for (uint8_t i = 0; i < n; ++i)
            {
                Moth& m = moths_[i];
                m.x = uint16_t(m.x + int32_t(m.vx) * s / 128); // Q8 * s / 2048, in Q12; wraps
                int32_t y = m.y + int32_t(m.vy) * s / 128;
                if (y < 0)
                {
                    y = -y;
                    m.vy = int16_t(-m.vy);
                }
                if (y > hi)
                {
                    y = 2 * hi - y;
                    m.vy = int16_t(-m.vy);
                }
                m.y = uint16_t(y);
                turn(m);

                if (m.state == 255)
                {
                    if (step_ == i && random8(2) == 0) takeOff(m);
                }
                else
                {
                    if (step_ == i) ++m.state;
                    const uint8_t left = uint8_t(255 - m.state);
                    // Within 1/left of a pixel past a whole one on both axes:
                    // the moth settles on that LED without a visible hop. The
                    // nearer its flight is to the end, the looser the rule.
                    const uint32_t fx = m.x & (kOne - 1);
                    const uint32_t fy = m.y & (kOne - 1);
                    if (left == 0 || (fx * left < uint32_t(kOne) && fy * left < uint32_t(kOne)))
                    {
                        m.x = uint16_t((m.x + kOne / 2) & ~(kOne - 1)); // 16 columns round is 0 again
                        m.y = uint16_t((m.y + kOne / 2) & ~(kOne - 1));
                        m.vx = m.vy = m.shift = 0;
                        m.state = 255;
                    }
                }

                // In flight the wings beat: half or nearly full brightness,
                // at random every tick. Without wings a flying moth is a touch
                // dimmer than a sitting one.
                const uint8_t v = m.state == 255 ? 255 : (beat ? uint8_t(random8(2) ? 239 : 128) : m.state);
                core::pointWu(f, m.x >> 4, m.y >> 4, lamp ? CRGB(v, v, v) : CRGB(CHSV(m.hue, 255, v)));
            }
            // Sitting moths once more on top, whole and at full brightness.
            if (!lamp)
                for (uint8_t i = 0; i < n; ++i)
                {
                    const Moth& m = moths_[i];
                    if (m.state == 255)
                        f.at(uint8_t(m.x >> 12), uint8_t(m.y >> 12)) = CHSV(m.hue, 255, 255);
                }
        }

        static void takeOff(Moth& m)
        {
            m.state = random8(220, 244);
            // 1.0 .. 6.0 a component, each sign at random.
            m.vx = int16_t(256 + random8(101) * 64 / 5);
            if (random8(2) == 0) m.vx = int16_t(-m.vx);
            m.vy = int16_t(256 + random8(101) * 64 / 5);
            if (random8(2) == 0) m.vy = int16_t(-m.vy);
            // Turning: up to a tenth of the speed a tick, either way.
            const auto span = uint8_t(((abs16(m.vx) + abs16(m.vy)) * 20 >> 8) + 2);
            m.shift = int16_t(random8(span) * 256 / 200);
            if (random8(2) == 0) m.shift = int16_t(-m.shift);
        }

        // The original's turn of the velocity round a "circle" of constant
        // |vx| + |vy|: vx moves by shift, vy follows to keep the sum, and a
        // vector that runs past an axis carries on into the next quarter.
        static void turn(Moth& m)
        {
            if (m.shift == 0) return;
            const int16_t ax = abs16(m.vx);
            const int16_t ay = abs16(m.vy);
            const int16_t sum = int16_t(ax + ay);
            int16_t vx = m.vx;
            int16_t vy;
            const bool sameSign = (m.vx >= 0) == (m.vy >= 0) || m.vx == 0 || m.vy == 0;
            if (sameSign)
            {
                if (vx > 0) // up and to the right
                {
                    vx = int16_t(vx + m.shift);
                    if (vx > sum)
                    {
                        vx = int16_t(2 * sum - vx);
                        vy = int16_t(vx - sum);
                    }
                    else vy = int16_t(sum - abs16(vx));
                }
                else // down and to the left
                {
                    vx = int16_t(vx - m.shift);
                    if (vx + sum < 0)
                    {
                        vx = int16_t(-vx - 2 * sum);
                        vy = int16_t(sum - abs16(vx));
                    }
                    else vy = int16_t(abs16(vx) - sum);
                }
            }
            else
            {
                if (vx > 0) // down and to the right
                {
                    vx = int16_t(vx - m.shift);
                    if (vx > sum)
                    {
                        vx = int16_t(2 * sum - vx);
                        vy = int16_t(sum - vx);
                    }
                    else vy = int16_t(abs16(vx) - sum);
                }
                else // up and to the left
                {
                    vx = int16_t(vx + m.shift);
                    if (vx + sum < 0)
                    {
                        vx = int16_t(-vx - 2 * sum);
                        vy = int16_t(-vx - sum);
                    }
                    else vy = int16_t(sum - abs16(vx));
                }
            }
            m.vx = vx;
            m.vy = vy;
        }

        Moth moths_[kMaxMoths] = {};
        uint16_t acc_ = 0;
        uint8_t step_ = 0;
    };
}

REGISTER_EFFECT(Moths, "Мотыльки", Light)
