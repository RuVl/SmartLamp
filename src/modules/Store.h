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
// Everything here runs in loop(), except what says it is for the web server's
// callbacks: those only leave a request for tick().

#include <stddef.h>
#include <stdint.h>

#include "Format.h"
#include "core/Registry.h"

namespace modules
{
    // Finds the installed modules and adds them to core::Registry. Before
    // app::lamp().begin(), which looks up the saved effect there.
    void begin();

    // Writes the received chunk, finishes an install, restarts afterwards.
    void tick(uint32_t nowMs);

    // Which effect is about to be built: the one to blame if the lamp crashes.
    void effectStarting(uint32_t effectId);

    // Right before a restart that is meant: no crash so far counts after it.
    void restarting();

    // --- requests, from the web server's callbacks ---

    // One piece of a module file: a chunk with its map, or the signature that
    // ends the file. Copied to RAM, written by tick(). `at` is its offset in the
    // file; 0 starts a new install. `more`: do not restart after this module.
    // False if the lamp is still busy with the previous piece, or this is not
    // the next one.
    bool feed(uint32_t at, bool more, const uint8_t* data, size_t len, size_t index, size_t total);

    // Each is carried out by tick() and ends in a restart (a removal with
    // `more` does not). False if the lamp is busy with something else.
    bool requestRemove(uint32_t effectId, bool more);
    bool requestEnable(uint32_t effectId);
    bool requestRestart();

    // Developer mode: unsigned modules are accepted, nothing else changes.
    void setDeveloper(bool on);

    // --- what there is; safe from the web server's callbacks ---

    bool developer();

    struct Usage
    {
        uint32_t firmware, modules, free; // bytes of the first megabyte
    };
    Usage usage();

    // The functions this firmware offers to modules (Header::exports).
    uint32_t exportCount();

    // The file offset the lamp waits for next.
    uint32_t nextOffset();
    // The lamp is about to restart.
    bool done();
    // Something was installed, removed or switched on that only a restart brings in.
    bool pending();
    // Why the last request failed; nullptr if it did not. In flash.
    const char* error();

    // The lamp crashed twice and nobody could be blamed: this one time no
    // module is loaded, and the lamp is to start with a plain effect.
    bool skipped();

    enum class State : uint8_t
    {
        Ok,
        Off,     // switched off by the crash guard
        Abi,     // made for another firmware
        Broken,  // its flash is damaged
        Builtin, // this firmware has the effect itself, the module is not used
    };

    struct Installed
    {
        uint32_t id;
        uint32_t fileSize;
        uint32_t flash; // whole sectors
        uint32_t version;
        State state;
        core::Flash name; // "?" when the module cannot be read
    };

    // The installed modules, one by one: pass 0 first, then what came back.
    // Returns the module's address, 0 after the last.
    uint32_t nextInstalled(uint32_t address);
    Installed describe(uint32_t address);

    // Is this effect part of the firmware rather than a module?
    bool builtIn(const core::EffectInfo& effect);
}
