#include <gtest/gtest.h>

#include <Babylon/AppRuntime.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Graphics/DeviceContext.h>
#include <Babylon/Graphics/FrameBuffer.h>
#include <Babylon/Graphics/Texture.h>
#include <Babylon/Polyfills/Console.h>
#include <Babylon/Polyfills/Window.h>
#include <Babylon/Plugins/NativeEngine.h>
#include <Babylon/Plugins/ExternalTexture.h>
#include <Babylon/ScriptLoader.h>
#include <napi/pointer.h>

#include "Helpers.h"
#ifdef HAS_RENDERDOC
#include "RenderDoc.h"
#endif

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <future>
#include <iostream>
#include <stdexcept>

extern Babylon::Graphics::Configuration g_deviceConfig;

TEST(ExternalTexture, RenderTargetImportDetectsCapabilities)
{
#ifdef SKIP_EXTERNAL_TEXTURE_TESTS
    GTEST_SKIP();
#else
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    auto nativeTexture = Helpers::CreateOutputOnlyTexture(device.GetPlatformInfo().Device, 16, 16);
    using ExternalTexture = Babylon::Plugins::ExternalTexture;
    ExternalTexture externalTexture{nativeTexture};
    Helpers::DestroyTexture(nativeTexture);

    EXPECT_EQ(externalTexture.Width(), 16u);
    EXPECT_EQ(externalTexture.Height(), 16u);

    const bool outputOnly = bgfx::getRendererType() == bgfx::RendererType::Direct3D11 ||
                            bgfx::getRendererType() == bgfx::RendererType::Metal;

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
        EXPECT_EQ((texture->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY) != 0, outputOnly);
        EXPECT_NE(texture->Flags() & BGFX_TEXTURE_RT, 0u);
        EXPECT_EQ(texture->Width(), 16u);
        env.Global().Set("_outputOnlyTestTexture", value);
    }));

    device.FinishRenderingCurrentFrame();
    device.StartRenderingCurrentFrame();
    auto sampledTexture = Helpers::CreateTexture(device.GetPlatformInfo().Device, 8, 8);
    externalTexture.Update(sampledTexture);
    Helpers::DestroyTexture(sampledTexture);
    ASSERT_NO_THROW(dispatchAndWait([&](Napi::Env env) {
        auto* texture = env.Global().Get("_outputOnlyTestTexture").As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
        EXPECT_EQ(texture->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY, 0u);
        EXPECT_EQ(texture->Flags() & BGFX_TEXTURE_RT, 0u);
        EXPECT_EQ(texture->Width(), 8u);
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
        EXPECT_EQ((texture->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY) != 0, outputOnly);
        EXPECT_NE(texture->Flags() & BGFX_TEXTURE_RT, 0u);
        EXPECT_EQ(texture->Width(), 32u);
        if (outputOnly)
        {
            EXPECT_THROW(texture->GenerateMipMaps(), std::runtime_error);
        }
        texture->Dispose();
        env.Global().Set("_outputOnlyTestTexture", env.Undefined());
    }));

    device.FinishRenderingCurrentFrame();
#endif
}

