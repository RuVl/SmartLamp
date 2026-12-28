#include "Routine.h"

namespace core
{
    namespace
    {
        // left/whole in 1/65536, squared. Light is seen roughly as its square
        // root, so a fade that is even to the eye is a square in light.
        uint16_t eased(uint32_t left, uint32_t whole)
        {
            if (left >= whole) return 65535;
            const auto r = uint32_t(uint64_t(left) * 65535 / whole);
            return uint16_t((r * r) >> 16);
        }
    }

    void Routine::sleep(uint8_t minutes)
    {
        if (minutes > kMaxSleepMinutes) minutes = kMaxSleepMinutes;
        const uint8_t count = uint8_t((sleepRequest_.load(std::memory_order_relaxed) >> 8) + 1);
        sleepRequest_.store(uint16_t(count << 8 | minutes), std::memory_order_relaxed);
        // Seen by whoever asks before the next frame.
        sleepLeft_.store(minutes, std::memory_order_relaxed);
    }

    bool Routine::step(uint32_t nowMs, uint16_t dtMs, bool on, bool goingOut)
    {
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
        return uint16_t((uint32_t(brightness) * (uint32_t(gain_) + 1)) >> 8);
    }
}
