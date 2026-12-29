#pragma once
// Answers "what is the address of <name>.local?" and nothing else: enough to
// open the lamp by name, in a few hundred bytes of code and no memory. The
// core's own responder joins the multicast group on the access point too and
// crashed the lamp when that went away (net/Ota.cpp).
//
// Bytes in, bytes out; the socket is Mdns.cpp.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "core/Flash.h"

namespace net::mdns
{
    constexpr uint16_t kPort = 5353;
    constexpr size_t kMaxReply = 12 + 40 + 6 + 14;

    inline uint8_t lower(uint8_t c) { return c >= 'A' && c <= 'Z' ? uint8_t(c + 32) : c; }

    // True if the name at packet[at] is "<host>.local".
    inline bool isHost(const uint8_t* packet, size_t len, size_t at, const char* host)
    {
        const size_t n = strlen(host);
        if (n == 0 || n > 32 || at + n + 8 > len || packet[at] != n) return false;
        for (size_t i = 0; i < n; ++i)
            if (lower(packet[at + 1 + i]) != lower(uint8_t(host[i]))) return false;
        static const char tail[] CORE_PROGMEM = "\5local"; // its end is the name's
        for (size_t i = 0; i < sizeof(tail); ++i)
            if (lower(packet[at + 1 + n + i]) != CORE_READ_BYTE(&tail[i])) return false;
        return true;
    }

    // Past the name at `at`; 0 if it runs off the packet.
    inline size_t skipName(const uint8_t* packet, size_t len, size_t at)
    {
        while (at < len)
        {
            const uint8_t c = packet[at];
            if (c == 0) return at + 1;
            if (c >= 0xC0) return at + 2 <= len ? at + 2 : 0;
            if (c > 63) return 0;
            at += size_t(c) + 1;
        }
        return 0;
    }

    // Writes the reply into out[kMaxReply] and returns its length; 0 when the
    // packet does not ask for one of the lamp's names. `legacy`: the question
    // came from an ordinary DNS client (not from port 5353), which wants its
    // id and its question back.
    inline size_t answer(const uint8_t* packet, size_t len, const char* const* hosts, uint8_t hostCount,
                         const uint8_t ip[4], bool legacy, uint8_t* out)
    {
        if (len < 12 || (packet[2] & 0xF8) != 0) return 0; // too short, a reply, or not a query
        const uint16_t questions = uint16_t(packet[4] << 8 | packet[5]);
        size_t at = 12;
        for (uint16_t q = 0; q < questions; ++q)
        {
            const size_t end = skipName(packet, len, at);
            if (end == 0 || end + 4 > len) return 0;
            const uint16_t type = uint16_t(packet[end] << 8 | packet[end + 1]);
            const uint16_t cls = uint16_t((packet[end + 2] & 0x7F) << 8 | packet[end + 3]);
            bool ours = false;
            for (uint8_t h = 0; h < hostCount && !ours; ++h) ours = isHost(packet, len, at, hosts[h]);
            if (!ours || cls != 1 || (type != 1 && type != 255))
            {
                at = end + 4;
                continue;
            }
            const size_t name = end - at;
            memset(out, 0, 12);
            if (legacy) out[0] = packet[0], out[1] = packet[1], out[5] = 1;
            out[2] = 0x84; // a reply, authoritative
            out[7] = 1;
            size_t n = 12;
            memcpy(out + n, packet + at, name);
            n += name;
            if (legacy)
            {
                static constexpr uint8_t question[] = {0, 1, 0, 1, 0xC0, 12};
                memcpy(out + n, question, sizeof(question));
                n += sizeof(question);
            }
            // A, IN (the only holder of the name, so caches drop an older
            // address), for two minutes, four bytes.
            const uint8_t record[] = {0, 1, uint8_t(legacy ? 0 : 0x80), 1, 0, 0, 0, uint8_t(legacy ? 10 : 120),
                                      0, 4, ip[0], ip[1], ip[2], ip[3]};
            memcpy(out + n, record, sizeof(record));
            return n + sizeof(record);
        }
        return 0;
    }
}
