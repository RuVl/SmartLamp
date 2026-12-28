#pragma once
// Included ahead of an effect that is compiled as a module (tools/module.py).
//
// FastLED's random functions are inline and work on a global of the firmware,
// whose address moves with every build. A module has no RAM of its own and
// must not know that address, so here the same functions go through a firmware
// call. The include guard is FastLED's (lib8tion/random8.h).

#define __INC_LIB8TION_RANDOM_H

#include <stdint.h>

// Used by FastLED's own fl::fl_random, which has its seed inside.
#define FASTLED_RAND16_2053 ((uint16_t)(2053))
#define FASTLED_RAND16_13849 ((uint16_t)(13849))
#define APPLY_FASTLED_RAND16_2053(x) (x * FASTLED_RAND16_2053)

extern "C" uint16_t module_random16();

__attribute__((unused)) static uint16_t random16_get_seed() { return module_random16(); }

__attribute__((unused)) static uint16_t random16() { return module_random16(); }

__attribute__((unused)) static uint8_t random8()
{
    const uint16_t r = module_random16();
    return uint8_t(uint8_t(r) + uint8_t(r >> 8));
}

__attribute__((unused)) static uint8_t random8(uint8_t lim) { return uint8_t((random8() * lim) >> 8); }

__attribute__((unused)) static uint8_t random8(uint8_t min, uint8_t lim)
{
    return uint8_t(random8(uint8_t(lim - min)) + min);
}

__attribute__((unused)) static uint16_t random16(uint16_t lim)
{
    return uint16_t((uint32_t(lim) * random16()) >> 16);
}

__attribute__((unused)) static uint16_t random16(uint16_t min, uint16_t lim)
{
    return uint16_t(random16(uint16_t(lim - min)) + min);
}
