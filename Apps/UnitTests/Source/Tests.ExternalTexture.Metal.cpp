#include <gtest/gtest.h>

#include <Babylon/AppRuntime.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Graphics/Texture.h>
#include <Babylon/Plugins/ExternalTexture.h>
#include <napi/pointer.h>

#include "Helpers.h"

#include <chrono>
#include <cstdlib>
#include <future>
#include <stdexcept>
#include <tuple>

extern Babylon::Graphics::Configuration g_deviceConfig;

class ExternalTextureMetalUsage : public testing::TestWithParam<std::tuple<MTL::PixelFormat, MTL::TextureUsage>>
{
};

TEST_P(ExternalTextureMetalUsage, ImportAndReplace)
{
#ifdef SKIP_EXTERNAL_TEXTURE_TESTS
    GTEST_SKIP();
#else
    Babylon::Graphics::Device device{g_deviceConfig};
    const auto [format, usage] = GetParam();
    const bool renderable = format == MTL::PixelFormatRGBA8Unorm;
    const bool outputOnly = usage == MTL::TextureUsageRenderTarget;

    auto* descriptor = MTL::TextureDescriptor::texture2DDescriptor(format, 8, 8, false);
    descriptor->setUsage(usage);
    auto nativeTexture = NS::TransferPtr(g_deviceConfig.Device->newTexture(descriptor));
    if (format == MTL::PixelFormatBC1_RGBA && !nativeTexture)
    {
        GTEST_SKIP() << "BC1 texture allocation is not supported on this device";
    }
    ASSERT_NE(nativeTexture.get(), nullptr);
    Babylon::Plugins::ExternalTexture externalTexture{nativeTexture.get()};
    auto initialTexture = Helpers::CreateTexture(g_deviceConfig.Device, 16, 16);
    Babylon::Plugins::ExternalTexture replacementTexture{initialTexture};
    Babylon::Plugins::ExternalTexture preRenderingReplacement{initialTexture};
    preRenderingReplacement.Update(nativeTexture.get());
    Helpers::DestroyTexture(initialTexture);

    device.StartRenderingCurrentFrame();
    if (format == MTL::PixelFormatBC1_RGBA &&
        (bgfx::getCaps()->formats[bgfx::TextureFormat::BC1] & BGFX_CAPS_FORMAT_TEXTURE_2D) == 0)
    {
        device.FinishRenderingCurrentFrame();
        GTEST_SKIP() << "BC1 sampling is not supported on this device";
    }

    Babylon::AppRuntime runtime{};
    auto dispatchAndWait = [&runtime](auto callback) {
        std::promise<void> completed{};
        auto future = completed.get_future();
        runtime.Dispatch([&](Napi::Env env) {
            try
            {
                callback(env);
                completed.set_value();
            }
            catch (...)
            {
                completed.set_exception(std::current_exception());
            }
        });
        if (future.wait_for(std::chrono::seconds{30}) != std::future_status::ready)
        {
            ADD_FAILURE() << "Timed out waiting for the JavaScript runtime";
            std::quick_exit(EXIT_FAILURE);
        }
        future.get();
    };
    auto checkTexture = [renderable, outputOnly](const Napi::Value& value) {
        auto* texture = value.As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
        EXPECT_TRUE(texture->IsValid());
        EXPECT_EQ(texture->Width(), 8u);
        EXPECT_EQ(texture->Height(), 8u);
        EXPECT_EQ((texture->Flags() & BGFX_TEXTURE_RT) != 0, renderable);
        EXPECT_EQ((texture->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY) != 0, outputOnly);
    };
    ASSERT_NO_THROW(dispatchAndWait([&](Napi::Env env) {
        device.AddToJavaScript(env);
        auto imported = externalTexture.CreateForJavaScript(env);
        checkTexture(imported);
        imported.As<Napi::Pointer<Babylon::Graphics::Texture>>().Get()->Dispose();
        auto updatedBeforeRendering = preRenderingReplacement.CreateForJavaScript(env);
        checkTexture(updatedBeforeRendering);
        updatedBeforeRendering.As<Napi::Pointer<Babylon::Graphics::Texture>>().Get()->Dispose();
        env.Global().Set("_metalReplacementTexture", replacementTexture.CreateForJavaScript(env));
    }));
    device.FinishRenderingCurrentFrame();
    device.StartRenderingCurrentFrame();

    ASSERT_NO_THROW(replacementTexture.Update(nativeTexture.get()));
    if (outputOnly)
    {
        auto* rejectedDescriptor = MTL::TextureDescriptor::texture2DDescriptor(MTL::PixelFormatBGR10A2Unorm, 4, 4, false);
        rejectedDescriptor->setUsage(MTL::TextureUsageRenderTarget);
        auto rejectedTexture = NS::TransferPtr(g_deviceConfig.Device->newTexture(rejectedDescriptor));
        ASSERT_NE(rejectedTexture.get(), nullptr);
        EXPECT_THROW(replacementTexture.Update(rejectedTexture.get()), std::runtime_error);
        EXPECT_EQ(replacementTexture.Get(), nativeTexture.get());
        EXPECT_EQ(replacementTexture.Width(), 8u);
        EXPECT_EQ(replacementTexture.Height(), 8u);
    }
    ASSERT_NO_THROW(dispatchAndWait([&](Napi::Env env) {
        auto value = env.Global().Get("_metalReplacementTexture");
        checkTexture(value);
        auto rewrapped = replacementTexture.CreateForJavaScript(env);
        checkTexture(rewrapped);
        rewrapped.As<Napi::Pointer<Babylon::Graphics::Texture>>().Get()->Dispose();
        value.As<Napi::Pointer<Babylon::Graphics::Texture>>().Get()->Dispose();
        env.Global().Set("_metalReplacementTexture", env.Undefined());
    }));
    device.FinishRenderingCurrentFrame();
#endif
}

