#pragma once
// The crash guard's decision: what to do with the modules on a boot that
// follows a crash. A module that hangs the lamp would otherwise restart it
// forever, and the lamp may be in somebody else's house.
//
// Two crashes in a row under the same module switch that module off. When
// nobody can be blamed - different effects, a built-in one, a crash before any
// effect ran - the lamp starts once without modules and with a plain effect
// instead of the chosen one (app/Start.h), so that whichever it was can be
// removed. Pure logic: Store.cpp keeps the record in RTC memory, which a
// reset leaves alone and power loss fills with noise.
//
// The record counts only for the firmware that wrote it. After an update that
// never worked the old firmware comes back by a reset that looks like a crash
// (docs/rollback.md), and without this it would answer for the other's crashes:
// a white lamp with no alarm, or a store effect switched off for nothing.

#include <stdint.h>

namespace modules
{
    struct GuardRecord
    {
        uint32_t tag;     // guardMagic() | crashes in a row
        uint32_t active;  // the effect being drawn now, 0 before the first
        uint32_t suspect; // the one drawn at the previous crash, 0 if unknown
    };

    constexpr uint32_t kGuardMagic = 0x4D4F4500;
    constexpr uint8_t kMaxCrashes = 2;

    // `build`: any word that differs between two firmware images.
    inline uint32_t guardMagic(uint32_t build) { return (kGuardMagic ^ (build << 8)) & 0xFFFFFF00; }

    // How a run ended, from the next one's side. The chip tells exceptions and
    // watchdogs (reasons 1 to 3), but a restart by abort(), a failed `new`, an
    // assert or the core's stack check looks like one asked for (4). The core
    // calls custom_crash_callback() on those, and that leaves kCrashMark behind.
    constexpr uint32_t kCrashMark = 0x44454144;
    inline bool endedInCrash(uint32_t resetReason, uint32_t mark)
    {
        return (resetReason >= 1 && resetReason <= 3) || mark == kCrashMark;
    }

    struct GuardAction
    {
        enum Kind : uint8_t { LoadAll, SwitchOff, SkipAll };
        Kind kind = LoadAll;
        uint32_t effect = 0; // for SwitchOff

        bool operator==(const GuardAction& o) const { return kind == o.kind && effect == o.effect; }
    };

    // Called once per boot, before any module code runs. `crashed`:
    // see endedInCrash(). Without a record of this build's own, whoever crashed
    // was somebody else.
    inline GuardAction guardBoot(GuardRecord& r, uint32_t build, bool crashed, bool (*isModule)(uint32_t effect))
    {
        const uint32_t magic = guardMagic(build);
        const bool ours = crashed && (r.tag & 0xFFFFFF00) == magic;
        const uint8_t crashes = ours ? uint8_t(uint8_t(r.tag) + 1) : 0;
        const uint32_t culprit = ours ? r.active : 0;
        const uint32_t before = r.suspect;

        r.active = 0;
        r.suspect = culprit;
        r.tag = magic | crashes;
        if (crashes < kMaxCrashes) return {};

        r.tag = magic;
        r.suspect = 0;
        if (culprit != 0 && culprit == before && isModule(culprit)) return {GuardAction::SwitchOff, culprit};
        return {GuardAction::SkipAll, 0};
    }

    // Before an effect's constructor runs: it may be what crashes.
    inline void guardActive(GuardRecord& r, uint32_t effect) { r.active = effect; }

    // The lamp has run long enough for the last crash not to count.
    inline void guardStable(GuardRecord& r)
    {
        r.tag &= 0xFFFFFF00;
        r.suspect = 0;
    }

    // Before a restart that is meant. What starts next may be another firmware
    // that dies before it writes a record of its own.
    inline void guardClosed(GuardRecord& r) { r = {}; }
}
