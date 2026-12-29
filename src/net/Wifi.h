#pragma once

#include <Arduino.h>

namespace net::wifi
{
    void begin();

    void tick();

    // Connects to the saved network, dropping the current connection.
    void reconnect();

    // Tries a network the owner has just typed in. It is saved only once it
    // works: a wrong password leaves the lamp with the network it had.
    // From loop() only.
    void tryNetwork(const String& ssid, const String& pass);

    bool connected();

    // An attempt somebody is waiting for is under way.
    bool connecting();

    bool accessPointUp();

    void openAccessPoint();

    // Somebody's phone is on the lamp's own network.
    bool hasGuests();

    // False until the owner has given the lamp a network: then being without
    // one is no fault.
    bool configured();

    // The name of the lamp's own network, and "<name>.local" on the home one.
    const String& networkName();

    // One line for the panel: address and signal when connected, otherwise what
    // is going on and the last reason the router gave.
    String status();
}
