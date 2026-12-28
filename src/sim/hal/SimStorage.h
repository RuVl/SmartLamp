#pragma once
// Where the simulator keeps its settings.

#include <string>

namespace hal
{
    // Keep the settings in this file from now on, starting with what it holds.
    // Call before app::Lamp::begin(). Without it they live as long as the process.
    void simStorageFile(const std::string& path);
}
