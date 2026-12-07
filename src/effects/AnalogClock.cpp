// Analog clock: a dial with anti-aliased hands, facing the front.
//
// The lamp is a tube: a dial as wide as the matrix would put 3 and 9 o'clock
// side by side at the back, and 3:45 would look like 9:15. So the whole face
// is squashed sideways by half into a tall oval over columns 4..11, the part
// a viewer sees; the back of the lamp stays dark.
//
// Hands are Wu lines from the centre, so they turn smoothly through every
// angle instead of jumping between the few staircase shapes a 16x16 grid
// allows; the hour hand is two lines side by side, a touch heavier. The
// seconds run as a dot with a short tail round the rim of the oval. Until the
// lamp knows the time the hands turn slowly together, as when a clock is
// being set.

#include <FastLED.h>

#include "core/Draw.h"
#include "core/Env.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    using core::Q8;

    constexpr Q8 kCentre = core::q8(7.5);

    // A point of the dial at `angle` (clockwise from twelve) and radius r:
    // x is halved, which turns the round dial into the front-facing oval.
    Q8 dialX(uint16_t angle, Q8 r) { return kCentre + core::q8Sin(angle, r) / 2; }
    Q8 dialY(uint16_t angle, Q8 r) { return kCentre + core::q8Cos(angle, r); }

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
            const Q8 dx = dialX(angle, length) - kCentre;
            const Q8 dy = dialY(angle, length) - kCentre;
            // Perpendicular to the hand as drawn (after the squash), so the
            // doubled hour hand is equally heavy at every angle.
            Q8 ox = 0;
            Q8 oy = 0;
            const auto len = int32_t(core::hypot32(dx, dy));
            if (side != 0 && len > 0)
            {
                ox = Q8(int64_t(dy) * side / len);
                oy = Q8(-int64_t(dx) * side / len);
            }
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
                    // Radius on the round dial, 16 per px: x counts double.
                    const int32_t dx = (int32_t(x) * 2 - 15) * 16;
                    const int32_t dy = (int32_t(y) * 2 - 15) * 8;
                    const uint32_t r = core::hypot32(dx, dy);
                    if (r > 124) continue;                        // outside the dial
                    const auto glow = uint8_t(2 + r / 18);
                    f.at(x, y) = CRGB(tint).nscale8_video(glow);
                }
            for (uint8_t i = 0; i < 12; ++i)
            {
                const auto a = uint16_t(i * 65536u / 12);
                const uint8_t bri = i % 3 == 0 ? 230 : 90;
                core::pointWu(f, dialX(a, core::q8(6.6)), dialY(a, core::q8(6.6)),
                              blend(CRGB::White, hc, 90).nscale8_video(bri), core::Blend::Max);
            }
        }

        // The second as a dot with a short fading tail round the rim. The rim
        // is a little wider than the oval so the dot clears the 3 and 9 marks.
        static void secondsDot(const core::Frame& f, const core::Clock& c, CRGB mc)
        {
            const uint32_t msOfMinute = uint32_t(c.second) * 1000 + c.ms;
            const auto head = uint16_t(uint64_t(msOfMinute) * 65536 / 60000);
            const CRGB tint = blend(mc, CRGB::White, 100);
            constexpr uint8_t kTail = 4;
            constexpr uint16_t kStep = 65536 / 120;   // half a second apart
            for (uint8_t i = 0; i <= kTail; ++i)
            {
                const auto a = uint16_t(head - i * kStep);
                const auto bri = uint8_t(255 - i * 55);
                core::pointWu(f, kCentre + core::q8Sin(a, core::q8(4.4)), kCentre + core::q8Cos(a, core::q8(7.5)),
                              CRGB(tint).nscale8_video(bri), core::Blend::Max);
            }
        }

        core::Phase spin_;
        uint16_t lastSpin_ = 0;
        uint16_t hourBase_ = 0;
    };
}

REGISTER_EFFECT(AnalogClock, "Стрелочные часы", Text)
