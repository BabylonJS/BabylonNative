#include <gtest/gtest.h>

#include "App.h"

#include <Babylon/Embedding/Runtime.h>
#include <Babylon/Embedding/View.h>

#include <gsl/util>
#include <napi/napi.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{
    using namespace std::chrono_literals;

    constexpr auto TestTimeout = 30s;
    constexpr auto OperationTimeout = 15s;
    constexpr uint8_t ClearRed = 32;
    constexpr uint8_t ClearGreen = 96;
    constexpr uint8_t ClearBlue = 223;

    class Watchdog final
    {
    public:
        explicit Watchdog(std::chrono::seconds timeout)
            : m_thread{[this, timeout] {
                std::unique_lock lock{m_mutex};
                if (!m_cv.wait_for(lock, timeout, [this] { return m_done; }))
                {
                    std::abort();
                }
            }}
        {
        }

        ~Watchdog()
        {
            {
                std::lock_guard lock{m_mutex};
                m_done = true;
            }
            m_cv.notify_one();
            m_thread.join();
        }

        Watchdog(const Watchdog&) = delete;
        Watchdog& operator=(const Watchdog&) = delete;

    private:
        std::mutex m_mutex;
        std::condition_variable m_cv;
        bool m_done{};
        std::thread m_thread;
    };

    struct LogState
    {
        std::mutex Mutex;
        std::vector<std::string> Errors;
    };

    Babylon::Embedding::RuntimeOptions MakeRuntimeOptions(const std::shared_ptr<LogState>& logState)
    {
        Babylon::Embedding::RuntimeOptions options{};
        options.msaaSamples = 0;
        options.log = [logState](Babylon::Embedding::LogLevel level, std::string_view message) {
            if (level == Babylon::Embedding::LogLevel::Error || level == Babylon::Embedding::LogLevel::Fatal)
            {
                std::lock_guard lock{logState->Mutex};
                logState->Errors.emplace_back(message);
            }
        };
        return options;
    }

    void ExpectNoErrors(const std::shared_ptr<LogState>& logState)
    {
        std::lock_guard lock{logState->Mutex};
        EXPECT_TRUE(logState->Errors.empty()) << (logState->Errors.empty() ? "" : logState->Errors.front());
    }

    class TestWindow final
    {
    public:
        TestWindow()
            : m_window{CreateEmbeddingTestWindow()}
        {
        }

        ~TestWindow()
        {
            DestroyEmbeddingTestWindow(m_window);
        }

        Babylon::Graphics::WindowT Get() const
        {
            return m_window;
        }

        void Resize(uint32_t width, uint32_t height)
        {
            if (!ResizeEmbeddingTestWindow(m_window, width, height))
            {
                throw std::runtime_error{"Failed to resize embedding test window."};
            }
        }

    private:
        Babylon::Graphics::WindowT m_window{};
    };

    struct RenderState
    {
        bool Ready{};
        std::string Error;
    };

    struct ScreenshotRequest
    {
        std::future<void> Requested;
        std::future<std::vector<uint8_t>> Completed;
    };

    template<typename T>
    void SetPromiseException(const std::shared_ptr<std::promise<T>>& promise)
    {
        try
        {
            promise->set_exception(std::current_exception());
        }
        catch (const std::future_error&)
        {
        }
    }

    template<typename T>
    void SetPromiseException(const std::shared_ptr<std::promise<T>>& promise, const std::string& message)
    {
        try
        {
            promise->set_exception(std::make_exception_ptr(std::runtime_error{message}));
        }
        catch (const std::future_error&)
        {
        }
    }

    void QueueRenderLoop(
        Babylon::Embedding::Runtime& runtime,
        const std::shared_ptr<std::atomic_uint32_t>& renderedFrames)
    {
        runtime.RunOnJsThread([renderedFrames](Napi::Env env) {
            env.Global().Set(
                "recordEmbeddingLifecycleFrame",
                Napi::Function::New(env, [renderedFrames](const Napi::CallbackInfo&) {
                    renderedFrames->fetch_add(1, std::memory_order_relaxed);
                }));
        },
            true);
        runtime.LoadScript("app:///Assets/babylon.es5.js");
        runtime.Eval(R"JS(
(function () {
    var state = globalThis.embeddingLifecycleState = {
        ready: false,
        error: ""
    };

    function start(engine) {
        engine.runRenderLoop(function () {
            recordEmbeddingLifecycleFrame();
            engine.clear(new BABYLON.Color4(0.125, 0.375, 0.875, 1.0), true, true, true);
        });
        state.ready = true;
    }

    try {
        if (typeof navigator !== "undefined" && navigator.gpu) {
            var canvas = document.getElementById("renderCanvas");
            var engine = new BABYLON.WebGPUEngine(canvas, {
                antialias: false,
                adaptToDeviceRatio: false
            });
            engine.initAsync().then(function () {
                start(engine);
            }, function (error) {
                state.error = String(error && (error.stack || error.message) || error);
            });
        } else {
            start(new BABYLON.NativeEngine({
                adaptToDeviceRatio: false
            }));
        }
    } catch (error) {
        state.error = String(error && (error.stack || error.message) || error);
    }
}());
)JS",
            "embedding-lifecycle-render-loop.js");
    }

    RenderState GetRenderState(Babylon::Embedding::Runtime& runtime)
    {
        auto promise = std::make_shared<std::promise<RenderState>>();
        auto future = promise->get_future();
        runtime.RunOnJsThread([promise](Napi::Env env) {
            try
            {
                const auto state = env.Global().Get("embeddingLifecycleState").As<Napi::Object>();
                promise->set_value({
                    state.Get("ready").ToBoolean().Value(),
                    state.Get("error").ToString().Utf8Value(),
                });
            }
            catch (...)
            {
                SetPromiseException(promise);
            }
        },
            true);

        if (future.wait_for(OperationTimeout) != std::future_status::ready)
        {
            throw std::runtime_error{"Timed out reading embedding render state."};
        }
        return future.get();
    }

    void WaitForRenderLoop(Babylon::Embedding::Runtime& runtime, Babylon::Embedding::View& view)
    {
        const auto deadline = std::chrono::steady_clock::now() + OperationTimeout;
        while (std::chrono::steady_clock::now() < deadline)
        {
            const auto state = GetRenderState(runtime);
            if (!state.Error.empty())
            {
                throw std::runtime_error{"Failed to initialize embedding render loop: " + state.Error};
            }
            if (state.Ready)
            {
                return;
            }
            view.RenderFrame();
            std::this_thread::sleep_for(1ms);
        }
        throw std::runtime_error{"Timed out initializing embedding render loop."};
    }

    void RenderUntilFrame(
        Babylon::Embedding::View& view,
        const std::shared_ptr<std::atomic_uint32_t>& renderedFrames,
        uint32_t previousCount)
    {
        const auto deadline = std::chrono::steady_clock::now() + OperationTimeout;
        while (std::chrono::steady_clock::now() < deadline)
        {
            view.RenderFrame();
            if (renderedFrames->load(std::memory_order_relaxed) > previousCount)
            {
                return;
            }
            std::this_thread::sleep_for(1ms);
        }
        throw std::runtime_error{"Timed out waiting for an embedding frame."};
    }

    uint32_t WaitForFramesToSettle(const std::shared_ptr<std::atomic_uint32_t>& renderedFrames)
    {
        constexpr auto StableDuration = 20ms;
        const auto deadline = std::chrono::steady_clock::now() + OperationTimeout;
        auto stableSince = std::chrono::steady_clock::now();
        auto observed = renderedFrames->load(std::memory_order_relaxed);
        while (std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::sleep_for(1ms);
            const auto current = renderedFrames->load(std::memory_order_relaxed);
            if (current != observed)
            {
                observed = current;
                stableSince = std::chrono::steady_clock::now();
            }
            else if (std::chrono::steady_clock::now() - stableSince >= StableDuration)
            {
                return observed;
            }
        }
        throw std::runtime_error{"Timed out waiting for embedding frames to settle."};
    }

    ScreenshotRequest RequestScreenshot(Babylon::Embedding::Runtime& runtime)
    {
        auto requestedPromise = std::make_shared<std::promise<void>>();
        auto completedPromise = std::make_shared<std::promise<std::vector<uint8_t>>>();
        ScreenshotRequest request{
            requestedPromise->get_future(),
            completedPromise->get_future(),
        };

        runtime.RunOnJsThread([requestedPromise, completedPromise](Napi::Env env) {
            try
            {
                const auto success = Napi::Function::New(env, [completedPromise](const Napi::CallbackInfo& info) {
                    try
                    {
                        const auto data = info[0].As<Napi::Uint8Array>();
                        completedPromise->set_value({data.Data(), data.Data() + data.ByteLength()});
                    }
                    catch (...)
                    {
                        SetPromiseException(completedPromise);
                    }
                });
                const auto error = Napi::Function::New(env, [completedPromise](const Napi::CallbackInfo& info) {
                    SetPromiseException(completedPromise, info[0].ToString().Utf8Value());
                });
                const auto testUtils = env.Global().Get("TestUtils").As<Napi::Object>();
                static_cast<void>(testUtils.Get("getFrameBufferData").As<Napi::Function>().Call(testUtils, {success, error}));
                requestedPromise->set_value();
            }
            catch (...)
            {
                SetPromiseException(requestedPromise);
                SetPromiseException(completedPromise);
            }
        },
            true);

        return request;
    }

    std::vector<uint8_t> FinishScreenshot(
        ScreenshotRequest& request,
        Babylon::Embedding::View& view)
    {
        if (request.Requested.wait_for(OperationTimeout) != std::future_status::ready)
        {
            throw std::runtime_error{"Timed out requesting an embedding screenshot."};
        }
        request.Requested.get();

        const auto deadline = std::chrono::steady_clock::now() + OperationTimeout;
        while (std::chrono::steady_clock::now() < deadline)
        {
            view.RenderFrame();
            if (request.Completed.wait_for(1ms) == std::future_status::ready)
            {
                return request.Completed.get();
            }
        }
        throw std::runtime_error{"Timed out capturing an embedding screenshot."};
    }

    std::vector<uint8_t> CaptureFrame(
        Babylon::Embedding::Runtime& runtime,
        Babylon::Embedding::View& view)
    {
        auto request = RequestScreenshot(runtime);
        return FinishScreenshot(request, view);
    }

    void ExpectClearFrame(const std::vector<uint8_t>& pixels, uint32_t width, uint32_t height)
    {
        ASSERT_EQ(pixels.size(), static_cast<size_t>(width) * height * 4);
        const auto offset = (static_cast<size_t>(height / 2) * width + width / 2) * 4;
        const auto isNear = [](uint8_t actual, uint8_t expected) {
            return std::abs(static_cast<int>(actual) - static_cast<int>(expected)) <= 3;
        };
        const bool rgba =
            isNear(pixels[offset], ClearRed) &&
            isNear(pixels[offset + 1], ClearGreen) &&
            isNear(pixels[offset + 2], ClearBlue);
        const bool bgra =
            isNear(pixels[offset], ClearBlue) &&
            isNear(pixels[offset + 1], ClearGreen) &&
            isNear(pixels[offset + 2], ClearRed);
        EXPECT_TRUE(rgba || bgra);
        EXPECT_GE(pixels[offset + 3], 250);
    }
}

