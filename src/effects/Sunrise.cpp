// Sunrise: an artificial dawn over the minutes set - the night sky with its
// stars turns violet, rose and orange, a sun rises from below the bottom edge
// and the lamp ends in warm daylight. Starts at once, or by the wall clock so
// that the sun is up at the chosen time: a wake-up light.
#include <FastLED.h>

#include "core/Env.h"
#include "core/Fixed.h"
#include "core/Flash.h"
#include "core/Noise.h"
#include "core/Registry.h"

namespace
{
    constexpr uint32_t kDayMs = 86400000UL;
    constexpr uint32_t kHalfDayMs = kDayMs / 2;
    // How long a dawn started by hand holds the day before the clock (if a
    // wake time is set) takes over again.
    constexpr uint32_t kHoldMs = 60000;

    // Night to day, from the top of the sky; lower rows are further along. The
    // day is this yellow because the strip's own white is far colder than daylight.
    const TProgmemRGBPalette16 kSky FL_PROGMEM = {
        0x020824, 0x040B30, 0x0A0D3A, 0x160E44, 0x1B0C3C, 0x310F45, 0x551648, 0x7E1F48,
        0xAB2D2E, 0xD53E18, 0xEF5D18, 0xFF7D21, 0xFF9D38, 0xFFB048, 0xFFBE5E, 0xFFCA70,
    };

    // Where the stars are: x in the high nibble, rows down from the top in
    // the low one. Scattered by hand - a hash lines them up on 16x16.
    constexpr uint8_t kStarCount = 9;
    const uint8_t kStars[kStarCount] CORE_PROGMEM = {0x21, 0x63, 0xB0, 0xE4, 0x46, 0x92, 0xD7, 0x15, 0x78};

    // A dawn started by hand begins here, at 7/20: a violet sky with stars
    // and the glow of the sun under the horizon. From true night at 5 %
    // the lamp would look switched off for five minutes. The clock mode
    // keeps the whole ramp - black at 4 am is what a wake-up light wants.
    constexpr uint32_t kManualStart20 = 7;

    struct Sunrise final : core::Effect
    {
        PARAM(duration, "Длительность, мин", 1, 60, 20);
        PARAM(wake, "Рассвет к",
              core::Select{FSTR("Сразу;5:00;5:30;6:00;6:30;7:00;7:30;8:00;8:30;9:00;9:30;10:00"), 0});
        PARAM(bri, "Яркость, %", core::Range{0, 100, 5, 100});
        PARAM(cycle, "По кругу", core::Switch{false});
        PARAM(restart, "Начать заново", core::Button{});

        void begin(core::Frame& f) override
        {
            f.clear();
            elapsed_ = durationMs() * kManualStart20 / 20;
            manual_ = false;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            if (restart.pressed())
            {
                elapsed_ = durationMs() * kManualStart20 / 20;
                manual_ = true;
            }
            draw(f, dtMs, progress(dtMs));
        }

    private:
        [[nodiscard]] uint32_t durationMs() const { return uint32_t(duration) * 60000UL; }

        // 0..65535 from night to full day.
        uint16_t progress(uint16_t dtMs)
        {
            const uint32_t d = durationMs();
            const core::Clock& clock = core::env().clock;
            const bool byClock = wake != 0 && clock.valid && !manual_;
            if (byClock) return fromClock(clock, d);
            // Set to wake somebody, but the time is not known yet: a dawn now
            // could be one at three in the morning, after a power cut.
            if (wake != 0 && !clock.valid && !manual_) return 0;

            // From when the effect started (or the button was pressed).
            elapsed_ += dtMs;
            // The cycle never ends, so it must not run under a wake time: the
            // clock would not get the lamp back.
            if (cycle.on() && wake == 0)
            {
                // Dawn, a day as long as the dawn, dusk, a night as long: round
                // and round.
                elapsed_ %= 4 * d;
                if (elapsed_ < d) return ramp(elapsed_, d);
                if (elapsed_ < 2 * d) return 65535;
                if (elapsed_ < 3 * d) return uint16_t(65535 - ramp(elapsed_ - 2 * d, d));
                return 0;
            }
            if (elapsed_ > d + kHoldMs)
            {
                elapsed_ = d + kHoldMs; // stay in the day, no overflow
                manual_ = false;        // and let the clock have it back
            }
            return ramp(elapsed_, d);
        }

        static uint16_t ramp(uint32_t t, uint32_t d)
        {
            if (t >= d) return 65535;
            return uint16_t((uint64_t(t) * 65535) / d);
        }

        // Dawn ends at the wake time; the day lasts twelve hours from the
        // dawn's start, then dusk takes as long as dawn did, then night.
        uint16_t fromClock(const core::Clock& c, uint32_t d) const
        {
            const uint32_t now = ((uint32_t(c.hour) * 60 + c.minute) * 60 + c.second) * 1000UL + c.ms;
            // Option 1 is 5:00, each next half an hour later.
            const uint32_t wakeMs = (uint32_t(4 * 60 + 30) + uint32_t(wake) * 30) * 60000UL;
            const uint32_t start = (wakeMs + kDayMs - d) % kDayMs;
            const uint32_t t = (now + kDayMs - start) % kDayMs;
            if (t < d) return ramp(t, d);
            if (t < kHalfDayMs) return 65535;
            if (t < kHalfDayMs + d) return uint16_t(65535 - ramp(t - kHalfDayMs, d));
            return 0;
        }

