#include <gtest/gtest.h>

#include <Babylon/AppRuntime.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Plugins/NativeEngine.h>
#include <gsl/util>

#ifdef HAS_NATIVE_CAMERA
#include <Babylon/Plugins/NativeCamera.h>
#endif

#ifdef HAS_NATIVE_CAPTURE
#include <Babylon/Plugins/NativeCapture.h>
#endif

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

extern Babylon::Graphics::Configuration g_deviceConfig;

#ifdef HAS_NATIVE_CAMERA
namespace Babylon::Plugins
{
    void NativeVideoRaiseEventForTest(Napi::Object video, const char* eventType);
}
#endif

#ifdef HAS_NATIVE_CAPTURE
namespace Babylon::Plugins::Internal
{
    void NativeCaptureDataReceivedForTest(Napi::Object capture);
}
#endif

namespace
{
    struct ListenerDispatchState
    {
        std::atomic_size_t UnhandledExceptions{};
        std::vector<std::string> Results;
        std::vector<std::string> RemovalCalls;
        std::vector<std::string> AdditionCalls;
        std::vector<std::string> ThrowingCalls;
        std::vector<std::string> EngineCalls;
        std::promise<void> RemovalDone;
        std::promise<void> AdditionDone;
        std::promise<void> ThrowingDone;
        std::promise<void> EngineDone;
    };

    template<typename Callback>
    std::string DispatchAndWait(Babylon::AppRuntime& runtime, Callback callback)
    {
        auto completed = std::make_shared<std::promise<std::string>>();
        auto future = completed->get_future();
        runtime.Dispatch([callback{std::move(callback)}, completed](Napi::Env env) mutable {
            try
            {
                callback(env);
                completed->set_value({});
            }
            catch (const Napi::Error& error)
            {
                completed->set_value(Napi::GetErrorString(error));
            }
            catch (const std::exception& error)
            {
                completed->set_value(error.what());
            }
            catch (...)
            {
                completed->set_value("unknown dispatch exception");
            }
        });
        if (future.wait_for(std::chrono::seconds{10}) != std::future_status::ready)
        {
            return "runtime dispatch timed out";
        }
        return future.get();
    }

    bool WaitForCount(const std::atomic_size_t& count, size_t expected)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
        while (count.load() != expected && std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        return count.load() == expected;
    }
}

#ifdef HAS_NATIVE_CAMERA
TEST(ListenerDispatch, NativeVideoSnapshotsListenersAndIsolatesExceptions)
{
    auto state = std::make_shared<ListenerDispatchState>();
    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [state](const Napi::Error&) {
        ++state->UnhandledExceptions;
    };
    Babylon::AppRuntime runtime{options};

    ASSERT_EQ(DispatchAndWait(runtime, [state](Napi::Env env) {
        Babylon::Plugins::NativeCamera::Initialize(env);
        env.Global().Set("_raiseNativeVideoEventForTest", Napi::Function::New(env, [](const Napi::CallbackInfo& info) {
            Babylon::Plugins::NativeVideoRaiseEventForTest(
                info[0].As<Napi::Object>(),
                info[1].As<Napi::String>().Utf8Value().c_str());
        }));
        const auto jsState = Napi::Eval(env, R"(
            (function() {
                var video = (new _native.Camera()).createVideo();
                var result = {};

                var calls = [];
                var selfRemoving = function() {
                    calls.push("self");
                    video.removeEventListener("self", selfRemoving);
                };
                var afterSelf = function() { calls.push("afterSelf"); };
                video.addEventListener("self", selfRemoving);
                video.addEventListener("self", afterSelf);
                _raiseNativeVideoEventForTest(video, "self");
                _raiseNativeVideoEventForTest(video, "self");
                result.selfRemoval = calls.join(",");

                calls = [];
                var removed = function() { calls.push("removed"); };
                var removeOther = function() {
                    calls.push("removeOther");
                    video.removeEventListener("other", removed);
                };
                var survivor = function() { calls.push("survivor"); };
                video.addEventListener("other", removeOther);
                video.addEventListener("other", removed);
                video.addEventListener("other", survivor);
                _raiseNativeVideoEventForTest(video, "other");
                result.otherRemoval = calls.join(",");

                calls = [];
                var added = false;
                var late = function() { calls.push("late"); };
                var addDuringDispatch = function() {
                    calls.push("adder");
                    if (!added) {
                        added = true;
                        video.addEventListener("addition", late);
                    }
                };
                var existing = function() { calls.push("existing"); };
                video.addEventListener("addition", addDuringDispatch);
                video.addEventListener("addition", existing);
                _raiseNativeVideoEventForTest(video, "addition");
                result.firstAddition = calls.join(",");
                calls = [];
                _raiseNativeVideoEventForTest(video, "addition");
                result.secondAddition = calls.join(",");

                calls = [];
                video.addEventListener("throwing", function() { throw new Error("expected video listener failure"); });
                video.addEventListener("throwing", function() { calls.push("afterThrow"); });
                _raiseNativeVideoEventForTest(video, "throwing");
                result.throwing = calls.join(",");
                return result;
            })()
        )",
            "native-video-listener-dispatch.js")
                                 .As<Napi::Object>();

        state->Results = {
            jsState.Get("selfRemoval").As<Napi::String>().Utf8Value(),
            jsState.Get("otherRemoval").As<Napi::String>().Utf8Value(),
            jsState.Get("firstAddition").As<Napi::String>().Utf8Value(),
            jsState.Get("secondAddition").As<Napi::String>().Utf8Value(),
            jsState.Get("throwing").As<Napi::String>().Utf8Value(),
        };
    }),
        "");

    ASSERT_EQ(state->Results.size(), 5u);
    EXPECT_EQ(state->Results[0], "self,afterSelf,afterSelf");
    EXPECT_EQ(state->Results[1], "removeOther,survivor");
    EXPECT_EQ(state->Results[2], "adder,existing");
    EXPECT_EQ(state->Results[3], "adder,existing,late");
    EXPECT_EQ(state->Results[4], "afterThrow");
    EXPECT_TRUE(WaitForCount(state->UnhandledExceptions, 1u));
}
#endif

