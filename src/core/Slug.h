#pragma once
// The lamp's address made from the name its owner typed: what stands in MQTT
// topics, in the name of its WiFi network and in its host name.
//
// Those take a narrow alphabet. Home Assistant ignores a discovery topic with
// anything but [a-zA-Z0-9_-] in it, '#', '+' and '/' mean something in a topic,
// and a network name longer than 32 bytes does not come up at all - which is
// 17 Russian letters.

#include <stddef.h>

namespace core
{
    // A name that already fits is kept as it is up to this length, so the
    // topics of a lamp named "bedroom_lamp" never move.
    constexpr size_t kAddressMax = 32;

    // One that has to be rewritten is cut here: 24 is what a host name may
    // have (RFC 952).
    constexpr size_t kSlugMax = 24;

    // Writes the address for a UTF-8 name into dst[cap] and returns its length.
    // Russian letters are transliterated, everything else becomes a single
    // '-'. Empty when nothing of the name survives; the caller has a default.
    size_t slug(char* dst, size_t cap, const char* name);
}
