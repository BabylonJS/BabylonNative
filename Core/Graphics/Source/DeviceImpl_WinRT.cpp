#include <Babylon/Graphics/Platform.h>
#include <Babylon/Graphics/DeviceQueries.h>
#include "DeviceImpl.h"
#include <Windows.UI.Core.h>
#include <Windows.UI.Xaml.Controls.h>
#include <Microsoft.UI.Xaml.Controls.h>
#include <winrt/Windows.Graphics.Display.h>

namespace Babylon::Graphics
{
    void DeviceImpl::ConfigureBgfxSwapChain(bgfx::SwapChain& swapChain, WindowT window)
    {
        swapChain.ndt = nullptr;
        // Assume window is a xaml swap chain panel if not a core window.
        if (!window.try_as<ABI::Windows::UI::Core::ICoreWindow>())
        {
            // Set ndt greater than 1 for xaml swap chain panels.
            // See https://github.com/bkaradzic/bgfx/blob/23edb9c4d90744bf90a89ff9e7308b8ff6517fee/src/dxgi.cpp#L531-L552
            swapChain.ndt = reinterpret_cast<void*>(2);
        }

        swapChain.nwh = winrt::get_abi(window);
    }

    // WindowT is a WinRT smart pointer, so copies the device keeps already hold a reference.
    void DeviceImpl::RetainWindow(WindowT)
    {
    }

    bool DeviceImpl::ReleaseWindow(WindowT)
    {
        return false;
    }

    void DeviceImpl::ConfigureBgfxRenderType(bgfx::Init& /*init*/)
    {
    }

    float GetDevicePixelRatio(WindowT window)
    {
        if (auto uiElement = window.try_as<ABI::Microsoft::UI::Xaml::IUIElement>())
        {
            // Use the ABI layer manually generated from the Windows App SDK winmd files to avoid C++/WinRT versioning issues.
            DOUBLE rasterizationScale{1};
            winrt::check_hresult(uiElement->get_RasterizationScale(&rasterizationScale));
            return static_cast<float>(rasterizationScale);
        }
        else
        {
            return static_cast<float>(winrt::Windows::Graphics::Display::DisplayInformation::GetForCurrentView().RawPixelsPerViewPixel());
        }
    }
}