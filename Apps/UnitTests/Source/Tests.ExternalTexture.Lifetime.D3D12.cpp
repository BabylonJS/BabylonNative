#include <gtest/gtest.h>

#include <Babylon/AppRuntime.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Graphics/Texture.h>
#include <Babylon/Polyfills/Console.h>
#include <Babylon/Polyfills/Window.h>
#include <Babylon/Plugins/ExternalTexture.h>
#include <Babylon/Plugins/NativeEngine.h>

#include "DeviceImplTestAccess.h"
#include "Helpers.h"

#include <d3d12sdklayers.h>
#include <gsl/gsl>
#include <napi/pointer.h>
#include <winrt/base.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <stdexcept>
#include <thread>

extern Babylon::Graphics::Configuration g_deviceConfig;

namespace
{
    using namespace std::chrono_literals;

    constexpr GUID LifetimeTrackerGuid{
        0x024906f7, 0x7728, 0x468f, {0x8e, 0xe7, 0x2a, 0x27, 0xdb, 0xd4, 0x7f, 0xb9}};

    class TestWatchdog final
    {
    public:
        explicit TestWatchdog(std::chrono::seconds timeout)
        {
            auto completed = m_completed.get_future();
            m_thread = std::thread{[timeout, completed = std::move(completed)]() mutable {
                if (completed.wait_for(timeout) != std::future_status::ready)
                {
                    std::fputs("D3D12 ExternalTexture lifetime test timed out.\n", stderr);
                    std::fflush(stderr);
                    std::quick_exit(EXIT_FAILURE);
                }
            }};
        }

        ~TestWatchdog()
        {
            m_completed.set_value();
            m_thread.join();
        }

        TestWatchdog(const TestWatchdog&) = delete;
        TestWatchdog& operator=(const TestWatchdog&) = delete;

    private:
        std::promise<void> m_completed;
        std::thread m_thread;
    };

    class FrameLifecycleGuard final
    {
    public:
        explicit FrameLifecycleGuard(Babylon::Graphics::Device& device)
            : m_device{device}
        {
        }

        ~FrameLifecycleGuard()
        {
            if (m_open)
            {
                try
                {
                    Finish();
                }
                catch (...)
                {
                }
            }
        }

        void Start()
        {
            m_device.StartRenderingCurrentFrame();
            m_open = true;
        }

        void Finish()
        {
            const auto markClosed = gsl::finally([&] { m_open = false; });
            m_device.FinishRenderingCurrentFrame();
        }

    private:
        Babylon::Graphics::Device& m_device;
        bool m_open{};
    };

    class LifetimeTracker final : public IUnknown
    {
    public:
        explicit LifetimeTracker(std::atomic_bool& destroyed)
            : m_destroyed{destroyed}
        {
        }

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
        {
            if (object == nullptr)
            {
                return E_POINTER;
            }
            if (!IsEqualIID(iid, __uuidof(IUnknown)))
            {
                *object = nullptr;
                return E_NOINTERFACE;
            }
            *object = static_cast<IUnknown*>(this);
            AddRef();
            return S_OK;
        }

        ULONG STDMETHODCALLTYPE AddRef() override
        {
            return ++m_references;
        }

        ULONG STDMETHODCALLTYPE Release() override
        {
            const ULONG references = --m_references;
            if (references == 0)
            {
                m_destroyed.store(true, std::memory_order_release);
                delete this;
            }
            return references;
        }

    private:
        std::atomic_ulong m_references{1};
        std::atomic_bool& m_destroyed;
    };

#if defined(__ID3D12InfoQueue1_INTERFACE_DEFINED__)
    void WINAPI CountD3D12Errors(D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY severity,
        D3D12_MESSAGE_ID, LPCSTR, void* context)
    {
        if (severity == D3D12_MESSAGE_SEVERITY_ERROR || severity == D3D12_MESSAGE_SEVERITY_CORRUPTION)
        {
            static_cast<std::atomic_uint32_t*>(context)->fetch_add(1, std::memory_order_relaxed);
        }
    }
#endif
}

