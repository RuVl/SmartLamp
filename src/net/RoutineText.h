#pragma once
// The days of the alarm in words: the panel's list, and what MQTT and Home
// Assistant say.

#include "Config.h"
#include "core/Routine.h"

namespace net
{
    // In the order of core::Alarm::Days.
    inline core::Flash alarmDays() { return FSTR("Выкл;По будням;Каждый день;По выходным"); }

    // One of them, "" past the last.
    inline String alarmDaysText(uint8_t days)
    {
        String s;
        const core::Flash list = alarmDays();
        for (size_t i = 0; list.at(i) != 0; ++i)
        {
            const char c = char(list.at(i));
            if (c == ';')
            {
                if (days-- == 0) break;
            }
            else if (days == 0) s += c;
        }
        return s;
    }
}
