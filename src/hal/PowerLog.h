#pragma once
// Counts how many times in a row the lamp was switched on and off again within
// a few seconds: the way to ask for its password when there is no button.
//
// One flash sector, written a word at a time: a mark when the power comes on,
// another once the lamp has stayed on for a while. The answer is the number of
// power-on marks at the end of the log. Each word is written once, so pulling
// the plug at any moment costs at most the mark being written - unlike the
// settings file, which is rewritten whole.
//
// `Sector` is the flash (hal/PowerOnsArduino.cpp) or an array (the host test):
//     uint32_t read(uint16_t i); void write(uint16_t i, uint32_t v); void erase();

#include <stdint.h>

namespace hal
{
    template <typename Sector>
    class PowerLog
    {
    public:
        static constexpr uint16_t kWords = 1024;
        static constexpr uint32_t kFree = 0xFFFFFFFF;
        static constexpr uint32_t kHead = 0x50574C31; // "PWL1": the sector is ours
        static constexpr uint32_t kOn = 0x4F4E4F4E;
        static constexpr uint32_t kStayed = 0x53544159;

        // `next` carries a log over from started() to stayedOn() without keeping
        // the object.
        explicit PowerLog(Sector& sector, uint16_t next = 0) : sector_(sector), next_(next) {}

        [[nodiscard]] uint16_t next() const { return next_; }

        // The lamp has started: with the power coming on, or (`power` false)
        // from a crash or a restart, which is nobody's gesture and counts for
        // nothing. Returns how many times in a row the power came on.
        uint8_t started(bool power)
        {
            if (sector_.read(0) != kHead) start();
            uint16_t i = 1;
            uint8_t run = 0;
            for (; i < kWords; ++i)
            {
                const uint32_t w = sector_.read(i);
                if (w == kFree) break;
                // Anything else is a mark cut short by the plug: the power was
                // on, which is all a mark says.
                run = w == kStayed ? 0 : uint8_t(run < 255 ? run + 1 : 255);
            }
            if (!power)
            {
                if (run != 0 && i < kWords) next_ = i; // still to be marked as staying on
                return 0;
            }
            if (i + 1 >= kWords) // room for this mark and for "stayed"
            {
                start();
                for (i = 1; i <= run && i < 16; ++i) sector_.write(i, kOn);
            }
            sector_.write(i, kOn);
            next_ = uint16_t(i + 1);
            return uint8_t(run < 255 ? run + 1 : 255);
        }

        // It has been on long enough, or the count has been acted upon.
        void stayedOn()
        {
            if (next_ == 0) return; // noted already
            sector_.write(next_, kStayed);
            next_ = 0;
        }

    private:
        void start()
        {
            sector_.erase();
            sector_.write(0, kHead);
        }

        Sector& sector_;
        uint16_t next_;
    };
}
