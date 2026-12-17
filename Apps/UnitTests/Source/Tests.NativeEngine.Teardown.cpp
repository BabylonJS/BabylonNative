#include <gtest/gtest.h>

#include <Babylon/AppRuntime.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Plugins/NativeEngine.h>
#include <gsl/util>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <future>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <utility>

extern Babylon::Graphics::Configuration g_deviceConfig;

namespace Babylon::Plugins
{
    // Test-only hooks defined in NativeEngine.cpp (compiled in when BABYLON_NATIVE_BUILD_APPS is
    // set). The native engine exposes a JS method "_disposeDrainTestSchedule" that schedules a
    // tracked threadpool task which stays in flight until NativeEngineDisposeDrainTestReleaseTask.
    bool NativeEngineDisposeDrainTestWaitForTaskStarted(uint32_t timeoutMilliseconds);
    bool NativeEngineDisposeDrainTestWaitForDisposeStarted(uint32_t timeoutMilliseconds);
    bool NativeEngineDisposeDrainTestWaitForDisposeReturned(uint32_t timeoutMilliseconds);
    void NativeEngineDisposeDrainTestReleaseTask();
    bool NativeEngineDisposeDrainTestTaskFinishedBeforeDisposeReturned();
#ifdef BABYLON_NATIVE_NATIVEENGINE_NAPI_REMOVE_WRAP_TEST_HOOK
    bool NativeEngineTextureContinuationTestWaitForStarted(uint32_t timeoutMilliseconds);
    bool NativeEngineTextureContinuationTestWaitForDispatched(uint32_t timeoutMilliseconds);
    void NativeEngineTextureContinuationTestRelease();
    napi_status NativeEngineTextureContinuationTestDestroy(Napi::Env env, Napi::Object engine);
#endif
}

// Regression test for the loadTexture async-teardown race. NativeEngine::Dispose must drain
// in-flight threadpool tasks (created via TrackAsyncTask, the same mechanism the async texture
// and shader loaders use) before teardown frees the resources those tasks touch.
//
// The native engine's test-only "_disposeDrainTestSchedule" schedules such a tracked task, which
// stays in flight until the test releases it. We dispose the engine while the task is held:
//   * With the drain, Dispose can't return until the task is released, so the task always
//     finishes before Dispose returns, regardless of scheduling.
//   * Without it, Dispose returns while the task is still held, which the test observes before
//     releasing the task.
// The task touches no graphics resources, so the test never relies on undefined behaviour.
TEST(NativeEngineTeardown, DisposeDrainsInFlightAsyncTask)
{
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();

    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [](const Napi::Error& error) {
        std::cerr << "[Uncaught Error] " << Napi::GetErrorString(error) << std::endl;
        std::quick_exit(1);
    };

    Babylon::AppRuntime runtime{options};
    const auto finishFrame = gsl::finally([&] { device.FinishRenderingCurrentFrame(); });
    // Releases the task on every exit path before the runtime is destroyed, so a failed check
    // can't leave the engine's drain waiting on it.
    const auto releaseTask = gsl::finally([] { Babylon::Plugins::NativeEngineDisposeDrainTestReleaseTask(); });

    // Create a native engine and schedule the in-flight tracked task.
    auto scheduled = std::make_shared<std::promise<void>>();
    runtime.Dispatch([&device, scheduled](Napi::Env env) {
        device.AddToJavaScript(env);
        Babylon::Plugins::NativeEngine::Initialize(env);

        auto nativeObject = env.Global().Get("_native").As<Napi::Object>();
        auto engine = nativeObject.Get("Engine").As<Napi::Function>().New({});
        env.Global().Set("_testEngine", engine);
        engine.Get("_disposeDrainTestSchedule").As<Napi::Function>().Call(engine, {});
        scheduled->set_value();
    });

    // The task state is process-wide; read it only after this test's schedule reset it.
    ASSERT_EQ(scheduled->get_future().wait_for(std::chrono::seconds{30}), std::future_status::ready);
    ASSERT_TRUE(Babylon::Plugins::NativeEngineDisposeDrainTestWaitForTaskStarted(30000))
        << "async task never started; cannot exercise the teardown drain";

    // Dispose the engine on the JS thread while the task is held in flight.
    auto disposed = std::make_shared<std::promise<void>>();
    runtime.Dispatch([disposed](Napi::Env env) {
        auto engine = env.Global().Get("_testEngine").As<Napi::Object>();
        engine.Get("dispose").As<Napi::Function>().Call(engine, {});
        disposed->set_value();
    });

    ASSERT_TRUE(Babylon::Plugins::NativeEngineDisposeDrainTestWaitForDisposeStarted(30000));
    EXPECT_FALSE(Babylon::Plugins::NativeEngineDisposeDrainTestWaitForDisposeReturned(250))
        << "NativeEngine::Dispose returned while an async task was still in flight (drain missing)";

    Babylon::Plugins::NativeEngineDisposeDrainTestReleaseTask();
    ASSERT_EQ(disposed->get_future().wait_for(std::chrono::seconds{30}), std::future_status::ready);
    EXPECT_TRUE(Babylon::Plugins::NativeEngineDisposeDrainTestTaskFinishedBeforeDisposeReturned())
        << "NativeEngine::Dispose returned while an async task was still in flight (drain missing)";
}

