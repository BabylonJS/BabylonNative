#include <gtest/gtest.h>

#include <Babylon/AppRuntime.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Graphics/DeviceContext.h>
#include <Babylon/Graphics/FrameBuffer.h>
#include <Babylon/Graphics/Texture.h>
#include <Babylon/Plugins/ExternalTexture.h>
#include <Babylon/Plugins/NativeEngine.h>
#include <Babylon/Polyfills/Console.h>
#include <Babylon/Polyfills/Window.h>
#include <Babylon/ScriptLoader.h>
#include <napi/pointer.h>
#include <winrt/base.h>

#include "Helpers.h"

#include <Windows.h>
#include <dxgi1_3.h>

#include <array>
#include <chrono>
#include <cstdlib>
#include <future>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <type_traits>

extern Babylon::Graphics::Configuration g_deviceConfig;

namespace
{
    using ExternalTexture = Babylon::Plugins::ExternalTexture;

    Babylon::Graphics::DeviceContext& InitializeRuntime(Babylon::Graphics::Device& device, Babylon::AppRuntime& runtime);

    winrt::com_ptr<ID3D11Device> CreateD3D11Device()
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

    template<typename Dispatcher, typename Callback>
    void DispatchAndWait(Dispatcher& dispatcher, Callback&& callback)
    {
        std::promise<void> completed;
        auto future = completed.get_future();
        dispatcher.Dispatch([&](Napi::Env env) {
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
            std::quick_exit(1);
        }
        future.get();
    }

    winrt::com_ptr<ID3D11Texture2D> CreateNativeTexture(ID3D11Device* device, uint32_t width,
        uint32_t height, uint32_t bindFlags, uint32_t mipLevels = 1, uint32_t samples = 1,
        const D3D11_SUBRESOURCE_DATA* data = nullptr)
    {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = mipLevels;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = samples;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = bindFlags;
        winrt::com_ptr<ID3D11Texture2D> texture;
        winrt::check_hresult(device->CreateTexture2D(&desc, data, texture.put()));
        return texture;
    }

    winrt::com_ptr<IDXGISwapChain1> CreateOutputSwapChain(ID3D11Device* device, HWND window, bool waitable)
    {
        winrt::com_ptr<IDXGIDevice> dxgiDevice;
        winrt::check_hresult(device->QueryInterface(__uuidof(IDXGIDevice), dxgiDevice.put_void()));
        winrt::com_ptr<IDXGIAdapter> adapter;
        winrt::check_hresult(dxgiDevice->GetAdapter(adapter.put()));
        winrt::com_ptr<IDXGIFactory2> factory;
        winrt::check_hresult(adapter->GetParent(__uuidof(IDXGIFactory2), factory.put_void()));

        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = 32;
        desc.Height = 24;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        desc.Flags = waitable ? DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT : 0;

        winrt::com_ptr<IDXGISwapChain1> swapChain;
        winrt::check_hresult(factory->CreateSwapChainForHwnd(device, window, &desc, nullptr, nullptr, swapChain.put()));
        return swapChain;
    }

    TEST(ExternalTextureD3D11, CapabilityDetectionAndWrappedUpdates)
    {
        Babylon::Graphics::Device device{g_deviceConfig};
        Babylon::AppRuntime runtime{};
        device.StartRenderingCurrentFrame();
        InitializeRuntime(device, runtime);
        auto* nativeDevice = device.GetPlatformInfo().Device;

        auto sampled = CreateNativeTexture(nativeDevice, 8, 8, D3D11_BIND_SHADER_RESOURCE);
        auto output = CreateNativeTexture(nativeDevice, 8, 8, D3D11_BIND_RENDER_TARGET);
        auto replacement = CreateNativeTexture(nativeDevice, 16, 16, D3D11_BIND_RENDER_TARGET, 5);
        auto sampledAndOutput = CreateNativeTexture(nativeDevice, 16, 16,
            D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
        auto unsupported = CreateNativeTexture(nativeDevice, 8, 8, 0);

        EXPECT_THROW((ExternalTexture{unsupported.get()}), std::runtime_error);

        ExternalTexture external{output.get()};
        DispatchAndWait(runtime, [&](Napi::Env env) {
            Babylon::Plugins::NativeEngine::Initialize(env);
            const auto engine = env.Global().Get("_native").As<Napi::Object>().Get("Engine").As<Napi::Function>().New({});
            env.Global().Set("_externalUsageEngine", engine);
            env.Global().Set("_externalUsageA", external.CreateForJavaScript(env));
            env.Global().Set("_externalUsageB", external.CreateForJavaScript(env));

            auto* first = env.Global().Get("_externalUsageA").As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
            auto* second = env.Global().Get("_externalUsageB").As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
            EXPECT_NE(first->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY, 0u);
            EXPECT_NE(second->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY, 0u);
            EXPECT_EQ(first->Width(), 8);

            const auto result = Napi::Eval(env, R"(
                (function(engine, texture) {
                    const stream = new _native.NativeDataStream(function() {});
                    engine.setCommandDataStream({_nativeDataStream: stream});
                    const framebuffer = engine.createFrameBuffer(texture, 8, 8, false, false);
                    const words = new Uint32Array([..._native.Engine.COMMAND_DELETEFRAMEBUFFER, ...framebuffer]);
                    stream.writeBuffer(words.buffer, words.length);
                    engine.submitCommands();
                    return "ok";
                })
            )",
                "external-output-single-mip.js")
                                    .As<Napi::Function>()
                                    .Call({engine, env.Global().Get("_externalUsageA")});
            EXPECT_EQ(result.As<Napi::String>().Utf8Value(), "ok");
        });

        external.Update(replacement.get());
        EXPECT_EQ(external.Width(), 16u);
        EXPECT_EQ(external.Height(), 16u);
        EXPECT_EQ(external.Get(), replacement.get());

        DispatchAndWait(runtime, [&](Napi::Env env) {
            auto* first = env.Global().Get("_externalUsageA").As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
            auto* second = env.Global().Get("_externalUsageB").As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
            EXPECT_EQ(first->Width(), 16);
            EXPECT_EQ(second->Width(), 16);
            EXPECT_NE(first->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY, 0u);
            EXPECT_NE(second->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY, 0u);
            EXPECT_THROW(first->GenerateMipMaps(), std::runtime_error);

            const auto message = Napi::Eval(env, R"(
                (function(engine, texture) {
                    try {
                        engine.createFrameBuffer(texture, 16, 16, false, false);
                        return "no error";
                    } catch (error) {
                        return error.message;
                    }
                })
            )",
                "external-output-auto-mips.js")
                                     .As<Napi::Function>()
                                     .Call(
                                         {env.Global().Get("_externalUsageEngine"), env.Global().Get("_externalUsageA")});
            EXPECT_EQ(message.As<Napi::String>().Utf8Value(), "Cannot generate mipmaps for a render-target-only texture");

            const auto multiMessage = Napi::Eval(env, R"(
                (function(engine, texture) {
                    try {
                        engine.createMultiFrameBuffer([texture], 16, 16, false, false);
                        return "no error";
                    } catch (error) {
                        return error.message;
                    }
                })
            )",
                "external-output-multi-auto-mips.js")
                                          .As<Napi::Function>()
                                          .Call(
                                              {env.Global().Get("_externalUsageEngine"), env.Global().Get("_externalUsageA")});
            EXPECT_EQ(multiMessage.As<Napi::String>().Utf8Value(), "Cannot generate mipmaps for a render-target-only texture");

            const auto framebuffer = env.Global().Get("_externalUsageEngine").As<Napi::Object>().Get("createFrameBuffer").As<Napi::Function>().Call(env.Global().Get("_externalUsageEngine"), {env.Global().Get("_externalUsageA"), Napi::Number::New(env, 16), Napi::Number::New(env, 16), Napi::Boolean::New(env, false), Napi::Boolean::New(env, false), Napi::Number::New(env, 1), Napi::Number::New(env, 0), Napi::Number::New(env, 0), Napi::Boolean::New(env, false)});
            framebuffer.As<Napi::Pointer<Babylon::Graphics::FrameBuffer>>().Get()->Dispose();
        });

