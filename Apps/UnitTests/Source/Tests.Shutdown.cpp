#include <gtest/gtest.h>

#include <Babylon/AppRuntime.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Plugins/NativeEngine.h>
#include <Babylon/Polyfills/Window.h>
#include <gsl/util>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <future>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

extern Babylon::Graphics::Configuration g_deviceConfig;

namespace Babylon::Plugins
{
    // Test-only hooks defined in NativeEngine.cpp (BABYLON_NATIVE_NATIVEENGINE_TEST_HOOKS).
    bool NativeEngineDisposeDrainTestWaitForTaskStarted(uint32_t timeoutMilliseconds);
    bool NativeEngineDisposeDrainTestWaitForDisposeStarted(uint32_t timeoutMilliseconds);
    bool NativeEngineDisposeDrainTestWaitForDisposeReturned(uint32_t timeoutMilliseconds);
    void NativeEngineDisposeDrainTestReleaseTask();
    bool NativeEngineDisposeDrainTestTaskFinishedBeforeDisposeReturned();
}

#ifdef JSRUNTIMEHOST_APPRUNTIME_TEST_HOOKS
namespace Babylon::Internal
{
    // Test-only hook defined in AppRuntime.cpp. It runs inside ~AppRuntime after the dispatch loop
    // is cancelled and before the JavaScript thread is joined.
    void SetAppRuntimeTeardownTestHook(std::function<void()> hook);
}
#endif

namespace
{
    using namespace std::chrono_literals;

    Babylon::AppRuntime::Options FailOnUnhandledException()
    {
        Babylon::AppRuntime::Options options{};
        options.UnhandledExceptionHandler = [](const Napi::Error& error) {
            ADD_FAILURE() << "Unhandled JavaScript exception: " << error.Message();
        };
        return options;
    }

    // Destroys the runtime on a worker thread so a teardown deadlock can't hang the test binary.
    // Construction arms the guard without starting teardown, so setup-failure exits are covered too.
    // Join exits the process if teardown doesn't finish in time instead of blocking forever.
    class TeardownThread
    {
    public:
        explicit TeardownThread(std::unique_ptr<Babylon::AppRuntime>& runtime)
            : m_finished{m_promise.get_future()}
            , m_runtime{runtime}
        {
        }

        ~TeardownThread()
        {
            Join();
        }

        void Start()
        {
            if (m_started)
            {
                return;
            }

            m_started = true;
            m_thread = std::thread{[this] {
                m_runtime.reset();
                m_promise.set_value();
            }};
        }

        void Join()
        {
            Start();

            if (!m_thread.joinable())
            {
                return;
            }

            if (m_finished.wait_for(30s) != std::future_status::ready)
            {
                std::cerr << "AppRuntime teardown did not finish within 30s; exiting instead of hanging." << std::endl;
                std::quick_exit(1);
            }

            m_thread.join();
        }

    private:
        std::promise<void> m_promise{};
        std::future<void> m_finished;
        std::unique_ptr<Babylon::AppRuntime>& m_runtime;
        std::thread m_thread;
        bool m_started{};
    };
}

TEST(Shutdown, PendingTimers)
{
    auto initialized = std::make_shared<std::promise<void>>();
    auto callbackCount = std::make_shared<std::atomic_size_t>(0u);

    auto runtime = std::make_unique<Babylon::AppRuntime>(FailOnUnhandledException());
    TeardownThread teardown{runtime};
    runtime->Dispatch([initialized, callbackCount](Napi::Env env) {
        Babylon::Polyfills::Window::Initialize(env);
        const auto callback = Napi::Function::New(env, [callbackCount](const Napi::CallbackInfo&) {
            ++*callbackCount;
        });
        env.Global().Get("setTimeout").As<Napi::Function>().Call(env.Global(), {callback, Napi::Number::New(env, 60000)});
        env.Global().Get("setInterval").As<Napi::Function>().Call(env.Global(), {callback, Napi::Number::New(env, 60000)});
        initialized->set_value();
    });
    ASSERT_EQ(initialized->get_future().wait_for(10s), std::future_status::ready);

    teardown.Join();
    EXPECT_EQ(callbackCount->load(), 0u);
}

TEST(Shutdown, PendingPromiseAndMicrotask)
{
#ifndef JSRUNTIMEHOST_APPRUNTIME_TEST_HOOKS
    GTEST_SKIP() << "Requires the AppRuntime teardown test hook (JSRUNTIMEHOST_TESTS).";
#else
    struct State
    {
        std::promise<void> microtaskStarted;
        std::promise<void> releaseMicrotask;
        std::promise<void> initialized;
        std::atomic<bool> microtaskReturned{false};
    };

    auto state = std::make_shared<State>();
    auto release = state->releaseMicrotask.get_future().share();
    auto runtime = std::make_unique<Babylon::AppRuntime>(FailOnUnhandledException());
    TeardownThread teardown{runtime};
    runtime->Dispatch([state, release](Napi::Env env) {
        env.Global().Set("blockMicrotask", Napi::Function::New(env, [state, release](const Napi::CallbackInfo&) {
            state->microtaskStarted.set_value();
            release.wait();
            state->microtaskReturned = true;
        }));
        // Some engines drain microtasks before Eval returns, so signal first.
        state->initialized.set_value();
        Napi::Eval(env, R"(
            var pendingShutdownPromise = new Promise(function () {});
            Promise.resolve().then(blockMicrotask);
        )",
            "shutdown-microtask.js");
    });

    // The cleanup is declared last so it runs first on every exit path: it releases the microtask
    // before anything joins the JavaScript thread.
    bool microtaskReleased{};
    const auto releaseMicrotask = [&] {
        if (!microtaskReleased)
        {
            microtaskReleased = true;
            state->releaseMicrotask.set_value();
        }
    };
    const auto cleanup = gsl::finally([&] {
        releaseMicrotask();
        Babylon::Internal::SetAppRuntimeTeardownTestHook(nullptr);
    });

    ASSERT_EQ(state->initialized.get_future().wait_for(10s), std::future_status::ready);
    ASSERT_EQ(state->microtaskStarted.get_future().wait_for(10s), std::future_status::ready);

    // Signalled from inside ~AppRuntime, after it cancels the dispatch loop and before it joins the
    // JavaScript thread. The value records whether the microtask was still blocked at that point.
    auto teardownEntered = std::make_shared<std::promise<bool>>();
    auto teardownEnteredFuture = teardownEntered->get_future();
    Babylon::Internal::SetAppRuntimeTeardownTestHook([teardownEntered, state] {
        teardownEntered->set_value(!state->microtaskReturned.load());
    });

    teardown.Start();
    ASSERT_EQ(teardownEnteredFuture.wait_for(10s), std::future_status::ready) << "~AppRuntime never reached its join";
    EXPECT_TRUE(teardownEnteredFuture.get()) << "the microtask returned before teardown started";

    releaseMicrotask();
    teardown.Join();
    EXPECT_TRUE(state->microtaskReturned.load());
