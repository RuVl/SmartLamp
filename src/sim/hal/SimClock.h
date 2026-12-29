#pragma once
// Sets the simulator's wall clock by hand, for the tests of what the lamp does
// at a given hour: the lamp reads *clock before every frame. nullptr gives the
// host's time back. Sim-only.

#include "core/Env.h"

namespace hal
{
    void simClock(const core::Clock* clock);
}
