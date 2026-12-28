#pragma once
// What the simulator can do with its settings beyond hal::Storage.

#include <cstdint>
#include <string>

namespace hal
{
    // Keep the settings in this file from now on, starting with what it holds.
    // Call before app::Lamp::begin(). Without it they live as long as the process.
    void simStorageFile(const std::string& path);

    // Forgets a key, as if it had never been set.
    void simErase(uint32_t key);
}
