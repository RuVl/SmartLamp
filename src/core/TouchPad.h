#pragma once
// Tells a finger from a fault on the touch pad's line, before the gestures
// (hal/ButtonArduino.cpp).
//
// The TTP223 holds its output high under a finger - unless jumper A on the
// module is soldered, which turns the output over. A broken wire reads high
// for good, through the pull-up. Taken at face value either is a hold that
// never ends: it sweeps the brightness down to 1 % and leaves it there. So the
// level at rest is learned at power-up, and what lasts longer than anybody
// holds a finger is not a touch.

#include <stdint.h>

namespace core
{
    class TouchPad
    {
    public:
        // The level at rest is the one that stays put this long after start.
        static constexpr uint32_t kSettleMs = 1000;
        // For a line that starts high the wait is longer: that may also be a
        // finger on the pad while the lamp is plugged in, and it lifts.
        static constexpr uint32_t kSettleHighMs = 12000;
        // The longest hold there is a use for is the 3 s brightness sweep.
        static constexpr uint32_t kLongestTouchMs = 10000;
        // A line learned as resting high that then stays low: it was learned
        // wrong (a wire that made contact again).
        static constexpr uint32_t kRelearnMs = 60000;

        // Feed it the line's level on every poll; true while a finger is on.
        bool touched(bool high, uint32_t nowMs)
        {
            if (!started_ || high != high_)
            {
                started_ = true;
                high_ = high;
                sinceMs_ = nowMs;
            }
            const uint32_t heldMs = nowMs - sinceMs_;

            if (!ready_)
            {
                if (heldMs < (high ? kSettleHighMs : kSettleMs)) return false;
                ready_ = true;
                restHigh_ = high;
            }
            if (high == restHigh_)
            {
                stuck_ = false;
                return false;
            }
            // Sticky, not a comparison each time: the time held wraps after
            // 49 days, and a broken wire would come back as a touch.
            if (heldMs >= kLongestTouchMs) stuck_ = true;
            if (stuck_ && !high && heldMs >= kRelearnMs) restHigh_ = false;
            return !stuck_;
        }

        // False until the level at rest is known; no touch is reported before.
        [[nodiscard]] bool ready() const { return ready_; }
        [[nodiscard]] bool restsHigh() const { return restHigh_; }

    private:
        uint32_t sinceMs_ = 0;
        bool started_ = false;
        bool high_ = false;
        bool ready_ = false;
        bool restHigh_ = false;
        bool stuck_ = false;
    };
}
