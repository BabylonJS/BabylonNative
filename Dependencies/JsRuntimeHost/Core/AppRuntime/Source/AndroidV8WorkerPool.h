#pragma once

#include <cerrno>
#include <future>
#include <sys/resource.h>
#include <utility>

namespace Babylon::Internal
{
    template<typename Create>
    auto CreateAndroidV8WorkerPool(Create create)
    {
        errno = 0;
        const int nice = getpriority(PRIO_PROCESS, 0);
        if (nice >= 0 || (nice == -1 && errno != 0))
        {
            return create();
        }

        // V8 starts its worker threads in NewDefaultPlatform. Let them inherit
        // normal priority, without lowering (and later trying to boost) the JS thread.
        return std::async(std::launch::async, [create = std::move(create)]() mutable {
            setpriority(PRIO_PROCESS, 0, 0);
            return create();
        }).get();
    }
}