        EXPECT_THROW(external.Update(unsupported.get()), std::runtime_error);
        EXPECT_EQ(external.Get(), replacement.get());
        EXPECT_EQ(external.Width(), 16u);
        DispatchAndWait(runtime, [&](Napi::Env env) {
            auto* texture = env.Global().Get("_externalUsageA").As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
            EXPECT_EQ(texture->Width(), 16);
            EXPECT_NE(texture->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY, 0u);
        });

        external.Update(sampled.get());
        DispatchAndWait(runtime, [&](Napi::Env env) {
            auto* first = env.Global().Get("_externalUsageA").As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
            auto* second = env.Global().Get("_externalUsageB").As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
            EXPECT_EQ(first->Width(), 8);
            EXPECT_EQ(second->Width(), 8);
            EXPECT_EQ(first->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY, 0u);
            EXPECT_EQ(second->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY, 0u);
            EXPECT_EQ(first->Flags() & BGFX_TEXTURE_RT, 0u);
        });
        external.Update(sampledAndOutput.get());
        DispatchAndWait(runtime, [&](Napi::Env env) {
            auto* first = env.Global().Get("_externalUsageA").As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
            auto* second = env.Global().Get("_externalUsageB").As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
            EXPECT_EQ(first->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY, 0u);
            EXPECT_EQ(second->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY, 0u);
            EXPECT_NE(first->Flags() & BGFX_TEXTURE_RT, 0u);
            first->Dispose();
        });
        external.Update(output.get());
        DispatchAndWait(runtime, [&](Napi::Env env) {
            auto* first = env.Global().Get("_externalUsageA").As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
            auto* second = env.Global().Get("_externalUsageB").As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
            EXPECT_FALSE(first->IsValid());
            EXPECT_EQ(second->Width(), 8);
            EXPECT_NE(second->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY, 0u);
            second->Dispose();
            const auto engine = env.Global().Get("_externalUsageEngine").As<Napi::Object>();
            engine.Get("dispose").As<Napi::Function>().Call(engine, {});
            env.Global().Set("_externalUsageEngine", env.Undefined());
            env.Global().Set("_externalUsageA", env.Undefined());
            env.Global().Set("_externalUsageB", env.Undefined());
        });
        device.FinishRenderingCurrentFrame();
    }

    Babylon::Graphics::DeviceContext& InitializeRuntime(Babylon::Graphics::Device& device, Babylon::AppRuntime& runtime)
    {
        Babylon::Graphics::DeviceContext* context{};
        DispatchAndWait(runtime, [&](Napi::Env env) {
            device.AddToJavaScript(env);
            context = &Babylon::Graphics::DeviceContext::GetFromJavaScript(env);
        });
        return *context;
    }

    void ClearWrappedTexture(Babylon::AppRuntime& runtime, ExternalTexture& externalTexture,
        uint16_t width, uint16_t height, const std::array<float, 4>& color)
    {
        std::promise<void> completed;
        auto future = completed.get_future();
        runtime.Dispatch([&](Napi::Env env) {
            try
            {
                auto value = externalTexture.CreateForJavaScript(env);
                auto* texture = value.As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
                EXPECT_NE(texture->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY, 0u);
                EXPECT_EQ(texture->Flags() & BGFX_TEXTURE_MSAA_SAMPLE, 0u);

                auto& context = Babylon::Graphics::DeviceContext::GetFromJavaScript(env);
                auto scope = context.AcquireFrameCompletionScope();
                bgfx::Attachment attachment{};
                attachment.init(texture->Handle(), bgfx::Access::Write, 0, 1, 0, BGFX_ATTACHMENT_NONE);
                const auto handle = bgfx::createFrameBuffer(1, &attachment);
                if (!bgfx::isValid(handle))
                {
                    throw std::runtime_error{"Failed to create a framebuffer for the external texture"};
                }
                Babylon::Graphics::FrameBuffer frameBuffer{context, handle, width, height, false, false, false};
                frameBuffer.Clear(*context.GetActiveEncoder(), BGFX_CLEAR_COLOR,
                    color[0], color[1], color[2], color[3], 1.0f, 0);
                frameBuffer.Dispose();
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
            ADD_FAILURE() << "Timed out rendering into the wrapped swap-chain buffer";
            std::quick_exit(1);
        }
        future.get();
    }
}

TEST(ExternalTextureD3D11, RejectsUnmappedNativeFormat)
{
    auto d3dDevice = CreateD3D11Device();
    ASSERT_NE(d3dDevice.get(), nullptr);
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

TEST(ExternalTextureD3D11, OutputOnlyMultisampledRenderTarget)
{
    constexpr uint16_t size = 8;
    Babylon::Graphics::Device device{g_deviceConfig};
    Babylon::AppRuntime runtime{};
    device.StartRenderingCurrentFrame();
    auto* nativeDevice = device.GetPlatformInfo().Device;
    UINT qualityLevels{};
    ASSERT_HRESULT_SUCCEEDED(nativeDevice->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 4, &qualityLevels));
    if (qualityLevels == 0)
    {
        device.FinishRenderingCurrentFrame();
        GTEST_SKIP() << "Four-sample render targets are not supported";
    }

    InitializeRuntime(device, runtime);
    auto output = CreateNativeTexture(nativeDevice, size, size, D3D11_BIND_RENDER_TARGET, 1, 4);
    ExternalTexture external{output.get()};
    ClearWrappedTexture(runtime, external, size, size, {1.0f, 0.0f, 0.0f, 1.0f});
    device.FinishRenderingCurrentFrame();
    const auto pixels = Helpers::ReadPixels(device.GetPlatformInfo(), output.get(), size, size);
    ASSERT_EQ(pixels.size(), static_cast<size_t>(size) * size * 4);
    for (size_t index = 0; index < pixels.size(); index += 4)
    {
        if (pixels[index] != 255 || pixels[index + 1] != 0 || pixels[index + 2] != 0)
        {
            ADD_FAILURE() << "Unexpected multisampled pixel at " << index / 4;
            break;
        }
    }
}

TEST(ExternalTextureD3D11, OutputOnlySwapChainRenderResizeAndPresent)
{
#if defined(SKIP_EXTERNAL_TEXTURE_TESTS) || defined(SKIP_RENDER_TESTS) || defined(SKIP_EXTERNAL_TEXTURE_ARRAY_TESTS)
    GTEST_SKIP();
#else
    Babylon::Graphics::Device device{g_deviceConfig};
    Babylon::AppRuntime runtime{};
    device.StartRenderingCurrentFrame();
    auto& context = InitializeRuntime(device, runtime);
    constexpr std::array<Helpers::Color, 3> colors{{{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}}};
    winrt::com_ptr<ID3D11Resource> input;
    input.attach(Helpers::CreateTextureArrayWithData(device.GetPlatformInfo().Device, 4, 4,
        colors.data(), static_cast<uint32_t>(colors.size())));
    ExternalTexture inputExternal{input.get()};

    DispatchAndWait(runtime, [&](Napi::Env env) {
        env.Global().Set("globalThis", env.Global());
        Babylon::Polyfills::Console::Initialize(env, [](const char* message, auto) {
            std::cout << message << std::endl;
        });
        Babylon::Polyfills::Window::Initialize(env);
        Babylon::Plugins::NativeEngine::Initialize(env);
    });
    Babylon::ScriptLoader loader{runtime};
    loader.LoadScript("app:///Assets/babylon.es5.js");
    DispatchAndWait(loader, [&](Napi::Env env) {
        Napi::Eval(env, R"(
            (function(nativeInput) {
                const engine = new BABYLON.NativeEngine();
                delete engine.getCaps().parallelShaderCompile;
                const input = new BABYLON.ThinTexture(engine.wrapNativeTexture(nativeInput, false));
                const renderer = new BABYLON.EffectRenderer(engine);
                let resolveReady;
                let rejectReady;
                const ready = new Promise(function(resolve, reject) {
                    resolveReady = resolve;
                    rejectReady = reject;
                });
                const effect = new BABYLON.EffectWrapper({
                    engine: engine,
                    vertexShader: "attribute vec2 position; varying vec2 uv;\n" +
                        "void main() { uv = position * 0.5 + 0.5; gl_Position = vec4(position, 0.0, 1.0); }",
                    fragmentShader: "precision highp float; precision highp sampler2DArray;\n" +
                        "varying vec2 uv; uniform sampler2DArray source; uniform float slice;\n" +
                        "void main() { gl_FragColor = texture(source, vec3(uv, slice)); }",
                    samplers: ["source"],
                    uniforms: ["slice"],
                    onCompiled: resolveReady,
                    onError: function(effect, errors) { rejectReady(new Error(errors)); }
                });
                let slice = 0;
                effect.onApplyObservable.add(function() {
                    effect.effect.setTexture("source", input);
                    effect.effect.setFloat("slice", slice);
                });
                let internalTexture;
                let target;
                function release() {
                    if (target) {
                        target.dispose();
                        target = null;
                        internalTexture = null;
                    }
                }
                globalThis._outputSwapChain = {
                    ready: ready,
                    bind: function(texture, width, height) {
                        if (target) {
                            engine.updateWrappedNativeTexture(internalTexture, texture);
                            return "updated";
                        }
                        internalTexture = engine.wrapNativeTexture(texture, false);
                        target = engine.createRenderTargetTexture(
                            {width: width, height: height}, {colorAttachment: internalTexture, generateDepthBuffer: false});
                        target.setTexture(internalTexture);
                        return "wrapped";
                    },
                    render: function(index) {
                        if (!effect.isReady()) { throw new Error("Shader is not ready"); }
                        slice = index;
                        renderer.render(effect, target);
                    },
                    release: release,
                    dispose: function() {
                        release();
                        effect.dispose();
                        renderer.dispose();
                        input.dispose();
                        engine.dispose();
                    }
                };
            })
        )",
            "external-output-swap-chain.js")
            .As<Napi::Function>()
            .Call({inputExternal.CreateForJavaScript(env)});
    });
    std::promise<void> compiled;
    auto compiledFuture = compiled.get_future();
    DispatchAndWait(loader, [&](Napi::Env env) {
        const auto ready = env.Global().Get("_outputSwapChain").As<Napi::Object>().Get("ready").As<Napi::Promise>();
        const auto fulfilled = Napi::Function::New(env, [&](const Napi::CallbackInfo&) {
            compiled.set_value();
        });
        const auto rejected = Napi::Function::New(env, [&](const Napi::CallbackInfo& info) {
            compiled.set_exception(std::make_exception_ptr(
                std::runtime_error{Napi::GetErrorString(info[0].As<Napi::Error>())}));
        });
        ready.Get("then").As<Napi::Function>().Call(ready, {fulfilled, rejected});
    });
    if (compiledFuture.wait_for(std::chrono::seconds{30}) != std::future_status::ready)
    {
        ADD_FAILURE() << "Timed out compiling the swap-chain sampling shader";
        std::quick_exit(1);
    }
    ASSERT_NO_THROW(compiledFuture.get());
    device.FinishRenderingCurrentFrame();

    for (const bool waitable : {false, true})
    {
        SCOPED_TRACE(waitable ? "waitable swap chain" : "non-waitable swap chain");
        std::unique_ptr<std::remove_pointer_t<HWND>, decltype(&DestroyWindow)> window{
            CreateWindowExW(0, L"STATIC", L"External texture", WS_OVERLAPPEDWINDOW,
                0, 0, 64, 48, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr),
            &DestroyWindow};
        ASSERT_NE(window, nullptr);
        auto swapChain = CreateOutputSwapChain(device.GetPlatformInfo().Device, window.get(), waitable);
        std::unique_ptr<ExternalTexture> externalTexture;
        for (uint32_t iteration = 0; iteration < colors.size(); ++iteration)
        {
            SCOPED_TRACE(iteration);
            device.StartRenderingCurrentFrame();
            const uint16_t width = iteration < 2 ? 32 : 48;
            const uint16_t height = iteration < 2 ? 24 : 36;
            const auto& color = colors[iteration];
            const std::array<uint8_t, 4> expected{color.B, color.G, color.R, color.A};
            winrt::com_ptr<ID3D11Texture2D> backBuffer;
            ASSERT_HRESULT_SUCCEEDED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), backBuffer.put_void()));
            D3D11_TEXTURE2D_DESC desc{};
            backBuffer->GetDesc(&desc);
            ASSERT_NE(desc.BindFlags & D3D11_BIND_RENDER_TARGET, 0u);
            ASSERT_EQ(desc.BindFlags & D3D11_BIND_SHADER_RESOURCE, 0u);

            if (externalTexture)
            {
                externalTexture->Update(backBuffer.get());
            }
            else
            {
                externalTexture = std::make_unique<ExternalTexture>(backBuffer.get());
            }
            DispatchAndWait(loader, [&](Napi::Env env) {
                const auto test = env.Global().Get("_outputSwapChain").As<Napi::Object>();
                const auto value = externalTexture->CreateForJavaScript(env);
                auto* texture = value.As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
                EXPECT_NE(texture->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY, 0u);
                const auto result = test.Get("bind").As<Napi::Function>().Call(test,
                    {value, Napi::Number::New(env, width), Napi::Number::New(env, height)});
                EXPECT_EQ(result.As<Napi::String>().Utf8Value(), iteration == 1 ? "updated" : "wrapped");
                test.Get("render").As<Napi::Function>().Call(test, {Napi::Number::New(env, iteration)});
            });
            device.FinishRenderingCurrentFrame();

            const auto pixels = Helpers::ReadPixels(device.GetPlatformInfo(), backBuffer.get(), width, height);
            ASSERT_EQ(pixels.size(), static_cast<size_t>(width) * height * 4);
            for (size_t index = 0; index < pixels.size(); ++index)
            {
                if (pixels[index] != expected[index % expected.size()])
                {
                    ADD_FAILURE() << "Unexpected channel at byte " << index << ": " << unsigned(pixels[index]);
                    break;
                }
            }
            EXPECT_EQ(swapChain->Present(0, 0), S_OK);

            device.StartRenderingCurrentFrame();
            if (iteration != 0)
            {
                DispatchAndWait(loader, [&](Napi::Env env) {
                    const auto test = env.Global().Get("_outputSwapChain").As<Napi::Object>();
                    test.Get("release").As<Napi::Function>().Call(test, {});
                });
                externalTexture.reset();
            }
            backBuffer = nullptr;
            Babylon::Graphics::FrameBuffer defaultBuffer{context, BGFX_INVALID_HANDLE, 0, 0, true, true, true};
            defaultBuffer.Clear(*context.GetActiveEncoder(), BGFX_CLEAR_COLOR, 0, 0, 0, 1, 1, 0);
            device.FinishRenderingCurrentFrame();
            if (iteration == 1)
            {
                const UINT flags = waitable ? DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT : 0;
                ASSERT_HRESULT_SUCCEEDED(swapChain->ResizeBuffers(0, 48, 36, DXGI_FORMAT_UNKNOWN, flags));
            }
        }
        swapChain = nullptr;
    }

    device.StartRenderingCurrentFrame();
    DispatchAndWait(loader, [&](Napi::Env env) {
        const auto test = env.Global().Get("_outputSwapChain").As<Napi::Object>();
        test.Get("dispose").As<Napi::Function>().Call(test, {});
        env.Global().Set("_outputSwapChain", env.Undefined());
    });
    device.FinishRenderingCurrentFrame();
