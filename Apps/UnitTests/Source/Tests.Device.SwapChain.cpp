#include <gtest/gtest.h>

#include "App.h"
#include "DeviceImplTestAccess.h"
#include <Babylon/AppRuntime.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Graphics/DeviceContext.h>
#include <Babylon/Graphics/FrameBuffer.h>
#include <gsl/util>

#include <array>
#include <atomic>
#include <cstdlib>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>

#ifdef _WIN32
#include <Windows.h>
#endif
#if defined(_WIN32) && defined(BABYLON_NATIVE_GRAPHICS_API_D3D12)
#include <d3d12sdklayers.h>
#include <winrt/base.h>
#endif
#if defined(__linux__) && defined(BABYLON_NATIVE_GRAPHICS_API_OPENGL)
#include <X11/Xlib.h>
#undef None
#endif

extern Babylon::Graphics::Configuration g_deviceConfig;

#if !defined(USE_NOOP_METAL_DEVICE)
namespace
{
#ifdef _WIN32
    class TestDevice final : public Babylon::Graphics::Device
    {
    public:
        explicit TestDevice(const Babylon::Graphics::Configuration& config)
            : Babylon::Graphics::Device{ResizeWindow(config)}
            , m_window{config.Window}
        {
        }

        void UpdateWindow(Babylon::Graphics::WindowT window)
        {
            m_window = window;
            Babylon::Graphics::Device::UpdateWindow(window);
        }

        void UpdateSize(size_t width, size_t height)
        {
            if (!ResizeWindowClientArea(m_window, width, height))
            {
                throw std::runtime_error{"Failed to resize the UnitTests window."};
            }
            Babylon::Graphics::Device::UpdateSize(width, height);
        }

    private:
        static const Babylon::Graphics::Configuration& ResizeWindow(const Babylon::Graphics::Configuration& config)
        {
            if (!ResizeWindowClientArea(config.Window, config.Width, config.Height))
            {
                throw std::runtime_error{"Failed to resize the UnitTests window."};
            }
            return config;
        }

        Babylon::Graphics::WindowT m_window;
    };

    void ExpectWindowClientArea(HWND window, LONG width, LONG height)
    {
        RECT rect{};
        ASSERT_TRUE(GetClientRect(window, &rect));
        EXPECT_EQ(rect.right - rect.left, width);
        EXPECT_EQ(rect.bottom - rect.top, height);
    }
#else
    using TestDevice = Babylon::Graphics::Device;
#endif

    Babylon::Graphics::DeviceContext& GetContext(Babylon::Graphics::Device& device, Babylon::AppRuntime& runtime)
    {
        std::promise<Babylon::Graphics::DeviceContext*> result;
        auto future = result.get_future();
        runtime.Dispatch([&](Napi::Env env) {
            device.AddToJavaScript(env);
            result.set_value(&Babylon::Graphics::DeviceContext::GetFromJavaScript(env));
        });
        return *future.get();
    }

    std::vector<uint8_t> ClearAndCapture(
        Babylon::Graphics::Device& device, Babylon::Graphics::DeviceContext& context, uint32_t color,
        const std::function<void(bgfx::Encoder&)>& render = {})
    {
        auto captured = std::make_shared<std::optional<std::vector<uint8_t>>>();
        context.RequestScreenShot([captured](auto result) {
            ASSERT_FALSE(result.has_error());
            captured->emplace(std::move(result.value()));
        });
        for (size_t frame = 0; frame < 3 && !captured->has_value(); ++frame)
        {
            device.StartRenderingCurrentFrame();
            Babylon::Graphics::FrameBuffer backBuffer{context, BGFX_INVALID_HANDLE, 0, 0, true, true, true};
            backBuffer.Clear(*context.GetActiveEncoder(), BGFX_CLEAR_COLOR,
                static_cast<uint8_t>(color >> 24) / 255.0f, static_cast<uint8_t>(color >> 16) / 255.0f,
                static_cast<uint8_t>(color >> 8) / 255.0f, static_cast<uint8_t>(color) / 255.0f, 1.0f, 0);
            if (render)
            {
                render(*context.GetActiveEncoder());
            }
            device.FinishRenderingCurrentFrame();
        }
        if (!captured->has_value())
        {
            throw std::runtime_error{"Window screenshot did not complete within three frames."};
        }
        return std::move(captured->value());
    }

