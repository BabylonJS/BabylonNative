#include "ProcessMemory.h"

#include <Windows.h>
#include <Psapi.h>

namespace Babylon::Tests
{
    ProcessMemoryStats ReadProcessMemoryStats()
    {
        PROCESS_MEMORY_COUNTERS_EX counters{};
        counters.cb = sizeof(counters);
        if (GetProcessMemoryInfo(
                GetCurrentProcess(),
                reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                sizeof(counters)))
        {
            return {
                "GetProcessMemoryInfo",
                static_cast<uint64_t>(counters.WorkingSetSize),
                static_cast<uint64_t>(counters.PrivateUsage),
                std::nullopt,
            };
        }
        return {"GetProcessMemoryInfo unavailable"};
    }
}
