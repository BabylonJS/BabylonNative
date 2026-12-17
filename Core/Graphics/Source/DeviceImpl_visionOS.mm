#include <Babylon/Graphics/Platform.h>
#include <Babylon/Graphics/DeviceQueries.h>
#include "DeviceImpl.h"

namespace Babylon::Graphics
{
    void DeviceImpl::ConfigureBgfxSwapChain(bgfx::SwapChain& swapChain, WindowT window)
    {
        swapChain.nwh = window;
    }

    void DeviceImpl::RetainWindow(WindowT window)
    {
        if (window != nullptr)
        {
            window->retain();
        }
    }

    bool DeviceImpl::ReleaseWindow(WindowT window)
    {
        if (window == nullptr)
        {
            return false;
        }

        // retainCount only overcounts (autorelease pools, Core Animation transactions), so 1
        // means the device's reference is the last one.
        const bool last = window->retainCount() == 1;
        window->release();
        return last;
    }

    void DeviceImpl::ConfigureBgfxRenderType(bgfx::Init& /*init*/)
    {
    }

    float GetDevicePixelRatio(WindowT)
    {
      return [UITraitCollection currentTraitCollection].displayScale;
    }
}
