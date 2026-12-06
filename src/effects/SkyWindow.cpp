// Sky through a window, following the real time of day.
//
// Navy night with stars and the moon in its real phase; the blue hour; the
// sunrise painting the horizon; a pale midday with drifting clouds; the
// golden hour and a long red sunset - all from the lamp's clock and the
// sunrise and sunset the owner sets. Below the sky a landscape: hills, the
// sea, a town or a forest.
//
// Until the lamp knows the time, and with Ускоренный день, a whole day passes
// in two minutes.

#include <math.h>

#include <FastLED.h>

#include "core/Draw.h"
#include "core/Env.h"
#include "core/Osc.h"
#include "core/Registry.h"

namespace
{
    using core::Q8;

    constexpr uint8_t kHorizon = 4;     // first row of sky
    constexpr uint32_t kDayMs = 86400000UL;

    // Sky keyframes by sun elevation e (x100): top colour, horizon colour.
    // In flash; read with CORE_READ_BYTE.
    constexpr uint8_t kKeys = 7;
    const uint8_t kSkyKeys[kKeys][7] CORE_PROGMEM = {
        {uint8_t(-100), 1, 2, 9, 3, 6, 22},          // deep night
        {uint8_t(-30), 2, 4, 18, 10, 12, 40},         // astronomical twilight
        {uint8_t(-12), 12, 20, 70, 120, 60, 120},     // blue hour, violet horizon
        {0, 40, 70, 150, 255, 110, 50},               // sunrise: orange horizon
        {15, 90, 150, 230, 255, 190, 110},            // golden hour
        {40, 50, 120, 235, 170, 210, 255},            // day
        {100, 40, 110, 230, 150, 200, 255},           // high noon
    };

    CRGB key(uint8_t i, uint8_t part)
    {
        const uint8_t* k = &kSkyKeys[i][1 + part * 3];
        return CRGB(CORE_READ_BYTE(k), CORE_READ_BYTE(k + 1), CORE_READ_BYTE(k + 2));
    }

    int8_t keyE(uint8_t i) { return int8_t(CORE_READ_BYTE(&kSkyKeys[i][0])); }

    uint8_t hash8(uint16_t v)
    {
        v ^= v << 7;
        v ^= v >> 9;
        v *= 0x2F5B;
        return uint8_t(v ^ (v >> 8));
    }

    // Days since 1970-01-01 of a civil date (Howard Hinnant's algorithm).
    int32_t daysFromCivil(int32_t y, uint32_t m, uint32_t d)
    {
        y -= m <= 2;
        const int32_t era = (y >= 0 ? y : y - 399) / 400;
        const auto yoe = uint32_t(y - era * 400);
        const uint32_t doy = (153 * (m + (m > 2 ? uint32_t(-3) : 9)) + 2) / 5 + d - 1;
        const uint32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
        return era * 146097 + int32_t(doe) - 719468;
    }

    struct SkyWindow final : core::Effect
    {
        PARAM(sun, "Рассвет — закат", core::Range{0, 96, 28, 70});
        PARAM(scene, "Пейзаж", core::Select{FSTR("Холмы;Море;Город;Лес"), 0});
        PARAM(fast, "Ускоренный день", core::Switch{false});

        void begin(core::Frame& f) override
        {
            f.clear();
            // An accelerated day starts in the early evening: the first
            // minute shows a sunset, the one after it the night.
            dayMs_ = 16UL * 3600000UL;
        }