TEST(ExternalTexture, RenderTargetClearAndReplace)
{
#if defined(SKIP_EXTERNAL_TEXTURE_TESTS)
    GTEST_SKIP();
#else
    constexpr uint16_t size = 16;
    Babylon::Graphics::Device device{g_deviceConfig};
    Babylon::AppRuntime runtime{};
    device.StartRenderingCurrentFrame();
    auto nativeTexture = Helpers::CreateOutputOnlyTexture(device.GetPlatformInfo().Device, size, size);
    using ExternalTexture = Babylon::Plugins::ExternalTexture;
    ExternalTexture externalTexture{nativeTexture};

    for (int iteration = 0; iteration < 2; ++iteration)
    {
        if (iteration != 0)
        {
            device.StartRenderingCurrentFrame();
            auto replacement = Helpers::CreateOutputOnlyTexture(device.GetPlatformInfo().Device, size, size);
            externalTexture.Update(replacement);
            Helpers::DestroyTexture(nativeTexture);
            nativeTexture = replacement;
        }

        std::promise<void> completed;
        auto future = completed.get_future();
        runtime.Dispatch([&](Napi::Env env) {
            try
            {
                device.AddToJavaScript(env);
                auto value = externalTexture.CreateForJavaScript(env);
                auto* texture = value.As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
                auto& context = Babylon::Graphics::DeviceContext::GetFromJavaScript(env);
                auto scope = context.AcquireFrameCompletionScope();
                bgfx::Attachment attachment{};
                attachment.init(texture->Handle(), bgfx::Access::Write, 0, 1, 0, BGFX_ATTACHMENT_NONE);
                auto handle = bgfx::createFrameBuffer(1, &attachment);
                if (!bgfx::isValid(handle))
                {
                    throw std::runtime_error{"Failed to create a framebuffer for the external texture"};
                }
                Babylon::Graphics::FrameBuffer framebuffer{context, handle, size, size, false, false, false};
                framebuffer.Clear(*context.GetActiveEncoder(), BGFX_CLEAR_COLOR,
                    iteration == 0 ? 1.0f : 0.0f, iteration == 0 ? 0.0f : 1.0f, 0.0f, 1.0f, 1.0f, 0);
                framebuffer.Dispose();
                texture->Dispose();
                completed.set_value();
            }
            catch (...)
            {
                completed.set_exception(std::current_exception());
            }
        });
        if (future.wait_for(std::chrono::seconds{30}) != std::future_status::ready)
        {
            ADD_FAILURE() << "Timed out rendering into the external texture";
            std::quick_exit(EXIT_FAILURE);
        }
        ASSERT_NO_THROW(future.get());
        device.FinishRenderingCurrentFrame();

        auto pixels = Helpers::ReadPixels(device.GetPlatformInfo(), nativeTexture, size, size);
        ASSERT_EQ(pixels.size(), size * size * 4u);
        size_t matchingPixels = 0;
        for (size_t i = 0; i < pixels.size(); i += 4)
        {
            if (pixels[i] == (iteration == 0 ? 255 : 0) &&
                pixels[i + 1] == (iteration == 0 ? 0 : 255) &&
                pixels[i + 2] == 0 && pixels[i + 3] == 255)
            {
                ++matchingPixels;
            }
        }
        EXPECT_EQ(matchingPixels, size * size);
    }

    Helpers::DestroyTexture(nativeTexture);
#endif
}

#if (!defined(SKIP_EXTERNAL_TEXTURE_TESTS) || defined(RUN_EXTERNAL_TEXTURE_ARRAY_TESTS)) && !defined(SKIP_RENDER_TESTS) && !defined(SKIP_EXTERNAL_TEXTURE_ARRAY_TESTS)
// Renders each slice of a three-slice texture array into an output texture and checks its color.
// If selectLayer is false, the whole array is bound to a sampler2DArray and the shader picks the
// slice. If it is true, each slice is wrapped on its own with a layerIndex and sampled through a
// sampler2D, the way a host binds one plane of an NV12 array.
enum class TextureArrayUpdate
{
    None,
    Replace,
    RejectMissingLayer,
};
static void RenderTextureArraySlices(bool selectLayer, TextureArrayUpdate update = TextureArrayUpdate::None);
#endif

TEST(ExternalTexture, RenderTextureArray)
{
#if (defined(SKIP_EXTERNAL_TEXTURE_TESTS) && !defined(RUN_EXTERNAL_TEXTURE_ARRAY_TESTS)) || defined(SKIP_RENDER_TESTS) || defined(SKIP_EXTERNAL_TEXTURE_ARRAY_TESTS)
    GTEST_SKIP();
#else
    RenderTextureArraySlices(false);
#endif
}

TEST(ExternalTexture, RenderTextureArrayLayerIndex)
{
#if (defined(SKIP_EXTERNAL_TEXTURE_TESTS) && !defined(RUN_EXTERNAL_TEXTURE_ARRAY_TESTS)) || defined(SKIP_RENDER_TESTS) || defined(SKIP_EXTERNAL_TEXTURE_ARRAY_TESTS)
    GTEST_SKIP();
#else
    RenderTextureArraySlices(true);
#endif
}

TEST(ExternalTexture, RenderTextureArrayLayerIndicesSurviveUpdate)
{
#if (defined(SKIP_EXTERNAL_TEXTURE_TESTS) && !defined(RUN_EXTERNAL_TEXTURE_ARRAY_TESTS)) || defined(SKIP_RENDER_TESTS) || defined(SKIP_EXTERNAL_TEXTURE_ARRAY_TESTS)
    GTEST_SKIP();
#else
    RenderTextureArraySlices(true, TextureArrayUpdate::Replace);
#endif
}