TEST(ExternalTexture, D3D12UpdateRetainsInFlightResource)
{
    TestWatchdog watchdog{30s};
    std::atomic_bool originalDestroyed{};

    winrt::com_ptr<ID3D12Debug> debugController;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(debugController.put()))))
    {
        debugController->EnableDebugLayer();
    }

    auto config = g_deviceConfig;
    config.Window = {};
    config.Width = 4;
    config.Height = 4;
    Babylon::Graphics::Device device{config};
    Babylon::AppRuntime runtime{};
    winrt::com_ptr<ID3D12Fence> gpuBlocker;
    bool gpuBlocked{};
    bool frameOpen{};
    const auto finishFrame = [&] {
        const auto markClosed = gsl::finally([&] { frameOpen = false; });
        device.FinishRenderingCurrentFrame();
    };
    const auto startFrame = [&] {
        device.StartRenderingCurrentFrame();
        frameOpen = true;
    };
    const auto cleanupFrame = gsl::finally([&] {
        if (gpuBlocked)
        {
            gpuBlocker->Signal(1);
            gpuBlocked = false;
        }
        if (frameOpen)
        {
            try
            {
                finishFrame();
            }
            catch (...)
            {
            }
        }
    });
    startFrame();

    auto* d3dDevice = device.GetPlatformInfo().Device;
    winrt::com_ptr<ID3D12CommandQueue> queue;
    UINT queueSize = sizeof(ID3D12CommandQueue*);
    winrt::check_hresult(d3dDevice->GetPrivateData(
        __uuidof(ID3D12CommandQueue), &queueSize, queue.put()));

    std::atomic_uint32_t debugErrors{};
#if defined(__ID3D12InfoQueue1_INTERFACE_DEFINED__)
    winrt::com_ptr<ID3D12InfoQueue1> infoQueue;
    DWORD callbackCookie{};
    if (SUCCEEDED(d3dDevice->QueryInterface(IID_PPV_ARGS(infoQueue.put()))))
    {
        winrt::check_hresult(infoQueue->RegisterMessageCallback(
            CountD3D12Errors, D3D12_MESSAGE_CALLBACK_FLAG_NONE, &debugErrors, &callbackCookie));
    }
    const auto unregisterCallback = gsl::finally([&] {
        if (infoQueue && callbackCookie != 0)
        {
            infoQueue->UnregisterMessageCallback(callbackCookie);
        }
    });
