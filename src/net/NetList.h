#pragma once
// The networks the lamp hears, for the setup page: strongest first, a name
// once however many access points carry it. Fixed size; it lives on the heap
// while the page may need it (Setup.cpp).

#include <stdint.h>
#include <string.h>

namespace net
{
    // A string as JSON, quotes included. SSIDs are whatever the neighbours
    // typed: 32 arbitrary bytes.
    template <typename Put>
    void jsonString(Put&& put, const char* s)
    {
        put('"');
        for (; *s != 0; ++s)
        {
            const auto c = uint8_t(*s);
            if (c < 0x20)
            {
                constexpr char hex[] = "0123456789abcdef";
                put('\\'), put('u'), put('0'), put('0'), put(hex[c >> 4]), put(hex[c & 15]);
                continue;
            }
            if (c == '"' || c == '\\') put('\\');
            put(char(c));
        }
        put('"');
    }

    class NetList
    {
    public:
        static constexpr uint8_t kMax = 12;

        void clear() { count_ = 0; }

        void add(const char* ssid, uint8_t length, int8_t rssi, bool locked)
        {
            if (length == 0 || length > 32 || ssid[0] == 0) return; // a hidden one
            Item item;
            memcpy(item.ssid, ssid, length);
            item.ssid[length] = 0;
            item.rssi = rssi;
            item.locked = locked;

            uint8_t at = 0;
            while (at < count_ && strcmp(items_[at].ssid, item.ssid) != 0) ++at;
            if (at < count_)
            {
                if (items_[at].rssi >= rssi) return;
            }
            else if (count_ < kMax) ++count_;
            else if (items_[--at].rssi >= rssi) return;

            // `at` is free now; the stronger ones stay in front of it.
            while (at > 0 && items_[at - 1].rssi < rssi)
            {
                items_[at] = items_[at - 1];
                --at;
            }
            items_[at] = item;
        }

        [[nodiscard]] uint8_t count() const { return count_; }
        [[nodiscard]] const char* ssid(uint8_t i) const { return items_[i].ssid; }
        [[nodiscard]] int8_t rssi(uint8_t i) const { return items_[i].rssi; }

        // [["name",bars 1..4,locked 0|1],...]
        template <typename Put>
        void json(Put&& put) const
        {
            put('[');
            for (uint8_t i = 0; i < count_; ++i)
            {
                if (i != 0) put(',');
                put('[');
                jsonString(put, items_[i].ssid);
                put(',');
                const int8_t r = items_[i].rssi;
                put(char('1' + (r > -80) + (r > -70) + (r > -60)));
                put(',');
                put(items_[i].locked ? '1' : '0');
                put(']');
            }
            put(']');
        }

    private:
        struct Item
        {
            char ssid[33];
            int8_t rssi;
            bool locked;
        };
        Item items_[kMax];
        uint8_t count_ = 0;
    };
}