TEST(ExternalTexture, RenderTextureArrayRejectsReplacementMissingSelectedLayer)
{
#if (defined(SKIP_EXTERNAL_TEXTURE_TESTS) && !defined(RUN_EXTERNAL_TEXTURE_ARRAY_TESTS)) || defined(SKIP_RENDER_TESTS) || defined(SKIP_EXTERNAL_TEXTURE_ARRAY_TESTS)
    GTEST_SKIP();
#else
    RenderTextureArraySlices(true, TextureArrayUpdate::RejectMissingLayer);
#endif
}

#if (!defined(SKIP_EXTERNAL_TEXTURE_TESTS) || defined(RUN_EXTERNAL_TEXTURE_ARRAY_TESTS)) && !defined(SKIP_RENDER_TESTS) && !defined(SKIP_EXTERNAL_TEXTURE_ARRAY_TESTS)
static void RenderTextureArraySlices(bool selectLayer, TextureArrayUpdate update)
{
    constexpr uint32_t TEX_SIZE = 64;
    constexpr uint32_t SLICE_COUNT = 3;
    constexpr uint32_t REPLACEMENT_SLICE_COUNT = 2;
    const uint32_t sliceCount = update == TextureArrayUpdate::Replace ? REPLACEMENT_SLICE_COUNT : SLICE_COUNT;
    const bool updateAfterWrapping = update != TextureArrayUpdate::None;

    const Helpers::Color sliceColors[SLICE_COUNT] = {
        {255, 0, 0, 255},
        {0, 255, 0, 255},
        {0, 0, 255, 255},
    };
    const Helpers::Color replacementSliceColors[SLICE_COUNT] = {
        {0, 0, 255, 255},
        {255, 255, 0, 255},
        {255, 0, 255, 255},
    };

#ifdef HAS_RENDERDOC
    RenderDoc::Init();
#endif

    Babylon::Graphics::Device device{g_deviceConfig};

    device.StartRenderingCurrentFrame();

    auto inputTexture = Helpers::CreateTextureArrayWithData(
        device.GetPlatformInfo().Device, TEX_SIZE, TEX_SIZE, sliceColors, sliceCount);
    Babylon::Plugins::ExternalTexture inputExternalTexture{inputTexture};

    auto outputTexture = Helpers::CreateTexture(
        device.GetPlatformInfo().Device, TEX_SIZE, TEX_SIZE, 1, true);
    Babylon::Plugins::ExternalTexture outputExternalTexture{outputTexture};

    std::promise<void> startupDone;

    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [](const Napi::Error& error) {
        std::cerr << "[Uncaught Error] " << Napi::GetErrorString(error) << std::endl;
        std::cerr.flush();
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
    loader.LoadScript("app:///Assets/tests.externalTexture.render.js");

    loader.Dispatch([&inputExternalTexture, &outputExternalTexture, &startupDone, sliceCount, updateAfterWrapping](Napi::Env env) {
        auto jsInput = inputExternalTexture.CreateForJavaScript(env);
        auto jsOutput = outputExternalTexture.CreateForJavaScript(env);
        env.Global().Get("startup").As<Napi::Function>().Call({
            jsInput,
            jsOutput,
            Napi::Number::New(env, TEX_SIZE),
            Napi::Number::New(env, TEX_SIZE),
        });
        if (updateAfterWrapping)
        {
            auto layers = Napi::Array::New(env, sliceCount);
            for (uint32_t sliceIndex = 0; sliceIndex < sliceCount; ++sliceIndex)
            {
                layers.Set(sliceIndex, inputExternalTexture.CreateForJavaScript(env, static_cast<uint16_t>(sliceIndex)));
            }
            env.Global().Set("_externalTextureLayers", layers);
        }
        startupDone.set_value();
    });

    startupDone.get_future().wait();

    device.FinishRenderingCurrentFrame();

    if (updateAfterWrapping)
    {
        device.StartRenderingCurrentFrame();
        auto replacementInputTexture = Helpers::CreateTextureArrayWithData(
            device.GetPlatformInfo().Device, TEX_SIZE, TEX_SIZE, replacementSliceColors, REPLACEMENT_SLICE_COUNT);
        if (update == TextureArrayUpdate::RejectMissingLayer)
        {
            EXPECT_THROW(inputExternalTexture.Update(replacementInputTexture, {}, 0), std::runtime_error);
        }
        else
        {
            EXPECT_NO_THROW(inputExternalTexture.Update(replacementInputTexture, {}, 0));
        }
        Helpers::DestroyTexture(replacementInputTexture);
        device.FinishRenderingCurrentFrame();
    }

    for (uint32_t sliceIndex = 0; sliceIndex < sliceCount; ++sliceIndex)
    {
#ifdef HAS_RENDERDOC
        RenderDoc::StartFrameCapture(device.GetPlatformInfo().Device);
#endif

        device.StartRenderingCurrentFrame();

        std::promise<void> renderDone;

        loader.Dispatch([sliceIndex, selectLayer, updateAfterWrapping, &inputExternalTexture, &renderDone](Napi::Env env) {
            const Napi::Value argument = !selectLayer
                                             ? Napi::Value{Napi::Number::New(env, sliceIndex)}
                                         : updateAfterWrapping
                                             ? env.Global().Get("_externalTextureLayers").As<Napi::Array>().Get(sliceIndex)
                                             : inputExternalTexture.CreateForJavaScript(env, static_cast<uint16_t>(sliceIndex));
            auto jsPromise = env.Global().Get(selectLayer ? "renderLayer" : "renderSlice").As<Napi::Function>().Call({argument}).As<Napi::Promise>();

            auto jsOnFulfilled = Napi::Function::New(env, [&renderDone](const Napi::CallbackInfo&) {
                renderDone.set_value();
            });

            auto jsOnRejected = Napi::Function::New(env, [&renderDone](const Napi::CallbackInfo& info) {
                renderDone.set_exception(std::make_exception_ptr(
                    std::runtime_error{Napi::GetErrorString(info[0].As<Napi::Error>())}));
            });

            jsPromise.Get("then").As<Napi::Function>().Call(jsPromise, {jsOnFulfilled, jsOnRejected});
        });

        auto renderFuture = renderDone.get_future();
        ASSERT_EQ(renderFuture.wait_for(std::chrono::seconds(30)), std::future_status::ready)
            << "Slice " << sliceIndex << ": renderSlice timed out";
        ASSERT_NO_THROW(renderFuture.get()) << "Slice " << sliceIndex << ": renderSlice rejected";

        device.FinishRenderingCurrentFrame();

#ifdef HAS_RENDERDOC
        RenderDoc::StopFrameCapture(device.GetPlatformInfo().Device);
#endif

        auto pixels = Helpers::ReadPixels(
            device.GetPlatformInfo(), outputTexture, TEX_SIZE, TEX_SIZE);

        const auto& expected = update == TextureArrayUpdate::Replace ? replacementSliceColors[sliceIndex] : sliceColors[sliceIndex];
        uint32_t matchCount = 0;
        const uint32_t totalPixels = TEX_SIZE * TEX_SIZE;

        for (uint32_t i = 0; i < 5 && i < totalPixels; ++i)
        {
            std::cout << "  pixel[" << i << "] = ("
                      << static_cast<int>(pixels[i * 4 + 0]) << ", "
                      << static_cast<int>(pixels[i * 4 + 1]) << ", "
                      << static_cast<int>(pixels[i * 4 + 2]) << ", "
                      << static_cast<int>(pixels[i * 4 + 3]) << ")" << std::endl;
        }

        for (uint32_t i = 0; i < totalPixels; ++i)
        {
            const uint8_t r = pixels[i * 4 + 0];
            const uint8_t g = pixels[i * 4 + 1];
            const uint8_t b = pixels[i * 4 + 2];

            if (std::abs(static_cast<int>(r) - expected.R) < 2 &&
                std::abs(static_cast<int>(g) - expected.G) < 2 &&
                std::abs(static_cast<int>(b) - expected.B) < 2)
            {
                ++matchCount;
            }
        }

        const double matchPercent =
            static_cast<double>(matchCount) / totalPixels * 100.0;

        std::cout << "Slice " << sliceIndex << ": " << matchCount << "/"
                  << totalPixels << " pixels match (" << matchPercent << "%)"
                  << std::endl;

        EXPECT_EQ(matchPercent, 100.0)
            << "Slice " << sliceIndex << ": expected ("
            << static_cast<int>(expected.R) << ", "
            << static_cast<int>(expected.G) << ", "
            << static_cast<int>(expected.B) << ") but only "
            << matchPercent << "% of pixels matched";
    }

    Helpers::DestroyTexture(outputTexture);
    Helpers::DestroyTexture(inputTexture);
}
#endif
