#include "Trig.h"

#include <FastLED.h>

namespace core
{
    int16_t isin16(uint16_t theta) { return sin16(theta); }
    int16_t icos16(uint16_t theta) { return cos16(theta); }
    uint8_t isin8(uint8_t theta) { return sin8(theta); }
    uint8_t icos8(uint8_t theta) { return cos8(theta); }
}
