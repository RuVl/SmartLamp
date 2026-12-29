#pragma once
// How many times in a row the lamp was switched on and off within seconds
// (PowerLog.h), on the board. Kept in the flash sector the Arduino core sets
// aside for EEPROM, which nothing else here uses.

#include <stdint.h>

namespace hal
{
    // A power-on shorter than this is a flick of the switch: longer than anybody
    // keeps the lamp on while flicking, and shorter than it is on in earnest.
    // The rollback goes by the same time (rollback/Journal.h).
    constexpr uint32_t kStayedMs = 8000;

    // Once per start. 0 after a crash or a restart.
    uint8_t countPowerOns();

    // Ends the run: the lamp has stayed on, or the count was acted upon.
    void endPowerOns();

    // Notes that everything the owner has saved is to go; the next start does it.
    // False: the flash did not take the note, nothing will happen.
    bool requestWipe();

    // First thing in setup(), before anything reads the settings. If a wipe was
    // asked for, erases the filesystem and the SDK's WiFi settings - whole, so
    // that nothing can be read out of the chip either - and restarts. The
    // installed effects are elsewhere and stay.
    void wipeIfRequested();
}
