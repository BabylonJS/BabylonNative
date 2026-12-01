#include <gtest/gtest.h>

#include <Babylon/AppRuntime.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Graphics/Texture.h>
#include <Babylon/Polyfills/Console.h>
#include <Babylon/Polyfills/Window.h>
#include <Babylon/Plugins/NativeEngine.h>
#include <Babylon/Plugins/ExternalTexture.h>
#include <napi/pointer.h>

#include "Helpers.h"

#include <chrono>
#include <cstdlib>
#include <exception>
#include <future>
#include <iostream>

extern Babylon::Graphics::Configuration g_deviceConfig;

TEST(ExternalTexture, Construction)
{
#ifdef SKIP_EXTERNAL_TEXTURE_TESTS
    GTEST_SKIP();
#else
    Babylon::Graphics::Device device{g_deviceConfig};

    device.StartRenderingCurrentFrame();

    auto nativeTexture = Helpers::CreateTexture(device.GetPlatformInfo().Device, 256, 256);
    Babylon::Plugins::ExternalTexture externalTexture{nativeTexture};
    Helpers::DestroyTexture(nativeTexture);

    EXPECT_EQ(externalTexture.Width(), 256u);
    EXPECT_EQ(externalTexture.Height(), 256u);

    device.FinishRenderingCurrentFrame();
#endif
}

TEST(ExternalTexture, RenderTargetOnlyImport)
{
#ifdef SKIP_EXTERNAL_TEXTURE_TESTS
    GTEST_SKIP();
#else
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    auto nativeTexture = Helpers::CreateOutputOnlyTexture(device.GetPlatformInfo().Device, 16, 16);
    using ExternalTexture = Babylon::Plugins::ExternalTexture;
    ExternalTexture externalTexture{nativeTexture, {}, ExternalTexture::Usage::RenderTargetOnly};
    Helpers::DestroyTexture(nativeTexture);

    EXPECT_EQ(externalTexture.Width(), 16u);
    EXPECT_EQ(externalTexture.Height(), 16u);

    auto sampledTexture = Helpers::CreateTexture(device.GetPlatformInfo().Device, 8, 8);
    EXPECT_THROW(externalTexture.Update(sampledTexture), std::runtime_error);
    Helpers::DestroyTexture(sampledTexture);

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
    ASSERT_NO_THROW(dispatchAndWait([&](Napi::Env env) {
        device.AddToJavaScript(env);
        auto value = externalTexture.CreateForJavaScript(env);
        auto* texture = value.As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
        EXPECT_NE(texture->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY, 0u);
        EXPECT_EQ(texture->Width(), 16u);
        env.Global().Set("_outputOnlyTestTexture", value);
    }));

    device.FinishRenderingCurrentFrame();
    device.StartRenderingCurrentFrame();
    auto replacement = Helpers::CreateOutputOnlyTexture(device.GetPlatformInfo().Device, 32, 32);
    externalTexture.Update(replacement);
    Helpers::DestroyTexture(replacement);
    EXPECT_EQ(externalTexture.Width(), 32u);
    EXPECT_EQ(externalTexture.Height(), 32u);

    ASSERT_NO_THROW(dispatchAndWait([&](Napi::Env env) {
        auto* texture = env.Global().Get("_outputOnlyTestTexture").As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
        EXPECT_NE(texture->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY, 0u);
        EXPECT_EQ(texture->Width(), 32u);
        EXPECT_THROW(texture->GenerateMipMaps(), std::runtime_error);
        texture->Dispose();
        env.Global().Set("_outputOnlyTestTexture", env.Undefined());
    }));

    device.FinishRenderingCurrentFrame();
#endif
}

TEST(ExternalTexture, CreateForJavaScript)
{
#ifdef SKIP_EXTERNAL_TEXTURE_TESTS
    GTEST_SKIP();
#else
    Babylon::Graphics::Device device{g_deviceConfig};

    device.StartRenderingCurrentFrame();

    auto nativeTexture = Helpers::CreateTexture(device.GetPlatformInfo().Device, 256, 256);
    Babylon::Plugins::ExternalTexture externalTexture{nativeTexture};
    Helpers::DestroyTexture(nativeTexture);

    std::promise<void> done{};

    Babylon::AppRuntime runtime{};
    runtime.Dispatch([&device, &done, externalTexture](Napi::Env env) {
        device.AddToJavaScript(env);

        Babylon::Polyfills::Console::Initialize(env, [](const char* message, auto) {
            std::cout << message << std::endl;
        });

        Babylon::Polyfills::Window::Initialize(env);

        Babylon::Plugins::NativeEngine::Initialize(env);

        auto jsTexture = externalTexture.CreateForJavaScript(env);
        EXPECT_TRUE(jsTexture.IsObject());

        done.set_value();
    });

    done.get_future().wait();

    device.FinishRenderingCurrentFrame();
#endif
}

