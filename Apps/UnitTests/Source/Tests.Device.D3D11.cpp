#include <gtest/gtest.h>

#include <Babylon/Graphics/Device.h>

#include "Helpers.h"
#include "DeviceImplTestAccess.h"

#include <winrt/base.h>

#include <iterator>
#include <stdexcept>
#include <vector>

extern Babylon::Graphics::Configuration g_deviceConfig;

namespace
{
    winrt::com_ptr<ID3D11Device> CreateDevice()
    {
        winrt::com_ptr<ID3D11Device> device{};
        EXPECT_HRESULT_SUCCEEDED(D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_WARP,
            nullptr,
            0,
            nullptr,
            0,
            D3D11_SDK_VERSION,
            device.put(),
            nullptr,
            nullptr));
        return device;
    }

    struct RenderTargetTexture
    {
        winrt::com_ptr<ID3D11Texture2D> Texture;
        winrt::com_ptr<ID3D11RenderTargetView> View;
    };

    RenderTargetTexture CreateTestRenderTargetTexture(ID3D11Device* device, uint32_t width, uint32_t height)
    {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.SampleDesc.Quality = 0;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        desc.CPUAccessFlags = 0;
        desc.MiscFlags = 0;

        winrt::com_ptr<ID3D11Texture2D> texture;
        EXPECT_HRESULT_SUCCEEDED(device->CreateTexture2D(&desc, nullptr, texture.put()));

        D3D11_RENDER_TARGET_VIEW_DESC rtvDesc{};
        rtvDesc.Format = desc.Format;
        rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        rtvDesc.Texture2D.MipSlice = 0;

        winrt::com_ptr<ID3D11RenderTargetView> view;
        EXPECT_HRESULT_SUCCEEDED(device->CreateRenderTargetView(texture.get(), &rtvDesc, view.put()));

        return {texture, view};
    }
}

TEST(Device, BackBuffer)
{
    // The caller keeps the device and every view alive past the device, so none may be reported.
    Babylon::Graphics::ReleasedByCallerReports reports;

    winrt::com_ptr<ID3D11Device> d3dDevice = CreateDevice();

    constexpr SIZE dimensions[] = {
        {1600, 900},
        {1280, 720},
        {1600, 900},
        {640, 360},
        {640, 360},
        {1280, 720},
    };

    std::vector<RenderTargetTexture> renderTargetTextures;
    for (size_t i = 0; i < std::size(dimensions); ++i)
    {
        renderTargetTextures.push_back(CreateTestRenderTargetTexture(d3dDevice.get(), dimensions[i].cx, dimensions[i].cy));
    }

    Babylon::Graphics::Configuration config{};
    config.Device = d3dDevice.get();
    config.BackBufferColor = renderTargetTextures[0].View.get();
    config.Width = dimensions[0].cx;
    config.Height = dimensions[0].cy;

    {
        Babylon::Graphics::Device device{config};

        for (size_t i = 1; i < std::size(dimensions); ++i)
        {
            device.StartRenderingCurrentFrame();

            device.UpdateBackBuffer(renderTargetTextures[i].View.get());
            device.UpdateSize(dimensions[i].cx, dimensions[i].cy);

            device.FinishRenderingCurrentFrame();
        }
    }

    EXPECT_EQ(reports.Total(), 0u);
}

// The device keeps its own reference on Configuration::Device, so a device the caller releases
// too early stays alive, and the device reports the misuse when it drops the last reference.
TEST(Device, ReportsDeviceReleasedByCaller)
{
    using CallerObject = Babylon::Graphics::ReleasedByCallerReports::CallerObject;
    Babylon::Graphics::ReleasedByCallerReports reports;

    winrt::com_ptr<ID3D11Device> d3dDevice = CreateDevice();

    Babylon::Graphics::Configuration config{};
    config.Device = d3dDevice.get();
    config.Width = 32;
    config.Height = 24;

    {
        Babylon::Graphics::Device device{config};
        device.StartRenderingCurrentFrame();
        device.FinishRenderingCurrentFrame();

        d3dDevice = nullptr;
        device.StartRenderingCurrentFrame();
        device.FinishRenderingCurrentFrame();
        EXPECT_EQ(reports.Total(), 0u);
    }

    EXPECT_EQ(reports.Count(CallerObject::Device), 1u);
    EXPECT_EQ(reports.Total(), 1u);
}

// Verifies that UpdateDevice throws when called while rendering is enabled.
TEST(Device, UpdateDeviceThrowsWhenRenderingEnabled)
{
    winrt::com_ptr<ID3D11Device> d3dDevice = CreateDevice();

    Babylon::Graphics::Configuration config = g_deviceConfig;
    config.Device = d3dDevice.get();

    Babylon::Graphics::Device device{config};

    // Permitted before EnableRendering.
    EXPECT_NO_THROW(device.UpdateDevice(d3dDevice.get()));

    // StartRenderingCurrentFrame triggers EnableRendering -> throws.
    device.StartRenderingCurrentFrame();
    EXPECT_THROW(device.UpdateDevice(d3dDevice.get()), std::runtime_error);
    device.FinishRenderingCurrentFrame();

    // Permitted again after DisableRendering.
    device.DisableRendering();
    EXPECT_NO_THROW(device.UpdateDevice(d3dDevice.get()));
}
