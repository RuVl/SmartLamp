// Wall clock on the board: lwIP's SNTP client sets the system time (the core
// routes it into settimeofday), and the local time is an offset from it.
//
// Not configTime(tz, ...): that goes through setTZ() and newlib's tzset and
// localtime_r, whose tables and zone names live in DRAM - a few hundred bytes
// of heap for daylight-saving rules no Russian zone has had since 2014.
// core::civilTime() does the breakdown instead.

#include "hal/Clock.h"

#include <Arduino.h>
#include <coredecls.h>
#include <sntp.h>
#include <sys/time.h>

namespace hal
{
    namespace
    {
        // Before the first SNTP answer the system time counts up from 1970
        // after boot; anything earlier than this was never synced.
        constexpr time_t kSyncedAfter = 1'700'000'000; // November 2023

        // The SNTP client keeps the pointer, and reads it with byte loads:
        // a RAM literal, not PSTR. The pool's DNS name rotates servers itself.
        const char kServer[] = "pool.ntp.org";
        // Asked when the pool does not answer: a home router's DNS or a
        // provider sometimes loses exactly that name.
        const char kSpareServer[] = "time.google.com";

        class NtpClock final : public WallClock
        {
        public:
            void begin(int16_t utcMinutes) override
            {
                setUtcOffset(utcMinutes);
                sntp_stop();
                sntp_setservername(0, const_cast<char*>(kServer));
                sntp_setservername(1, const_cast<char*>(kSpareServer));
                settimeofday_cb([this](bool fromSntp) { if (fromSntp) synced_ = true; });
                sntp_init();
            }

            void resync() override
            {
                // The server name survives a stop; init sends the first
                // request at once instead of after the backed-off retry.
                sntp_stop();
                sntp_init();
            }

            void setUtcOffset(int16_t utcMinutes) override
            {
                if (!validUtcOffset(utcMinutes)) utcMinutes = kUtcDefaultMinutes;
                offsetSec_ = int32_t(utcMinutes) * 60;
                lastSec_ = 0; // the cached breakdown is in the old zone
            }

            void setSummerTime(bool eu) override
            {
                euSummer_ = eu;
                lastSec_ = 0;
            }

            void suggest(uint32_t unixSeconds) override
            {
                if (synced_ || time_t(unixSeconds) < kSyncedAfter) return;
                const timeval tv{time_t(unixSeconds), 0};
                settimeofday(&tv, nullptr);
            }

            void now(core::Clock& out) override
            {
                timeval tv{};
                gettimeofday(&tv, nullptr);
                if (tv.tv_sec < kSyncedAfter)
                {
                    out.valid = false;
                    return;
                }
                // The calendar once a second, not once a frame: only the
                // milliseconds move in between.
                if (tv.tv_sec != lastSec_)
                {
                    lastSec_ = tv.tv_sec;
                    const bool summer = euSummer_ && core::euSummerTime(tv.tv_sec);
                    cached_ = core::civilTime(tv.tv_sec, offsetSec_ + (summer ? 3600 : 0));
                }
                out = cached_;
                out.ms = uint16_t(tv.tv_usec / 1000);
            }

        private:
            int32_t offsetSec_ = 0;
            time_t lastSec_ = 0;
            bool euSummer_ = false;
            bool synced_ = false; // by a server, at least once since boot
            core::Clock cached_;
        };
    }

    WallClock& wallClock()
    {
        static NtpClock instance;
        return instance;
    }

    uint32_t micros() { return ::micros(); }
}
