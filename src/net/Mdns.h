#pragma once
// The lamp by name on the home network: http://<name>.local, and
// http://smartlamp.local for the paper in the box (MdnsAnswer.h).

#include <Arduino.h>
#include <IPAddress.h>

namespace net::mdns
{
    // Each time the station comes up: the address may be another one.
    void start(const String& name, IPAddress address);

    // Before the station interface goes away.
    void stop();
}
