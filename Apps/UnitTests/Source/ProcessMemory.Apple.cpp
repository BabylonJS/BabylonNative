#include "ProcessMemory.h"

#include <mach/mach.h>

namespace Babylon::Tests
{
    ProcessMemoryStats ReadProcessMemoryStats()
    {
        task_vm_info_data_t info{};
        mach_msg_type_number_t count{TASK_VM_INFO_COUNT};
        if (task_info(
                mach_task_self(),
                TASK_VM_INFO,
                reinterpret_cast<task_info_t>(&info),
                &count) == KERN_SUCCESS)
        {
            return {
                "task_info(TASK_VM_INFO)",
                static_cast<uint64_t>(info.resident_size),
                std::nullopt,
                static_cast<uint64_t>(info.phys_footprint),
            };
        }
        return {"task_info(TASK_VM_INFO) unavailable"};
    }
}
