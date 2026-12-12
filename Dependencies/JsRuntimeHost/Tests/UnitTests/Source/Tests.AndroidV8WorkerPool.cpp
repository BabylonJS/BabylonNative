#include "AndroidV8WorkerPool.h"
#include <gtest/gtest.h>
#include <algorithm>
#include <thread>

TEST(AndroidV8WorkerPool, DoesNotChangeOwnerPriorityOrBoostChildren)
{
    const int ownerNice = getpriority(PRIO_PROCESS, 0);
    auto childNice = Babylon::Internal::CreateAndroidV8WorkerPool([] {
        return std::async(std::launch::async, [] { return getpriority(PRIO_PROCESS, 0); });
    });
    EXPECT_EQ(childNice.get(), std::max(ownerNice, 0));
    EXPECT_EQ(getpriority(PRIO_PROCESS, 0), ownerNice);
}

TEST(AndroidV8WorkerPool, DoesNotBoostBackgroundOwner)
{
    auto checked = std::async(std::launch::async, [] {
        const int nice = std::max(5, getpriority(PRIO_PROCESS, 0));
        ASSERT_EQ(setpriority(PRIO_PROCESS, 0, nice), 0);
        const auto owner = std::this_thread::get_id();
        EXPECT_EQ(Babylon::Internal::CreateAndroidV8WorkerPool([] { return std::this_thread::get_id(); }), owner);
        EXPECT_EQ(getpriority(PRIO_PROCESS, 0), nice);
    });
    checked.get();
}