#endif

    auto original = Helpers::CreateTexture(d3dDevice, 4, 4);
    auto tracker = winrt::com_ptr<LifetimeTracker>{};
    tracker.attach(new LifetimeTracker{originalDestroyed});
    winrt::check_hresult(original->SetPrivateDataInterface(LifetimeTrackerGuid, tracker.get()));
    tracker = nullptr;

    Babylon::Plugins::ExternalTexture externalTexture{original};
    Helpers::DestroyTexture(original);

    std::promise<void> readQueued;
    std::promise<void> readCompleted;
    auto readQueuedFuture = readQueued.get_future();
    auto readFuture = readCompleted.get_future();
    Babylon::Graphics::DeviceImpl* deviceImpl{};
    runtime.Dispatch([&](Napi::Env env) {
        try
        {
            env.Global().Set("globalThis", env.Global());
            device.AddToJavaScript(env);
            deviceImpl = &Babylon::Graphics::DeviceImpl::GetFromJavaScript(env);
            Babylon::Polyfills::Console::Initialize(env, [](const char*, auto) {});
            Babylon::Polyfills::Window::Initialize(env);
            Babylon::Plugins::NativeEngine::Initialize(env);

            auto jsTexture = externalTexture.CreateForJavaScript(env);
            env.Global().Set("__lifetimeTexture", jsTexture);
            auto promise = Napi::Eval(env, R"(
                (function () {
                    var engine = new _native.Engine();
                    var output = new ArrayBuffer(64);
                    return engine.readTexture2(__lifetimeTexture, 0, 0, 0, 4, 4, output, 0, 64, -1)
                        .then(function () {
                            engine.dispose();
                        });
                })()
            )",
                "external-texture-lifetime-test.js")
                               .As<Napi::Promise>();

            auto onFulfilled = Napi::Function::New(env, [&readCompleted](const Napi::CallbackInfo&) {
                readCompleted.set_value();
            });
            auto onRejected = Napi::Function::New(env, [&readCompleted](const Napi::CallbackInfo& info) {
                readCompleted.set_exception(std::make_exception_ptr(
                    std::runtime_error{Napi::GetErrorString(info[0].As<Napi::Error>())}));
            });
            promise.Get("then").As<Napi::Function>().Call(promise, {onFulfilled, onRejected});
            readQueued.set_value();
        }
        catch (...)
        {
            readQueued.set_exception(std::current_exception());
        }
    });

    std::exception_ptr setupFailure;
    try
    {
        readQueuedFuture.get();
    }
    catch (...)
    {
        setupFailure = std::current_exception();
    }
    finishFrame();
    if (setupFailure)
    {
        std::rethrow_exception(setupFailure);
    }
    ASSERT_NE(deviceImpl, nullptr);

    winrt::check_hresult(d3dDevice->CreateFence(
        0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(gpuBlocker.put())));

    // Queue the blocker after bgfx submits this frame but before the owner's completion fence.
    // The owner's fence is therefore guaranteed to remain pending until the test unblocks it.
    arcana::make_task(deviceImpl->AfterRenderScheduler(), arcana::cancellation::none(), [&] {
        winrt::check_hresult(queue->Wait(gpuBlocker.get(), 1));
        gpuBlocked = true;
    });

    startFrame();
    auto replacement = Helpers::CreateTexture(d3dDevice, 4, 4);
    externalTexture.Update(replacement);
    Helpers::DestroyTexture(replacement);
    EXPECT_FALSE(originalDestroyed.load(std::memory_order_acquire));
    finishFrame();
    ASSERT_TRUE(gpuBlocked);
    ASSERT_EQ(Babylon::Graphics::DeviceImplTestAccess::RetiredNativeTextureOwners(*deviceImpl), 1u);
    Babylon::Graphics::DeviceImplTestAccess::ReleaseCompletedNativeTextureOwners(*deviceImpl);
    EXPECT_EQ(Babylon::Graphics::DeviceImplTestAccess::RetiredNativeTextureOwners(*deviceImpl), 1u);
    EXPECT_FALSE(originalDestroyed.load(std::memory_order_acquire));

    winrt::check_hresult(gpuBlocker->Signal(1));
    gpuBlocked = false;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    while ((!originalDestroyed.load(std::memory_order_acquire) ||
               readFuture.wait_for(std::chrono::seconds{0}) != std::future_status::ready) &&
           std::chrono::steady_clock::now() < deadline)
    {
        startFrame();
        finishFrame();
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }

    EXPECT_TRUE(originalDestroyed.load(std::memory_order_acquire));
    ASSERT_EQ(readFuture.wait_for(std::chrono::seconds{0}), std::future_status::ready);
    EXPECT_NO_THROW(readFuture.get());
    EXPECT_HRESULT_SUCCEEDED(d3dDevice->GetDeviceRemovedReason());
    EXPECT_EQ(debugErrors.load(std::memory_order_relaxed), 0u);

    runtime.Dispatch([](Napi::Env env) {
        env.Global().Set("__lifetimeTexture", env.Undefined());
    });
}

TEST(ExternalTexture, D3D12ImportedTextureWorksWithNoopDevice)
{
    TestWatchdog watchdog{30s};
    winrt::com_ptr<ID3D12Device> d3dDevice;
    ASSERT_HRESULT_SUCCEEDED(D3D12CreateDevice(
        nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(d3dDevice.put())));
    auto texture = Helpers::CreateTexture(d3dDevice.get(), 4, 4);
    Babylon::Plugins::ExternalTexture externalTexture{texture};
    Helpers::DestroyTexture(texture);

    auto config = g_deviceConfig;
    config.Window = {};
    config.Width = 0;
    config.Height = 0;
    Babylon::Graphics::Device device{config};
    Babylon::AppRuntime runtime{};
    FrameLifecycleGuard frame{device};
    frame.Start();

    std::promise<void> created;
    runtime.Dispatch([&](Napi::Env env) {
        try
        {
            device.AddToJavaScript(env);
            env.Global().Set("__noopExternalTexture", externalTexture.CreateForJavaScript(env));
            created.set_value();
        }
        catch (...)
        {
            created.set_exception(std::current_exception());
        }
    });
    ASSERT_NO_THROW(created.get_future().get());
    frame.Finish();
    device.DisableRendering();

    runtime.Dispatch([](Napi::Env env) {
        env.Global().Set("__noopExternalTexture", env.Undefined());
    });
}

