// Sky through a window, following the real time of day.
//
// Navy night with stars and the moon in its real phase; the blue hour; the
// sunrise painting the horizon; a pale midday with drifting clouds; the
// golden hour and a long red sunset - all from the lamp's clock and the
// sunrise and sunset the owner sets. Below the sky a landscape: hills, the
// sea, a town or a forest. At night there are windows lit in the hills, going
// out one by one towards midnight, and now and then a shooting star.
//
// Until the lamp knows the time, and with Ускоренный день, a whole day passes
// in two minutes.
//
// The lamp is a cylinder, so the view is a panorama: the landscape and the
// clouds close round it. The sun and the moon cross the front, rising and
// setting near the joint at the back.

#include <FastLED.h>

#include "core/Cylinder.h"
#include "core/Draw.h"
#include "core/Env.h"
#include "core/Noise.h"
#include "core/Osc.h"
#include "core/Registry.h"
#include "core/Trig.h"

namespace
{
    using core::Q8;

    constexpr uint8_t kHorizon = 4;     // first row of sky
    constexpr uint32_t kDayMs = 86400000UL;

    // Sky keyframes by sun elevation e (x100): top colour, horizon colour.
    // In flash; read with CORE_READ_BYTE.
    constexpr uint8_t kKeys = 7;
    const uint8_t kSkyKeys[kKeys][7] CORE_PROGMEM = {
        {uint8_t(-100), 1, 2, 10, 3, 6, 20},         // deep night
        {uint8_t(-30), 2, 4, 18, 9, 10, 34},          // astronomical twilight
        {uint8_t(-12), 8, 12, 52, 96, 30, 60},        // blue hour, violet horizon
        {0, 22, 26, 90, 230, 66, 14},                 // sunrise: orange horizon
        {15, 24, 56, 130, 240, 128, 40},              // golden hour
        {40, 10, 44, 130, 40, 86, 140},               // day: a real blue, so sun and clouds read
        {100, 8, 38, 120, 36, 80, 134},               // high noon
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
        // In whole hours, so the panel reads «7 — 18». Quarter-hours were
        // finer, but the panel shows a Range as raw numbers, and «28 — 70»
        // meant nothing to anyone.
        PARAM(sun, "Рассвет — закат, ч", core::Range{0, 24, 7, 18});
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
            // The clouds read it divided by 300 and 600 as noise coordinates
            // and modulo 120000 as a turn: this is where all three come round.
            cloud_ = (cloud_ + uint32_t(dtMs) * (real ? 1 : 6)) % 983040000u;
            twinkle_ += dtMs;

            // Sunrise and sunset, in ms of the day; kept apart by an hour.
            uint32_t rise = uint32_t(sun.lo()) * 3600000UL;
            uint32_t set = uint32_t(sun.hi()) * 3600000UL;
            if (set < rise + 3600000UL) set = rise + 3600000UL;
            if (set >= kDayMs) set = kDayMs - 1;
            if (rise >= set) rise = set > 3600000UL ? set - 3600000UL : 0;

            // Sun elevation proxy, -100..100: a half sine over the day,
            // another (negative) over the night. Phases are 0..65535 across
            // the day or the night, -1 when it is the other one.
            int32_t dayP = -1;
            int32_t nightP = -1;
            int16_t s;
            if (dayMs_ >= rise && dayMs_ < set)
            {
                dayP = int32_t((uint64_t(dayMs_ - rise) << 16) / (set - rise));
                s = core::isin16(uint16_t(dayP >> 1));
            }
            else
            {
                const uint32_t night = kDayMs - (set - rise);
                const uint32_t since = (dayMs_ + kDayMs - set) % kDayMs;
                nightP = int32_t((uint64_t(since) << 16) / night);
                if (nightP > 65535) nightP = 65535;
                s = int16_t(-core::isin16(uint16_t(nightP >> 1)));
            }
            // Whole hundredths would do for a colour, but the sun takes
            // minutes to climb one, and the whole sky would tick: Q8.
            const auto e = int16_t(int32_t(s) * 100 >> 7);
            const auto e100 = int8_t(e / 256);

            sky(f, e);
            const uint8_t night = e < 0 ? uint8_t(e < -25 * 256 ? 255 : -int32_t(e) * 10 / 256) : 0;
            // The moon's way across the front of the night sky.
            const Q8 moonX = core::q8(1.5) + Q8((nightP * 13) >> 8);
            const Q8 moonY = core::q8(kHorizon + 1) + Q8(int32_t(core::isin16(uint16_t(nightP >> 1))) * 1920 / 32767); // 7.5 px
            if (night > 0)
            {
                stars(f, night, moonX, moonY);
                meteor(f, night, dtMs);
            }
            if (dayP >= 0) sunDisc(f, dayP, e100);
            if (nightP >= 0) moon(f, moonX, moonY, c, night);
            clouds(f, e);
            land(f, e, dayP);
        }

