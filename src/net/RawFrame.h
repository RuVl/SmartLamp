#pragma once
// Frames pushed from the laptop over UDP, shown on the matrix as they are.
//
// Exists for tools/camcal.py: the simulator is fitted to photographs of the
// real lamp, and that needs the lamp to show exactly the bytes the simulator
// is fed. See app::Lamp::overrideFrame() for what the matrix does meanwhile.
//
// Packet: "SLRF", the panel password's hash as a little-endian u32 (the same
// value the panel and /ota take; anything when there is no password), then
// MATRIX_WIDTH * MATRIX_HEIGHT RGB triples, row by row from the bottom-left,
// then optionally one byte: a brightness in percent, to show the frame the way
// an effect's is shown at that brightness - for checking the output stage
// (core::toStrip) against the camera. The header alone hands the matrix back
// to the effect at once.

#include <stdint.h>

namespace net::rawframe
{
    constexpr uint16_t kPort = 4211;

    void begin();

    void tick(uint32_t nowMs);
}