        void render(core::Frame& f, uint16_t dtMs) override
        {
            const core::Clock& c = core::env().clock;
            const bool real = c.valid && !fast.on();
            if (real)
                dayMs_ = ((uint32_t(c.hour) * 60 + c.minute) * 60 + c.second) * 1000UL + c.ms;
            else
                dayMs_ = (dayMs_ + uint32_t(dtMs) * 720UL) % kDayMs;   // 24 h in 2 min
            cloud_ += uint32_t(dtMs) * (real ? 1 : 6);
            twinkle_ += dtMs;

            // Sunrise and sunset, in ms of the day; kept apart by an hour.
            uint32_t rise = uint32_t(sun.lo()) * 900000UL;
            uint32_t set = uint32_t(sun.hi()) * 900000UL;
            if (set < rise + 3600000UL) set = rise + 3600000UL;
            if (set >= kDayMs) set = kDayMs - 1;
            if (rise >= set) rise = set > 3600000UL ? set - 3600000UL : 0;

            // Sun elevation proxy, -1..1: a half sine over the day, another
            // (negative) over the night.
            float e;
            float dayP = -1.0f;    // 0..1 across the day, -1 at night
            float nightP = -1.0f;  // 0..1 across the night
            if (dayMs_ >= rise && dayMs_ < set)
            {
                dayP = float(dayMs_ - rise) / float(set - rise);
                e = sinf(float(M_PI) * dayP);
            }
            else
            {
                const uint32_t night = kDayMs - (set - rise);
                const uint32_t since = (dayMs_ + kDayMs - set) % kDayMs;
                nightP = float(since) / float(night);
                e = -sinf(float(M_PI) * nightP);
            }
            // Twilight lasts: stretch the shallow end so dawn and dusk linger.
            const int8_t e100 = int8_t(e * 100.0f);

            sky(f, e100);
            const uint8_t night = e100 < 0 ? uint8_t(e100 < -25 ? 255 : -e100 * 10) : 0;
            if (night > 0) stars(f, night);
            if (dayP >= 0.0f) sunDisc(f, dayP, e100);
            if (nightP >= 0.0f) moon(f, nightP, c, night);
            clouds(f, e100);
            land(f, e100, dayP);
        }

    private:
        // Sky colour of row y at elevation e100.
        void sky(const core::Frame& f, int8_t e100)
        {
            uint8_t i = 0;
            while (i + 2 < kKeys && e100 > keyE(uint8_t(i + 1))) ++i;
            const int16_t e0 = keyE(i);
            const int16_t e1 = keyE(uint8_t(i + 1));
            int16_t t = e1 > e0 ? int16_t((int16_t(e100) - e0) * 255 / (e1 - e0)) : 0;
            t = t < 0 ? 0 : (t > 255 ? 255 : t);
            top_ = blend(key(i, 0), key(uint8_t(i + 1), 0), uint8_t(t));
            horizon_ = blend(key(i, 1), key(uint8_t(i + 1), 1), uint8_t(t));
            for (uint8_t y = 0; y < f.height(); ++y)
            {
                // The horizon colour hugs the horizon: a quadratic falloff.
                const uint8_t up = y <= kHorizon ? 0 : uint8_t((y - kHorizon) * 255 / (f.height() - 1 - kHorizon));
                const CRGB row = blend(horizon_, top_, uint8_t(255 - scale8(255 - up, 255 - up)));
                for (uint8_t x = 0; x < f.width(); ++x) f.at(x, y) = row;
            }
        }

        void stars(const core::Frame& f, uint8_t night) const
        {
            for (uint8_t i = 0; i < 18; ++i)
            {
                const uint8_t x = hash8(uint16_t(i * 31 + 7)) % f.width();
                const auto y = uint8_t(kHorizon + 2 + hash8(uint16_t(i * 57 + 3)) % (f.height() - kHorizon - 2));
                const uint8_t tw = inoise8(uint16_t(i * 400), uint16_t(twinkle_ / 6));
                const uint8_t b = scale8(night, uint8_t(60 + scale8(tw, 170)));
                f.at(x, y) += CRGB(b, b, uint8_t(b * 7 / 8));
            }
        }

