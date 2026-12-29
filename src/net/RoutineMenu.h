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
#include "RoutineText.h"
#include "app/Lamp.h"
#include "core/Env.h"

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

        // In place of the settings, not above them: the page is short of room.
        // It is rebuilt when the dawn begins and when it is gone.
        if (lamp.dawn())
        {
            if (b.Button(kIdAlarmStop, F("Остановить рассвет"))) lamp.stopDawn();
            return;
        }
        if (!core::env().clock.valid) b.Label(F("Время неизвестно: нет интернета"));

        core::QuietHours q = lamp.quietHours();
        uint8_t choice = 0;
        while (quietPercent(choice) < q.percent && choice < 5) ++choice;
        bool changed = false;
        if (b.Select(kIdQuiet, F("Тихие часы, не ярче"), F("Выкл;3 %;5 %;10 %;20 %;30 %"), &choice))
        {
            q.percent = quietPercent(choice);
            changed = true;
        }
        changed |= timeWidget(b, kIdQuietFrom, F("Тихо с"), q.from);
        changed |= timeWidget(b, kIdQuietTo, F("Тихо до"), q.to);
        if (changed) lamp.setQuietHours(q);

        core::Alarm a = lamp.alarm();
        choice = a.days;
        changed = false;
        if (b.Select(kIdAlarm, F("Будильник"), fs(alarmDays()), &choice))
        {
            a.days = core::Alarm::Days(choice & 3);
            changed = true;
        }
        changed |= timeWidget(b, kIdAlarmAt, F("Разбудить в"), a.at);
        choice = a.dawn <= 10 ? 0 : a.dawn <= 20 ? 1 : 2;
        if (b.Select(kIdAlarmDawn, F("Рассвет длится"), F("10 мин;20 мин;30 мин"), &choice))
        {
            a.dawn = uint8_t((choice + 1) * 10);
            changed = true;
        }
        changed |= b.Slider(kIdAlarmLight, F("Яркость утром"), 1, 100, 1, "%", &a.percent);
        if (changed) lamp.setAlarm(a);
    }
}