    private:
        // Sky colour of row y at elevation e, Q8.
        void sky(const core::Frame& f, int16_t e)
        {
            uint8_t i = 0;
            while (i + 2 < kKeys && e > keyE(uint8_t(i + 1)) * 256) ++i;
            const int32_t e0 = keyE(i) * 256;
            const int32_t e1 = keyE(uint8_t(i + 1)) * 256;
            int32_t t = e1 > e0 ? (e - e0) * 255 / (e1 - e0) : 0;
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

        // `moonX`, `moonY`: the moon's centre; the stars next to it are lost in
        // its light, and drawn there they would only spoil its outline.
        void stars(const core::Frame& f, uint8_t night, Q8 moonX, Q8 moonY) const
        {
            for (uint8_t i = 0; i < 12; ++i)
            {
                const uint8_t x = hash8(uint16_t(i * 31 + 7)) % f.width();
                const auto y = uint8_t(kHorizon + 3 + hash8(uint16_t(i * 57 + 3)) % (f.height() - kHorizon - 3));
                const Q8 dx = core::dxWrapQ8(core::q8(x) - moonX), dy = core::q8(y) - moonY;
                if (dx < 1000 && dx > -1000 && dy < 1000 && dy > -1000) continue;
                const uint8_t tw = core::noise8(uint16_t(i * 400), uint16_t(twinkle_ / 12));
                const uint8_t b = scale8(night, uint8_t(14 + i * 4 + scale8(tw, 80)));
                f.at(x, y) += CRGB(b, b, uint8_t(b * 7 / 8));
            }
        }

        // One in a minute or two, 0.9 s from the first glint to the last.
        void meteor(const core::Frame& f, uint8_t night, uint16_t dtMs)
        {
            constexpr uint16_t kFlight = 900;
            if (untilMeteor_ > dtMs)
            {
                untilMeteor_ -= dtMs;
                if (untilMeteor_ > kFlight) return;
            }
            else
            {
                untilMeteor_ = 45000 + random16(60000);
                meteorX_ = random8(16);
                return;
            }
            const auto t = int32_t(kFlight - untilMeteor_); // since it lit up
            const Q8 x = core::q8(int(meteorX_)) + t * 5 / 3; // ~6 px a second across, 3 down
            const Q8 y = core::q8(14.5) - t * 5 / 6;
            const auto v = scale8(night, uint8_t(core::isin8(uint8_t(t * 128 / kFlight)) - 128) * 2);
            core::lineWu(f, x - 500, y + 250, x, y, CRGB(v / 3, v / 3, v / 2), core::Blend::Max);
            core::pointWu(f, x, y, CRGB(v, v, v), core::Blend::Max);
        }

        // The sun on an arc from the left horizon to the right, red and big
        // near the horizon, yellow-white high up, with a glow around it.
        static void sunDisc(const core::Frame& f, int32_t p, int8_t e100)
        {
            const Q8 x = core::q8(0.5) + Q8((p * 14) >> 8);
            const Q8 y = core::q8(kHorizon) + Q8(int32_t(core::isin16(uint16_t(p >> 1))) * 2432 / 32767);   // 9.5 px
            const uint8_t low = e100 < 30 ? uint8_t((30 - e100) * 8) : 0;   // 0 high .. 240 at horizon
            const CRGB core = blend(CRGB(255, 240, 200), CRGB(255, 90, 20), low);
            // It rises and sets on the horizon itself, half of it in view: out
            // of the haze over a quarter of an hour, not all at once.
            const int32_t in = (p < 32768 ? p : 65536 - p) / 4;
            const auto haze = uint8_t(in > 255 ? 255 : in);
            core::discWu(f, x, y, core::q8(3.2), CRGB(core).nscale8_video(uint8_t(40 + low / 4)).nscale8(haze), core::Blend::Add);
            core::discWu(f, x, y, core::q8(1.4), CRGB(core).nscale8(haze), core::Blend::Max);
        }

        // The moon crosses the night sky in its real phase: lit on the right
        // while waxing, on the left while waning. All integer: libm's sinf
        // drags 1 KB of reduction tables into DRAM.
        static void moon(const core::Frame& f, Q8 cx, Q8 cy, const core::Clock& c, uint8_t night)
        {
            uint16_t phase = 22200;   // a fat crescent when the date is unknown
            if (c.valid)
            {
                // Milli-hours since the new moon of 2000-01-06 18:14 UTC,
                // modulo the synodic month (29.530589 d = 708734 mh).
                const int64_t mh = (int64_t(daysFromCivil(c.year, c.month, c.day) - 10962) * 24 + c.hour) * 1000 - 18240;
                int64_t age = mh % 708734;
                if (age < 0) age += 708734;
                phase = uint16_t((age << 16) / 708734);
            }
            const int32_t k = core::icos16(phase) / 128;   // Q8: 256 new .. -256 full
            const bool waxing = phase < 32768;
            constexpr int32_t r = 500;                              // just under 2 px, Q8
            constexpr int32_t outer = (r + 128) * (r + 128);        // soft rim from r - 0.5 to r + 0.5
            constexpr int32_t inner = (r - 128) * (r - 128);
            const uint8_t level = scale8(night, 220);
            const int16_t px0 = int16_t(core::q8Round(cx));
            const int16_t py0 = int16_t(core::q8Round(cy));
            for (int8_t dy = -3; dy <= 3; ++dy)
            {
                const int16_t py = int16_t(py0 + dy);
                if (py < int16_t(kHorizon) || py >= f.height()) continue;
                const int32_t fy = core::q8(py) - cy;
                // Half the width of the disc on this row, Q8.
                const int32_t chord = r * r - fy * fy;
                const int32_t w = chord <= 0 ? 3 : int32_t(sqrt16(uint16_t(chord >> 4))) * 4 + 3;
                for (int8_t dx = -3; dx <= 3; ++dx)
                {
                    const int16_t px = int16_t(px0 + dx);
                    const int32_t fx = core::q8(px) - cx;
                    const int32_t d2 = fx * fx + fy * fy;
                    if (d2 >= outer) continue;
                    const int32_t lit = d2 <= inner ? 256 : (outer - d2) * 256 / (outer - inner);
                    int32_t u = fx * 256 / w;                         // -256 left .. 256 right
                    u = u < -256 ? -256 : (u > 256 ? 256 : u);
                    const int32_t side = waxing ? (u - k) : (-u - k);
                    int32_t shade = side * 3 / 2 + 128;               // AA across the terminator
                    shade = shade < 0 ? 0 : (shade > 256 ? 256 : shade);
                    // The dark side keeps a faint earthshine.
                    const int32_t b = lit * (15 + shade * 241 / 256) / 256;
                    const auto v = uint8_t(level * b / 256);
                    f.at(uint8_t(core::wrapX(px)), uint8_t(py)) += CRGB(v, scale8(v, 215), scale8(v, 160));
                }
            }
        }

        // A band of noise clouds, lit by the sky: white by day, pink and
        // gold at the ends of it, a dark veil at night.
        void clouds(const core::Frame& f, int16_t e) const
        {
            CRGB lit;
            // White by day, pink at the ends of it, fading into a dark veil
            // through the twilight - no step anywhere on the way.
            const CRGB day = core::rgb(130, 145, 165);
            const CRGB pink = core::rgb(220, 70, 46);
            const CRGB veil = core::rgb(14, 16, 28);
            constexpr int32_t kPink = -12 * 256, kDay = 26 * 256, kVeil = -30 * 256;
            if (e >= kDay) lit = day;
            else if (e > kPink) lit = blend(pink, day, uint8_t((e - kPink) * 255 / (kDay - kPink)));
            else if (e > kVeil) lit = blend(veil, pink, uint8_t((e - kVeil) * 255 / (kPink - kVeil)));
            else lit = veil;
            // The wind turns the cloud ring round the lamp in two minutes.
            const auto turn = uint16_t(((cloud_ % 120000u) << 9) * 8 / 7500u);
            // z from the full counter: a shorter one would wrap and swap the
            // whole cloud band at once. Moving the ring's centre with it
            // reshapes the clouds as they go.
            const auto z = uint16_t(cloud_ / 300);
            core::CylNoise ring;
            ring.setup(38, turn, z, uint16_t(cloud_ / 600));
            for (uint8_t y = 8; y < 15; ++y)
            {
                const uint8_t band = y < 11 ? uint8_t((y - 7) * 70) : uint8_t((15 - y) * 60);
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const uint8_t n = core::noise8(ring.u(x), ring.v(x), uint16_t(y * 60));
                    const uint8_t a = scale8(qsub8(n, 100), band);
                    if (a == 0) continue;
                    CRGB& px = f.at(x, y);
                    px = blend(px, lit, qadd8(a, qadd8(a, a)));
                }
            }
        }

