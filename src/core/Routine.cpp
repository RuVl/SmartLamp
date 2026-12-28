#include "Routine.h"

#include "PostFX.h"

namespace core
{
    namespace
    {
        constexpr uint16_t kDayMinutes = 24 * 60;

        // left/whole in 1/65536, squared. Light is seen roughly as its square
        // root, so a fade that is even to the eye is a square in light.
        uint16_t eased(uint32_t left, uint32_t whole)
        {
            if (left >= whole) return 65535;
            const auto r = uint32_t(uint64_t(left) * 65535 / whole);
            return uint16_t((r * r) >> 16);
        }
    }

    QuietHours QuietHours::of(uint32_t word)
    {
        QuietHours q;
        const uint8_t percent = word & 0x7F;
        const uint16_t from = (word >> 7) & 0x7FF;
        const uint16_t to = (word >> 18) & 0x7FF;
        if (percent > 100 || from >= kDayMinutes || to >= kDayMinutes) return q;
        q.percent = percent;
        q.from = from;
        q.to = to;
        return q;
    }

    bool QuietHours::covers(uint16_t minuteOfDay) const
    {
        if (from <= to) return minuteOfDay >= from && minuteOfDay < to;
        return minuteOfDay >= from || minuteOfDay < to;
    }

    bool parseTime(const char* text, uint16_t& minutes)
    {
        uint16_t part[2] = {0, 0};
        uint8_t digits = 0, at = 0;
        for (; *text != 0; ++text)
        {
            if (*text == ':' && at == 0 && digits != 0)
            {
                at = 1;
                digits = 0;
                continue;
            }
            if (*text < '0' || *text > '9' || ++digits > 2) return false;
            part[at] = uint16_t(part[at] * 10 + (*text - '0'));
        }
        if (at != 1 || digits != 2 || part[0] > 23 || part[1] > 59) return false;
        minutes = uint16_t(part[0] * 60 + part[1]);
        return true;
    }

    void Routine::setQuiet(const QuietHours& q)
    {
        quiet_.store(q.word(), std::memory_order_relaxed);
        quietLight_.store(gammaCorrect(q.percent), std::memory_order_relaxed);
    }

    void Routine::begin(const QuietHours& q)
    {
        setQuiet(q);
        quietShare_ = q.percent != 0 ? kFull : 0;
        touchSeen_ = touches_.load(std::memory_order_relaxed);
    }

    void Routine::stepQuiet(uint32_t nowMs, uint16_t dtMs, const Clock& clock)
    {
        const QuietHours q = quietHours();
        isQuiet_ = q.percent != 0 &&
                   (clock.valid ? q.covers(uint16_t(clock.hour * 60 + clock.minute)) : nowMs < kTimeWaitMs);
        const uint32_t move = uint32_t(dtMs) * kFull / kQuietMs;
        if (isQuiet_) quietShare_ = uint16_t(quietShare_ + move < kFull ? quietShare_ + move : kFull);
        else quietShare_ = uint16_t(quietShare_ > move ? quietShare_ - move : 0);
    }

    void Routine::sleep(uint8_t minutes)
    {
        if (minutes > kMaxSleepMinutes) minutes = kMaxSleepMinutes;
        const uint8_t count = uint8_t((sleepRequest_.load(std::memory_order_relaxed) >> 8) + 1);
        sleepRequest_.store(uint16_t(count << 8 | minutes), std::memory_order_relaxed);
        // Seen by whoever asks before the next frame.
        sleepLeft_.store(minutes, std::memory_order_relaxed);
    }

    bool Routine::step(uint32_t nowMs, uint16_t dtMs, const Clock& clock, bool on, bool goingOut)
    {
        stepQuiet(nowMs, dtMs, clock);

        const uint8_t touches = touches_.load(std::memory_order_relaxed);
        const bool touched = touches != touchSeen_;
        touchSeen_ = touches;

        // Before the fade a touch means nothing: people set the timer first
        // and pick the effect after.
        if ((touched && fading_) || (wasOn_ && !on)) sleepMinutes_ = 0;
        wasOn_ = on;

        const uint16_t request = sleepRequest_.load(std::memory_order_relaxed);
        if (request != sleepSeen_)
        {
            sleepSeen_ = request;
            sleepMinutes_ = uint8_t(request);
            sleepStartMs_ = nowMs;
        }

        uint16_t target = kFull;
        uint8_t minutesLeft = 0;
        bool expired = false;
        fading_ = false;
        if (sleepMinutes_ != 0)
        {
            const uint32_t whole = sleepMinutes_ * 60000UL;
            const uint32_t elapsed = nowMs - sleepStartMs_;
            const uint32_t left = elapsed < whole ? whole - elapsed : 0;
            const uint32_t fade = whole / 3 < kMaxFadeMs ? whole / 3 : kMaxFadeMs;
            target = eased(left, fade);
            fading_ = left < fade;
            minutesLeft = uint8_t((left + 59999) / 60000);
            if (left == 0)
            {
                sleepMinutes_ = 0;
                fading_ = false;
                expired = true;
            }
        }
        sleepLeft_.store(minutesLeft, std::memory_order_relaxed);

        // Down as the fade says, up gently - and not at all while the lamp is
        // going out: after a fade that ended in the dark it would flash.
        if (target <= gain_) gain_ = target;
        else if (!goingOut)
        {
            const uint32_t up = gain_ + uint32_t(dtMs) * kFull / kReturnMs;
            gain_ = uint16_t(up < target ? up : target);
        }
        return expired;
    }

    uint16_t Routine::light(uint8_t brightness) const
    {
        uint32_t light = uint32_t(brightness) << 8;
        const uint32_t limit = uint32_t(quietLight_.load(std::memory_order_relaxed)) << 8;
        if (quietShare_ != 0 && light > limit)
            light = limit + uint32_t(uint64_t(light - limit) * eased(kFull - quietShare_, kFull) >> 16);
        return uint16_t((light * (uint64_t(gain_) + 1)) >> 16);
    }
}
