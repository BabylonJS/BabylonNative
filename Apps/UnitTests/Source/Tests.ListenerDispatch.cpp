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
    template<typename Callback>
    void DispatchAndWait(Babylon::AppRuntime& runtime, Callback callback)
    {
        auto completed = std::make_shared<std::promise<void>>();
        auto future = completed->get_future();
        runtime.Dispatch([callback{std::move(callback)}, completed](Napi::Env env) mutable {
            try
            {
                callback(env);
                completed->set_value();
            }
            catch (...)
            {
                completed->set_exception(std::current_exception());
            }
        });
        ASSERT_EQ(future.wait_for(std::chrono::seconds{10}), std::future_status::ready);
        EXPECT_NO_THROW(future.get());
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
    std::atomic_size_t unhandledExceptions{};
    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [&unhandledExceptions](const Napi::Error&) {
        ++unhandledExceptions;
    };
    Babylon::AppRuntime runtime{options};

    std::vector<std::string> results;
    DispatchAndWait(runtime, [&results](Napi::Env env) {
        Babylon::Plugins::NativeCamera::Initialize(env);
        env.Global().Set("_raiseNativeVideoEventForTest", Napi::Function::New(env, [](const Napi::CallbackInfo& info) {
            Babylon::Plugins::NativeVideoRaiseEventForTest(
                info[0].As<Napi::Object>(),
                info[1].As<Napi::String>().Utf8Value().c_str());
        }));
        const auto state = Napi::Eval(env, R"(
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

        results = {
            state.Get("selfRemoval").As<Napi::String>().Utf8Value(),
            state.Get("otherRemoval").As<Napi::String>().Utf8Value(),
            state.Get("firstAddition").As<Napi::String>().Utf8Value(),
            state.Get("secondAddition").As<Napi::String>().Utf8Value(),
            state.Get("throwing").As<Napi::String>().Utf8Value(),
        };
    });

    ASSERT_EQ(results.size(), 5u);
    EXPECT_EQ(results[0], "self,afterSelf,afterSelf");
    EXPECT_EQ(results[1], "removeOther,survivor");
    EXPECT_EQ(results[2], "adder,existing");
    EXPECT_EQ(results[3], "adder,existing,late");
    EXPECT_EQ(results[4], "afterThrow");
    EXPECT_TRUE(WaitForCount(unhandledExceptions, 1u));
}
#endif

#ifdef HAS_NATIVE_CAPTURE
TEST(ListenerDispatch, NativeCaptureSnapshotsCallbacksAndIsolatesExceptions)
{
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    const auto finishFrame = gsl::finally([&] { device.FinishRenderingCurrentFrame(); });

    std::atomic_size_t unhandledExceptions{};
    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [&unhandledExceptions](const Napi::Error&) {
        ++unhandledExceptions;
    };
    Babylon::AppRuntime runtime{options};

    std::vector<std::string> removalCalls;
    std::vector<std::string> additionCalls;
    std::vector<std::string> throwingCalls;
    std::promise<void> removalDone;
    std::promise<void> additionDone;
    std::promise<void> throwingDone;

    DispatchAndWait(runtime, [&](Napi::Env env) {
        device.AddToJavaScript(env);
        Babylon::Plugins::NativeCapture::Initialize(env);
        env.Global().Set("_captureDataReceivedForTest", Napi::Function::New(env, [](const Napi::CallbackInfo& info) {
            Babylon::Plugins::Internal::NativeCaptureDataReceivedForTest(info[0].As<Napi::Object>());
        }));
        const auto constructor = env.Global().Get("NativeCapture").As<Napi::Function>();
        const auto captureDataReceivedForTest = env.Global().Get("_captureDataReceivedForTest").As<Napi::Function>();

        auto removalCapture = constructor.New({});
        env.Global().Set("_removalCapture", removalCapture);
        auto disposeDuringDispatch = Napi::Function::New(env, [&](const Napi::CallbackInfo& info) {
            removalCalls.emplace_back("dispose");
            auto capture = info.Env().Global().Get("_removalCapture").As<Napi::Object>();
            capture.Get("dispose").As<Napi::Function>().Call(capture, {});
            removalDone.set_value();
        });
        auto removedCallback = Napi::Function::New(env, [&](const Napi::CallbackInfo&) {
            removalCalls.emplace_back("removed");
        });
        removalCapture.Get("addCallback").As<Napi::Function>().Call(removalCapture, {disposeDuringDispatch});
        removalCapture.Get("addCallback").As<Napi::Function>().Call(removalCapture, {removedCallback});
        captureDataReceivedForTest.Call({removalCapture});

        auto additionCapture = constructor.New({});
        env.Global().Set("_additionCapture", additionCapture);
        auto additionScheduled = std::make_shared<bool>(false);
        auto addDuringDispatch = Napi::Function::New(env, [&, additionScheduled](const Napi::CallbackInfo& info) {
            additionCalls.emplace_back("adder");
            if (!*additionScheduled)
            {
                *additionScheduled = true;
                auto capture = info.Env().Global().Get("_additionCapture").As<Napi::Object>();
                auto late = Napi::Function::New(info.Env(), [&](const Napi::CallbackInfo& lateInfo) {
                    additionCalls.emplace_back("late");
                    auto lateCapture = lateInfo.Env().Global().Get("_additionCapture").As<Napi::Object>();
                    lateCapture.Get("dispose").As<Napi::Function>().Call(lateCapture, {});
                    additionDone.set_value();
                });
                capture.Get("addCallback").As<Napi::Function>().Call(capture, {late});
                info.Env().Global().Get("_captureDataReceivedForTest").As<Napi::Function>().Call({capture});
            }
        });
        auto existingCallback = Napi::Function::New(env, [&](const Napi::CallbackInfo&) {
            additionCalls.emplace_back("existing");
        });
        additionCapture.Get("addCallback").As<Napi::Function>().Call(additionCapture, {addDuringDispatch});
        additionCapture.Get("addCallback").As<Napi::Function>().Call(additionCapture, {existingCallback});
        captureDataReceivedForTest.Call({additionCapture});

        auto throwingCapture = constructor.New({});
        env.Global().Set("_throwingCapture", throwingCapture);
        auto throwingCallback = Napi::Function::New(env, [](const Napi::CallbackInfo& info) {
            throw Napi::Error::New(info.Env(), "expected capture callback failure");
        });
        auto afterThrow = Napi::Function::New(env, [&](const Napi::CallbackInfo& info) {
            throwingCalls.emplace_back("afterThrow");
            auto capture = info.Env().Global().Get("_throwingCapture").As<Napi::Object>();
            capture.Get("dispose").As<Napi::Function>().Call(capture, {});
            throwingDone.set_value();
        });
        throwingCapture.Get("addCallback").As<Napi::Function>().Call(throwingCapture, {throwingCallback});
        throwingCapture.Get("addCallback").As<Napi::Function>().Call(throwingCapture, {afterThrow});
        captureDataReceivedForTest.Call({throwingCapture});
    });

    auto removalFuture = removalDone.get_future();
    auto additionFuture = additionDone.get_future();
    auto throwingFuture = throwingDone.get_future();
    ASSERT_EQ(removalFuture.wait_for(std::chrono::seconds{10}), std::future_status::ready);
    ASSERT_EQ(additionFuture.wait_for(std::chrono::seconds{10}), std::future_status::ready);
    ASSERT_EQ(throwingFuture.wait_for(std::chrono::seconds{10}), std::future_status::ready);
    EXPECT_TRUE(WaitForCount(unhandledExceptions, 1u));

    EXPECT_EQ(removalCalls, std::vector<std::string>{"dispose"});
    EXPECT_EQ(additionCalls, (std::vector<std::string>{"adder", "existing", "adder", "existing", "late"}));
    EXPECT_EQ(throwingCalls, std::vector<std::string>{"afterThrow"});
}
#endif

TEST(ListenerDispatch, NativeEngineIsolatesAnimationFrameCallbackExceptions)
{
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    const auto finishFrame = gsl::finally([&] { device.FinishRenderingCurrentFrame(); });

    std::atomic_size_t unhandledExceptions{};
    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [&unhandledExceptions](const Napi::Error&) {
        ++unhandledExceptions;
    };
    Babylon::AppRuntime runtime{options};

    std::vector<std::string> calls;
    std::promise<void> lateCallbackDone;
    DispatchAndWait(runtime, [&](Napi::Env env) {
        device.AddToJavaScript(env);
        Babylon::Plugins::NativeEngine::Initialize(env);
        auto engine = env.Global().Get("_native").As<Napi::Object>().Get("Engine").As<Napi::Function>().New({});
        env.Global().Set("_listenerDispatchEngine", engine);

        auto addDuringDispatch = Napi::Function::New(env, [&](const Napi::CallbackInfo& info) {
            calls.emplace_back("adder");
            auto callback = Napi::Function::New(info.Env(), [&](const Napi::CallbackInfo&) {
                calls.emplace_back("late");
                lateCallbackDone.set_value();
            });
            auto callbackEngine = info.Env().Global().Get("_listenerDispatchEngine").As<Napi::Object>();
            callbackEngine.Get("requestAnimationFrame").As<Napi::Function>().Call(callbackEngine, {callback});
        });
        auto throwingCallback = Napi::Function::New(env, [](const Napi::CallbackInfo& info) {
            throw Napi::Error::New(info.Env(), "expected animation frame callback failure");
        });
        auto afterThrow = Napi::Function::New(env, [&](const Napi::CallbackInfo&) {
            calls.emplace_back("afterThrow");
        });

        engine.Get("requestAnimationFrame").As<Napi::Function>().Call(engine, {addDuringDispatch});
        engine.Get("requestAnimationFrame").As<Napi::Function>().Call(engine, {throwingCallback});
        engine.Get("requestAnimationFrame").As<Napi::Function>().Call(engine, {afterThrow});
    });

    auto lateFuture = lateCallbackDone.get_future();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    while (lateFuture.wait_for(std::chrono::milliseconds{1}) != std::future_status::ready &&
           std::chrono::steady_clock::now() < deadline)
    {
        device.FinishRenderingCurrentFrame();
        device.StartRenderingCurrentFrame();
    }

    ASSERT_EQ(lateFuture.wait_for(std::chrono::seconds{0}), std::future_status::ready);
    EXPECT_TRUE(WaitForCount(unhandledExceptions, 1u));
    EXPECT_EQ(calls, (std::vector<std::string>{"adder", "afterThrow", "late"}));
}