TEST(EmbeddingLifecycle, RendersAcrossAttachResizeSuspendAndTeardown)
{
    Watchdog watchdog{TestTimeout};
    const auto restoreTraceOutput = gsl::finally([] { RestoreUnitTestDebugTrace(); });
    const auto logState = std::make_shared<LogState>();
    const auto renderedFrames = std::make_shared<std::atomic_uint32_t>();
    TestWindow window;
    auto runtime = std::make_unique<Babylon::Embedding::Runtime>(MakeRuntimeOptions(logState));

    runtime->Eval("globalThis.queuedHostCallValue = 41;", "embedding-lifecycle-queued.js");
    QueueRenderLoop(*runtime, renderedFrames);

    auto hostCallPromise = std::make_shared<std::promise<int>>();
    auto hostCallFuture = hostCallPromise->get_future();
    runtime->RunOnJsThread([hostCallPromise](Napi::Env env) {
        hostCallPromise->set_value(env.Global().Get("queuedHostCallValue").As<Napi::Number>().Int32Value() + 1);
    },
        true);

    {
        window.Resize(320, 180);
        Babylon::Embedding::View view{*runtime, window.Get()};
        view.Resize(320, 180, Babylon::Embedding::CoordinateUnits::Logical);
        WaitForRenderLoop(*runtime, view);

        ASSERT_EQ(hostCallFuture.wait_for(OperationTimeout), std::future_status::ready);
        EXPECT_EQ(hostCallFuture.get(), 42);

        RenderUntilFrame(view, renderedFrames, 0);
        ExpectClearFrame(CaptureFrame(*runtime, view), 320, 180);

        window.Resize(640, 360);
        view.Resize(640, 360, Babylon::Embedding::CoordinateUnits::Logical);
        RenderUntilFrame(view, renderedFrames, renderedFrames->load(std::memory_order_relaxed));
        ExpectClearFrame(CaptureFrame(*runtime, view), 640, 360);

        runtime->Suspend();
        EXPECT_TRUE(runtime->IsSuspended());
        const auto suspendedBaseline = WaitForFramesToSettle(renderedFrames);
        for (size_t index = 0; index < 5; ++index)
        {
            view.RenderFrame();
        }
        EXPECT_EQ(WaitForFramesToSettle(renderedFrames), suspendedBaseline);

        runtime->Resume();
        EXPECT_FALSE(runtime->IsSuspended());
        std::this_thread::sleep_for(20ms);
        const auto afterResume = renderedFrames->load(std::memory_order_relaxed);
        EXPECT_LE(afterResume, suspendedBaseline + 1);
        RenderUntilFrame(view, renderedFrames, afterResume);
    }

    {
        window.Resize(480, 270);
        Babylon::Embedding::View view{*runtime, window.Get()};
        view.Resize(480, 270, Babylon::Embedding::CoordinateUnits::Logical);
        RenderUntilFrame(view, renderedFrames, renderedFrames->load(std::memory_order_relaxed));
        ExpectClearFrame(CaptureFrame(*runtime, view), 480, 270);

        auto runtimeFirstScreenshot = RequestScreenshot(*runtime);
        ASSERT_EQ(runtimeFirstScreenshot.Requested.wait_for(OperationTimeout), std::future_status::ready);
        runtime.reset();
        ExpectClearFrame(FinishScreenshot(runtimeFirstScreenshot, view), 480, 270);
    }

    ExpectNoErrors(logState);
}

