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

extern Babylon::Graphics::Configuration g_deviceConfig;

class ExternalTextureMetalUnknownUsage : public testing::TestWithParam<MTL::PixelFormat>
{
};

TEST_P(ExternalTextureMetalUnknownUsage, ImportAndReplace)
{
#ifdef SKIP_EXTERNAL_TEXTURE_TESTS
    GTEST_SKIP();
#else
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    const auto format = GetParam();
    const bool renderable = format == MTL::PixelFormatRGBA8Unorm;
    if (format == MTL::PixelFormatBC1_RGBA &&
        (bgfx::getCaps()->formats[bgfx::TextureFormat::BC1] & BGFX_CAPS_FORMAT_TEXTURE_2D) == 0)
    {
        GTEST_SKIP() << "BC1 sampling is not supported on this device";
    }

    auto* descriptor = MTL::TextureDescriptor::texture2DDescriptor(format, 8, 8, false);
    descriptor->setUsage(MTL::TextureUsageUnknown);
    auto nativeTexture = NS::TransferPtr(device.GetPlatformInfo().Device->newTexture(descriptor));
    ASSERT_NE(nativeTexture.get(), nullptr);
    Babylon::Plugins::ExternalTexture externalTexture{nativeTexture.get()};
    auto initialTexture = Helpers::CreateTexture(device.GetPlatformInfo().Device, 16, 16);
    Babylon::Plugins::ExternalTexture replacementTexture{initialTexture};
    Helpers::DestroyTexture(initialTexture);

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
    auto checkTexture = [renderable](const Napi::Value& value) {
        auto* texture = value.As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
        EXPECT_TRUE(texture->IsValid());
        EXPECT_EQ(texture->Width(), 8u);
        EXPECT_EQ(texture->Height(), 8u);
        EXPECT_EQ((texture->Flags() & BGFX_TEXTURE_RT) != 0, renderable);
        EXPECT_EQ(texture->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY, 0u);
    };
    ASSERT_NO_THROW(dispatchAndWait([&](Napi::Env env) {
        device.AddToJavaScript(env);
        auto imported = externalTexture.CreateForJavaScript(env);
        checkTexture(imported);
        imported.As<Napi::Pointer<Babylon::Graphics::Texture>>().Get()->Dispose();
        env.Global().Set("_metalReplacementTexture", replacementTexture.CreateForJavaScript(env));
    }));
    device.FinishRenderingCurrentFrame();
    device.StartRenderingCurrentFrame();

    ASSERT_NO_THROW(replacementTexture.Update(nativeTexture.get()));
    ASSERT_NO_THROW(dispatchAndWait([&](Napi::Env env) {
        auto value = env.Global().Get("_metalReplacementTexture");
        checkTexture(value);
        value.As<Napi::Pointer<Babylon::Graphics::Texture>>().Get()->Dispose();
        env.Global().Set("_metalReplacementTexture", env.Undefined());
    }));
    device.FinishRenderingCurrentFrame();
#endif
}

INSTANTIATE_TEST_SUITE_P(ExternalTexture, ExternalTextureMetalUnknownUsage,
    testing::Values(MTL::PixelFormatA8Unorm, MTL::PixelFormatBC1_RGBA, MTL::PixelFormatRGBA8Unorm));
