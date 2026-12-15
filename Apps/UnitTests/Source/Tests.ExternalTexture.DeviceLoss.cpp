#include <gtest/gtest.h>

#include <Babylon/AppRuntime.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Polyfills/Console.h>
#include <Babylon/Polyfills/Window.h>
#include <Babylon/Plugins/NativeEngine.h>
#include <Babylon/Plugins/ExternalTexture.h>
#include <Babylon/ScriptLoader.h>

#include "Helpers.h"

#include <gsl/util>

#include <cstdlib>
#include <future>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <vector>

extern Babylon::Graphics::Configuration g_deviceConfig;

namespace
{
    constexpr uint32_t TEX_SIZE = 128;

    struct PixelStats
    {
        uint32_t pureRed = 0;
        uint32_t pureBlue = 0;
        uint32_t pureWhite = 0;
        uint32_t other = 0;
    };

    PixelStats ClassifyPixels(const std::vector<uint8_t>& pixels, uint32_t width, uint32_t height)
    {
        PixelStats stats{};
        constexpr int tolerance = 20;
        for (uint32_t i = 0; i < width * height; ++i)
        {
            const int r = pixels[i * 4 + 0];
            const int g = pixels[i * 4 + 1];
            const int b = pixels[i * 4 + 2];

            if (r >= 255 - tolerance && g <= tolerance && b <= tolerance)
            {
                ++stats.pureRed;
            }
            else if (r <= tolerance && g <= tolerance && b >= 255 - tolerance)
            {
                ++stats.pureBlue;
            }
            else if (r >= 255 - tolerance && g >= 255 - tolerance && b >= 255 - tolerance)
            {
                ++stats.pureWhite;
            }
            else
            {
                ++stats.other;
            }
        }
        return stats;
    }
}

