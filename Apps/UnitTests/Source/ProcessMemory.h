#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace Babylon::Tests
{
    struct ProcessMemoryStats
    {
        std::string Provider{};
        std::optional<uint64_t> ResidentBytes{};
        std::optional<uint64_t> PrivateBytes{};
        std::optional<uint64_t> PhysicalFootprintBytes{};
    };

    ProcessMemoryStats ReadProcessMemoryStats();
}
