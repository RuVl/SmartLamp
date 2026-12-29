#pragma once
// Storage keys for the lamp's own state. Shared with the web panel, whose
// widgets bind to these keys directly so that Settings' own, rate-limited
// update channel keeps the panel in sync - no unsolicited pushes.
//
// Effect parameters get their keys from hal::paramKey and never collide.

#include <stdint.h>

namespace app::keys
{
    constexpr uint32_t kPower = 0x6C616D70; // 'lamp'
    constexpr uint32_t kBrightness = 0x62726774; // 'brgt'
    // The effect's id (core::EffectInfo::id), not a panel widget: the panel
    // shows the effect as a position within a category, built per page.
    constexpr uint32_t kEffect = 0x65666378; // 'efcx'
    // The lamp's text slot (core/Env.h), a string; the panel's Input binds to
    // it while a text effect is active. One per lamp, not per effect.
    constexpr uint32_t kText = 0x74657874; // 'text'
    // Time zone: the offset from UTC in minutes (hal/Clock.h).
    constexpr uint32_t kUtcOffset = 0x747a6f66; // 'tzof'
    // 1: an hour more during the European Union's summer time.
    constexpr uint32_t kSummerTime = 0x73756d74; // 'sumt'
    // The quiet hours (core::QuietHours), one word. In a spare bit a sleep timer that is
    // running is marked here: after a power cut the lamp must not come back
    // shining over somebody it was putting to sleep.
    constexpr uint32_t kNight = 0x6e676874; // 'nght'
    constexpr int32_t kNightAsleep = 1 << 30;
    // The alarm (core::Alarm), one word.
    constexpr uint32_t kAlarm = 0x616c726d; // 'alrm'
    // What firmware before the UTC offsets stored: an index, offset from Moscow
    // + 1 (МСК-1..МСК+9). Read once, to carry the owner's zone over.
    constexpr uint32_t kTimeZoneLegacy = 0x747a6f6e; // 'tzon'
    // The marked effects' ids, one key each: this one and the 15 after it.
    constexpr uint32_t kFavourites = 0x66617630; // 'fav0'
    constexpr uint32_t kCarousel = 0x6361726d; // 'carm', minutes between effects, 0 is off
    constexpr uint32_t kShuffle = 0x73686666; // 'shff'
    // Which set of effect defaults the saved values were last brought up to
    // (app/Defaults.cpp).
    constexpr uint32_t kDefaults = 0x64656676; // 'defv'
    // Developer mode: unsigned effect modules are accepted (src/modules).
    constexpr uint32_t kDeveloper = 0x6465766d; // 'devm'
}
