#pragma once
// When the settings changed in memory go to flash (hal/StorageArduino.cpp).
//
// A write stops the picture for ~190 ms and wears the flash, a write not made
// is lost with the plug pulled. A slider moves dozens of times before it is
// let go, so by default a change waits for ten quiet seconds. Switching the
// lamp or choosing an effect is a finished act, and with a lamp plugged into a
// switched socket the power goes right after it: those go out in two seconds,
// or at once while the matrix is dark and there is no picture to stop.

#include <stdint.h>

namespace core
{
    class SaveTimer
    {
    public:
        static constexpr uint32_t kQuietMs = 10000;
        // A value that never settles (a slider held in motion) is still
        // written once a minute, so a power cut loses at most that.
        static constexpr uint32_t kLongestMs = 60000;
        static constexpr uint32_t kUrgentMs = 2000;
        // Early writes in stock, and how often one is added: enough for an
        // evening of trying effects, while an automation that changes them
        // every second falls back to the slow rule instead of wearing the
        // flash out in months.
        static constexpr uint8_t kEarlyWrites = 30;
        static constexpr uint32_t kRefillMs = 60000;

        [[nodiscard]] bool pending() const { return pending_; }

        void changed(uint32_t nowMs)
        {
            if (!pending_)
            {
                pending_ = true;
                firstMs_ = nowMs;
            }
            lastMs_ = nowMs;
        }

        // The change just made is not to be lost. Without one it means nothing.
        void urgent(uint32_t nowMs)
        {
            urgent_ = true;
            urgentMs_ = nowMs;
        }

        // True when the changes are to be written now; they count as written.
        bool take(uint32_t nowMs, bool dark)
        {
            if (nowMs - refillMs_ >= kRefillMs)
            {
                refillMs_ = nowMs;
                if (early_ < kEarlyWrites) ++early_;
            }
            if (!pending_)
            {
                urgent_ = false;
                return false;
            }
            if (nowMs - lastMs_ < kQuietMs && nowMs - firstMs_ < kLongestMs)
            {
                if (!urgent_ || early_ == 0 || (!dark && nowMs - urgentMs_ < kUrgentMs)) return false;
                --early_;
            }
            clear();
            return true;
        }

        // Written by someone else's hand (Storage::flush).
        void clear()
        {
            pending_ = false;
            urgent_ = false;
        }

    private:
        uint32_t firstMs_ = 0;
        uint32_t lastMs_ = 0;
        uint32_t urgentMs_ = 0;
        uint32_t refillMs_ = 0;
        uint8_t early_ = kEarlyWrites;
        bool pending_ = false;
        bool urgent_ = false;
    };
}
