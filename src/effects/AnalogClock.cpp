// Analog clock: a round dial with anti-aliased hands.
//
// Hands are Wu lines from the centre, so they turn smoothly through every
// angle instead of jumping between the few staircase shapes a 16x16 grid
// allows; the hour hand is two lines side by side, a touch heavier. The
// seconds run as a dot with a short tail around the 60-pixel border - one
// pixel per second. Until the lamp knows the time the hands turn slowly
// together, as when a clock is being set.

#include <FastLED.h>

#include "core/Draw.h"
#include "core/Env.h"
#include "core/Osc.h"
#include "core/Polar.h"
#include "core/Registry.h"

namespace
{
    using core::Q8;

    constexpr Q8 kCentre = core::q8(7.5);

    // TODO(helpers): Perimeter60, shared with Часы and Таймер.
    void perimeter60(uint8_t i, uint8_t& x, uint8_t& y)
    {
        i %= 60;
        if (i < 8) { x = uint8_t(8 + i); y = 15; return; }
        if (i < 23) { x = 15; y = uint8_t(14 - (i - 8)); return; }
        if (i < 38) { x = uint8_t(14 - (i - 23)); y = 0; return; }
        if (i < 53) { x = 0; y = uint8_t(1 + (i - 38)); return; }
        x = uint8_t(1 + (i - 53)); y = 15;
    }

    struct AnalogClock final : core::Effect
    {
        PARAM(dial, "Циферблат", core::Switch{true});
        PARAM(seconds, "Секунды", core::Switch{true});
        PARAM(hour, "Часовая", core::Color{0xFFA040});
        PARAM(minute, "Минутная", core::Color{0x60C0FF});

        void begin(core::Frame& f) override { f.clear(); }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const core::Clock& c = core::env().clock;
            const CRGB hc = hour.rgb();
            const CRGB mc = minute.rgb();

            // Hand angles, 65536 a turn, clockwise from twelve.
            uint16_t aMin;
            uint16_t aHour;
            uint8_t level = 255;
            if (c.valid)
            {
                const uint32_t secOfHour = uint32_t(c.minute) * 60 + c.second;
                aMin = uint16_t(((secOfHour * 1000 + c.ms) * 65536ULL) / 3600000ULL);
                const uint32_t secOfHalfDay = uint32_t(c.hour % 12) * 3600 + secOfHour;
                aHour = uint16_t((uint64_t(secOfHalfDay) * 65536ULL) / 43200ULL);
            }
            else
            {
                // Being set: the minute hand turns every 8 s, the hour hand
                // follows at a twelfth of that.
                aMin = spin_.advance(dtMs, 125);
                aHour = uint16_t(aMin / 12 + hourBase_);
                if (aMin < lastSpin_) hourBase_ = uint16_t(hourBase_ + 65536 / 12);
                lastSpin_ = aMin;
                level = 150;
            }

            f.clear();
            if (dial.on()) face(f, hc, mc);
            if (seconds.on() && c.valid) secondsDot(f, c, mc);

            // Minute hand: long, thin. Hour hand: short, doubled for weight.
            hand(f, aMin, core::q8(6.6), CRGB(mc).nscale8_video(level), 0);
            hand(f, aHour, core::q8(4.4), CRGB(hc).nscale8_video(level), core::q8(0.3));
            hand(f, aHour, core::q8(4.4), CRGB(hc).nscale8_video(level), -core::q8(0.3));
            // The hub.
            core::discWu(f, kCentre, kCentre, core::q8(0.75), blend(hc, CRGB::White, 120), core::Blend::Max);
        }

    private:
        // A hand from the centre along `angle`, shifted sideways by `side`.
        static void hand(const core::Frame& f, uint16_t angle, Q8 length, CRGB c, Q8 side)
        {
            const Q8 dx = core::q8Sin(angle, length);
            const Q8 dy = core::q8Cos(angle, length);
            // Perpendicular offset for the doubled hour hand.
            const Q8 ox = core::q8Cos(angle, side);
            const Q8 oy = -core::q8Sin(angle, side);
            core::lineWu(f, kCentre + ox, kCentre + oy, kCentre + ox + dx, kCentre + oy + dy, c,
                         core::Blend::Add);
        }

        // A dim face lit a little towards the rim, and twelve marks, the
        // quarters brighter.
        static void face(const core::Frame& f, CRGB hc, CRGB mc)
        {
            const CRGB tint = blend(hc, mc, 200);
            for (uint8_t y = 0; y < f.height(); ++y)
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const uint8_t r = core::polarRadius(x, y);   // 16 per px
                    if (r > 124) continue;                        // outside the dial
                    const uint8_t glow = uint8_t(2 + r / 18);
                    f.at(x, y) = CRGB(tint).nscale8_video(glow);
                }
            for (uint8_t i = 0; i < 12; ++i)
            {
                const auto a = uint16_t(i * 65536u / 12);
                const Q8 x = kCentre + core::q8Sin(a, core::q8(6.7));
                const Q8 y = kCentre + core::q8Cos(a, core::q8(6.7));
                const uint8_t bri = i % 3 == 0 ? 230 : 90;
                core::pointWu(f, x, y, blend(CRGB::White, hc, 90).nscale8_video(bri), core::Blend::Max);
            }
        }

        // The second as a dot with a short tail round the border.
        static void secondsDot(const core::Frame& f, const core::Clock& c, CRGB mc)
        {
            const Q8 pos = Q8(c.second) * 256 + Q8(uint32_t(c.ms) * 256 / 1000);
            constexpr int16_t kTail = 4;
            const int16_t head = int16_t(core::q8Floor(pos));
            const CRGB tint = blend(mc, CRGB::White, 100);
            for (int16_t i = int16_t(head - kTail); i <= head + 1; ++i)
            {
                const Q8 d = pos - core::q8(i);
                uint16_t bri;
                if (d < 0)
                    bri = uint16_t(256 + d);
                else
                {
                    const int32_t t = core::q8(kTail) - d;
                    if (t <= 0) continue;
                    const uint32_t u = uint32_t(t) * 256 / uint32_t(core::q8(kTail));
                    bri = uint16_t((u * u) >> 8);
                }
                uint8_t x, y;
                perimeter60(uint8_t((i + 120) % 60), x, y);
                core::plot(f, x, y, CRGB(tint).nscale8_video(uint8_t(bri > 255 ? 255 : bri)), core::Blend::Max);
            }
        }

        core::Phase spin_;
        uint16_t lastSpin_ = 0;
        uint16_t hourBase_ = 0;
    };
}

REGISTER_EFFECT(AnalogClock, "Стрелочные часы", Text)