    std::vector<uint8_t> ClearAndCaptureWindow(
        Babylon::Graphics::Device& device, Babylon::Graphics::DeviceContext& context,
        Babylon::Graphics::DeviceImpl& impl, uint32_t color)
    {
        std::optional<std::vector<uint8_t>> captured;
        device.StartRenderingCurrentFrame();
        Babylon::Graphics::FrameBuffer backBuffer{context, BGFX_INVALID_HANDLE, 0, 0, true, true, true};
        backBuffer.Clear(*context.GetActiveEncoder(), BGFX_CLEAR_COLOR,
            static_cast<uint8_t>(color >> 24) / 255.0f, static_cast<uint8_t>(color >> 16) / 255.0f,
            static_cast<uint8_t>(color >> 8) / 255.0f, static_cast<uint8_t>(color) / 255.0f, 1.0f, 0);
        Babylon::Graphics::DeviceImplTestAccess::RequestWindowScreenShot(impl, [&captured](auto result) {
            ASSERT_FALSE(result.has_error());
            captured.emplace(std::move(result.value()));
        });
        device.FinishRenderingCurrentFrame();
        if (!captured)
        {
            throw std::runtime_error{"Window back-buffer screenshot did not complete."};
        }
        return std::move(*captured);
    }

    void ExpectSolidColor(const std::vector<uint8_t>& pixels, uint32_t width, uint32_t height, uint32_t color)
    {
        ASSERT_EQ(pixels.size(), static_cast<size_t>(width) * height * 4);
        const std::array<uint8_t, 4> expected{
            static_cast<uint8_t>(color >> 24), static_cast<uint8_t>(color >> 16),
            static_cast<uint8_t>(color >> 8), static_cast<uint8_t>(color)};
        for (size_t i = 0; i < pixels.size(); ++i)
        {
            if (pixels[i] != expected[i % 4])
            {
                ADD_FAILURE() << "Unexpected channel at byte " << i << ": " << unsigned(pixels[i])
                              << ", expected " << unsigned(expected[i % 4]);
                break;
            }
        }
    }

#if defined(__linux__) && defined(BABYLON_NATIVE_GRAPHICS_API_OPENGL)
    std::pair<uint32_t, uint32_t> GetWindowSize(Window window)
    {
        Display* display = XOpenDisplay(nullptr);
        if (display == nullptr)
        {
            throw std::runtime_error{"Failed to open X11 display."};
        }
        auto closeDisplay = gsl::finally([display] { XCloseDisplay(display); });
        XWindowAttributes attributes{};
        if (XGetWindowAttributes(display, window, &attributes) == 0)
        {
            throw std::runtime_error{"Failed to query X11 window attributes."};
        }
        return {static_cast<uint32_t>(attributes.width), static_cast<uint32_t>(attributes.height)};
    }

#endif
}

TEST(Device, ExplicitDefaultFrameBufferPreservesTarget)
{
    auto config = g_deviceConfig;
    config.Width = 32;
    config.Height = 24;
    TestDevice device{config};
    Babylon::AppRuntime runtime{};
    auto& context = GetContext(device, runtime);
    Babylon::Graphics::FrameBuffer window{context, BGFX_INVALID_HANDLE, 0, 0, true, true, true};
    ExpectSolidColor(ClearAndCapture(device, context, 0xff0000ff), 32, 24, 0xff0000ff);
    EXPECT_EQ(window.Handle().idx, context.GetBackBufferHandle().idx);

    for (bool defaultBackBuffer : {false, true})
    {
        const auto handle = bgfx::createFrameBuffer(32, 24, bgfx::TextureFormat::RGBA8);
        ASSERT_TRUE(bgfx::isValid(handle));
        Babylon::Graphics::FrameBuffer target{context, handle, 32, 24, defaultBackBuffer, false, false};
        EXPECT_EQ(target.DefaultBackBuffer(), defaultBackBuffer);
        EXPECT_EQ(target.Handle().idx, handle.idx);
        EXPECT_NE(target.Handle().idx, window.Handle().idx);

        ExpectSolidColor(ClearAndCapture(device, context, 0xff0000ff, [&](bgfx::Encoder& encoder) {
            target.Clear(encoder, BGFX_CLEAR_COLOR, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0);
        }),
            32, 24, 0xff0000ff);

        target.Dispose();
        EXPECT_FALSE(bgfx::isValid(target.Handle()));
    }
}

