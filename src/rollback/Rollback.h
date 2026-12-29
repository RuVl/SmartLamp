#pragma once
// The return to the previous firmware, for the rest of the lamp. How it works:
// docs/rollback.md. Without LAMP_ROLLBACK all of it is empty, so callers need
// no #ifdef.
//
// Rules for whoever restarts the lamp:
//  - every intended ESP.restart() comes right after beforeRestart(), as in
//    net::restart(), which is what to call;
//  - after Update.end(), that call is what saves the running firmware. If it
//    returns false the lamp would take the new one with no way back:
//    dropStaged() cancels the update, restarting anyway accepts the risk.

#include <stdint.h>

namespace rollback
{
    enum class State : uint8_t
    {
        Settled,  // nothing on trial
        Trial,    // a new firmware that has not proved itself yet
        Returned, // the last update failed and this firmware was brought back
    };

#ifdef LAMP_ROLLBACK
    // Reads the record, once, from setup().
    void begin();

    // Ends the trial: five minutes of work, and WiFi if the lamp has one to
    // connect to. `online` is true if it is connected or has none configured.
    void tick(uint32_t nowMs, bool online);

    State state();

    // Call from loop(), not from a callback. With a firmware staged by Update
    // this takes 2-20 s, calling `during` (may be nullptr) some hundred times;
    // otherwise it is instant. False: a staged firmware, but no copy to return to.
    bool beforeRestart(void (*during)() = nullptr);

    // Takes back the command that makes the bootloader install what is staged.
    void dropStaged();
#else
    inline void begin() {}
    inline void tick(uint32_t, bool) {}
    inline State state() { return State::Settled; }
    inline bool beforeRestart(void (*)() = nullptr) { return true; }
    inline void dropStaged() {}
#endif
}
