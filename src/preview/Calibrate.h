#pragma once

namespace preview
{
    // Prints one JSON line per micro-benchmark: host ns per operation and the
    // estimated LX106 cycles for the same operation. See Calibrate.cpp.
    int calibrate();
}
