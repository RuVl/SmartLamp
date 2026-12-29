#pragma once
// What an effect may know about the world beyond its frame: the wall-clock
// time and the lamp's text.
//
// Effects must not call time(), millis() or the database - that would tie them
// to the board and break the host tests and the preview. Whoever drives the
// effects fills this before each render instead: app::Lamp on the board and
// in the simulator (from NTP or the host clock, and the text slot), the
// preview from its --time/--text flags, a test by hand. Everything lives on
// the render side, so a reader never sees a half-written value.

#include <stddef.h>
#include <stdint.h>

namespace core
{
    // Local time in the zone the owner picked in the panel.
    struct Clock
    {
        // False until the first NTP sync (or in the preview without --time).
        // Every other field is meaningless then; a clock effect shows that it
        // does not know the time rather than a made-up one.
        bool valid = false;
        uint8_t hour = 0;      // 0..23
        uint8_t minute = 0;    // 0..59
        uint8_t second = 0;    // 0..59
        uint16_t ms = 0;       // 0..999 within the second, for smooth hands
        uint8_t weekday = 1;   // 1 = Monday .. 7 = Sunday, as in Russia
        uint8_t day = 1;       // 1..31
        uint8_t month = 1;     // 1..12
        uint16_t year = 2000;
    };

    // The lamp's text slot: UTF-8, at most this many bytes plus the NUL.
    // 64 bytes is 32 Cyrillic letters or 64 Latin ones.
    constexpr size_t kTextMax = 64;

    struct Env
    {
        Clock clock;
        const char* text = "";       // never null
        uint16_t textVersion = 0;    // bumped on every edit
    };

    // Read side, for effects (through Param::str() for the text).
    const Env& env();

    // Write side, for the driver of the effects only: app::Lamp, the
    // preview, tests.
    Env& envWritable();

    // A Unix time as local wall-clock fields, valid, in a zone that is a fixed
    // offset from UTC. That is the whole rule for Russia (no daylight saving
    // since 2014), euSummerTime() adds the hour elsewhere, and it spares the board newlib's TZ machinery: its tables
    // sit in RAM. Arithmetic only, so it is tested on the host.
    Clock civilTime(int64_t unixSeconds, int32_t offsetSeconds, uint16_t ms = 0);

    // Whether the European Union has its clocks an hour ahead at this Unix time:
    // from 01:00 UTC on the last Sunday of March to 01:00 UTC on the last
    // Sunday of October, everywhere at once. The one rule of its kind worth
    // having here, for the same price as civilTime(): arithmetic, no table.
    bool euSummerTime(int64_t unixSeconds);

    // Copies src into dst[cap], cutting at a character boundary: a UTF-8
    // sequence is either whole or absent, so a running text never ends on half
    // a Cyrillic letter. Returns the number of bytes copied.
    size_t copyUtf8(char* dst, size_t cap, const char* src);
}