TEST(Device, SwapChainResizeAndMsaaPreserveCapture)
{
    for (auto depth : {Babylon::Graphics::DepthStencilFormat::None,
             Babylon::Graphics::DepthStencilFormat::Depth32,
             Babylon::Graphics::DepthStencilFormat::Depth24Stencil8})
    {
        auto config = g_deviceConfig;
        config.Width = 64;
        config.Height = 48;
        config.BackBufferDepthStencilFormat = depth;
        TestDevice device{config};
#ifdef _WIN32
        ExpectWindowClientArea(config.Window, 64, 48);
#endif
        Babylon::AppRuntime runtime{};
        auto& context = GetContext(device, runtime);
        ExpectSolidColor(ClearAndCapture(device, context, 0x2050a0ff), 64, 48, 0x2050a0ff);
        const auto handle = context.GetBackBufferHandle();
        ASSERT_TRUE(bgfx::isValid(handle));

        for (uint8_t samples : std::array<uint8_t, 4>{1, 2, 4, 1})
        {
            device.UpdateSize(32, 24);
#ifdef _WIN32
            ExpectWindowClientArea(config.Window, 32, 24);
#endif
            device.UpdateMSAA(samples);
            device.StartRenderingCurrentFrame();
            device.FinishRenderingCurrentFrame();
            EXPECT_EQ(context.GetBackBufferHandle().idx, handle.idx);
            ExpectSolidColor(ClearAndCapture(device, context, 0x4080c0ff), 32, 24, 0x4080c0ff);
        }
    }
}

#if defined(__linux__) && defined(BABYLON_NATIVE_GRAPHICS_API_VULKAN)
TEST(Device, HardwareScalingIgnoresOnlyX11SurfaceResizeEcho)
{
    const char* previousScale = std::getenv("GDK_SCALE");
    const std::optional<std::string> savedScale{previousScale ? std::optional<std::string>{previousScale} : std::nullopt};
    setenv("GDK_SCALE", "1.5", 1);
    auto restoreScale = gsl::finally([&savedScale] {
        if (savedScale)
        {
            setenv("GDK_SCALE", savedScale->c_str(), 1);
        }
        else
        {
            unsetenv("GDK_SCALE");
        }
    });

    auto config = g_deviceConfig;
    config.Width = 600;
    config.Height = 400;
    TestDevice device{config};
    Babylon::AppRuntime runtime{};
    auto& context = GetContext(device, runtime);

    constexpr float HARDWARE_SCALING_LEVEL{0.9f};
    context.SetHardwareScalingLevel(HARDWARE_SCALING_LEVEL);
    const auto surfaceWidth = static_cast<size_t>(config.Width / HARDWARE_SCALING_LEVEL);
    const auto surfaceHeight = static_cast<size_t>(config.Height / HARDWARE_SCALING_LEVEL);
    const auto devicePixelRatio = device.GetDevicePixelRatio();
    ASSERT_FLOAT_EQ(devicePixelRatio, 1.5f);
    const auto resizeEchoWidth = static_cast<size_t>(surfaceWidth / devicePixelRatio);
    const auto resizeEchoHeight = static_cast<size_t>(surfaceHeight / devicePixelRatio);
    device.UpdateSize(resizeEchoWidth, resizeEchoHeight);

    EXPECT_EQ(context.GetWidth(), config.Width);
    EXPECT_EQ(context.GetHeight(), config.Height);

    device.UpdateSize(resizeEchoWidth, resizeEchoHeight);

    EXPECT_EQ(context.GetWidth(), resizeEchoWidth);
    EXPECT_EQ(context.GetHeight(), resizeEchoHeight);
}
#endif

#if defined(__linux__) && defined(BABYLON_NATIVE_GRAPHICS_API_OPENGL)
TEST(Device, HardwareScalingPreservesOpenGLWindowSizeAndReadback)
{
    auto config = g_deviceConfig;
    const auto windowSize = GetWindowSize(config.Window);
    TestDevice device{config};
    Babylon::AppRuntime runtime{};
    auto& context = GetContext(device, runtime);
    std::promise<Babylon::Graphics::DeviceImpl*> implResult;
    auto implFuture = implResult.get_future();
    runtime.Dispatch([&implResult](Napi::Env env) {
        implResult.set_value(&Babylon::Graphics::DeviceImpl::GetFromJavaScript(env));
    });
    auto* impl = implFuture.get();
    ASSERT_NE(impl, nullptr);

    constexpr float HARDWARE_SCALING_LEVEL{0.5f};
    context.SetHardwareScalingLevel(HARDWARE_SCALING_LEVEL);
    auto restoreScaling = gsl::finally([&] {
        context.SetHardwareScalingLevel(1.0f);
        device.StartRenderingCurrentFrame();
        device.FinishRenderingCurrentFrame();
    });

    const auto renderWidth = static_cast<uint32_t>(config.Width / HARDWARE_SCALING_LEVEL);
    const auto renderHeight = static_cast<uint32_t>(config.Height / HARDWARE_SCALING_LEVEL);
    ExpectSolidColor(ClearAndCapture(device, context, 0x2050a0ff), renderWidth, renderHeight, 0x2050a0ff);
    EXPECT_EQ(GetWindowSize(config.Window), windowSize);
    ExpectSolidColor(ClearAndCaptureWindow(device, context, *impl, 0x4080c0ff),
        windowSize.first, windowSize.second, 0x4080c0ff);
}
#endif