// Run each parameter in a fresh process to exercise construction before the first bgfx initialization.
INSTANTIATE_TEST_SUITE_P(ExternalTexture, ExternalTextureMetalUsage,
    testing::Values(
        std::tuple{MTL::PixelFormatA8Unorm, MTL::TextureUsageUnknown},
        std::tuple{MTL::PixelFormatBC1_RGBA, MTL::TextureUsageUnknown},
        std::tuple{MTL::PixelFormatRGBA8Unorm, MTL::TextureUsageUnknown},
        std::tuple{MTL::PixelFormatRGBA8Unorm, MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead},
        std::tuple{MTL::PixelFormatRGBA8Unorm, MTL::TextureUsageRenderTarget}));

#ifndef SKIP_EXTERNAL_TEXTURE_TESTS
TEST(ExternalTexture, RejectsInvalidMetalFormatOverride)
{
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();

    auto nativeTexture = Helpers::CreateTexture(device.GetPlatformInfo().Device, 256, 256);
    auto replacement = Helpers::CreateTexture(device.GetPlatformInfo().Device, 128, 128);
    constexpr auto invalidFormat = static_cast<Babylon::Graphics::TextureFormatT>(0);
    EXPECT_THROW((Babylon::Plugins::ExternalTexture{nativeTexture, invalidFormat}), std::runtime_error);

    Babylon::Plugins::ExternalTexture externalTexture{nativeTexture};
    EXPECT_THROW(externalTexture.Update(replacement, invalidFormat), std::runtime_error);
    EXPECT_EQ(externalTexture.Get(), nativeTexture);
    EXPECT_EQ(externalTexture.Width(), 256u);
    EXPECT_EQ(externalTexture.Height(), 256u);
    Helpers::DestroyTexture(replacement);
    Helpers::DestroyTexture(nativeTexture);
    device.FinishRenderingCurrentFrame();
}
#endif
