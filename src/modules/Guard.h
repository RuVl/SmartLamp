#pragma once
// The crash guard's decision: what to do with the modules on a boot that
// follows a crash. A module that hangs the lamp would otherwise restart it
// forever, and the lamp may be in somebody else's house.
//
// Two crashes in a row under the same module switch that module off. When
// nobody can be blamed - different effects, a built-in one, a crash before any
// effect ran - the lamp starts once without modules, so that whichever it was
// can be removed. Pure logic: Store.cpp keeps the record in RTC memory, which a
// reset leaves alone and power loss fills with noise.

#include <stdint.h>

namespace modules
{
    struct GuardRecord
    {
        uint32_t tag;     // kGuardMagic | crashes in a row
        uint32_t active;  // the effect being drawn now, 0 before the first
        uint32_t suspect; // the one drawn at the previous crash, 0 if unknown
    };

    constexpr uint32_t kGuardMagic = 0x4D4F4500;
    constexpr uint8_t kMaxCrashes = 2;

    struct GuardAction
    {
        enum Kind : uint8_t { LoadAll, SwitchOff, SkipAll };
        Kind kind = LoadAll;
        uint32_t effect = 0; // for SwitchOff

        bool operator==(const GuardAction& o) const { return kind == o.kind && effect == o.effect; }
    };

    // Called once per boot, before any module code runs. `crashed`: the
    // previous run ended in an exception or a watchdog reset.
    inline GuardAction guardBoot(GuardRecord& r, bool crashed, bool (*isModule)(uint32_t effect))
    {
        const bool valid = (r.tag & 0xFFFFFF00) == kGuardMagic;
        const uint8_t crashes = crashed ? uint8_t((valid ? uint8_t(r.tag) : 0) + 1) : 0;
        const uint32_t culprit = valid && crashed ? r.active : 0;
        const uint32_t before = r.suspect;

        r.active = 0;
        r.suspect = culprit;
        r.tag = kGuardMagic | crashes;
        if (crashes < kMaxCrashes) return {};

        r.tag = kGuardMagic;
        r.suspect = 0;
        if (culprit != 0 && culprit == before && isModule(culprit)) return {GuardAction::SwitchOff, culprit};
        return {GuardAction::SkipAll, 0};
    }

    // Before an effect's constructor runs: it may be what crashes.
    inline void guardActive(GuardRecord& r, uint32_t effect) { r.active = effect; }

    // The lamp has run long enough for the last crash not to count.
    inline void guardStable(GuardRecord& r)
    {
        r.tag = kGuardMagic;
        r.suspect = 0;
    }
}