#ifdef HAS_NATIVE_CAPTURE
TEST(ListenerDispatch, NativeCaptureSnapshotsCallbacksAndIsolatesExceptions)
{
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    const auto finishFrame = gsl::finally([&] { device.FinishRenderingCurrentFrame(); });

    auto state = std::make_shared<ListenerDispatchState>();
    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [state](const Napi::Error&) {
        ++state->UnhandledExceptions;
    };
    Babylon::AppRuntime runtime{options};

    auto removalFuture = state->RemovalDone.get_future();
    auto additionFuture = state->AdditionDone.get_future();
    auto throwingFuture = state->ThrowingDone.get_future();

    ASSERT_EQ(DispatchAndWait(runtime, [&device, state](Napi::Env env) {
        device.AddToJavaScript(env);
        Babylon::Plugins::NativeCapture::Initialize(env);
        env.Global().Set("_captureDataReceivedForTest", Napi::Function::New(env, [](const Napi::CallbackInfo& info) {
            Babylon::Plugins::Internal::NativeCaptureDataReceivedForTest(info[0].As<Napi::Object>());
        }));
        const auto constructor = env.Global().Get("NativeCapture").As<Napi::Function>();
        const auto captureDataReceivedForTest = env.Global().Get("_captureDataReceivedForTest").As<Napi::Function>();

        auto removalCapture = constructor.New({});
        env.Global().Set("_removalCapture", removalCapture);
        auto disposeDuringDispatch = Napi::Function::New(env, [state](const Napi::CallbackInfo& info) {
            state->RemovalCalls.emplace_back("dispose");
            auto capture = info.Env().Global().Get("_removalCapture").As<Napi::Object>();
            capture.Get("dispose").As<Napi::Function>().Call(capture, {});
            state->RemovalDone.set_value();
            throw Napi::Error::New(info.Env(), "expected disposed capture callback failure");
        });
        auto removedCallback = Napi::Function::New(env, [state](const Napi::CallbackInfo&) {
            state->RemovalCalls.emplace_back("removed");
        });
        removalCapture.Get("addCallback").As<Napi::Function>().Call(removalCapture, {disposeDuringDispatch});
        removalCapture.Get("addCallback").As<Napi::Function>().Call(removalCapture, {removedCallback});
        captureDataReceivedForTest.Call({removalCapture});

        auto additionCapture = constructor.New({});
        env.Global().Set("_additionCapture", additionCapture);
        auto additionScheduled = std::make_shared<bool>(false);
        auto addDuringDispatch = Napi::Function::New(env, [state, additionScheduled](const Napi::CallbackInfo& info) {
            state->AdditionCalls.emplace_back("adder");
            if (!*additionScheduled)
            {
                *additionScheduled = true;
                auto capture = info.Env().Global().Get("_additionCapture").As<Napi::Object>();
                auto late = Napi::Function::New(info.Env(), [state](const Napi::CallbackInfo& lateInfo) {
                    state->AdditionCalls.emplace_back("late");
                    auto lateCapture = lateInfo.Env().Global().Get("_additionCapture").As<Napi::Object>();
                    lateCapture.Get("dispose").As<Napi::Function>().Call(lateCapture, {});
                    state->AdditionDone.set_value();
                });
                capture.Get("addCallback").As<Napi::Function>().Call(capture, {late});
                info.Env().Global().Get("_captureDataReceivedForTest").As<Napi::Function>().Call({capture});
            }
        });
        auto existingCallback = Napi::Function::New(env, [state](const Napi::CallbackInfo&) {
            state->AdditionCalls.emplace_back("existing");
        });
        additionCapture.Get("addCallback").As<Napi::Function>().Call(additionCapture, {addDuringDispatch});
        additionCapture.Get("addCallback").As<Napi::Function>().Call(additionCapture, {existingCallback});
        captureDataReceivedForTest.Call({additionCapture});

        auto throwingCapture = constructor.New({});
        env.Global().Set("_throwingCapture", throwingCapture);
        auto throwingCallback = Napi::Function::New(env, [](const Napi::CallbackInfo& info) {
            throw Napi::Error::New(info.Env(), "expected capture callback failure");
        });
        auto afterThrow = Napi::Function::New(env, [state](const Napi::CallbackInfo& info) {
            state->ThrowingCalls.emplace_back("afterThrow");
            auto capture = info.Env().Global().Get("_throwingCapture").As<Napi::Object>();
            capture.Get("dispose").As<Napi::Function>().Call(capture, {});
            state->ThrowingDone.set_value();
        });
        throwingCapture.Get("addCallback").As<Napi::Function>().Call(throwingCapture, {throwingCallback});
        throwingCapture.Get("addCallback").As<Napi::Function>().Call(throwingCapture, {afterThrow});
        captureDataReceivedForTest.Call({throwingCapture});
    }),
        "");

    ASSERT_EQ(removalFuture.wait_for(std::chrono::seconds{10}), std::future_status::ready);
    ASSERT_EQ(additionFuture.wait_for(std::chrono::seconds{10}), std::future_status::ready);
    ASSERT_EQ(throwingFuture.wait_for(std::chrono::seconds{10}), std::future_status::ready);
    EXPECT_TRUE(WaitForCount(state->UnhandledExceptions, 2u));

    EXPECT_EQ(state->RemovalCalls, std::vector<std::string>{"dispose"});
    EXPECT_EQ(state->AdditionCalls, (std::vector<std::string>{"adder", "existing", "adder", "existing", "late"}));
    EXPECT_EQ(state->ThrowingCalls, std::vector<std::string>{"afterThrow"});
}
#endif

