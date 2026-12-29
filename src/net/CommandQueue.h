#pragma once
// Inbound MQTT commands on their way from the client's callback to loop().
//
// The callback must not allocate, so the room is fixed; but commands are short
// ("brightness" "57") while the longest one is not, and a slot of the full
// size for each took 768 bytes of RAM. Here they lie one after another.
//
// Single producer (the callback), single consumer (tick()): each index is
// written by one side only, plain load and store, no lock.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <atomic>

namespace net
{
    struct Command
    {
        char topic[32]; // the topic's suffix
        char value[64];
    };

    class CommandQueue
    {
    public:
        // False if there is no room now. The caller checks the lengths
        // against Command first; a value ends at its first zero byte.
        bool push(const char* topic, const char* value, size_t valueLen)
        {
            const size_t topicLen = strlen(topic);
            valueLen = strnlen(value, valueLen);
            const uint16_t head = head_.load(std::memory_order_relaxed);
            const uint16_t tail = tail_.load(std::memory_order_acquire);
            // One byte stays free: head == tail means empty.
            if (topicLen + valueLen + 2 > size_t((tail + kBytes - head - 1) % kBytes)) return false;
            head_.store(put(put(head, topic, topicLen), value, valueLen), std::memory_order_release);
            return true;
        }

        bool pop(Command& c)
        {
            const uint16_t tail = tail_.load(std::memory_order_relaxed);
            if (tail == head_.load(std::memory_order_acquire)) return false;
            tail_.store(take(take(tail, c.topic), c.value), std::memory_order_release);
            return true;
        }

    private:
        // Three of the longest, or some twenty ordinary ones: Home Assistant
        // sends on + brightness + effect in one burst, and retained commands
        // arrive in one segment on subscribe.
        static constexpr uint16_t kBytes = 320;

        uint16_t put(uint16_t at, const char* s, size_t n)
        {
            for (size_t i = 0; i <= n; ++i)
            {
                bytes_[at] = i < n ? s[i] : '\0';
                at = uint16_t((at + 1) % kBytes);
            }
            return at;
        }

        uint16_t take(uint16_t at, char* out) const
        {
            do
            {
                *out = bytes_[at];
                at = uint16_t((at + 1) % kBytes);
            }
            while (*out++ != '\0');
            return at;
        }

        char bytes_[kBytes] = {};
        std::atomic<uint16_t> head_{0};
        std::atomic<uint16_t> tail_{0};
    };
}
