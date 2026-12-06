#pragma once
// Wall-clock time for the effects (core::Clock).
//
// On the board: SNTP started by configTime() with a POSIX TZ string; until the
// first answer from the server the time is not valid. In the simulator: the
// host's local time, always valid.
//
// The zone is one of the Russian ones, by its offset from Moscow, as the owner
// knows it: МСК-1 (Калининград) .. МСК+9 (Камчатка). None of them has daylight
// saving since 2014, so a fixed offset is the whole rule.

#include <stdint.h>

#include "core/Env.h"

namespace hal
{
    // Zone index = offset from Moscow + 1: 0 is МСК-1, 1 is МСК, 10 is МСК+9.
    constexpr uint8_t kZoneCount = 11;
    constexpr uint8_t kZoneMoscow = 1;

    // UTC offset of a zone in hours: Moscow is UTC+3.
    constexpr int8_t zoneUtcHours(uint8_t zone) { return int8_t(zone + 2); }

    class WallClock
    {
    public:
        virtual ~WallClock() = default;

        // Starts the time source. Safe before WiFi is up: SNTP keeps asking
        // until the network answers.
        virtual void begin(uint8_t zone) = 0;

        virtual void setZone(uint8_t zone) = 0;

        // Fills `out` with the local time now; out.valid is false until synced.
        virtual void now(core::Clock& out) = 0;
    };

    WallClock& wallClock();

    // Microseconds since boot, wrapping every ~71 minutes: for timing a span
    // of code with an unsigned difference, not for telling the time. What
    // app::Lamp measures render() with (millis() is too coarse for a frame).
    uint32_t micros();
}
