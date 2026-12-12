#include <gtest/gtest.h>

#include <Babylon/Graphics/Device.h>
#include <Babylon/Plugins/ExternalTexture.h>

#include "Helpers.h"

#include <winrt/base.h>

#include <iterator>
#include <stdexcept>
#include <string>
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

    winrt::com_ptr<ID3D11Texture2D> CreateTextureWithFormat(ID3D11Device* device, DXGI_FORMAT format)
    {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = 256;
        desc.Height = 256;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        winrt::com_ptr<ID3D11Texture2D> texture;
        winrt::check_hresult(device->CreateTexture2D(&desc, nullptr, texture.put()));
        return texture;
    }
}

TEST(Device, BackBuffer)
{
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

    Babylon::Graphics::Device device{config};

    for (size_t i = 1; i < std::size(dimensions); ++i)
    {
        device.StartRenderingCurrentFrame();

        device.UpdateBackBuffer(renderTargetTextures[i].View.get());
        device.UpdateSize(dimensions[i].cx, dimensions[i].cy);

        device.FinishRenderingCurrentFrame();
    }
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

TEST(ExternalTexture, RejectsUnmappedNativeFormat)
{
    auto d3dDevice = CreateDevice();
    auto unmapped = CreateTextureWithFormat(d3dDevice.get(), DXGI_FORMAT_B8G8R8X8_UNORM);
    auto mapped = CreateTextureWithFormat(d3dDevice.get(), DXGI_FORMAT_R8G8B8A8_UNORM);

    try
    {
        Babylon::Plugins::ExternalTexture externalTexture{unmapped.get()};
        FAIL() << "Unmapped native format was accepted";
    }
    catch (const std::runtime_error& error)
    {
        EXPECT_EQ(error.what(), "ExternalTexture: unsupported Direct3D 11 texture format " +
            std::to_string(DXGI_FORMAT_B8G8R8X8_UNORM));
    }
    EXPECT_NO_THROW(Babylon::Plugins::ExternalTexture{mapped.get()});
}