TEST(ListenerDispatch, NativeEngineIsolatesAnimationFrameCallbackExceptions)
{
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    const auto finishFrame = gsl::finally([&] { device.FinishRenderingCurrentFrame(); });

    auto state = std::make_shared<ListenerDispatchState>();
    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [state](const Napi::Error&) {
        ++state->UnhandledExceptions;
    };
    Babylon::AppRuntime runtime{options};

    auto engineFuture = state->EngineDone.get_future();
    ASSERT_EQ(DispatchAndWait(runtime, [&device, state](Napi::Env env) {
        device.AddToJavaScript(env);
        Babylon::Plugins::NativeEngine::Initialize(env);
        auto engine = env.Global().Get("_native").As<Napi::Object>().Get("Engine").As<Napi::Function>().New({});
        env.Global().Set("_listenerDispatchEngine", engine);

        auto addDuringDispatch = Napi::Function::New(env, [state](const Napi::CallbackInfo& info) {
            state->EngineCalls.emplace_back("adder");
            auto disposeAndThrow = Napi::Function::New(info.Env(), [state](const Napi::CallbackInfo& callbackInfo) {
                state->EngineCalls.emplace_back("disposeAndThrow");
                auto engine = callbackInfo.Env().Global().Get("_listenerDispatchEngine").As<Napi::Object>();
                engine.Get("dispose").As<Napi::Function>().Call(engine, {});
                throw Napi::Error::New(callbackInfo.Env(), "expected disposed animation frame callback failure");
            });
            auto afterDisposedThrow = Napi::Function::New(info.Env(), [state](const Napi::CallbackInfo&) {
                state->EngineCalls.emplace_back("afterDisposedThrow");
                state->EngineDone.set_value();
            });
            auto callbackEngine = info.Env().Global().Get("_listenerDispatchEngine").As<Napi::Object>();
            callbackEngine.Get("requestAnimationFrame").As<Napi::Function>().Call(callbackEngine, {disposeAndThrow});
            callbackEngine.Get("requestAnimationFrame").As<Napi::Function>().Call(callbackEngine, {afterDisposedThrow});
        });
        auto throwingCallback = Napi::Function::New(env, [](const Napi::CallbackInfo& info) {
            throw Napi::Error::New(info.Env(), "expected animation frame callback failure");
        });
        auto afterThrow = Napi::Function::New(env, [state](const Napi::CallbackInfo&) {
            state->EngineCalls.emplace_back("afterThrow");
        });

        engine.Get("requestAnimationFrame").As<Napi::Function>().Call(engine, {addDuringDispatch});
        engine.Get("requestAnimationFrame").As<Napi::Function>().Call(engine, {throwingCallback});
        engine.Get("requestAnimationFrame").As<Napi::Function>().Call(engine, {afterThrow});
    }),
        "");

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    while (engineFuture.wait_for(std::chrono::milliseconds{1}) != std::future_status::ready &&
           std::chrono::steady_clock::now() < deadline)
    {
        device.FinishRenderingCurrentFrame();
        device.StartRenderingCurrentFrame();
    }

    ASSERT_EQ(engineFuture.wait_for(std::chrono::seconds{0}), std::future_status::ready);
    EXPECT_TRUE(WaitForCount(state->UnhandledExceptions, 2u));
    EXPECT_EQ(state->EngineCalls, (std::vector<std::string>{"adder", "afterThrow", "disposeAndThrow", "afterDisposedThrow"}));
}