#endif
}

TEST(ExternalTextureD3D11, BabylonJsWrapsOutputOnlyRenderTarget)
{
#if defined(SKIP_EXTERNAL_TEXTURE_TESTS) || defined(SKIP_RENDER_TESTS) || defined(SKIP_EXTERNAL_TEXTURE_ARRAY_TESTS)
    GTEST_SKIP();
#else
    constexpr uint32_t size = 64;
    constexpr std::array<Helpers::Color, 3> colors{{{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}}};

    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    auto output = CreateNativeTexture(device.GetPlatformInfo().Device, size, size, D3D11_BIND_RENDER_TARGET);
    winrt::com_ptr<ID3D11Resource> input;
    input.attach(Helpers::CreateTextureArrayWithData(device.GetPlatformInfo().Device, size, size,
        colors.data(), static_cast<uint32_t>(colors.size())));
    ExternalTexture inputExternal{input.get()};
    ExternalTexture outputExternal{output.get()};

    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [](const Napi::Error& error) {
        std::cerr << "[Uncaught Error] " << Napi::GetErrorString(error) << std::endl;
    };
    Babylon::AppRuntime runtime{options};
    DispatchAndWait(runtime, [&](Napi::Env env) {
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
    DispatchAndWait(loader, [&](Napi::Env env) {
        env.Global().Get("startup").As<Napi::Function>().Call({inputExternal.CreateForJavaScript(env), outputExternal.CreateForJavaScript(env),
            Napi::Number::New(env, size), Napi::Number::New(env, size)});
    });
    device.FinishRenderingCurrentFrame();
    device.StartRenderingCurrentFrame();

    std::promise<void> rendered;
    auto future = rendered.get_future();
    loader.Dispatch([&](Napi::Env env) {
        try
        {
            const auto promise = env.Global().Get("renderSlice").As<Napi::Function>().Call({Napi::Number::New(env, 1)}).As<Napi::Promise>();
            const auto fulfilled = Napi::Function::New(env, [&](const Napi::CallbackInfo&) {
                rendered.set_value();
            });
            const auto rejected = Napi::Function::New(env, [&](const Napi::CallbackInfo& info) {
                rendered.set_exception(std::make_exception_ptr(
                    std::runtime_error{Napi::GetErrorString(info[0].As<Napi::Error>())}));
            });
            promise.Get("then").As<Napi::Function>().Call(promise, {fulfilled, rejected});
        }
        catch (...)
        {
            rendered.set_exception(std::current_exception());
        }
    });
    if (future.wait_for(std::chrono::seconds{30}) != std::future_status::ready)
    {
        ADD_FAILURE() << "Timed out rendering through Babylon.js";
        std::quick_exit(1);
    }
    ASSERT_NO_THROW(future.get());
    device.FinishRenderingCurrentFrame();

    const auto pixels = Helpers::ReadPixels(device.GetPlatformInfo(), output.get(), size, size);
    ASSERT_EQ(pixels.size(), static_cast<size_t>(size) * size * 4);
    for (size_t index = 0; index < pixels.size(); index += 4)
    {
        if (pixels[index] != 0 || pixels[index + 1] != 255 || pixels[index + 2] != 0)
        {
            ADD_FAILURE() << "Unexpected pixel at " << index / 4;
            break;
        }
    }
#endif
}

TEST(ExternalTextureD3D11, BabylonJsReplacementAndResize)
{
#if defined(SKIP_EXTERNAL_TEXTURE_TESTS) || defined(SKIP_RENDER_TESTS)
    GTEST_SKIP();
#else
    Babylon::Graphics::Device device{g_deviceConfig};
    Babylon::AppRuntime runtime{};
    device.StartRenderingCurrentFrame();
    auto* nativeDevice = device.GetPlatformInfo().Device;
    auto first = CreateNativeTexture(nativeDevice, 8, 8, D3D11_BIND_RENDER_TARGET);
    auto second = CreateNativeTexture(nativeDevice, 8, 8, D3D11_BIND_RENDER_TARGET);
    auto resized = CreateNativeTexture(nativeDevice, 12, 10, D3D11_BIND_RENDER_TARGET);
    ExternalTexture external{first.get()};

    DispatchAndWait(runtime, [&](Napi::Env env) {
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
    DispatchAndWait(loader, [&](Napi::Env env) {
        Napi::Eval(env, R"(
            (function(nativeTexture) {
                const engine = new BABYLON.NativeEngine();
                let internalTexture;
                let target;
                function wrap(texture, width, height) {
                    internalTexture = engine.wrapNativeTexture(texture, false);
                    target = engine.createRenderTargetTexture(
                        {width: width, height: height}, {colorAttachment: internalTexture, generateDepthBuffer: false});
                    target.setTexture(internalTexture);
                }
                wrap(nativeTexture, 8, 8);
                globalThis._outputReplacement = {
                    replace: function(texture, width, height) {
                        if (width === internalTexture.width && height === internalTexture.height) {
                            engine.updateWrappedNativeTexture(internalTexture, texture);
                            return "updated";
                        }
                        try {
                            engine.updateWrappedNativeTexture(internalTexture, texture);
                            throw new Error("Expected a size mismatch");
                        } catch (error) {
                            if (!/dimensions/.test(error.message)) {
                                throw error;
                            }
                        }
                        target.dispose();
                        wrap(texture, width, height);
                        return "rewrapped";
                    },
                    clear: function(red, green, blue) {
                        engine.bindFramebuffer(target);
                        engine.clear({r: red, g: green, b: blue, a: 1}, true, false, false);
                        engine.unBindFramebuffer(target);
                    },
                    dispose: function() {
                        target.dispose();
                        engine.dispose();
                    }
                };
            })
        )",
            "external-output-replacement.js")
            .As<Napi::Function>()
            .Call({external.CreateForJavaScript(env)});
    });
    device.FinishRenderingCurrentFrame();

    const std::array<ID3D11Texture2D*, 3> outputs{first.get(), second.get(), resized.get()};
    constexpr std::array<uint16_t, 3> widths{8, 8, 12};
    constexpr std::array<uint16_t, 3> heights{8, 8, 10};
    constexpr std::array<std::array<uint8_t, 4>, 3> colors{{{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}}};

    for (size_t index = 0; index < outputs.size(); ++index)
    {
        device.StartRenderingCurrentFrame();
        if (index != 0)
        {
            external.Update(outputs[index]);
        }
        DispatchAndWait(loader, [&](Napi::Env env) {
            const auto test = env.Global().Get("_outputReplacement").As<Napi::Object>();
            if (index != 0)
            {
                const auto result = test.Get("replace").As<Napi::Function>().Call(test, {external.CreateForJavaScript(env),
                                                                                            Napi::Number::New(env, widths[index]), Napi::Number::New(env, heights[index])});
                EXPECT_EQ(result.As<Napi::String>().Utf8Value(), index == 1 ? "updated" : "rewrapped");
            }
            test.Get("clear").As<Napi::Function>().Call(test, {Napi::Number::New(env, index == 0 ? 1 : 0),
                                                                  Napi::Number::New(env, index == 1 ? 1 : 0),
                                                                  Napi::Number::New(env, index == 2 ? 1 : 0)});
        });
        device.FinishRenderingCurrentFrame();

        const auto pixels = Helpers::ReadPixels(device.GetPlatformInfo(), outputs[index], widths[index], heights[index]);
        ASSERT_EQ(pixels.size(), static_cast<size_t>(widths[index]) * heights[index] * 4);
        for (size_t byte = 0; byte < pixels.size(); ++byte)
        {
            if (pixels[byte] != colors[index][byte % 4])
            {
                ADD_FAILURE() << "Unexpected channel in output " << index << " at byte " << byte;
                break;
            }
        }
    }

    device.StartRenderingCurrentFrame();
    DispatchAndWait(loader, [&](Napi::Env env) {
        const auto test = env.Global().Get("_outputReplacement").As<Napi::Object>();
        test.Get("dispose").As<Napi::Function>().Call(test, {});
        env.Global().Set("_outputReplacement", env.Undefined());
    });
    device.FinishRenderingCurrentFrame();
#endif
}

TEST(ExternalTextureD3D11, SamplingTracksUpdatesAndRejectsOutputOnly)
{
#if !defined(HAS_SHADER_COMPILER) || defined(SKIP_RENDER_TESTS)
    GTEST_SKIP();
#else
    constexpr uint16_t size = 8;
    constexpr Helpers::Color red{255, 0, 0, 255};
    constexpr Helpers::Color green{0, 255, 0, 255};
    Babylon::Graphics::Device device{g_deviceConfig};
    Babylon::AppRuntime runtime{};
    device.StartRenderingCurrentFrame();
    InitializeRuntime(device, runtime);
    auto* nativeDevice = device.GetPlatformInfo().Device;

    winrt::com_ptr<ID3D11Resource> first;
    first.attach(Helpers::CreateTextureArrayWithData(nativeDevice, size, size, &red, 1));
    winrt::com_ptr<ID3D11Resource> second;
    second.attach(Helpers::CreateTextureArrayWithData(nativeDevice, size, size, &green, 1));
    std::array<Helpers::Color, size * size> stripes{};
    for (size_t index = 0; index < stripes.size(); ++index)
    {
        stripes[index] = index < stripes.size() / 2 ? red : green;
    }
    D3D11_SUBRESOURCE_DATA stripeData{};
    stripeData.pSysMem = stripes.data();
    stripeData.SysMemPitch = size * sizeof(Helpers::Color);
    auto striped = CreateNativeTexture(nativeDevice, size, size, D3D11_BIND_SHADER_RESOURCE, 1, 1, &stripeData);
    auto outputOnly = CreateNativeTexture(nativeDevice, size, size, D3D11_BIND_RENDER_TARGET);
    auto destination = CreateNativeTexture(nativeDevice, size, size, D3D11_BIND_RENDER_TARGET);
    ExternalTexture source{first.get()};
    ExternalTexture target{destination.get()};

    DispatchAndWait(runtime, [&](Napi::Env env) {
        Babylon::Plugins::NativeEngine::Initialize(env);
        const auto engine = env.Global().Get("_native").As<Napi::Object>().Get("Engine").As<Napi::Function>().New({});
        const auto probe = Napi::Eval(env, R"(
            (function(engine, source, target, floatType) {
                const stream = new _native.NativeDataStream(function() {});
                engine.setCommandDataStream({_nativeDataStream: stream});
                const command = _native.Engine;
                function submit(values) {
                    const words = new Uint32Array(values);
                    stream.writeBuffer(words.buffer, words.length);
                    try {
                        engine.submitCommands();
                        return "";
                    } catch (error) {
                        return error.message;
                    }
                }

                const program = engine.createProgram(
                    "#version 300 es\nprecision highp float;\nin vec2 position;\n" +
                    "void main() { gl_Position = vec4(position, 0.0, 1.0); }\n",
                    "#version 300 es\nprecision highp float;\nuniform sampler2D sourceTexture;\n" +
                    "out vec4 color;\nvoid main() { color = texture(sourceTexture, vec2(0.5)); }\n");
                const [position] = engine.getAttributes(program, ["position"]);
                const [sampler] = engine.getUniforms(program, ["sourceTexture"]);
                if (!sampler || position < 0) { throw new Error("Missing shader input"); }

                const vertices = new Float32Array([-1, -1, 3, -1, -1, 3]);
                const vertexBuffer = engine.createVertexBuffer(vertices.buffer, 0, vertices.byteLength, false);
                const vertexArray = engine.createVertexArray();
                engine.recordVertexBuffer(vertexArray, vertexBuffer, position, 0, 8, 2, floatType, false, 0);
                const framebuffer = engine.createFrameBuffer(target, 8, 8, false, false);
                const setupError = submit([
                    ...command.COMMAND_BINDFRAMEBUFFER, ...framebuffer,
                    ...command.COMMAND_SETPROGRAM, ...program,
                    ...command.COMMAND_BINDVERTEXARRAY, ...vertexArray,
                    ...command.COMMAND_SETSTATE, 0, 0, 0, 0, 0,
                    ...command.COMMAND_SETDEPTHTEST, 0,
                    ...command.COMMAND_SETTEXTURE, ...sampler, ...source,
                ]);
                if (setupError) { throw new Error(setupError); }
                return {
                    bind: () => submit([...command.COMMAND_SETTEXTURE, ...sampler, ...source]),
                    bindOutput: () => submit([...command.COMMAND_SETTEXTURE, ...sampler, ...target]),
                    setNearest: () => submit([
                        ...command.COMMAND_SETTEXTURESAMPLING, ...source, command.TEXTURE_NEAREST_NEAREST,
                    ]),
                    draw: () => submit([...command.COMMAND_DRAW, 0, 0, 3]),
                    dispose: () => {
                        const error = submit([
                            ...command.COMMAND_UNBINDFRAMEBUFFER, ...framebuffer,
                            ...command.COMMAND_DELETEFRAMEBUFFER, ...framebuffer,
                            ...command.COMMAND_DELETEVERTEXARRAY, ...vertexArray,
                            ...command.COMMAND_DELETEVERTEXBUFFER, ...vertexBuffer,
                            ...command.COMMAND_DELETEPROGRAM, ...program,
                            ...command.COMMAND_DELETETEXTURE, ...source,
                            ...command.COMMAND_DELETETEXTURE, ...target,
                        ]);
                        engine.dispose();
                        return error;
                    },
                };
            })
        )",
            "external-sampling-updates.js")
                               .As<Napi::Function>()
                               .Call({engine, source.CreateForJavaScript(env), target.CreateForJavaScript(env),
                                   Napi::Number::New(env, static_cast<double>(bgfx::AttribType::Float))});
        env.Global().Set("_externalSamplingProbe", probe);
        const auto object = probe.As<Napi::Object>();
        EXPECT_EQ(object.Get("draw").As<Napi::Function>().Call(object, {}).As<Napi::String>().Utf8Value(), "");
    });

    device.FinishRenderingCurrentFrame();
    auto pixels = Helpers::ReadPixels(device.GetPlatformInfo(), destination.get(), size, size);
    ASSERT_EQ(pixels.size(), static_cast<size_t>(size) * size * 4);
    EXPECT_EQ(pixels[0], 255);
    EXPECT_EQ(pixels[1], 0);

    device.StartRenderingCurrentFrame();
    source.Update(second.get());
    DispatchAndWait(runtime, [&](Napi::Env env) {
        const auto probe = env.Global().Get("_externalSamplingProbe").As<Napi::Object>();
        EXPECT_EQ(probe.Get("draw").As<Napi::Function>().Call(probe, {}).As<Napi::String>().Utf8Value(), "");
    });
    device.FinishRenderingCurrentFrame();
    pixels = Helpers::ReadPixels(device.GetPlatformInfo(), destination.get(), size, size);
    ASSERT_EQ(pixels.size(), static_cast<size_t>(size) * size * 4);
    EXPECT_EQ(pixels[0], 0);
    EXPECT_EQ(pixels[1], 255);

    device.StartRenderingCurrentFrame();
    source.Update(striped.get());
    DispatchAndWait(runtime, [&](Napi::Env env) {
        const auto probe = env.Global().Get("_externalSamplingProbe").As<Napi::Object>();
        EXPECT_EQ(probe.Get("setNearest").As<Napi::Function>().Call(probe, {}).As<Napi::String>().Utf8Value(), "");
        EXPECT_EQ(probe.Get("draw").As<Napi::Function>().Call(probe, {}).As<Napi::String>().Utf8Value(), "");
    });
    device.FinishRenderingCurrentFrame();
    pixels = Helpers::ReadPixels(device.GetPlatformInfo(), destination.get(), size, size);
    ASSERT_EQ(pixels.size(), static_cast<size_t>(size) * size * 4);
    EXPECT_NEAR(pixels[0], 128, 1);
    EXPECT_NEAR(pixels[1], 128, 1);

    device.StartRenderingCurrentFrame();
    DispatchAndWait(runtime, [&](Napi::Env env) {
        const auto probe = env.Global().Get("_externalSamplingProbe").As<Napi::Object>();
        EXPECT_EQ(probe.Get("bind").As<Napi::Function>().Call(probe, {}).As<Napi::String>().Utf8Value(), "");
        EXPECT_EQ(probe.Get("draw").As<Napi::Function>().Call(probe, {}).As<Napi::String>().Utf8Value(), "");
    });
    device.FinishRenderingCurrentFrame();
    pixels = Helpers::ReadPixels(device.GetPlatformInfo(), destination.get(), size, size);
    ASSERT_EQ(pixels.size(), static_cast<size_t>(size) * size * 4);
    EXPECT_TRUE((pixels[0] == 255 && pixels[1] == 0) || (pixels[0] == 0 && pixels[1] == 255));

    device.StartRenderingCurrentFrame();
    source.Update(outputOnly.get());
    DispatchAndWait(runtime, [&](Napi::Env env) {
        const auto probe = env.Global().Get("_externalSamplingProbe").As<Napi::Object>();
        EXPECT_EQ(probe.Get("draw").As<Napi::Function>().Call(probe, {}).As<Napi::String>().Utf8Value(),
            "Cannot sample a render-target-only texture");
        EXPECT_EQ(probe.Get("bind").As<Napi::Function>().Call(probe, {}).As<Napi::String>().Utf8Value(),
            "Cannot sample a render-target-only texture");
        EXPECT_EQ(probe.Get("bindOutput").As<Napi::Function>().Call(probe, {}).As<Napi::String>().Utf8Value(),
            "Cannot sample a render-target-only texture");
    });

    source.Update(first.get());
    DispatchAndWait(runtime, [&](Napi::Env env) {
        const auto probe = env.Global().Get("_externalSamplingProbe").As<Napi::Object>();
        EXPECT_EQ(probe.Get("bind").As<Napi::Function>().Call(probe, {}).As<Napi::String>().Utf8Value(), "");
        EXPECT_EQ(probe.Get("draw").As<Napi::Function>().Call(probe, {}).As<Napi::String>().Utf8Value(), "");
        EXPECT_EQ(probe.Get("dispose").As<Napi::Function>().Call(probe, {}).As<Napi::String>().Utf8Value(), "");
        env.Global().Set("_externalSamplingProbe", env.Undefined());
    });
    device.FinishRenderingCurrentFrame();
    pixels = Helpers::ReadPixels(device.GetPlatformInfo(), destination.get(), size, size);
    ASSERT_EQ(pixels.size(), static_cast<size_t>(size) * size * 4);
    EXPECT_EQ(pixels[0], 255);
    EXPECT_EQ(pixels[1], 0);
#endif
}
