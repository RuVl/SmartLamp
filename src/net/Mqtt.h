#pragma once

#include <Arduino.h>

namespace net::mqtt
{
    void begin();

    void tick(uint32_t nowMs);

    void reconnect();

    // Hangs up, and everybody sees the lamp offline. The next tick() dials
    // again. Before a restart use net::restart().
    void leave();

    // Replaces a port that cannot be dialled (an emptied field is saved as 0)
    // with the default, so the panel shows the one in use. RAM only: safe from
    // the panel's callback.
    void repairPort();

    bool connected();

    bool configured();

    // One line for the panel: host when connected, otherwise the last reason.
    String status();

    // Schedules the retained JSON state; tick() sends it as soon as the TCP
    // send buffer takes it. Called whenever the lamp changed.
    void publishState();
}
