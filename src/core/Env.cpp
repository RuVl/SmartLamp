#include "Env.h"

namespace core
{
    namespace
    {
        Env g_env;
    }

    const Env& env() { return g_env; }

    Env& envWritable() { return g_env; }

    Clock civilTime(int64_t unixSeconds, int32_t offsetSeconds, uint16_t ms)
    {
        const int64_t t = unixSeconds + offsetSeconds;
        // Floor division: a negative time still has its seconds counted up.
        int64_t days = t / 86400;
        int64_t sod = t % 86400;
        if (sod < 0)
        {
            sod += 86400;
            --days;
        }

        Clock c;
        c.valid = true;
        c.hour = uint8_t(sod / 3600);
        c.minute = uint8_t(sod / 60 % 60);
        c.second = uint8_t(sod % 60);
        c.ms = ms;
        // 1970-01-01 was a Thursday, ISO day 4.
        c.weekday = uint8_t(((days + 3) % 7 + 7) % 7 + 1);

        // Days to year/month/day in the proleptic Gregorian calendar, after
        // Howard Hinnant's civil_from_days: 400-year eras starting on 1 March,
        // so the leap day is the last day of its year.
        const int64_t z = days + 719468;
        const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
        const int64_t doe = z - era * 146097;                                  // 0..146096
        const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365; // 0..399
        const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);           // 0..365
        const int64_t mp = (5 * doy + 2) / 153;                                // 0..11, March first
        c.day = uint8_t(doy - (153 * mp + 2) / 5 + 1);
        c.month = uint8_t(mp < 10 ? mp + 3 : mp - 9);
        c.year = uint16_t(yoe + era * 400 + (c.month <= 2 ? 1 : 0));
        return c;
    }

    bool euSummerTime(int64_t unixSeconds)
    {
        const Clock c = civilTime(unixSeconds, 0);
        if (c.month != 3 && c.month != 10) return c.month > 3 && c.month < 10;
        // Both months have 31 days. The last Sunday is as many days before the
        // 31st as that day's number in the week; none if it is a Sunday.
        const uint8_t weekday31 = uint8_t((c.weekday + 31 - c.day - 1) % 7 + 1);
        const uint8_t lastSunday = uint8_t(31 - weekday31 % 7);
        const bool past = c.day > lastSunday || (c.day == lastSunday && c.hour >= 1);
        return past == (c.month == 3);
    }

    size_t copyUtf8(char* dst, size_t cap, const char* src)
    {
        if (cap == 0) return 0;
        size_t n = 0;
        if (src != nullptr)
            while (src[n] != 0 && n + 1 < cap) ++n;
        // Cut back to the start of the last character if it did not fit whole:
        // continuation bytes are 10xxxxxx, a lead byte says how many follow.
        if (src != nullptr && src[n] != 0)
        {
            size_t start = n;
            while (start > 0 && (uint8_t(src[start]) & 0xC0) == 0x80) --start;
            // src[start] is the lead byte of the character that was cut.
            n = start;
        }
        for (size_t i = 0; i < n; ++i) dst[i] = src[i];
        dst[n] = 0;
        return n;
    }
}
