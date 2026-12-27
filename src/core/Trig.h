#pragma once
// Integer sine and cosine, one copy per firmware.
//
// FastLED's sin8/cos8/sin16/cos16 are inline functions whose lookup tables are
// `static const` arrays in its headers. The ESP8266 linker places .rodata in
// DRAM, so every .cpp that calls them carries its own copy of the tables
// (8 B for sin8, 24 B for sin16): with dozens of effects that is most of a
// kilobyte of heap. These are defined out of line in Trig.cpp, so there is
// one copy. Same results as FastLED's; effects call these instead.
//
// The names differ from FastLED's on purpose: `sin16` is a macro there
// (`#define sin16 sin16_C`), and it would rewrite `core::sin16` too.

#include <stdint.h>

namespace core
{
    // 65536 = one full cycle; -32645..32645.
    int16_t isin16(uint16_t theta);
    int16_t icos16(uint16_t theta);

    // 256 = one full cycle; 0..255 around 128.
    uint8_t isin8(uint8_t theta);
    uint8_t icos8(uint8_t theta);
}