#endif
}

TEST(Shutdown, UnhandledException)
{
    auto message = std::make_shared<std::promise<std::string>>();
    auto completion = message->get_future();
    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [message](const Napi::Error& error) {
        message->set_value(error.Message());
    };

    auto runtime = std::make_unique<Babylon::AppRuntime>(options);
    TeardownThread teardown{runtime};
    runtime->Dispatch([](Napi::Env env) {
        throw Napi::Error::New(env, "shutdown exception");
    });
    ASSERT_EQ(completion.wait_for(10s), std::future_status::ready);
    EXPECT_EQ(completion.get(), "shutdown exception");
    teardown.Join();
}

TEST(Shutdown, RuntimeDrainsNativeEngineAsyncWorkDuringOpenFrame)
{
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    const auto finishFrame = gsl::finally([&] { device.FinishRenderingCurrentFrame(); });

    // The test task stays in flight until it is released, so the engine's dispose during runtime
    // teardown can only return before the release if it skips the drain.
    auto runtime = std::make_unique<Babylon::AppRuntime>(FailOnUnhandledException());
    TeardownThread teardown{runtime};
    const auto cleanup = gsl::finally([&] {
        Babylon::Plugins::NativeEngineDisposeDrainTestReleaseTask();
    });

    auto initialized = std::make_shared<std::promise<void>>();
    runtime->Dispatch([initialized, &device](Napi::Env env) {
        device.AddToJavaScript(env);
        Babylon::Plugins::NativeEngine::Initialize(env);
        const auto engine =
            env.Global().Get("_native").As<Napi::Object>().Get("Engine").As<Napi::Function>().New({});
        env.Global().Set("shutdownEngine", engine);
        engine.Get("_disposeDrainTestSchedule").As<Napi::Function>().Call(engine, {});
        initialized->set_value();
    });
    ASSERT_EQ(initialized->get_future().wait_for(10s), std::future_status::ready);
    ASSERT_TRUE(Babylon::Plugins::NativeEngineDisposeDrainTestWaitForTaskStarted(10000));

    teardown.Start();
    ASSERT_TRUE(Babylon::Plugins::NativeEngineDisposeDrainTestWaitForDisposeStarted(10000))
        << "runtime teardown never disposed the native engine";
    EXPECT_FALSE(Babylon::Plugins::NativeEngineDisposeDrainTestWaitForDisposeReturned(250))
        << "NativeEngine::Dispose returned while an async task was still in flight (drain missing)";

    Babylon::Plugins::NativeEngineDisposeDrainTestReleaseTask();
    teardown.Join();
    EXPECT_TRUE(Babylon::Plugins::NativeEngineDisposeDrainTestTaskFinishedBeforeDisposeReturned());
}

TEST(Shutdown, RepeatedRuntimeAndDeviceCycles)
{
    for (size_t cycle = 0; cycle < 10; ++cycle)
    {
        SCOPED_TRACE(cycle);
        Babylon::Graphics::Device device{g_deviceConfig};
        device.StartRenderingCurrentFrame();
        const auto finishFrame = gsl::finally([&] { device.FinishRenderingCurrentFrame(); });

        auto initialized = std::make_shared<std::promise<void>>();
        auto callbackCount = std::make_shared<std::atomic_size_t>(0u);
        auto runtime = std::make_unique<Babylon::AppRuntime>(FailOnUnhandledException());
        TeardownThread teardown{runtime};
        runtime->Dispatch([initialized, callbackCount, &device](Napi::Env env) {
            device.AddToJavaScript(env);
            Babylon::Polyfills::Window::Initialize(env);
            Babylon::Plugins::NativeEngine::Initialize(env);
            const auto callback = Napi::Function::New(env, [callbackCount](const Napi::CallbackInfo&) {
                ++*callbackCount;
            });
            env.Global().Get("setTimeout").As<Napi::Function>().Call(env.Global(), {callback, Napi::Number::New(env, 60000)});
            Napi::Eval(env, "var pendingCyclePromise = new Promise(function () {});", "shutdown-cycle.js");
            initialized->set_value();
        });
        ASSERT_EQ(initialized->get_future().wait_for(10s), std::future_status::ready);
        teardown.Join();
        EXPECT_EQ(callbackCount->load(), 0u);
    }
}
