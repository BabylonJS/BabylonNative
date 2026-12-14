#include <gtest/gtest.h>

#include <Babylon/AppRuntime.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Plugins/NativeEngine.h>
#include <Babylon/Polyfills/Window.h>
#include <gsl/util>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <future>
#include <memory>
#include <string>
#include <thread>

extern Babylon::Graphics::Configuration g_deviceConfig;

namespace Babylon::Plugins
{
    bool NativeEngineDisposeDrainTestTaskStarted();
    bool NativeEngineDisposeDrainTestTaskFinished();
}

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
}

TEST(Shutdown, PendingTimers)
{
    auto initialized = std::make_shared<std::promise<void>>();
    auto callbackCount = std::make_shared<std::atomic_size_t>();

    {
        Babylon::AppRuntime runtime{FailOnUnhandledException()};
        runtime.Dispatch([initialized, callbackCount](Napi::Env env) {
            Babylon::Polyfills::Window::Initialize(env);
            const auto callback = Napi::Function::New(env, [callbackCount](const Napi::CallbackInfo&) {
                ++*callbackCount;
            });
            env.Global().Get("setTimeout").As<Napi::Function>().Call(env.Global(), {callback, Napi::Number::New(env, 60000)});
            env.Global().Get("setInterval").As<Napi::Function>().Call(env.Global(), {callback, Napi::Number::New(env, 60000)});
            initialized->set_value();
        });
        ASSERT_EQ(initialized->get_future().wait_for(10s), std::future_status::ready);
    }

    EXPECT_EQ(callbackCount->load(), 0u);
}

TEST(Shutdown, PendingPromiseAndMicrotask)
{
    struct State
    {
        std::promise<void> microtaskStarted;
        std::promise<void> releaseMicrotask;
        std::promise<void> initialized;
    };

    auto state = std::make_shared<State>();
    auto release = state->releaseMicrotask.get_future().share();
    auto runtime = std::make_unique<Babylon::AppRuntime>(FailOnUnhandledException());
    runtime->Dispatch([state, release](Napi::Env env) {
        env.Global().Set("blockMicrotask", Napi::Function::New(env, [state, release](const Napi::CallbackInfo&) {
            state->microtaskStarted.set_value();
            release.wait();
        }));
        // Some engines drain microtasks before Eval returns, so signal first.
        state->initialized.set_value();
        Napi::Eval(env, R"(
            var pendingShutdownPromise = new Promise(function () {});
            Promise.resolve().then(blockMicrotask);
        )",
            "shutdown-microtask.js");
    });

    bool microtaskReleased{};
    const auto releaseMicrotask = gsl::finally([&] {
        if (!microtaskReleased)
        {
            state->releaseMicrotask.set_value();
        }
    });
    ASSERT_EQ(state->initialized.get_future().wait_for(10s), std::future_status::ready);
    ASSERT_EQ(state->microtaskStarted.get_future().wait_for(10s), std::future_status::ready);

    std::promise<void> shutdownStarted;
    auto shutdown = std::async(std::launch::async, [&] {
        shutdownStarted.set_value();
        runtime.reset();
    });
    ASSERT_EQ(shutdownStarted.get_future().wait_for(10s), std::future_status::ready);
    state->releaseMicrotask.set_value();
    microtaskReleased = true;
    ASSERT_EQ(shutdown.wait_for(10s), std::future_status::ready);
    EXPECT_NO_THROW(shutdown.get());
}

TEST(Shutdown, UnhandledException)
{
    auto message = std::make_shared<std::promise<std::string>>();
    auto completion = message->get_future();
    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [message](const Napi::Error& error) {
        message->set_value(error.Message());
    };

    {
        Babylon::AppRuntime runtime{options};
        runtime.Dispatch([](Napi::Env env) {
            throw Napi::Error::New(env, "shutdown exception");
        });
        ASSERT_EQ(completion.wait_for(10s), std::future_status::ready);
        EXPECT_EQ(completion.get(), "shutdown exception");
    }
}

TEST(Shutdown, RuntimeDrainsNativeEngineAsyncWorkDuringOpenFrame)
{
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    const auto finishFrame = gsl::finally([&] { device.FinishRenderingCurrentFrame(); });

    auto initialized = std::make_shared<std::promise<void>>();
    {
        Babylon::AppRuntime runtime{FailOnUnhandledException()};
        runtime.Dispatch([initialized, &device](Napi::Env env) {
            device.AddToJavaScript(env);
            Babylon::Plugins::NativeEngine::Initialize(env);
            const auto engine =
                env.Global().Get("_native").As<Napi::Object>().Get("Engine").As<Napi::Function>().New({});
            env.Global().Set("shutdownEngine", engine);
            engine.Get("_disposeDrainTestSchedule").As<Napi::Function>().Call(engine, {});
            initialized->set_value();
        });
        ASSERT_EQ(initialized->get_future().wait_for(10s), std::future_status::ready);

        const auto deadline = std::chrono::steady_clock::now() + 10s;
        while (!Babylon::Plugins::NativeEngineDisposeDrainTestTaskStarted() &&
               std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::sleep_for(1ms);
        }
        ASSERT_TRUE(Babylon::Plugins::NativeEngineDisposeDrainTestTaskStarted());
        ASSERT_FALSE(Babylon::Plugins::NativeEngineDisposeDrainTestTaskFinished());
    }

    EXPECT_TRUE(Babylon::Plugins::NativeEngineDisposeDrainTestTaskFinished());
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
        auto callbackCount = std::make_shared<std::atomic_size_t>();
        {
            Babylon::AppRuntime runtime{FailOnUnhandledException()};
            runtime.Dispatch([initialized, callbackCount, &device](Napi::Env env) {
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
        }
        EXPECT_EQ(callbackCount->load(), 0u);
    }
}