#if defined(HAS_NATIVE_IMAGE_LOADING) && defined(BABYLON_NATIVE_NATIVEENGINE_NAPI_REMOVE_WRAP_TEST_HOOK)
TEST(NativeEngineTeardown, TextureCompletionSurvivesOwnerDestruction)
{
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();

    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [](const Napi::Error& error) {
        std::cerr << "[Uncaught Error] " << Napi::GetErrorString(error) << std::endl;
        std::quick_exit(1);
    };

    Babylon::AppRuntime runtime{options};
    const auto finishFrame = gsl::finally([&] { device.FinishRenderingCurrentFrame(); });
    const auto releaseContinuation = gsl::finally([] { Babylon::Plugins::NativeEngineTextureContinuationTestRelease(); });

    auto scheduled = std::make_shared<std::promise<void>>();
    runtime.Dispatch([&device, scheduled](Napi::Env env) {
        device.AddToJavaScript(env);
        Babylon::Plugins::NativeEngine::Initialize(env);

        auto engine = env.Global().Get("_native").As<Napi::Object>().Get("Engine").As<Napi::Function>().New({});
        engine.Get("_textureContinuationTestArm").As<Napi::Function>().Call(engine, {});
        auto texture = engine.Get("createTexture").As<Napi::Function>().Call(engine, {});
        auto invalidImage = Napi::Uint8Array::New(env, 1);
        auto settled = Napi::Function::New(env, [](const Napi::CallbackInfo&) {});
        engine.Get("loadTexture").As<Napi::Function>().Call(engine, {texture, invalidImage, Napi::Boolean::New(env, false), Napi::Boolean::New(env, false), Napi::Boolean::New(env, false), settled, settled});
        env.Global().Set("_testEngine", engine);
        scheduled->set_value();
    });

    ASSERT_EQ(scheduled->get_future().wait_for(std::chrono::seconds{30}), std::future_status::ready);
    ASSERT_TRUE(Babylon::Plugins::NativeEngineTextureContinuationTestWaitForStarted(30000))
        << "texture completion never reached the continuation gate";

    auto destroyed = std::make_shared<std::promise<napi_status>>();
    runtime.Dispatch([destroyed](Napi::Env env) {
        auto engine = env.Global().Get("_testEngine").As<Napi::Object>();
        const auto status = Babylon::Plugins::NativeEngineTextureContinuationTestDestroy(env, engine);
        if (status == napi_ok)
        {
            env.Global().Set("_testEngine", env.Undefined());
        }
        destroyed->set_value(status);
    });

    auto destroyedFuture = destroyed->get_future();
    ASSERT_EQ(destroyedFuture.wait_for(std::chrono::seconds{30}), std::future_status::ready);
    ASSERT_EQ(destroyedFuture.get(), napi_ok);

    Babylon::Plugins::NativeEngineTextureContinuationTestRelease();
    EXPECT_TRUE(Babylon::Plugins::NativeEngineTextureContinuationTestWaitForDispatched(30000))
        << "texture completion was not dispatched after its NativeEngine owner was destroyed";
}
#endif

