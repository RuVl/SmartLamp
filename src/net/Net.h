#pragma once
// The network layer as one unit: WiFi, web panel, MQTT, OTA.
//
// Ticked from loop() after the lamp, before the frame is rendered.
// It drives app::Lamp through its setters and never touches pixels, except
// for the calibration frames of RawFrame.h, which go through Lamp too.

#include <stdint.h>

namespace net
{
    void begin();

    void tick(uint32_t nowMs);

    // For every restart that is meant: the MQTT broker hears that the lamp is
    // leaving. From loop() only.
    [[noreturn]] void restart();
}
