#pragma once
// The touch pad of the simulated lamp: whoever drives the simulator taps it.

#include "hal/Button.h"

namespace hal
{
    // Reported by the next poll(). A second one before that replaces it.
    void simTouch(Gesture g);
}