TEST(ExternalTexture, Update)
{
#ifdef SKIP_EXTERNAL_TEXTURE_TESTS
    GTEST_SKIP();
#else
    Babylon::Graphics::Device device{g_deviceConfig};

    device.StartRenderingCurrentFrame();

    auto nativeTexture = Helpers::CreateTexture(device.GetPlatformInfo().Device, 256, 256);
    Babylon::Plugins::ExternalTexture externalTexture{nativeTexture};
    Helpers::DestroyTexture(nativeTexture);

    EXPECT_EQ(externalTexture.Width(), 256u);
    EXPECT_EQ(externalTexture.Height(), 256u);

    device.FinishRenderingCurrentFrame();

    // Update the external texture to point at a new native texture with different dimensions.
    device.StartRenderingCurrentFrame();

    auto nativeTexture2 = Helpers::CreateTexture(device.GetPlatformInfo().Device, 128, 128);
    externalTexture.Update(nativeTexture2);
    Helpers::DestroyTexture(nativeTexture2);

    EXPECT_EQ(externalTexture.Width(), 128u);
    EXPECT_EQ(externalTexture.Height(), 128u);

    device.FinishRenderingCurrentFrame();
#endif
}

TEST(ExternalTexture, AddToContextAsyncAndUpdate)
{
#ifdef SKIP_EXTERNAL_TEXTURE_TESTS
    GTEST_SKIP();
#else
    Babylon::Graphics::Device device{g_deviceConfig};

    device.StartRenderingCurrentFrame();

    auto nativeTexture = Helpers::CreateTexture(device.GetPlatformInfo().Device, 256, 256);
    Babylon::Plugins::ExternalTexture externalTexture{nativeTexture};
    Helpers::DestroyTexture(nativeTexture);

    std::promise<void> addToContext{};
    std::promise<void> promiseResolved{};

    Babylon::AppRuntime runtime{};
    runtime.Dispatch([&device, &addToContext, &promiseResolved, externalTexture](Napi::Env env) {
        device.AddToJavaScript(env);

        Babylon::Polyfills::Console::Initialize(env, [](const char* message, auto) {
            std::cout << message << std::endl;
        });

        Babylon::Polyfills::Window::Initialize(env);

        Babylon::Plugins::NativeEngine::Initialize(env);

        auto jsPromise = externalTexture.AddToContextAsync(env);
        addToContext.set_value();

        auto jsOnFulfilled = Napi::Function::New(env, [&promiseResolved](const Napi::CallbackInfo& info) {
            promiseResolved.set_value();
        });

        auto jsOnRejected = Napi::Function::New(env, [&promiseResolved](const Napi::CallbackInfo& info) {
            promiseResolved.set_exception(std::make_exception_ptr(info[0].As<Napi::Error>()));
        });

        jsPromise.Get("then").As<Napi::Function>().Call(jsPromise, {jsOnFulfilled, jsOnRejected});
    });

    // Wait for AddToContextAsync to be called.
    addToContext.get_future().wait();

    // Close the frame in which the deprecated shim's synchronous CreateForJavaScript ran.
    device.FinishRenderingCurrentFrame();

    // Wait for promise to resolve.
    promiseResolved.get_future().wait();

    // Start a new frame.
    device.StartRenderingCurrentFrame();

    // Update the external texture to a new texture.
    auto nativeTexture2 = Helpers::CreateTexture(device.GetPlatformInfo().Device, 256, 256);
    externalTexture.Update(nativeTexture2);
    Helpers::DestroyTexture(nativeTexture2);

    device.FinishRenderingCurrentFrame();
#endif
}

TEST(ExternalTexture, AddToContextAsyncWithLayerIndex)
{
#if defined(SKIP_EXTERNAL_TEXTURE_TESTS) || defined(SKIP_EXTERNAL_TEXTURE_ARRAY_TESTS)
    GTEST_SKIP();
#else
    Babylon::Graphics::Device device{g_deviceConfig};

    device.StartRenderingCurrentFrame();

    // Array texture (3 layers) so a non-zero layer index is valid.
    auto nativeTexture = Helpers::CreateTexture(device.GetPlatformInfo().Device, 256, 256, 3);
    Babylon::Plugins::ExternalTexture externalTexture{nativeTexture};
    Helpers::DestroyTexture(nativeTexture);

    std::promise<void> addToContext{};
    std::promise<void> promiseResolved{};

    Babylon::AppRuntime runtime{};
    runtime.Dispatch([&device, &addToContext, &promiseResolved, externalTexture](Napi::Env env) {
        device.AddToJavaScript(env);

        Babylon::Polyfills::Console::Initialize(env, [](const char* message, auto) {
            std::cout << message << std::endl;
        });

        Babylon::Polyfills::Window::Initialize(env);

        Babylon::Plugins::NativeEngine::Initialize(env);

        // Backwards-compat: the deprecated AddToContextAsync must still accept a layer
        // index and forward it to CreateForJavaScript (views only that array slice).
        auto jsPromise = externalTexture.AddToContextAsync(env, 1);
        addToContext.set_value();

        auto jsOnFulfilled = Napi::Function::New(env, [&promiseResolved](const Napi::CallbackInfo& info) {
            promiseResolved.set_value();
        });

        auto jsOnRejected = Napi::Function::New(env, [&promiseResolved](const Napi::CallbackInfo& info) {
            promiseResolved.set_exception(std::make_exception_ptr(info[0].As<Napi::Error>()));
        });

        jsPromise.Get("then").As<Napi::Function>().Call(jsPromise, {jsOnFulfilled, jsOnRejected});
    });

    // Wait for AddToContextAsync to be called.
    addToContext.get_future().wait();

    // Close the frame in which the deprecated shim's synchronous CreateForJavaScript ran.
    device.FinishRenderingCurrentFrame();

    // get() (not wait()) so a rejected promise rethrows and fails the test.
    EXPECT_NO_THROW(promiseResolved.get_future().get());
#endif
}