#ifdef HAS_SHADER_COMPILER
// A program deleted (and submitted) in the same JS turn as createProgramAsync must not be compiled
// or reported: Babylon.js has disposed the effect, so onSuccess would initialize a deleted program
// and onError would be logged as a compile failure. A second, undeleted program compiles the same
// sources after it; once it settles, extra frames give the deleted program's continuation time to run.
TEST(NativeEngineTeardown, DeletedAsyncProgramDoesNotSettle)
{
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();

    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [](const Napi::Error& error) {
        std::cerr << "[Uncaught Error] " << Napi::GetErrorString(error) << std::endl;
        std::quick_exit(1);
    };

    {
        Babylon::AppRuntime runtime{options};
        runtime.Dispatch([&device](Napi::Env env) {
            device.AddToJavaScript(env);
            Babylon::Plugins::NativeEngine::Initialize(env);

            auto engine = env.Global().Get("_native").As<Napi::Object>().Get("Engine").As<Napi::Function>().New({});
            auto state = Napi::Eval(env, R"(
                (function(engine) {
                    const vertexSource = "#version 300 es\nprecision highp float;\nin vec3 position;\n" +
                        "void main() { gl_Position = vec4(position, 1.0); }\n";
                    const fragmentSource = "#version 300 es\nprecision highp float;\nout vec4 color;\n" +
                        "void main() { color = vec4(1.0); }\n";
                    const state = { deleted: "", control: "" };
                    const stream = new _native.NativeDataStream(function() {});
                    engine.setCommandDataStream({_nativeDataStream: stream});

                    const deleted = engine.createProgramAsync(vertexSource, fragmentSource,
                        () => { state.deleted = "onSuccess"; },
                        (error) => { state.deleted = "onError: " + error; });
                    const words = new Uint32Array([..._native.Engine.COMMAND_DELETEPROGRAM, ...deleted]);
                    stream.writeBuffer(words.buffer, words.length);
                    engine.submitCommands();

                    engine.createProgramAsync(vertexSource, fragmentSource,
                        () => { state.control = "onSuccess"; },
                        (error) => { state.control = "onError: " + error; });
                    return state;
                })
            )", "deleted-async-program.js").As<Napi::Function>().Call({engine});
            env.Global().Set("_testEngine", engine);
            env.Global().Set("_testState", state);
        });

        const auto readState = [&runtime, &device]() {
            std::promise<std::pair<std::string, std::string>> promise;
            runtime.Dispatch([&promise](Napi::Env env) {
                auto state = env.Global().Get("_testState").As<Napi::Object>();
                promise.set_value({state.Get("deleted").As<Napi::String>().Utf8Value(), state.Get("control").As<Napi::String>().Utf8Value()});
            });
            auto future = promise.get_future();
            while (future.wait_for(std::chrono::milliseconds{1}) != std::future_status::ready)
            {
                device.FinishRenderingCurrentFrame();
                device.StartRenderingCurrentFrame();
            }
            return future.get();
        };

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
        auto state = readState();
        while (state.second.empty() && std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
            state = readState();
        }
        EXPECT_EQ(state.second, "onSuccess") << "the undeleted program did not compile";
        if (state.second == "onSuccess")
        {
            const auto settleDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{500};
            while (std::chrono::steady_clock::now() < settleDeadline)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds{5});
                state = readState();
            }
            EXPECT_EQ(state.first, "") << "a program deleted before its async compilation completed was reported";
        }
    }

    device.FinishRenderingCurrentFrame();
}
#endif
