#include "ProcessMemory.h"

#include <fstream>
#include <limits>

namespace
{
    std::optional<uint64_t> ReadProcKilobytes(const char* path, const char* field)
    {
        std::ifstream stream{path};
        std::string key{};
        while (stream >> key)
        {
            if (key == field)
            {
                uint64_t kilobytes{};
                std::string unit{};
                if (stream >> kilobytes >> unit && unit == "kB")
                {
                    return kilobytes * 1024;
                }
                return std::nullopt;
            }
            stream.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
        }
        return std::nullopt;
    }
}

namespace Babylon::Tests
{
    ProcessMemoryStats ReadProcessMemoryStats()
    {
        const auto privateClean = ReadProcKilobytes("/proc/self/smaps_rollup", "Private_Clean:");
        const auto privateDirty = ReadProcKilobytes("/proc/self/smaps_rollup", "Private_Dirty:");
        std::optional<uint64_t> privateBytes{};
        if (privateClean || privateDirty)
        {
            privateBytes = privateClean.value_or(0) + privateDirty.value_or(0);
        }
        return {
            "/proc/self/status + /proc/self/smaps_rollup",
            ReadProcKilobytes("/proc/self/status", "VmRSS:"),
            privateBytes,
            std::nullopt,
        };
    }
}