        void draw(core::Frame& f, uint16_t dtMs, uint16_t p)
        {
            const uint32_t p8 = p >> 8; // 0..255
            // The lamp's own brightness ramps along the dawn as p^1.5, slow at
            // first: light is perceived roughly as its square root, so a
            // linear ramp would look done halfway through (p^2 is too slow at
            // the start). From the 16-bit progress, or a long dawn brightens
            // in visible steps.
            const uint8_t lo = bri.lo();
            const uint8_t hi = bri.hi();
            const uint32_t pp = (uint32_t(p) * core::isqrt32(uint32_t(p) << 16)) >> 16; // 0..65534
            const auto env = uint8_t((uint32_t(lo) * 65535U * 255U / 100U
                                      + (hi > lo ? uint64_t(hi - lo) * pp * 255U / 100U : 0)) / 65535U);

            // The sun climbs from three pixels below the edge to the upper
            // third and grows a little; low, it is deep red.
            const core::Q8 cx = core::q8(7.5);
            const core::Q8 cy = core::q8(-3) + core::Q8((p8 * 13 * 256) >> 8);
            const core::Q8 r = core::q8(1.5) + core::Q8((p8 * 384) >> 8);
            const core::Q8 glow = core::q8(4) + core::Q8((p8 * 3 * 256) >> 8);
            const CRGB sun = blend(CRGB(255, 60, 4), CRGB(255, 206, 104), uint8_t(p8));
            const auto skyBase = uint8_t((p8 * 215) >> 8);
            // The sky stays at most 70 % until the last stretch, so the disc
            // reads as the brightest thing in it; then the day catches up.
            const uint32_t late = p8 > 217 ? p8 - 217 : 0; // the last 15 %
            const auto skyLevel = uint8_t(90 + ((pp >> 8) * 89 >> 8) + late * 76 / 38);

            for (uint8_t y = 0; y < f.height(); ++y)
            {
                const uint16_t idx = uint16_t(skyBase + (f.height() - 1 - y) * 2);
                const CRGB sky = ColorFromPalette(kSky, uint8_t(idx > 255 ? 255 : idx), skyLevel, LINEARBLEND);
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const core::Q8 d = core::Q8(core::hypot32(core::q8(int(x)) - cx, core::q8(int(y)) - cy));
                    CRGB c = sky;
                    if (d < r + 128)
                    {
                        // The disc, with a half-pixel soft edge.
                        const int32_t cover = (r + 128 - d) > 255 ? 255 : (r + 128 - d);
                        c = blend(c, sun, uint8_t(cover));
                    }
                    else if (d < r + glow)
                    {
                        // Its glow, falling off as a square.
                        const auto g = uint8_t(255 - ((d - r) * 255) / glow);
                        CRGB h = sun;
                        h.nscale8_video(scale8(scale8(g, g), 100));
                        c += h;
                    }
                    c.nscale8_video(env);
                    f.at(x, y) = c;
                }
            }
            stars(f, dtMs, p8);
        }

        // A handful of stars in the upper sky, twinkling, fading out as the
        // sky turns rose. They do not follow the brightness ramp: at 5 % the
        // night sky itself is nearly black, and a starry night is the point.
        void stars(core::Frame& f, uint16_t dtMs, uint32_t p8)
        {
            if (p8 >= 110) return;
            const auto fade = uint8_t(p8 <= 72 ? 255 : 255 - (p8 - 72) * 255 / 38);
            // About a noise cell every 1.5 s: a slow twinkle. Noise repeats
            // every 65536, so the wrap of the counter is seamless.
            twinkle_ = uint16_t(twinkle_ + ((dtMs * 11U) >> 6));
            const uint16_t t = twinkle_;
            for (uint8_t i = 0; i < kStarCount; ++i)
            {
                const uint8_t at = CORE_READ_BYTE(&kStars[i]);
                const auto x = uint8_t(at >> 4);
                const auto y = uint8_t(f.height() - 1 - (at & 15));
                const uint8_t n = core::noise8(uint16_t(i * 1000), t);
                const uint8_t b = scale8(qsub8(n, 60), fade);
                f.at(x, y) += CRGB(scale8(b, 120), scale8(b, 120), scale8(b, 150));
            }
        }

        uint16_t twinkle_ = 0;
        uint32_t elapsed_ = 0;
        bool manual_ = false;
    };
}

// store: Световой будильник: за заданные минуты ночное небо розовеет, поднимается солнце, и к выбранному часу в комнате светло.
REGISTER_EFFECT(Sunrise, "Рассвет", Sky)