// End-to-end test for the wrapped-native-texture device-loss restore flow:
//   1. Wrap a texture on the active device, render red, readback → expect red.
//   2. DisableRendering tears bgfx down. Backends that support external devices switch to a fresh
//      device; OpenGL lets bgfx create a fresh context. The next StartRenderingCurrentFrame fires
//      the JS render-reset callback (BJS _restoreEngineAfterContextLost). BJS's rebuild walks skip
//      InternalTextureSource.External, leaving the wrapped RT untouched.
//   3. Create a NEW external texture on the restored device/context, call
//      updateWrappedNativeTexture to repoint the wrapper, render blue, readback → expect blue.
TEST(ExternalTexture, RestoreAfterDeviceLoss)
{
#if defined(SKIP_EXTERNAL_TEXTURE_TESTS) || defined(SKIP_RENDER_TESTS) || defined(SKIP_DEVICE_LOSS_TESTS)
    GTEST_SKIP();
#else
#if defined(BABYLON_NATIVE_GRAPHICS_API_OPENGL)
    Babylon::Graphics::Device device{g_deviceConfig};
#else
    Babylon::Graphics::DeviceT deviceA = Helpers::CreateDevice();
    ASSERT_NE(deviceA, nullptr);
    Babylon::Graphics::DeviceT deviceB = nullptr;

    // Declared before the Graphics::Device so the graphics devices outlive it, as Device.h requires.
    const auto destroyDevices = gsl::finally([&] {
        Helpers::DestroyDevice(deviceB);
        Helpers::DestroyDevice(deviceA);
    });

    Babylon::Graphics::Configuration config = g_deviceConfig;
    config.Device = deviceA;
    Babylon::Graphics::Device device{config};
#endif

    device.StartRenderingCurrentFrame();

    auto nativeTexture1 = Helpers::CreateTexture(
        device.GetPlatformInfo().Device, TEX_SIZE, TEX_SIZE, 1, true);
    std::optional<Babylon::Plugins::ExternalTexture> externalTexture{
        std::in_place, nativeTexture1};

    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [](const Napi::Error& error) {
        std::cerr << "[Uncaught Error] " << Napi::GetErrorString(error) << std::endl;
        std::quick_exit(1);
    };

    Babylon::AppRuntime runtime{options};

    runtime.Dispatch([&device](Napi::Env env) {
        env.Global().Set("globalThis", env.Global());
        device.AddToJavaScript(env);
        Babylon::Polyfills::Console::Initialize(env, [](const char* message, auto) {
            std::cout << message << std::endl;
        });
        Babylon::Polyfills::Window::Initialize(env);
        Babylon::Plugins::NativeEngine::Initialize(env);
    });

    Babylon::ScriptLoader loader{runtime};
    loader.LoadScript("app:///Assets/babylon.es5.js");
    loader.LoadScript("app:///Assets/tests.externalTexture.deviceLoss.js");

    // CreateForJavaScript is synchronous so startup() runs in the same JS task as the texture wrap.
    std::promise<void> startupDone;
    loader.Dispatch([&externalTexture, &startupDone](Napi::Env env) {
        try
        {
            auto jsNativeTexture = externalTexture->CreateForJavaScript(env);
            env.Global().Get("startup").As<Napi::Function>().Call({
                jsNativeTexture,
                Napi::Number::New(env, TEX_SIZE),
                Napi::Number::New(env, TEX_SIZE),
            });
            startupDone.set_value();
        }
        catch (...)
        {
            startupDone.set_exception(std::current_exception());
        }
    });

    startupDone.get_future().get();
    device.FinishRenderingCurrentFrame();

    // --- Phase 1: render red into texture 1, readback ---
    device.StartRenderingCurrentFrame();

    std::promise<void> render1Done;
    loader.Dispatch([&render1Done](Napi::Env env) {
        auto jsPromise = env.Global().Get("renderFrame").As<Napi::Function>().Call({}).As<Napi::Promise>();
        auto jsOnFulfilled = Napi::Function::New(env, [&render1Done](const Napi::CallbackInfo&) {
            render1Done.set_value();
        });
        auto jsOnRejected = Napi::Function::New(env, [&render1Done](const Napi::CallbackInfo& info) {
            render1Done.set_exception(std::make_exception_ptr(
                std::runtime_error{Napi::GetErrorString(info[0].As<Napi::Error>())}));
        });
        jsPromise.Get("then").As<Napi::Function>().Call(jsPromise, {jsOnFulfilled, jsOnRejected});
    });

    render1Done.get_future().get();
    device.FinishRenderingCurrentFrame();

    auto pixels1 = Helpers::ReadPixels(device.GetPlatformInfo(), nativeTexture1, TEX_SIZE, TEX_SIZE);
    auto stats1 = ClassifyPixels(pixels1, TEX_SIZE, TEX_SIZE);

    std::cout << "[before restore] pureRed=" << stats1.pureRed
              << " pureBlue=" << stats1.pureBlue
              << " pureWhite=" << stats1.pureWhite
              << " other=" << stats1.other << std::endl;

    EXPECT_GT(stats1.pureRed, 100u) << "Before restore: expected red plane pixels.";
    EXPECT_EQ(stats1.pureBlue, 0u) << "Before restore: no blue expected.";

    // OpenGL texture names belong to the context that created them. Release the old texture while
    // that context is still current, before bgfx tears it down and creates the replacement context.
#if defined(BABYLON_NATIVE_GRAPHICS_API_OPENGL)
    externalTexture.reset();
    Helpers::DestroyTexture(nativeTexture1);
    nativeTexture1 = nullptr;
#endif

    // --- Simulate device loss: tear bgfx down and, where supported, re-point Graphics::Device ---
    device.DisableRendering();

#if !defined(BABYLON_NATIVE_GRAPHICS_API_OPENGL)
    deviceB = Helpers::CreateDevice();
    ASSERT_NE(deviceB, nullptr);
    device.UpdateDevice(deviceB);
#endif

    // The next StartRenderingCurrentFrame (inside phase 2 below) triggers EnableRendering -> bgfx::init
    // on the restored device/context -> render-reset callback -> BJS _restoreEngineAfterContextLost ->
    // _rebuildGraphicsResources -> onContextRestoredObservable. External-source RT wrappers and
    // InternalTextures are skipped by the rebuild walks, leaving our wrapped RT intact and waiting
    // for updateWrappedNativeTexture below.

    // --- Phase 2: create a NEW texture on the restored device, call restoreTexture, render blue, readback ---
    device.StartRenderingCurrentFrame();

    // OpenGL object allocation targets the current context. StartRenderingCurrentFrame has made
    // bgfx's newly created context current, so the existing GL helper allocates in the replacement
    // context rather than the context that was destroyed above.
    auto nativeTexture2 = Helpers::CreateTexture(
        device.GetPlatformInfo().Device, TEX_SIZE, TEX_SIZE, 1, true);
    Babylon::Plugins::ExternalTexture externalTexture2{nativeTexture2};

    std::promise<void> restoreDone;
    loader.Dispatch([&externalTexture2, &restoreDone](Napi::Env env) {
        try
        {
            auto jsNewNativeTexture = externalTexture2.CreateForJavaScript(env);
            env.Global().Get("restoreTexture").As<Napi::Function>().Call({jsNewNativeTexture});
            restoreDone.set_value();
        }
        catch (...)
        {
            restoreDone.set_exception(std::current_exception());
        }
    });

    restoreDone.get_future().get();
    device.FinishRenderingCurrentFrame();

    // Render blue into restored RTT.
    device.StartRenderingCurrentFrame();

    std::promise<void> render2Done;
    loader.Dispatch([&render2Done](Napi::Env env) {
        auto jsPromise = env.Global().Get("renderFrame").As<Napi::Function>().Call({}).As<Napi::Promise>();
        auto jsOnFulfilled = Napi::Function::New(env, [&render2Done](const Napi::CallbackInfo&) {
            render2Done.set_value();
        });
        auto jsOnRejected = Napi::Function::New(env, [&render2Done](const Napi::CallbackInfo& info) {
            render2Done.set_exception(std::make_exception_ptr(
                std::runtime_error{Napi::GetErrorString(info[0].As<Napi::Error>())}));
        });
        jsPromise.Get("then").As<Napi::Function>().Call(jsPromise, {jsOnFulfilled, jsOnRejected});
    });

    render2Done.get_future().get();
    device.FinishRenderingCurrentFrame();

    auto pixels2 = Helpers::ReadPixels(device.GetPlatformInfo(), nativeTexture2, TEX_SIZE, TEX_SIZE);
    auto stats2 = ClassifyPixels(pixels2, TEX_SIZE, TEX_SIZE);

    std::cout << "[after restore] pureRed=" << stats2.pureRed
              << " pureBlue=" << stats2.pureBlue
              << " pureWhite=" << stats2.pureWhite
              << " other=" << stats2.other << std::endl;

    EXPECT_EQ(stats2.pureRed, 0u) << "After restore: red should be gone (color switched to blue).";
    EXPECT_GT(stats2.pureBlue, 100u) << "After restore: expected blue plane pixels.";

    externalTexture.reset();
#if !defined(BABYLON_NATIVE_GRAPHICS_API_OPENGL)
    Helpers::DestroyTexture(nativeTexture1);
#endif
    Helpers::DestroyTexture(nativeTexture2);
#endif
}
