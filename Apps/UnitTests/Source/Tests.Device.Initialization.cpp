#include <gtest/gtest.h>

#include <Babylon/Graphics/Device.h>
#include <gsl/util>

#include "DeviceImplTestAccess.h"

#include <stdexcept>
#include <string>

extern Babylon::Graphics::Configuration g_deviceConfig;

namespace
{
    bgfx::RendererType::Enum NoopRenderer()
    {
        return bgfx::RendererType::Noop;
    }

    void RestoreRendererTypeGetter()
    {
        Babylon::Graphics::DeviceImplTestAccess::SetRendererTypeGetter(&bgfx::getRendererType);
    }

    void LoseDeviceAndReportNoop(Babylon::Graphics::DeviceImpl& device)
    {
        Babylon::Graphics::DeviceImplTestAccess::LoseDevice(device);
        Babylon::Graphics::DeviceImplTestAccess::SetRendererTypeGetter(&NoopRenderer);
    }

    void RestoreInitializationHooks()
    {
        Babylon::Graphics::DeviceImplTestAccess::SetAfterBackBufferStateUpdateHook(nullptr);
        RestoreRendererTypeGetter();
    }
}

TEST(DeviceInitialization, RejectsUnexpectedNoopRenderer)
{
#ifdef USE_NOOP_METAL_DEVICE
    GTEST_SKIP() << "This configuration intentionally requests the Noop renderer";
#else
    Babylon::Graphics::DeviceImplTestAccess::SetRendererTypeGetter(&NoopRenderer);
    const auto restoreRendererTypeGetter = gsl::finally(&RestoreRendererTypeGetter);

    Babylon::Graphics::Device device{g_deviceConfig};
    try
    {
        device.EnableRendering();
    }
    catch (const std::runtime_error& error)
    {
        EXPECT_NE(std::string{error.what()}.find("bgfx could not initialize the "), std::string::npos);
        EXPECT_NE(std::string{error.what()}.find(" renderer."), std::string::npos);
        return;
    }
    device.DisableRendering();
    FAIL() << "Unexpected Noop renderer was accepted";
#endif
}

TEST(DeviceInitialization, AllowsRequestedNoopRenderer)
{
    Babylon::Graphics::DeviceImplTestAccess::SetRendererTypeGetter(&NoopRenderer);
    const auto restoreRendererTypeGetter = gsl::finally(&RestoreRendererTypeGetter);

    Babylon::Graphics::Configuration config{};
    Babylon::Graphics::Device device{config};
    EXPECT_NO_THROW({
        device.StartRenderingCurrentFrame();
        device.FinishRenderingCurrentFrame();
    });
    EXPECT_FALSE(device.IsDeviceLost());
}

TEST(DeviceInitialization, AllowsNoopFallbackDuringDeviceLoss)
{
#ifdef USE_NOOP_METAL_DEVICE
    GTEST_SKIP() << "This configuration intentionally requests the Noop renderer";
#else
    Babylon::Graphics::DeviceImplTestAccess::SetRendererTypeGetter(&NoopRenderer);
    const auto restoreRendererTypeGetter = gsl::finally(&RestoreRendererTypeGetter);

    Babylon::Graphics::DeviceImpl device{g_deviceConfig};
    Babylon::Graphics::DeviceImplTestAccess::LoseDevice(device);
    EXPECT_NO_THROW(device.EnableRendering());
    EXPECT_TRUE(device.IsDeviceLost());
    device.DisableRendering();
#endif
}

TEST(DeviceInitialization, PreservesDeviceLossRaisedDuringBackBufferInitialization)
{
#ifdef USE_NOOP_METAL_DEVICE
    GTEST_SKIP() << "This configuration intentionally requests the Noop renderer";
#else
    Babylon::Graphics::DeviceImplTestAccess::SetAfterBackBufferStateUpdateHook(&LoseDeviceAndReportNoop);
    const auto restoreInitializationHooks = gsl::finally(&RestoreInitializationHooks);

    Babylon::Graphics::DeviceImpl device{g_deviceConfig};
    EXPECT_NO_THROW(device.EnableRendering());
    EXPECT_TRUE(device.IsDeviceLost());
    device.DisableRendering();
#endif
}
