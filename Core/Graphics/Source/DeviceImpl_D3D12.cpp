#include <Babylon/Graphics/RendererType.h>
#include "DeviceImpl.h"

namespace Babylon::Graphics
{
    const bgfx::RendererType::Enum DeviceImpl::s_bgfxRenderType = bgfx::RendererType::Direct3D12;

    PlatformInfo DeviceImpl::GetPlatformInfo() const
    {
        return {static_cast<DeviceT>(bgfx::getInternalData()->context)};
    }

    void DeviceImpl::RetainDevice(DeviceT device)
    {
        if (device != nullptr)
        {
            device->AddRef();
        }
    }

    bool DeviceImpl::ReleaseDevice(DeviceT device)
    {
        // COM counts only overcount (child objects and shared devices hold references), so 0
        // means the device's reference was the last one.
        return device != nullptr && device->Release() == 0;
    }

    void DeviceImpl::ResizeRenderSurface(WindowT /*window*/, uint32_t /*width*/, uint32_t /*height*/)
    {
        // No-op: the swap chain size is managed elsewhere on this platform.
    }
}
