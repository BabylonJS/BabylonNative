#include <gtest/gtest.h>

#include <Babylon/AppRuntime.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Plugins/NativeEngine.h>
#include <gsl/util>

#include "DeviceImplTestAccess.h"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <functional>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <system_error>
#include <thread>

extern Babylon::Graphics::Configuration g_deviceConfig;

#ifdef JSRUNTIMEHOST_APPRUNTIME_TEST_HOOKS
namespace Babylon::Internal
{
    void SetAppRuntimeTeardownTestHook(std::function<void()> hook);
}
#endif

namespace
{
    using namespace std::chrono_literals;

    class Watchdog final
    {
    public:
        Watchdog()
            : m_thread{[this] {
                std::unique_lock lock{m_mutex};
                if (!m_changed.wait_for(lock, 30s, [this] { return m_finished; }))
                {
                    std::cerr << "Queued teardown test did not finish within 30s; exiting instead of hanging." << std::endl;
                    std::quick_exit(EXIT_FAILURE);
                }
            }}
        {
        }

        ~Watchdog()
        {
            {
                std::scoped_lock lock{m_mutex};
                m_finished = true;
            }
            m_changed.notify_all();
            m_thread.join();
        }

        Watchdog(const Watchdog&) = delete;
        Watchdog& operator=(const Watchdog&) = delete;

    private:
        std::mutex m_mutex{};
        std::condition_variable m_changed{};
        bool m_finished{};
        std::thread m_thread;
    };

    void DestroyRuntime(std::unique_ptr<Babylon::AppRuntime>& runtime)
    {
        std::promise<void> finished{};
        auto finishedFuture = finished.get_future();
        std::thread teardown{[&] {
            runtime.reset();
            finished.set_value();
        }};

        if (finishedFuture.wait_for(20s) != std::future_status::ready)
        {
            std::cerr << "AppRuntime teardown did not finish within 20s; exiting instead of hanging." << std::endl;
            std::quick_exit(EXIT_FAILURE);
        }

        teardown.join();
    }

    void ExpectCanceled(std::exception_ptr error)
    {
        ASSERT_NE(error, nullptr);
        EXPECT_EQ(error, Babylon::Graphics::ReadbackCanceled());
        try
        {
            std::rethrow_exception(error);
        }
        catch (const std::system_error& canceled)
        {
            EXPECT_EQ(canceled.code(), std::errc::operation_canceled);
        }
    }
}

TEST(QueuedTeardown, AppRuntimeDropsDispatchQueuedBehindRunningCallback)
{
#ifndef JSRUNTIMEHOST_APPRUNTIME_TEST_HOOKS
    GTEST_SKIP() << "Requires the AppRuntime teardown test hook.";
#else
    Watchdog watchdog{};
    auto runtime = std::make_unique<Babylon::AppRuntime>();

    auto firstStarted = std::make_shared<std::promise<void>>();
    auto releaseFirst = std::make_shared<std::promise<void>>();
    auto releaseFirstFuture = releaseFirst->get_future().share();
    runtime->Dispatch([firstStarted, releaseFirstFuture](Napi::Env) {
        firstStarted->set_value();
        releaseFirstFuture.wait();
    });
    ASSERT_EQ(firstStarted->get_future().wait_for(10s), std::future_status::ready);

    std::atomic_bool secondRan{};
    runtime->Dispatch([&secondRan](Napi::Env) {
        secondRan = true;
    });

    std::promise<void> teardownStarted{};
    auto teardownStartedFuture = teardownStarted.get_future();
    Babylon::Internal::SetAppRuntimeTeardownTestHook([&teardownStarted] {
        teardownStarted.set_value();
    });

    bool firstReleased{};
    std::thread teardown{[&runtime] {
        runtime.reset();
    }};
    const auto cleanup = gsl::finally([&] {
        Babylon::Internal::SetAppRuntimeTeardownTestHook({});
        if (!firstReleased)
        {
            releaseFirst->set_value();
        }
        if (teardown.joinable())
        {
            teardown.join();
        }
    });

    ASSERT_EQ(teardownStartedFuture.wait_for(10s), std::future_status::ready)
        << "AppRuntime teardown did not cancel its dispatch loop";
    firstReleased = true;
    releaseFirst->set_value();
    teardown.join();

    EXPECT_FALSE(secondRan.load()) << "dispatch queued before cancellation ran during teardown";
#endif
}

