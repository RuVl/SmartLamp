#pragma once

#include <Arduino.h>

namespace net::mqtt
{
    void begin();

    void tick(uint32_t nowMs);

    void reconnect();

    // Hangs up; the next tick() dials again.
    void suspend();

    bool connected();

    bool configured();

    // One line for the panel: host when connected, otherwise the last reason.
    String status();

    // Schedules the retained JSON state; tick() sends it as soon as the TCP
    // send buffer takes it. Called whenever the lamp changed.
    void publishState();
}