        // The sun on an arc from the left horizon to the right, red and big
        // near the horizon, yellow-white high up, with a glow around it.
        void sunDisc(const core::Frame& f, float p, int8_t e100) const
        {
            const Q8 x = Q8((0.5f + 14.0f * p) * 256.0f);
            const Q8 y = core::q8(kHorizon) + Q8(sinf(float(M_PI) * p) * 9.5f * 256.0f);
            const uint8_t low = e100 < 30 ? uint8_t((30 - e100) * 8) : 0;   // 0 high .. 240 at horizon
            const CRGB core = blend(CRGB(255, 240, 200), CRGB(255, 90, 20), low);
            core::discWu(f, x, y, core::q8(3.2), CRGB(core).nscale8_video(uint8_t(40 + low / 4)), core::Blend::Add);
            core::discWu(f, x, y, core::q8(1.4), core, core::Blend::Max);
        }

        // The moon crosses the night sky in its real phase: lit on the right
        // while waxing, on the left while waning.
        void moon(const core::Frame& f, float p, const core::Clock& c, uint8_t night) const
        {
            float age = 10.0f;   // a fat crescent when the date is unknown
            if (c.valid)
            {
                const float days = float(daysFromCivil(c.year, c.month, c.day)) + float(c.hour) / 24.0f;
                age = fmodf(days - 10962.76f, 29.530589f);
                if (age < 0) age += 29.530589f;
            }
            const float k = cosf(2.0f * float(M_PI) * age / 29.530589f);   // 1 new .. -1 full
            const bool waxing = age < 14.765f;
            const float cx = 1.5f + 13.0f * p;
            const float cy = float(kHorizon) + 1.0f + sinf(float(M_PI) * p) * 8.0f;
            constexpr float r = 1.6f;
            const uint8_t level = scale8(night, 190);
            for (int8_t dy = -3; dy <= 3; ++dy)
                for (int8_t dx = -3; dx <= 3; ++dx)
                {
                    const int16_t px = int16_t(lroundf(cx)) + dx;
                    const int16_t py = int16_t(lroundf(cy)) + dy;
                    if (px < 0 || py < int16_t(kHorizon) || px >= f.width() || py >= f.height()) continue;
                    const float fx = float(px) - cx;
                    const float fy = float(py) - cy;
                    const float d2 = fx * fx + fy * fy;
                    if (d2 > (r + 0.5f) * (r + 0.5f)) continue;
                    const float edge = (r + 0.5f - sqrtf(d2));   // soft rim
                    float lit = edge > 1.0f ? 1.0f : edge;
                    const float w = sqrtf(r * r - (fy * fy < r * r ? fy * fy : r * r)) + 0.01f;
                    const float u = fx / w;                       // -1 left .. 1 right
                    const float side = waxing ? (u - k) : (-u - k);
                    float shade = side * 1.5f + 0.5f;             // AA across the terminator
                    shade = shade < 0.0f ? 0.0f : (shade > 1.0f ? 1.0f : shade);
                    // The dark side keeps a faint earthshine.
                    const float b = lit * (0.06f + 0.94f * shade);
                    const auto v = uint8_t(float(level) * b);
                    f.at(uint8_t(px), uint8_t(py)) += CRGB(v, v, uint8_t(v * 7 / 8));
                }
        }

        // A band of noise clouds, lit by the sky: white by day, pink and
        // gold at the ends of it, a dark veil at night.
        void clouds(const core::Frame& f, int8_t e100) const
        {
            CRGB lit;
            if (e100 > 25) lit = CRGB(235, 240, 250);
            else if (e100 > -12) lit = blend(CRGB(255, 120, 110), CRGB(235, 240, 250), uint8_t((e100 + 12) * 6));
            else lit = CRGB(14, 16, 28);
            const auto t = uint16_t(cloud_ / 25);
            for (uint8_t y = 8; y < 15; ++y)
            {
                const uint8_t band = y < 11 ? uint8_t((y - 7) * 70) : uint8_t((15 - y) * 60);
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const uint8_t n = inoise8(uint16_t(x * 38 + t), uint16_t(y * 60), uint16_t(t / 4));
                    const uint8_t a = scale8(qsub8(n, 100), band);
                    if (a == 0) continue;
                    CRGB& px = f.at(x, y);
                    px = blend(px, lit, qadd8(a, qadd8(a, a)));
                }
            }
        }

