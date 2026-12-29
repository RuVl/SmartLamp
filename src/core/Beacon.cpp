#include "Beacon.h"

#include <algorithm>

#include <FastLED.h>

namespace core
{
    namespace
    {
        constexpr uint16_t kBreathMs = 8000;
        constexpr uint16_t kEaseMs = 1200; // in and out of a call
        constexpr uint16_t kWaveMs = 2600; // sent, seen
        constexpr uint16_t kFailedMs = 3000;
        // After this long nobody is in the room, or somebody is asleep in it.
        constexpr uint32_t kSettleMs = 3 * 60000u;

        // 0 -> 255 over `ms`, slow at both ends.
        uint8_t rise(int32_t t, uint16_t ms)
        {
            if (t <= 0) return 0;
            if (t >= ms) return 255;
            return ease8InOutCubic(uint8_t(t * 255 / ms));
        }

        // Up and down once, from t = 0.
        uint8_t swell(int32_t t, uint16_t up, uint16_t down)
        {
            return t < up ? rise(t, up) : uint8_t(255 - rise(t - up, down));
        }

        // Embers when faint, candlelight when full.
        CRGB warm(uint8_t v)
        {
            return CRGB(v, scale8(v, uint8_t(45 + scale8(v, 80))), scale8(v, scale8(v, 42)));
        }
    }

    void Beacon::start(Show s, uint32_t nowMs)
    {
        // Nothing covers a call: it waits for a person.
        if (show_ == Show::Call && s != Show::Leaving) return;
        show_ = s;
        startMs_ = nowMs;
    }

    void Beacon::call(uint32_t nowMs)
    {
        calledMs_ = nowMs;
        start(Show::Call, nowMs);
    }

    bool Beacon::answer(uint32_t nowMs)
    {
        if (!calling()) return false;
        show_ = Show::Leaving;
        leftMs_ = nowMs;
        return true;
    }

    bool Beacon::maySend(uint32_t nowMs)
    {
        if (gap_) return false;
        gap_ = true;
        sentMs_ = nowMs;
        return true;
    }

    void Beacon::sent(uint32_t nowMs)
    {
        waiting_ = true;
        start(Show::Sent, nowMs);
    }

    void Beacon::seen(uint32_t nowMs)
    {
        if (!waiting_) return;
        waiting_ = false;
        start(Show::Seen, nowMs);
    }

    bool Beacon::step(uint32_t nowMs)
    {
        if (gap_ && nowMs - sentMs_ >= kSendGapMs) gap_ = false;
        const uint32_t t = nowMs - startMs_;
        switch (show_)
        {
        case Show::None: break;
        case Show::Call:
            if (nowMs - calledMs_ >= kCallMs) return answer(nowMs);
            break;
        case Show::Leaving:
            if (nowMs - leftMs_ >= kEaseMs) show_ = Show::None;
            break;
        case Show::Failed:
            if (t >= kFailedMs) show_ = Show::None;
            break;
        case Show::Sent:
        case Show::Seen:
            if (t >= kWaveMs) show_ = Show::None;
            break;
        }
        return false;
    }

    uint8_t Beacon::percent(uint8_t owners, const Clock& clock)
    {
        const bool day = clock.valid && clock.hour >= 9 && clock.hour < 21;
        return std::clamp<uint8_t>(owners, 5, day ? 40 : 15);
    }

    void Beacon::draw(Frame& f, uint32_t nowMs, uint8_t keep) const
    {
        const auto t = int32_t(nowMs - startMs_);
        const uint8_t top = uint8_t(f.height() - 1);

        // A call: how much of it is there, and how far the effect steps back.
        uint8_t presence = 0;
        if (show_ == Show::Call || show_ == Show::Leaving)
        {
            presence = rise(t, kEaseMs);
            if (show_ == Show::Leaving) presence = scale8(presence, uint8_t(255 - rise(int32_t(nowMs - leftMs_), kEaseMs)));
        }
        const uint8_t strength = uint8_t(255 - scale8(rise(t - int32_t(kSettleMs), 60000), 130));

        for (uint8_t y = 0; y <= top; ++y)
        {
            uint8_t v = 0;
            switch (show_)
            {
            case Show::Call:
            case Show::Leaving:
                {
                    // Two breaths, the second one smaller, and a rest. It comes
                    // from the foot: a row higher is later and fainter.
                    const int32_t at = t % kBreathMs - y * 45;
                    v = std::max(swell(at, 1900, 2500), scale8(swell(at - 3200, 1500, 2200), 150));
                    v = scale8(v, uint8_t(255 - y * 130 / top));
                    v = std::max(v, uint8_t(y < 5 ? 26 - y * 5 : 0)); // embers between breaths
                    v = scale8(scale8(v, strength), presence);
                    break;
                }
            // A greeting leaves upwards, its answer comes down.
            case Show::Sent: v = swell(t - y * 60, 600, 1000); break;
            case Show::Seen: v = swell(t - (top - y) * 60, 600, 1000); break;
            // Twice, at the foot only: red all over would be an alarm.
            case Show::Failed:
                v = scale8(std::max(swell(t, 600, 800), swell(t - 1500, 600, 800)), uint8_t(y < 7 ? 170 - y * 24 : 0));
                break;
            case Show::None: break;
            }

            const uint8_t left = scale8(keep, uint8_t(255 - std::max(scale8(presence, 160), scale8(v, 200))));
            const CRGB glow = show_ == Show::Failed ? CRGB(v, 0, 0) : warm(v);
            for (uint8_t x = 0; x < f.width(); ++x)
            {
                CRGB& c = f.at(x, y);
                c.nscale8(left);
                c += glow;
            }
        }
    }
}