TEST(QueuedTeardown, NativeEngineDisposeCancelsRequestAnimationFrameQueuedForNextFrame)
{
    Watchdog watchdog{};
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    bool frameOpen{true};

    std::atomic_size_t controlCallbackCount{};
    std::atomic_size_t disposedCallbackCount{};
    auto scheduled = std::make_shared<std::promise<void>>();
    auto runtime = std::make_unique<Babylon::AppRuntime>();
    const auto finishFrame = gsl::finally([&] {
        if (frameOpen)
        {
            device.FinishRenderingCurrentFrame();
        }
    });

    runtime->Dispatch([&device, scheduled, &controlCallbackCount, &disposedCallbackCount](Napi::Env env) {
        device.AddToJavaScript(env);
        Babylon::Plugins::NativeEngine::Initialize(env);
        const auto engineConstructor = env.Global().Get("_native").As<Napi::Object>().Get("Engine").As<Napi::Function>();
        auto controlEngine = engineConstructor.New({});
        auto disposedEngine = engineConstructor.New({});
        controlEngine.Get("requestAnimationFrame").As<Napi::Function>().Call(controlEngine, {Napi::Function::New(env, [&controlCallbackCount](const Napi::CallbackInfo&) {
            ++controlCallbackCount;
        })});
        disposedEngine.Get("requestAnimationFrame").As<Napi::Function>().Call(disposedEngine, {Napi::Function::New(env, [&disposedCallbackCount](const Napi::CallbackInfo&) {
            ++disposedCallbackCount;
        })});
        disposedEngine.Get("dispose").As<Napi::Function>().Call(disposedEngine, {});
        env.Global().Set("queuedTeardownControlEngine", controlEngine);
        env.Global().Set("queuedTeardownDisposedEngine", disposedEngine);
        scheduled->set_value();
    });
    ASSERT_EQ(scheduled->get_future().wait_for(10s), std::future_status::ready);

    device.FinishRenderingCurrentFrame();
    frameOpen = false;
    device.StartRenderingCurrentFrame();
    frameOpen = true;
    device.FinishRenderingCurrentFrame();
    frameOpen = false;

    EXPECT_EQ(controlCallbackCount.load(), 1u) << "requestAnimationFrame control did not run";
    EXPECT_EQ(disposedCallbackCount.load(), 0u) << "requestAnimationFrame callback ran after NativeEngine disposal";
    DestroyRuntime(runtime);
}

TEST(QueuedTeardown, DeviceDestructionCancelsPendingTextureReadback)
{
    Watchdog watchdog{};
    auto device = std::make_unique<Babylon::Graphics::DeviceImpl>(g_deviceConfig);
    device->EnableRendering();

    const std::array<uint8_t, 4> pixels{1, 2, 3, 255};
    const auto texture = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8,
        BGFX_TEXTURE_READ_BACK, bgfx::copy(pixels.data(), static_cast<uint32_t>(pixels.size())));
    ASSERT_TRUE(bgfx::isValid(texture));

    std::array<uint8_t, 4> output{};
    auto completed = std::make_shared<std::promise<std::exception_ptr>>();
    auto completedFuture = completed->get_future();
    const auto destroyDevice = gsl::finally([&] { device.reset(); });
    device->ReadTextureAsync(texture, output, 0)
        .then(arcana::inline_scheduler, arcana::cancellation::none(),
            [completed](const arcana::expected<void, std::exception_ptr>& result) {
                completed->set_value(result.has_error() ? result.error() : nullptr);
            });
    bgfx::destroy(texture);
    ASSERT_EQ(Babylon::Graphics::DeviceImplTestAccess::PendingReadbacks(*device), 1u);

    device.reset();

    ASSERT_EQ(completedFuture.wait_for(10s), std::future_status::ready)
        << "pending readback did not settle during device destruction";
    ExpectCanceled(completedFuture.get());
}
