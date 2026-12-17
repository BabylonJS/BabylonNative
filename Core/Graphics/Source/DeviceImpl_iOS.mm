#include <cmath>
#include <Babylon/Graphics/Platform.h>
#include <Babylon/Graphics/DeviceQueries.h>
#include "DeviceImpl.h"

#import <QuartzCore/QuartzCore.h>
#import <UIKit/UIKit.h>


namespace
{
    bool IsValidScale(float scale)
    {
        return !std::isinf(scale) && scale > 0;
    }
}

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

    float GetDevicePixelRatio(WindowT window)
    {
        // contentsScale can return 0 if it hasn't been set yet.
        float scale = static_cast<float>(((CAMetalLayer*)window).contentsScale);
        if (IsValidScale(scale))
        {
            return scale;
        }

        // Prefer getting the scale from the active window scene's trait collection.
        if (@available(iOS 17.0, *))
        {
            for (UIScene* scene in UIApplication.sharedApplication.connectedScenes)
            {
                if ([scene isKindOfClass:[UIWindowScene class]])
                {
                    scale = static_cast<float>(((UIWindowScene*)scene).traitCollection.displayScale);
                    if (IsValidScale(scale))
                    {
                        return scale;
                    }
                }
            }
        }

        // Fallback for older iOS versions or if no active scene was found.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        return UIScreen.mainScreen.scale;
#pragma clang diagnostic pop
    }
}
