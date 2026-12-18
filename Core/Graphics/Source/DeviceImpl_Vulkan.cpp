#include <Babylon/Graphics/RendererType.h>
#include <Babylon/Graphics/Texture.h>
#include "DeviceImpl.h"

namespace Babylon::Graphics
{
    const bgfx::RendererType::Enum DeviceImpl::s_bgfxRenderType = bgfx::RendererType::Vulkan;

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

    void DeviceImpl::ResizeRenderSurface(WindowT window, uint32_t width, uint32_t height)
    {
#if defined(__linux__) && !defined(__ANDROID__)
        if (window != WindowT{} && width != 0 && height != 0 && m_nativeDisplay)
        {
            auto* display = static_cast<Display*>(m_nativeDisplay.get());
            XWindowAttributes attributes{};
            if (XGetWindowAttributes(display, window, &attributes) != 0 &&
                attributes.width == static_cast<int>(width) &&
                attributes.height == static_cast<int>(height))
            {
                return;
            }
            m_state.PendingRenderSurfaceResizes.emplace_back(width, height);
            XResizeWindow(display, window, width, height);
            // Vulkan uses the X11 surface's current extent, so apply the resize before updating the swap chain.
            XSync(display, False);
        }
#else
        (void)window;
        (void)width;
        (void)height;
#endif
    }
}
