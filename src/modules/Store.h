#pragma once
// The lamp's module store: what is installed in flash, and putting more there.
//
// Modules live between the end of the firmware and kTableOffset, in the first
// megabyte of flash - the only one the CPU can run code from. The firmware
// grows from the bottom, modules are laid from the top down, so neither needs
// a fixed share. An OTA image is staged in the second and third megabyte and
// then copied over the old firmware: it touches no module unless the new
// firmware is that much larger.
//
// Everything here runs in loop() except feed() and the read-only getters.

#include <stddef.h>
#include <stdint.h>

#include "Format.h"

namespace modules
{
    // Finds the installed modules and adds them to core::Registry. Before
    // app::lamp().begin(), which looks up the saved effect there.
    void begin();

    // Writes the received chunk, finishes an install, restarts afterwards.
    void tick(uint32_t nowMs);

    // One chunk of a module file, from the web server's callback (sys
    // context): copied to RAM, written by tick(). `at` is its offset in the
    // file; 0 starts a new install. False if the lamp is still busy with the
    // previous chunk, or this is not the next one.
    bool feed(uint32_t at, const uint8_t* data, size_t len, size_t index, size_t total);

    // Asks tick() to remove the module of this effect.
    void requestRemove(uint32_t effectId);

    struct Usage
    {
        uint32_t firmware, modules, free; // bytes of the first megabyte
    };
    Usage usage();

    // The file offset the lamp waits for next.
    uint32_t nextOffset();
    // An install or a removal is complete and the lamp is about to restart.
    bool done();
    // Why the last request failed; nullptr if it did not. In flash.
    const char* error();

    // The installed modules, one by one: pass 0 first, then what came back.
    // Returns the address of the header, 0 after the last.
    uint32_t nextInstalled(uint32_t address);
}
