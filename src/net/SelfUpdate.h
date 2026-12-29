#pragma once
// The lamp keeps its own firmware up to date from the store
// (docs/self-update.md). What is decided and in what order is in
// SelfUpdatePlan.h and SelfUpdateFlow.h; this is the flash, the network and the
// clock behind them.

#include <Arduino.h>

namespace net::update
{
    // In setup(), once the module store knows what is installed: puts in the
    // module files fetched together with this firmware. Restarts the lamp if
    // there were any.
    void installStagedModules();

    void begin();
    void tick(uint32_t nowMs);

    // The panel and MQTT are down to make room; only the effect goes on.
    bool light();
    // A check is going on. Its handshake holds loop(), though not the effect.
    bool working();

    // The owner changed something on the lamp, by whatever way: not now, then.
    void touched();

    // --- for the panel; safe from its callbacks ---

    // The button: look now and install what there is, whatever its day.
    void request();
    // This firmware was not made by the store: it updates only by the button.
    bool ownBuild();
    // One or two sentences about where things stand.
    String status();
}