        // The landscape in front, a silhouette with a hint of the sky's light.
        void land(const core::Frame& f, int16_t e, int32_t dayP) const
        {
            const auto e100 = int8_t(e / 256);
            const uint8_t light = e100 > 0 ? uint8_t(20 + e100 / 2) : uint8_t(e100 > -30 ? 20 + e100 / 2 : 5);
            switch (uint8_t(scene))
            {
            case 1:   // sea: the sky mirrored and darkened, glitter under the sun
            {
                const auto t = uint16_t(twinkle_ / 3);
                // From the full counter: half of a wrapped one would jump.
                core::CylNoise ring;
                ring.setup(50, 0, uint16_t(twinkle_ / 6));
                for (uint8_t y = 0; y < kHorizon; ++y)
                    for (uint8_t x = 0; x < f.width(); ++x)
                    {
                        const uint8_t wave = core::noise8(ring.u(x), ring.v(x), uint16_t(y * 90 + t));
                        CRGB w = blend(horizon_, top_, uint8_t((kHorizon - y) * 50));
                        w.nscale8_video(uint8_t(70 + scale8(wave, 60)));
                        if (dayP >= 0)
                        {
                            const auto sx = int16_t((dayP * 14 + 32768) >> 16);
                            const auto d = int16_t(core::dxWrap(int32_t(x) - sx));
                            if (d >= -1 && d <= 1 && wave > 150) w += CRGB(90, 70, 30);
                        }
                        f.at(x, y) = w;
                    }
                break;
            }
            case 2:   // town: blocks of houses, windows lit at night
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const uint8_t h = uint8_t(3 + hash8(uint16_t(x / 2 + 40)) % 5);
                    for (uint8_t y = 0; y < h; ++y)
                    {
                        CRGB c = CRGB(uint8_t(4 + light / 3), uint8_t(4 + light / 3), uint8_t(8 + light / 2));
                        const bool window = y > 0 && y + 1 < h && ((x + y) & 1) == 0 &&
                                            hash8(uint16_t(x * 16 + y)) < 110 &&
                                            e100 < int8_t(8 - hash8(uint16_t(x * 16 + y + 99)) % 24);   // one by one at dusk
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
                            f.at(uint8_t(core::wrapX(cx + dx)), y) = CRGB(0, light / 4, light / 8);
                        }
                    }
                }
                break;
            default:  // hills: two soft ridges, whole periods round the lamp
                for (uint8_t x = 0; x < f.width(); ++x)
                {
                    const uint8_t back = uint8_t(2 + (core::isin8(uint8_t(x * 16 + 60)) + core::isin8(uint8_t(x * 32 + 200)) / 2) / 110);
                    const uint8_t front = uint8_t(1 + core::isin8(uint8_t(x * 48 + 170)) / 110);
                    for (uint8_t y = 0; y < back; ++y)
                        f.at(x, y) = y < front ? CRGB(light / 5, light / 3, light / 8)
                                               : CRGB(light / 8, light / 5, light / 5);
                }
                // A few houses: lit one by one at dusk, dark one by one from
                // half past ten; one stays up all night.
                for (uint8_t i = 0; i < 4; ++i)
                {
                    const uint32_t bed = i == 1 ? kDayMs : (22 * 60 + 30 + i * 28) * 60000UL;
                    const int32_t dusk = ((-4 - i * 3) * 256 - e) / 4; // comes up over a few minutes
                    if (dusk <= 0 || (dayMs_ > bed || (dayMs_ < kDayMs / 2 && i != 1))) continue;
                    // Fades over half a minute at both ends of the evening.
                    const uint32_t left = i == 1 ? 30000 : (bed - dayMs_ > 30000 ? 30000 : bed - dayMs_);
                    f.at(uint8_t(4 + i * 2 + i / 2), uint8_t(i & 1)) = CRGB(200, 96, 20).nscale8(scale8(uint8_t(left * 255 / 30000), uint8_t(dusk > 255 ? 255 : dusk)));
                }
                break;
            }
        }

        uint32_t dayMs_ = 0;
        uint32_t cloud_ = 0;
        uint32_t twinkle_ = 0;
        uint32_t untilMeteor_ = 20000;
        uint8_t meteorX_ = 6;
        CRGB top_;
        CRGB horizon_;
    };
}

// store: Небо идёт по вашим часам: рассвет, бледный полдень с облаками, долгий закат, а ночью звёзды и луна в её настоящей фазе.
// store-version: 1
REGISTER_EFFECT(SkyWindow, "Небо за окном", Sky)
