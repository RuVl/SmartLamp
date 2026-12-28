#pragma once
// The panel's widgets for what the lamp does by itself (core/Routine.h).
//
// Their values are packed or live outside the database, so the widgets take
// them by pointer: the panel shows them as of the last page build. Settings
// builds every menu into one page and the page is heap (docs/memory.md), hence
// lists that hold their own "off" instead of a switch beside each.
//
// Included by WebUi.cpp alone, after SettingsWs.h.

#include "Config.h"
#include "app/Lamp.h"

namespace net
{
    // Position in the list below -> minutes.
    constexpr uint8_t sleepMinutes(uint8_t i) { return i == 0 ? 0 : i <= 4 ? uint8_t(i * 15) : 90; }

    inline void sleepSelect(sets::Builder& b)
    {
        app::Lamp& lamp = app::lamp();
        const uint8_t left = lamp.sleepLeft();
        uint8_t choice = 0;
        while (sleepMinutes(choice) < left && choice < 5) ++choice;
        String label = left == 0 ? F("Погаснуть через") : F("Погаснет через ");
        if (left != 0) (label += left) += F(" мин");
        if (b.Select(kIdSleep, label, F("Выкл;15 мин;30 мин;45 мин;1 час;1,5 часа"), &choice))
            lamp.sleep(sleepMinutes(choice));
    }

    // Position in the list below -> brightness, %.
    constexpr uint8_t quietPercent(uint8_t i) { return i == 0 ? 0 : i == 1 ? 3 : i == 2 ? 5 : uint8_t((i - 2) * 10); }

    // A time of day; the widget counts in seconds.
    inline bool timeWidget(sets::Builder& b, size_t id, const __FlashStringHelper* label, uint16_t& minutes)
    {
        uint32_t seconds = minutes * 60UL;
        if (!b.Time(id, label, &seconds) || seconds >= 86400UL) return false;
        minutes = uint16_t(seconds / 60);
        return true;
    }

    inline void routineMenu(sets::Builder& b)
    {
        app::Lamp& lamp = app::lamp();
        sets::Menu menu(b, F("Ночь и утро"));

        core::QuietHours q = lamp.quietHours();
        uint8_t choice = 0;
        while (quietPercent(choice) < q.percent && choice < 5) ++choice;
        bool changed = false;
        if (b.Select(kIdQuiet, F("Тихие часы"), F("Выкл;Не ярче 3 %;Не ярче 5 %;Не ярче 10 %;Не ярче 20 %;Не ярче 30 %"), &choice))
        {
            q.percent = quietPercent(choice);
            changed = true;
        }
        changed |= timeWidget(b, kIdQuietFrom, F("С"), q.from);
        changed |= timeWidget(b, kIdQuietTo, F("До"), q.to);
        if (changed) lamp.setQuietHours(q);
    }
}