TEST(EmbeddingLifecycle, RuntimeAndViewMovesPreserveAttachment)
{
    Watchdog watchdog{TestTimeout};
    const auto restoreTraceOutput = gsl::finally([] { RestoreUnitTestDebugTrace(); });
    const auto logState = std::make_shared<LogState>();
    TestWindow window;

    {
        Babylon::Embedding::Runtime source{MakeRuntimeOptions(logState)};
        auto view = std::make_optional<Babylon::Embedding::View>(source, window.Get());
        Babylon::Embedding::Runtime moved{std::move(source)};

        EXPECT_THROW(
            static_cast<void>(Babylon::Embedding::View{moved, window.Get()}),
            std::runtime_error);
        view.reset();
        EXPECT_NO_THROW(static_cast<void>(Babylon::Embedding::View{moved, window.Get()}));
    }

    {
        Babylon::Embedding::Runtime source{MakeRuntimeOptions(logState)};
        Babylon::Embedding::Runtime destination{MakeRuntimeOptions(logState)};
        auto view = std::make_optional<Babylon::Embedding::View>(source, window.Get());
        destination = std::move(source);

        EXPECT_THROW(
            static_cast<void>(Babylon::Embedding::View{destination, window.Get()}),
            std::runtime_error);
        view.reset();
        EXPECT_NO_THROW(static_cast<void>(Babylon::Embedding::View{destination, window.Get()}));
    }

    {
        Babylon::Embedding::Runtime runtime{MakeRuntimeOptions(logState)};
        auto source = std::make_optional<Babylon::Embedding::View>(runtime, window.Get());
        auto moved = std::make_optional<Babylon::Embedding::View>(std::move(*source));
        source.reset();

        EXPECT_THROW(
            static_cast<void>(Babylon::Embedding::View{runtime, window.Get()}),
            std::runtime_error);
        moved.reset();
        EXPECT_NO_THROW(static_cast<void>(Babylon::Embedding::View{runtime, window.Get()}));
    }

    {
        Babylon::Embedding::Runtime sourceRuntime{MakeRuntimeOptions(logState)};
        Babylon::Embedding::Runtime destinationRuntime{MakeRuntimeOptions(logState)};
        auto source = std::make_optional<Babylon::Embedding::View>(sourceRuntime, window.Get());
        auto destination = std::make_optional<Babylon::Embedding::View>(destinationRuntime, window.Get());
        *destination = std::move(*source);
        source.reset();

        EXPECT_THROW(
            static_cast<void>(Babylon::Embedding::View{sourceRuntime, window.Get()}),
            std::runtime_error);
        EXPECT_NO_THROW(static_cast<void>(Babylon::Embedding::View{destinationRuntime, window.Get()}));
        destination.reset();
        EXPECT_NO_THROW(static_cast<void>(Babylon::Embedding::View{sourceRuntime, window.Get()}));
    }

    ExpectNoErrors(logState);
}
