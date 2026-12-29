#pragma once
// The first start: a lamp out of the box shows its password on the matrix, and
// a phone that joins gets a page to pick the home WiFi. The same
// page comes back when the owner asks for help - five taps on the pad, or five
// quick power-ons - and that is the way out for a forgotten password: whoever
// can touch the lamp or its plug may see it.
//
// Nothing is erased by asking. What changes is only what is then done on the
// page.
//
// A lamp that was in use before this existed has none of it: no pictures, no
// page, its old password - until somebody asks (net/FirstRun.h).

#include <Arduino.h>

#include "Station.h"

namespace net::setup
{
    // --- for Wifi.cpp ---
    // Makes the password of a new lamp, once. Needs the radio on.
    void choosePassword();
    String accessPointPassword();
    // New, and never been on a network yet.
    bool pending();
    void onConnected();
    void onFailed(JoinFailure why); // of a network typed in on the page
    // The access point stays open although the lamp is on the home network.
    bool needsAccessPoint(uint32_t nowMs);

    // The page's list of the networks around is being made.
    bool scanning();
    // When the page last asked for its state, 0 if never. An open one asks
    // every other second.
    uint32_t usedMs();

    void begin();
    void tick(uint32_t nowMs);

    // The password on the matrix and the access point open, for
    // ten minutes.
    void help();

    // --- for the page (SetupRoutes.h), from the web server's callbacks ---
    // Served to phones on the lamp's own network, which know its password.
    bool pageOpen();
    // The bare address leads to the page and not to the panel.
    bool pageFirst();
    String stateJson();
    // These only leave a note for tick().
    bool askJoin(const String& ssid, const String& pass);
    enum class Ask : uint8_t { None = 0, Scan = 1, Skip = 2, PanelPassword = 4 };
    void ask(Ask what);
}
