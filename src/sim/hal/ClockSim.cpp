// Wall clock in the simulator: the host's local time, valid from the start.
// The offset the panel would set is ignored - the host already has a zone.

#include <sys/time.h>
#include <time.h>

#include <chrono>

#include "hal/Clock.h"

#include "SimClock.h"

namespace hal
{
    namespace
    {
        const core::Clock* g_fixed = nullptr;

        class HostClock final : public WallClock
        {
        public:
            void begin(int16_t) override {}

            void setUtcOffset(int16_t) override {}

            void setSummerTime(bool) override {}

            void suggest(uint32_t) override {}

            void resync() override {}

            void now(core::Clock& out) override
            {
                if (g_fixed != nullptr)
                {
                    out = *g_fixed;
                    return;
                }
                timeval tv{};
                gettimeofday(&tv, nullptr);
                const time_t sec = tv.tv_sec;
                tm t{};
                localtime_r(&sec, &t);
                out.valid = true;
                out.hour = uint8_t(t.tm_hour);
                out.minute = uint8_t(t.tm_min);
                out.second = uint8_t(t.tm_sec);
                out.ms = uint16_t(tv.tv_usec / 1000);
                out.weekday = uint8_t(t.tm_wday == 0 ? 7 : t.tm_wday);
                out.day = uint8_t(t.tm_mday);
                out.month = uint8_t(t.tm_mon + 1);
                out.year = uint16_t(t.tm_year + 1900);
            }
        };
    }

    WallClock& wallClock()
    {
        static HostClock instance;
        return instance;
    }

    void simClock(const core::Clock* clock) { g_fixed = clock; }

    uint32_t micros()
    {
        using namespace std::chrono;
        return uint32_t(duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
    }
}