TEST(Device, SwapChainIsRecreatedAfterRenderingIsReenabled)
{
    auto config = g_deviceConfig;
    config.Width = 32;
    config.Height = 24;
    TestDevice device{config};
    Babylon::AppRuntime runtime{};
    auto& context = GetContext(device, runtime);
    ExpectSolidColor(ClearAndCapture(device, context, 0xff0000ff), 32, 24, 0xff0000ff);
    const auto id = context.GetDeviceId();
    device.DisableRendering();
    ExpectSolidColor(ClearAndCapture(device, context, 0x00ff00ff), 32, 24, 0x00ff00ff);
    EXPECT_NE(context.GetDeviceId(), id);
}

#if defined(_WIN32) && defined(BABYLON_NATIVE_GRAPHICS_API_D3D12) && defined(__ID3D12InfoQueue1_INTERFACE_DEFINED__)
namespace
{
    void WINAPI CountD3D12Errors(D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY severity,
        D3D12_MESSAGE_ID, LPCSTR, void* context)
    {
        if (severity == D3D12_MESSAGE_SEVERITY_ERROR || severity == D3D12_MESSAGE_SEVERITY_CORRUPTION)
        {
            static_cast<std::atomic_uint32_t*>(context)->fetch_add(1, std::memory_order_relaxed);
        }
    }
}

TEST(Device, SwapChainMsaaUsesValidResourceStates)
{
    auto config = g_deviceConfig;
    config.Width = 32;
    config.Height = 24;
    config.MSAASamples = 1;
    TestDevice device{config};
    Babylon::AppRuntime runtime{};
    auto& context = GetContext(device, runtime);
    ExpectSolidColor(ClearAndCapture(device, context, 0x4080c0ff), 32, 24, 0x4080c0ff);
    winrt::com_ptr<ID3D12InfoQueue1> infoQueue;
    const auto result = device.GetPlatformInfo().Device->QueryInterface(IID_PPV_ARGS(infoQueue.put()));
    if (FAILED(result))
    {
        GTEST_SKIP() << "D3D12 debug-layer callbacks are unavailable: " << result;
    }

    std::atomic_uint32_t errors{};
    DWORD cookie{};
    winrt::check_hresult(infoQueue->RegisterMessageCallback(
        CountD3D12Errors, D3D12_MESSAGE_CALLBACK_FLAG_NONE, &errors, &cookie));
    const auto unregister = gsl::finally([&] { infoQueue->UnregisterMessageCallback(cookie); });

    for (uint8_t samples : std::array<uint8_t, 4>{4, 1, 2, 4})
    {
        device.UpdateMSAA(samples);
        device.StartRenderingCurrentFrame();
        device.FinishRenderingCurrentFrame();
        ExpectSolidColor(ClearAndCapture(device, context, 0x4080c0ff), 32, 24, 0x4080c0ff);
    }
    EXPECT_EQ(errors.load(std::memory_order_relaxed), 0u);
}
#endif

#ifdef _WIN32
TEST(Device, ReplacingWindowPreservesDeviceAndTargetsNewSurface)
{
    HWND first = CreateWindowExW(0, L"STATIC", L"First surface", WS_POPUP, 0, 0, 64, 48, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    HWND second = CreateWindowExW(0, L"STATIC", L"Second surface", WS_POPUP, 0, 0, 64, 48, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    const auto cleanup = gsl::finally([&] {
        if (first)
        {
            DestroyWindow(first);
        }
        if (second)
        {
            DestroyWindow(second);
        }
    });
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);

    auto config = g_deviceConfig;
    config.Window = first;
    config.Width = 32;
    config.Height = 24;
    TestDevice device{config};
    Babylon::AppRuntime runtime{};
    auto& context = GetContext(device, runtime);
    ExpectSolidColor(ClearAndCapture(device, context, 0xff0000ff), 32, 24, 0xff0000ff);
    const auto id = context.GetDeviceId();

    device.UpdateWindow(second);
    device.UpdateSize(48, 36);
    device.StartRenderingCurrentFrame();
    device.FinishRenderingCurrentFrame();
    ASSERT_TRUE(DestroyWindow(first));
    first = nullptr;

    EXPECT_EQ(context.GetDeviceId(), id);
    ExpectSolidColor(ClearAndCapture(device, context, 0x0000ffff), 48, 36, 0x0000ffff);
}
#endif
#endif