        // The landscape in front, a silhouette with a hint of the sky's light.
        void land(const core::Frame& f, int8_t e100, float dayP) const
        {
            const uint8_t light = e100 > 0 ? uint8_t(20 + e100 / 2) : uint8_t(e100 > -30 ? 20 + e100 / 2 : 5);
            switch (uint8_t(scene))
            {
            case 1:   // sea: the sky mirrored and darkened, glitter under the sun
                for (uint8_t y = 0; y < kHorizon; ++y)
                    for (uint8_t x = 0; x < f.width(); ++x)
                    {
                        const uint8_t wave = inoise8(uint16_t(x * 50), uint16_t(y * 90), uint16_t(twinkle_ / 3));
                        CRGB w = blend(horizon_, top_, uint8_t((kHorizon - y) * 50));
                        w.nscale8_video(uint8_t(70 + scale8(wave, 60)));
                        if (dayP >= 0.0f)
                        {
                            const int16_t sx = int16_t(0.5f + 14.0f * dayP);
                            const int16_t d = int16_t(x) - sx;
                            if (d >= -1 && d <= 1 && wave > 150) w += CRGB(90, 70, 30);
                        }
                        f.at(x, y) = w;
                    }
                break;
            case 2:   // town: blocks of houses, windows lit at night
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const uint8_t h = uint8_t(3 + hash8(uint16_t(x / 2 + 40)) % 5);
                    for (uint8_t y = 0; y < h; ++y)
                    {
                        CRGB c = CRGB(light / 3, light / 3, light / 2);
                        const bool window = y > 0 && y + 1 < h && ((x + y) & 1) == 0 &&
                                            hash8(uint16_t(x * 16 + y)) < (e100 < 5 ? 110 : 0);
                        if (window) c = CRGB(120, 80, 25);
                        f.at(x, y) = c;
                    }
                }
                break;
            case 3:   // forest: spruces of different heights
                for (uint8_t y = 0; y < kHorizon; ++y)
                    for (uint8_t x = 0; x < f.width(); ++x) f.at(x, y) = CRGB(0, light / 4, light / 8);
                for (uint8_t i = 0; i < 6; ++i)
                {
                    const uint8_t cx = uint8_t(1 + i * 3 - (i > 2 ? 1 : 0));
                    const uint8_t h = uint8_t(kHorizon + 2 + hash8(uint16_t(i + 9)) % 4);
                    for (uint8_t y = kHorizon; y < h; ++y)
                    {
                        const uint8_t half = uint8_t((h - y) / 2);
                        for (int8_t dx = int8_t(-half); dx <= half; ++dx)
                        {
                            const int16_t x = int16_t(cx + dx);
                            if (x >= 0 && x < f.width()) f.at(uint8_t(x), y) = CRGB(0, light / 4, light / 8);
                        }
                    }
                }
                break;
            default:  // hills: two soft ridges
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const uint8_t back = uint8_t(3 + sin8(uint8_t(x * 9 + 60)) / 120);
                    const uint8_t front = uint8_t(1 + sin8(uint8_t(x * 17 + 170)) / 128);
                    for (uint8_t y = 0; y < back; ++y)
                        f.at(x, y) = y < front ? CRGB(light / 5, light / 3, light / 8)
                                               : CRGB(light / 8, light / 5, light / 5);
                }
                break;
            }
        }

        uint32_t dayMs_ = 0;
        uint32_t cloud_ = 0;
        uint32_t twinkle_ = 0;
        CRGB top_;
        CRGB horizon_;
    };
}

REGISTER_EFFECT(SkyWindow, "Небо за окном", Space)
