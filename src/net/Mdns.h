#pragma once
// The lamp by name on the home network: http://<name>.local, and
// http://smartlamp.local for the paper in the box (MdnsAnswer.h).

#include <stdint.h>

namespace net::mdns
{
    // Called on every tick while the station is connected; does its work once,
    // and not before LAMP_MDNS_DELAY_MS after the start.
    void run(uint32_t nowMs);

    // On every new connection, so that run() joins the group again and tells
    // the router so; and always before the station's mode is switched off,
    // which deletes the interface the membership hangs on.
    void stop();
}
