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
    // Time zone as an index into hal/Clock.h's list (МСК-1..МСК+9).
    constexpr uint32_t kTimeZone = 0x747a6f6e; // 'tzon'
    // The carousel's interval as an index into core::carouselPeriodMs() (0 = off).
    // Which effects take part is stored per effect, see Lamp::inCarousel().
    constexpr uint32_t kCarousel = 0x6372736c; // 'crsl'
}
