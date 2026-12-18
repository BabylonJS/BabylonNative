#include <Babylon/Graphics/RendererType.h>
#include <Babylon/Graphics/Texture.h>
#include "DeviceImpl.h"

namespace Babylon::Graphics
{
    const bgfx::RendererType::Enum DeviceImpl::s_bgfxRenderType = bgfx::RendererType::OpenGLES;

    std::unique_ptr<NativeTextureOwnerStore> DeviceImpl::CreateNativeTextureOwnerStore()
    {
        return {};
    }

    PlatformInfo DeviceImpl::GetPlatformInfo() const
    {
        return {static_cast<DeviceT>(bgfx::getInternalData()->context)};
    }

    void DeviceImpl::RetainDevice(DeviceT)
    {
    }

    bool DeviceImpl::ReleaseDevice(DeviceT)
    {
        return false;
    }

    void DeviceImpl::ResizeRenderSurface(WindowT /*window*/, uint32_t /*width*/, uint32_t /*height*/)
    {
        // No-op: the surface size is managed elsewhere on this platform.
    }
}
