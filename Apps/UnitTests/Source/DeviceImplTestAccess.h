#pragma once

#include "../../../Core/Graphics/Source/DeviceImpl.h"

#include <array>
#include <functional>
#include <mutex>
#include <utility>

namespace Babylon::Graphics
{
    struct DeviceImplTestAccess
    {
        static void LoseDevice(DeviceImpl& device)
        {
            static_cast<bgfx::CallbackI&>(device.m_bgfxCallback).fatal(__FILE__, __LINE__, bgfx::Fatal::DeviceLost, "simulated device loss");
        }

        static void SubmitScreenshots(DeviceImpl& device)
        {
            device.RequestScreenShots();
        }

        static void FlushViews(DeviceImpl& device)
        {
            std::scoped_lock lock{device.m_frameSyncMutex};
            device.PerformMidFrameViewFlush();
        }

        static void SetFrameBlocked(DeviceImpl& device, bool blocked)
        {
            {
                std::scoped_lock lock{device.m_frameSyncMutex};
                device.m_frameBlocked = blocked;
            }
            device.m_frameSyncCV.notify_all();
        }

        static size_t CachedVertexLayouts(DeviceImpl& device)
        {
            std::scoped_lock lock{device.m_frameVertexLayoutsMutex};
            return device.m_frameVertexLayouts.size();
        }

        static int WaitingFrameScopes(DeviceImpl& device)
        {
            std::scoped_lock lock{device.m_frameSyncMutex};
            return device.m_waitingFrameScopes;
        }

        static size_t PendingReadbacks(const DeviceImpl& device)
        {
            return device.m_readTextureRequests.size();
        }

        static void SetReleasedByCallerHook(std::function<void(DeviceImpl::CallerObject)> hook)
        {
            DeviceImpl::s_releasedByCallerHook = std::move(hook);
        }

        static void SetRendererTypeGetter(bgfx::RendererType::Enum (*getter)())
        {
            DeviceImpl::s_rendererTypeGetter = getter;
        }

        static void SetAfterBackBufferStateUpdateHook(void (*hook)(DeviceImpl&))
        {
            DeviceImpl::s_afterBackBufferStateUpdateHook = hook;
        }
    };

    // Counts the native objects the device reports as released by the caller while it used them,
    // instead of asserting, for as long as it exists. Declare it before the device so it outlives
    // the device.
    class ReleasedByCallerReports
    {
    public:
        using CallerObject = DeviceImpl::CallerObject;

        ReleasedByCallerReports()
        {
            DeviceImplTestAccess::SetReleasedByCallerHook([this](CallerObject object) {
                std::scoped_lock lock{m_mutex};
                ++m_counts[static_cast<size_t>(object)];
            });
        }

        ~ReleasedByCallerReports()
        {
            DeviceImplTestAccess::SetReleasedByCallerHook({});
        }

        ReleasedByCallerReports(const ReleasedByCallerReports&) = delete;
        ReleasedByCallerReports& operator=(const ReleasedByCallerReports&) = delete;

        size_t Count(CallerObject object) const
        {
            std::scoped_lock lock{m_mutex};
            return m_counts[static_cast<size_t>(object)];
        }

        size_t Total() const
        {
            std::scoped_lock lock{m_mutex};
            size_t total = 0;
            for (const size_t count : m_counts)
            {
                total += count;
            }
            return total;
        }

    private:
        mutable std::mutex m_mutex{};
        std::array<size_t, 4> m_counts{};
    };
}
