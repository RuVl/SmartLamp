#pragma once
// How many times in a row the lamp was switched on and off within seconds
// (PowerLog.h), on the board. Kept in the flash sector the Arduino core sets
// aside for EEPROM, which nothing else here uses.

#include <stdint.h>

namespace hal
{
    // Once per start. 0 after a crash or a restart.
    uint8_t countPowerOns();

    // Ends the run: the lamp has stayed on, or the count was acted upon.
    void endPowerOns();
}
