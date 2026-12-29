#pragma once
// Wall-clock time for the effects (core::Clock).
//
// On the board: SNTP; until the first answer from a server the time is not
// valid, unless a browser with the panel open has told it. In the simulator:
// the host's local time, always valid.
//
// The zone is a fixed offset from UTC, in minutes, plus the European Union's
// summer hour where the owner asks for it. No other rules: Russia has had none
// since 2014, and a rule table would cost DRAM (see ClockArduino.cpp); where
// the clocks change on other days, the owner moves the offset.

#include <stdint.h>

#include "core/Env.h"

namespace hal
{
    // Offsets from UTC in minutes. The span of the zones in use: Baker Island
    // (UTC-12) to Kiritimati (UTC+14). Moscow, UTC+3, is the default.
    constexpr int16_t kUtcMinMinutes = -12 * 60;
    constexpr int16_t kUtcMaxMinutes = 14 * 60;
    constexpr int16_t kUtcDefaultMinutes = 3 * 60;

    constexpr bool validUtcOffset(int32_t minutes) { return minutes >= kUtcMinMinutes && minutes <= kUtcMaxMinutes; }

    class WallClock
    {
    public:
        virtual ~WallClock() = default;

        // Starts the time source. Safe before WiFi is up: SNTP keeps asking
        // until the network answers.
        virtual void begin(int16_t utcMinutes) = 0;

        virtual void setUtcOffset(int16_t utcMinutes) = 0;

        // An hour more while the European Union has its summer time.
        virtual void setSummerTime(bool eu) = 0;

        // The time as a browser knows it, for a lamp without the internet. Not
        // taken once a server has answered: that is the better clock. Safe
        // from the panel's callback.
        virtual void suggest(uint32_t unixSeconds) = 0;

        // Asks the time server again, now. For when the network has just come
        // up: SNTP started before WiFi fails its first lookups and backs off,
        // and the lamp then waited minutes for the time after a reboot.
        virtual void resync() = 0;

        // Fills `out` with the local time now; out.valid is false until synced.
        virtual void now(core::Clock& out) = 0;
    };

    WallClock& wallClock();

    // Microseconds since boot, wrapping every ~71 minutes: for timing a span
    // of code with an unsigned difference, not for telling the time. What
    // app::Lamp measures render() with (millis() is too coarse for a frame).
    uint32_t micros();
}