TEST(ExternalTexture, D3D12ShutdownInvalidatesLiveImportedTexture)
{
    TestWatchdog watchdog{30s};
    std::atomic_bool destroyed{};
    auto config = g_deviceConfig;
    config.Window = {};
    config.Width = 4;
    config.Height = 4;
    Babylon::Graphics::Device device{config};
    Babylon::AppRuntime runtime{};
    FrameLifecycleGuard frame{device};
    frame.Start();

    auto* d3dDevice = device.GetPlatformInfo().Device;
    auto texture = Helpers::CreateTexture(d3dDevice, 4, 4);
    auto tracker = winrt::com_ptr<LifetimeTracker>{};
    tracker.attach(new LifetimeTracker{destroyed});
    ASSERT_HRESULT_SUCCEEDED(texture->SetPrivateDataInterface(LifetimeTrackerGuid, tracker.get()));
    tracker = nullptr;

    std::promise<void> created;
    {
        Babylon::Plugins::ExternalTexture externalTexture{texture};
        Helpers::DestroyTexture(texture);
        runtime.Dispatch([&](Napi::Env env) {
            try
            {
                device.AddToJavaScript(env);
                env.Global().Set("__liveExternalTexture", externalTexture.CreateForJavaScript(env));
                created.set_value();
            }
            catch (...)
            {
                created.set_exception(std::current_exception());
            }
        });
        ASSERT_NO_THROW(created.get_future().get());
    }

    frame.Finish();
    EXPECT_FALSE(destroyed.load(std::memory_order_acquire));
    device.DisableRendering();
    EXPECT_TRUE(destroyed.load(std::memory_order_acquire));

    std::promise<void> invalidated;
    runtime.Dispatch([&](Napi::Env env) {
        auto* graphicsTexture =
            env.Global().Get("__liveExternalTexture").As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
        EXPECT_FALSE(graphicsTexture->IsValid());
        env.Global().Set("__liveExternalTexture", env.Undefined());
        invalidated.set_value();
    });
    ASSERT_NO_THROW(invalidated.get_future().get());
}

TEST(ExternalTexture, D3D12DeviceLossInvalidatesLiveImportedTexture)
{
    TestWatchdog watchdog{30s};
    std::atomic_bool destroyed{};
    auto config = g_deviceConfig;
    config.Window = {};
    config.Width = 4;
    config.Height = 4;
    Babylon::Graphics::Device device{config};
    Babylon::AppRuntime runtime{};
    FrameLifecycleGuard frame{device};
    frame.Start();

    auto* d3dDevice = device.GetPlatformInfo().Device;
    auto texture = Helpers::CreateTexture(d3dDevice, 4, 4);
    auto tracker = winrt::com_ptr<LifetimeTracker>{};
    tracker.attach(new LifetimeTracker{destroyed});
    ASSERT_HRESULT_SUCCEEDED(texture->SetPrivateDataInterface(LifetimeTrackerGuid, tracker.get()));
    tracker = nullptr;

    std::promise<void> created;
    {
        Babylon::Plugins::ExternalTexture externalTexture{texture};
        Helpers::DestroyTexture(texture);
        runtime.Dispatch([&](Napi::Env env) {
            try
            {
                device.AddToJavaScript(env);
                env.Global().Set("__lostExternalTexture", externalTexture.CreateForJavaScript(env));
                created.set_value();
            }
            catch (...)
            {
                created.set_exception(std::current_exception());
            }
        });
        ASSERT_NO_THROW(created.get_future().get());
    }

    winrt::com_ptr<ID3D12Device5> device5;
    if (FAILED(d3dDevice->QueryInterface(IID_PPV_ARGS(device5.put()))))
    {
        frame.Finish();
        GTEST_SKIP() << "ID3D12Device5 is unavailable.";
    }
    device5->RemoveDevice();
    device5 = nullptr;

    frame.Finish();
    EXPECT_TRUE(device.IsDeviceLost());
    EXPECT_TRUE(destroyed.load(std::memory_order_acquire));

    std::promise<void> invalidated;
    runtime.Dispatch([&](Napi::Env env) {
        auto* graphicsTexture =
            env.Global().Get("__lostExternalTexture").As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
        EXPECT_FALSE(graphicsTexture->IsValid());
        env.Global().Set("__lostExternalTexture", env.Undefined());
        invalidated.set_value();
    });
    ASSERT_NO_THROW(invalidated.get_future().get());
}
