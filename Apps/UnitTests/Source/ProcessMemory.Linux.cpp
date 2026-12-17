#include "ProcessMemory.h"

#include <algorithm>
#include <fstream>
#include <initializer_list>
#include <limits>

namespace
{
    std::optional<uint64_t> ReadProcKilobytes(
        const char* path,
        std::initializer_list<const char*> fields)
    {
        std::ifstream stream{path};
        uint64_t totalBytes{};
        size_t fieldsFound{};
        std::string key{};
        while (stream >> key)
        {
            const auto field = std::find_if(fields.begin(), fields.end(), [&](const char* candidate) {
                return key == candidate;
            });
            if (field == fields.end())
            {
                stream.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
                continue;
            }
            uint64_t kilobytes{};
            std::string unit{};
            if (!(stream >> kilobytes >> unit) || unit != "kB")
            {
                return std::nullopt;
            }
            totalBytes += kilobytes * 1024;
            ++fieldsFound;
        }
        return fieldsFound == fields.size() ? std::optional<uint64_t>{totalBytes} : std::nullopt;
    }
}

namespace Babylon::Tests
{
    ProcessMemoryStats ReadProcessMemoryStats()
    {
        return {
            "/proc/self/status + /proc/self/smaps_rollup",
            ReadProcKilobytes("/proc/self/status", {"VmRSS:"}),
            ReadProcKilobytes("/proc/self/smaps_rollup", {"Private_Clean:", "Private_Dirty:"}),
            std::nullopt,
        };
    }
}
