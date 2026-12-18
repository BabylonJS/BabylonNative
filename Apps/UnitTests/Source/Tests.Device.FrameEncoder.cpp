#include <gtest/gtest.h>

#include <Babylon/AppRuntime.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Graphics/DeviceContext.h>
#include <Babylon/Graphics/FrameBuffer.h>
#include <Babylon/Graphics/Texture.h>
#include <Babylon/Plugins/NativeEngine.h>
#include "DeviceImplTestAccess.h"
#include <napi/pointer.h>
#ifdef HAS_TEST_UTILS
#include <Babylon/Plugins/TestUtils.h>
#endif

#include <chrono>
#include <array>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <gsl/gsl>
#include <memory>
#include <stdexcept>
#include <thread>
#include <utility>

extern Babylon::Graphics::Configuration g_deviceConfig;

// Regression coverage for BabylonJS/BabylonNative#1767.
//
// NativeXr::Impl::BeginUpdate creates its per-view framebuffers in a continuation chained as
// make_task(AfterRenderScheduler).then(runtimeScheduler, ...), and then performed the WebXR
// implicit clear with:
//
//     frameBuffer.Clear(*GraphicsContext.GetActiveEncoder(), ...);
//
// AfterRenderScheduler is ticked at the tail of FinishRenderingCurrentFrame, i.e. after the frame
// encoder has already been ended and nulled, so that continuation runs on the runtime thread with
// no frame in flight and the dereference crashed (EXC_BAD_ACCESS on iOS/ARKit).
//
// NativeXr itself is only built for Android and iOS, so these tests pin the underlying
// DeviceContext contract that the fix relies on, which is reproducible on any desktop backend:
//
//   1. Outside a frame, GetActiveEncoder() is null -- the precondition that made the old code
//      dereference a null pointer.
//   2. Holding a FrameCompletionScope guarantees a non-null encoder, because
//      StartRenderingCurrentFrame publishes the encoder *before* it opens the gate that
//      FrameCompletionScope acquisition waits on.
//
// Both tests drive frames from the test thread only (BABYLON_NATIVE_CHECK_THREAD_AFFINITY is on in
// CI, and Start/FinishRenderingCurrentFrame are render-thread affine); the AppRuntime thread stands
// in for the runtime/JS thread that the XR continuation runs on.

namespace
{
    template<typename T>
    void SetPromiseException(std::promise<T>& promise, std::string message)
    {
        promise.set_exception(std::make_exception_ptr(std::runtime_error{std::move(message)}));
    }

    // Runs `callback` on the AppRuntime (runtime/JS) thread and blocks until it returns.
    template<typename CallbackT>
    void RunOnRuntimeThread(Babylon::AppRuntime& runtime, CallbackT callback)
    {
        std::promise<void> completed;
        auto future = completed.get_future();
        runtime.Dispatch([&completed, &callback](Napi::Env env) {
            try
            {
                callback(env);
                completed.set_value();
            }
            catch (const Napi::Error& error)
            {
                SetPromiseException(completed, error.Message());
            }
            catch (const std::exception& exception)
            {
                SetPromiseException(completed, exception.what());
            }
            catch (...)
            {
                SetPromiseException(completed, "Unknown runtime callback failure.");
            }
        });
        future.get();
    }

#ifdef HAS_TEST_UTILS
    std::filesystem::path CreateUniqueTemporaryDirectory()
    {
        static std::atomic<uint64_t> nextId{};
        const auto root = std::filesystem::temp_directory_path();
        const auto timestamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (uint32_t attempt = 0; attempt < 100; ++attempt)
        {
            const auto candidate = root /
                                   ("BabylonNative-TestUtils-" + std::to_string(timestamp) + "-" + std::to_string(nextId++));
            std::error_code error;
            if (std::filesystem::create_directory(candidate, error))
            {
                return candidate;
            }
            if (error)
            {
                throw std::filesystem::filesystem_error{"Unable to create TestUtils fixture", candidate, error};
            }
        }
        throw std::runtime_error{"Unable to create a unique TestUtils fixture."};
    }
#endif
}

// The state the crash depended on: between frames there is no encoder to dereference.
TEST(Device, ActiveEncoderIsNullOutsideFrame)
{
    Babylon::Graphics::Device device{g_deviceConfig};

    // Drive one complete frame so bgfx is initialized and a frame has genuinely started and
    // finished. FinishRenderingCurrentFrame ends the encoder and clears it.
    device.StartRenderingCurrentFrame();
    device.FinishRenderingCurrentFrame();

    Babylon::AppRuntime runtime{};

    bgfx::Encoder* encoderOutsideFrame{reinterpret_cast<bgfx::Encoder*>(~uintptr_t{0})};
    RunOnRuntimeThread(runtime, [&device, &encoderOutsideFrame](Napi::Env env) {
        device.AddToJavaScript(env);
        auto& context = Babylon::Graphics::DeviceContext::GetFromJavaScript(env);
        encoderOutsideFrame = context.GetActiveEncoder();
    });

    // No frame is in flight (the test thread is the only frame driver and it is parked here), so
    // this is deterministic. Pre-#1767-fix NativeXr dereferenced exactly this value.
    EXPECT_EQ(encoderOutsideFrame, nullptr)
        << "GetActiveEncoder() must report null outside a frame so callers can tell that "
           "dereferencing it is unsafe";
}

TEST(Device, FrameBufferMultisamplingTracksItsOwnTarget)
{
#ifdef HAS_TEST_UTILS
    const auto writeErrorRoot = CreateUniqueTemporaryDirectory();
    const auto removeWriteErrorRoot = gsl::finally([&writeErrorRoot] {
        std::error_code error;
        std::filesystem::remove_all(writeErrorRoot, error);
        EXPECT_FALSE(error) << error.message();
    });
#endif
    auto config = g_deviceConfig;
    config.MSAASamples = 4;
    Babylon::Graphics::Device device{config};
    Babylon::AppRuntime runtime{};
    device.StartRenderingCurrentFrame();
    bool frameActive{true};
    const auto finishFrame = [&] {
        if (std::exchange(frameActive, false))
        {
            device.FinishRenderingCurrentFrame();
        }
    };
    const auto finishFrameOnExit = gsl::finally(finishFrame);
    RunOnRuntimeThread(runtime, [&](Napi::Env env) {
        device.AddToJavaScript(env);
        auto& context = Babylon::Graphics::DeviceContext::GetFromJavaScript(env);
        Babylon::Graphics::FrameBuffer backBuffer{context, BGFX_INVALID_HANDLE, 0, 0, true, true, true};
        Babylon::Graphics::FrameBuffer singleSample{context, BGFX_INVALID_HANDLE, 64, 64, false, true, true};
        Babylon::Graphics::FrameBuffer multisample{context, BGFX_INVALID_HANDLE, 64, 64, false, true, true, -1, true};
        const auto xrHandle = bgfx::createFrameBuffer(64, 64, bgfx::TextureFormat::RGBA8);
        if (!bgfx::isValid(xrHandle))
        {
            throw std::runtime_error{"Unable to create the XR framebuffer fixture."};
        }
        Babylon::Graphics::FrameBuffer xrBackBuffer{context, xrHandle, 64, 64, true, false, false};
        EXPECT_EQ(context.GetMSAASamples(), 4);
        EXPECT_TRUE(backBuffer.IsMultisampled());
#ifdef HAS_TEST_UTILS
        Babylon::Plugins::TestUtils::Initialize(env, g_deviceConfig.Window);
        const auto testUtils = env.Global().Get("TestUtils").As<Napi::Object>();
        const auto setSamples = testUtils.Get("setMSAASamples").As<Napi::Function>();
        const auto getStats = testUtils.Get("getBgfxStats").As<Napi::Function>();
        const auto stats = getStats.Call(testUtils, {}).As<Napi::Object>();
        if (!stats.Get("ready").IsBoolean() || stats.Get("ready").As<Napi::Boolean>().Value())
        {
            throw std::runtime_error{"The initial bgfx statistics read should be not ready."};
        }
        const auto writeTextFile = testUtils.Get("writeTextFile").As<Napi::Function>();
        EXPECT_THROW(writeTextFile.Call(testUtils, {}), Napi::Error);
        EXPECT_THROW(
            writeTextFile.Call(testUtils, {Napi::Number::New(env, 1), Napi::String::New(env, "data")}),
            Napi::Error);
        EXPECT_THROW(
            writeTextFile.Call(testUtils, {Napi::String::New(env, ""), Napi::String::New(env, "data")}),
            Napi::Error);
        EXPECT_THROW(
            writeTextFile.Call(
                testUtils,
                {Napi::String::New(env, std::string{"invalid\0name", 12}), Napi::String::New(env, "data")}),
            Napi::Error);
        const auto errorParent = (writeErrorRoot / "report-blocker").generic_string();
        writeTextFile.Call(
            testUtils,
            {Napi::String::New(env, errorParent), Napi::String::New(env, "blocks directory creation")});
        try
        {
            writeTextFile.Call(
                testUtils,
                {Napi::String::New(env, errorParent + "/report.txt"), Napi::String::New(env, "data")});
            throw std::runtime_error{"Writing below an existing file should fail."};
        }
        catch (const Napi::Error& error)
        {
            EXPECT_NE(error.Message().find("code 0x"), std::string::npos) << error.Message();
        }
#endif
        for (const uint8_t samples : {0, 1, 2, 4, 8, 16})
        {
#ifdef HAS_TEST_UTILS
            setSamples.Call(testUtils, {Napi::Number::New(env, samples)});
#else
            context.UpdateMSAA(samples);
#endif
            EXPECT_EQ(context.GetMSAASamples(), samples == 0 ? 1 : samples);
            EXPECT_EQ(backBuffer.IsMultisampled(), samples > 1);
            EXPECT_FALSE(singleSample.IsMultisampled());
            EXPECT_TRUE(multisample.IsMultisampled());
            EXPECT_FALSE(xrBackBuffer.IsMultisampled());
        }
#ifdef HAS_TEST_UTILS
        const auto rejectsInvalid = Napi::Eval(env, R"(
            (function() {
                const invalid = [-1, 3, 4.5, 256, NaN, Infinity, undefined, null, "4",
                    true, false, {}, [], new Number(4)];
                return invalid.every(function(value) {
                    try {
                        TestUtils.setMSAASamples(value);
                        return false;
                    } catch (error) {
                        return error instanceof Error;
                    }
                });
            })()
        )", "validation-msaa-options.js");
        EXPECT_TRUE(rejectsInvalid.As<Napi::Boolean>().Value());
        EXPECT_THROW(setSamples.Call(testUtils, {}), Napi::Error);
        EXPECT_EQ(context.GetMSAASamples(), 16);
#endif
    });
    finishFrame();
}

TEST(Device, BgfxStatsCanBeReadBetweenFrames)
{
#ifndef HAS_TEST_UTILS
    GTEST_SKIP() << "TestUtils is unavailable";
#else
    Babylon::Graphics::Device device{g_deviceConfig};
    Babylon::AppRuntime runtime{};

    device.StartRenderingCurrentFrame();
    bool frameActive{true};
    const auto finishFrame = [&] {
        if (std::exchange(frameActive, false))
        {
            device.FinishRenderingCurrentFrame();
        }
    };
    const auto finishFrameOnExit = gsl::finally(finishFrame);
    RunOnRuntimeThread(runtime, [&](Napi::Env env) {
        device.AddToJavaScript(env);
        Babylon::Plugins::TestUtils::Initialize(env, g_deviceConfig.Window);
    });
    finishFrame();

    struct FirstReadState
    {
        std::promise<bool> Completed;
    };
    auto firstReadState = std::make_shared<FirstReadState>();
    auto firstReadFuture = firstReadState->Completed.get_future();
    runtime.Dispatch([firstReadState](Napi::Env env) {
        try
        {
            const auto testUtils = env.Global().Get("TestUtils").As<Napi::Object>();
            const auto getStats = testUtils.Get("getBgfxStats").As<Napi::Function>();
            const auto stats = getStats.Call(testUtils, {}).As<Napi::Object>();
            if (!stats.Get("ready").IsBoolean())
            {
                throw std::runtime_error{"The bgfx statistics readiness flag is missing."};
            }
            firstReadState->Completed.set_value(stats.Get("ready").As<Napi::Boolean>().Value());
        }
        catch (const Napi::Error& error)
        {
            SetPromiseException(firstReadState->Completed, error.Message());
        }
        catch (const std::exception& exception)
        {
            SetPromiseException(firstReadState->Completed, exception.what());
        }
        catch (...)
        {
            SetPromiseException(firstReadState->Completed, "Unknown bgfx statistics read failure.");
        }
    });

    const auto firstReadStatus = firstReadFuture.wait_for(std::chrono::seconds{5});
    if (firstReadStatus != std::future_status::ready)
    {
        device.StartRenderingCurrentFrame();
        device.FinishRenderingCurrentFrame();
        const auto recoveryStatus = firstReadFuture.wait_for(std::chrono::seconds{5});
        ASSERT_EQ(recoveryStatus, std::future_status::ready)
            << "The cleanup frame did not release the first statistics read";
    }
    ASSERT_EQ(firstReadStatus, std::future_status::ready)
        << "The first statistics read after a completed frame must not wait for another frame";
    EXPECT_FALSE(firstReadFuture.get());

    device.StartRenderingCurrentFrame();
    device.FinishRenderingCurrentFrame();
    RunOnRuntimeThread(runtime, [](Napi::Env env) {
        const auto testUtils = env.Global().Get("TestUtils").As<Napi::Object>();
        const auto getStats = testUtils.Get("getBgfxStats").As<Napi::Function>();
        const auto stats = getStats.Call(testUtils, {}).As<Napi::Object>();
        const bool validStats = stats.Get("ready").IsBoolean() &&
                                stats.Get("ready").As<Napi::Boolean>().Value() &&
                                stats.Get("cpuTimeFrame").IsString() &&
                                (stats.Get("cpuTimeFrameNs").IsNumber() || stats.Get("cpuTimeFrameNs").IsNull()) &&
                                (stats.Get("gpuTimeNs").IsNumber() || stats.Get("gpuTimeNs").IsNull()) &&
                                stats.Get("submittedFrameNum").IsNumber() &&
                                stats.Get("gpuFrameNum").IsNumber() &&
                                stats.Get("numDraw").IsNumber() &&
                                stats.Get("textureMemoryUsed").IsString() &&
                                stats.Get("width").IsNumber() &&
                                stats.Get("height").IsNumber() &&
                                stats.Get("renderer").IsString() &&
                                stats.Get("gpus").IsArray();
        if (!validStats)
        {
            throw std::runtime_error{"The completed bgfx statistics snapshot is invalid."};
        }
    });
#endif
}

TEST(NativeEngineScissor, EnablingBeforeRenderTargetDoesNotCreateBackBufferViews)
{
    Babylon::Graphics::Device device{g_deviceConfig};
    Babylon::AppRuntime runtime{};
    device.StartRenderingCurrentFrame();
    bool frameActive{true};
    const auto finishFrame = [&] {
        if (std::exchange(frameActive, false))
        {
            device.FinishRenderingCurrentFrame();
        }
    };
    const auto finishFrameOnExit = gsl::finally(finishFrame);
    RunOnRuntimeThread(runtime, [&](Napi::Env env) {
        device.AddToJavaScript(env);
        Babylon::Plugins::NativeEngine::Initialize(env);
        auto& context = Babylon::Graphics::DeviceContext::GetFromJavaScript(env);
        const auto engine = env.Global().Get("_native").As<Napi::Object>().Get("Engine").As<Napi::Function>().New({});
        const auto texture = engine.Get("createTexture").As<Napi::Function>().Call(engine, {});
        engine.Get("initializeTexture").As<Napi::Function>().Call(engine, {
                                                                              texture,
                                                                              Napi::Number::New(env, 16),
                                                                              Napi::Number::New(env, 16),
                                                                              Napi::Boolean::New(env, false),
                                                                              Napi::Number::New(env, bgfx::TextureFormat::RGBA8),
                                                                              Napi::Boolean::New(env, true),
                                                                              Napi::Boolean::New(env, false),
                                                                              Napi::Number::New(env, 1),
                                                                          });
        const auto frameBuffer = engine.Get("createFrameBuffer").As<Napi::Function>().Call(engine, {
                                                                                                       texture,
                                                                                                       Napi::Number::New(env, 16),
                                                                                                       Napi::Number::New(env, 16),
                                                                                                       Napi::Boolean::New(env, false),
                                                                                                       Napi::Boolean::New(env, false),
                                                                                                       Napi::Number::New(env, 1),
                                                                                                       Napi::Number::New(env, 0),
                                                                                                   });
        auto* nativeFrameBuffer = frameBuffer.As<Napi::Pointer<Babylon::Graphics::FrameBuffer>>().Get();
        const auto commands = Napi::Eval(env, R"(
            (function(engine, frameBuffer) {
                const stream = new _native.NativeDataStream(function() {});
                engine.setCommandDataStream({_nativeDataStream: stream});
                return {
                    setScissor: function() {
                        const command = _native.Engine.COMMAND_SETSCISSOR;
                        const values = new Float32Array([0, 0, 8, 8]);
                        const words = new Uint32Array(command.length + values.length);
                        words.set(command);
                        words.set(new Uint32Array(values.buffer), command.length);
                        stream.writeBuffer(words.buffer, words.length);
                        engine.submitCommands();
                    },
                    bindFrameBuffer: function() {
                        const command = _native.Engine.COMMAND_BINDFRAMEBUFFER;
                        const words = new Uint32Array(command.length + frameBuffer.length);
                        words.set(command);
                        words.set(frameBuffer, command.length);
                        stream.writeBuffer(words.buffer, words.length);
                        engine.submitCommands();
                    }
                };
            })
        )",
            "scissor-before-render-target.js")
                                  .As<Napi::Function>()
                                  .Call({engine, frameBuffer})
                                  .As<Napi::Object>();

        const auto firstView = context.PeekNextViewId();
        commands.Get("setScissor").As<Napi::Function>().Call(commands, {});
        EXPECT_EQ(context.PeekNextViewId(), firstView)
            << "Changing global scissor state must not start a back-buffer view";

        commands.Get("bindFrameBuffer").As<Napi::Function>().Call(commands, {});
        nativeFrameBuffer->Clear(*context.GetActiveEncoder(), BGFX_CLEAR_COLOR, 0.f, 0.f, 0.f, 1.f, 1.f, 0);
        EXPECT_EQ(context.PeekNextViewId(), firstView + 1)
            << "Only the render-target clear view should be submitted";

        engine.Get("dispose").As<Napi::Function>().Call(engine, {});
    });
    finishFrame();
}

TEST(Device, ClearPalettePreservesPendingColorsAndResetsAfterSubmission)
{
    Babylon::Graphics::Device device{g_deviceConfig};
#if defined(USE_NOOP_METAL_DEVICE) || defined(SKIP_RENDER_TESTS)
    GTEST_SKIP() << "GPU rendering/readback is unavailable in this test configuration";
#endif
    device.StartRenderingCurrentFrame();
    if (!bgfx::isTextureValid(0, false, 1, bgfx::TextureFormat::RGBA32F, BGFX_TEXTURE_RT))
    {
        GTEST_SKIP() << "RGBA32F render targets are unavailable";
    }
    constexpr uint16_t width = 40;
    std::array<std::array<float, 4>, width> colors{};
    for (uint16_t x = 0; x < width; ++x)
    {
        colors[x] = x < 24 ? std::array<float, 4>{float(x) / 255.f, float(x * 3) / 255.f, 0.f, 1.f}
                          : std::array<float, 4>{float(x), -0.5f, 0.125f, 1.f};
    }
    std::array<float, width * 4> pixels{};
    std::promise<void> completed;
    auto future = completed.get_future();
    Babylon::AppRuntime runtime{};
    runtime.Dispatch([&](Napi::Env env) {
        try
        {
            device.AddToJavaScript(env);
            auto& context = Babylon::Graphics::DeviceContext::GetFromJavaScript(env);
            auto scope = context.AcquireFrameCompletionScope();
            Babylon::Graphics::Texture target{context};
            target.Create2D(width, 1, false, 1, bgfx::TextureFormat::RGBA32F, BGFX_TEXTURE_RT);
            const auto handle = target.Handle();
            Babylon::Graphics::FrameBuffer frameBuffer{context, bgfx::createFrameBuffer(1, &handle), width, 1, false, false, false};
            for (uint16_t x = 0; x < width; ++x)
            {
                frameBuffer.SetScissor(float(x), 0, 1, 1);
                const auto& color = colors[x];
                frameBuffer.Clear(*context.GetActiveEncoder(), BGFX_CLEAR_COLOR, color[0], color[1], color[2], color[3], 1.f, 0);
            }
            const auto& last = colors.back();
            EXPECT_NO_THROW(frameBuffer.Clear(*context.GetActiveEncoder(), BGFX_CLEAR_COLOR, last[0], last[1], last[2], last[3], 1.f, 0));
            EXPECT_THROW(frameBuffer.Clear(*context.GetActiveEncoder(), BGFX_CLEAR_COLOR, 100.f, 0.f, 0.f, 1.f, 1.f, 0), std::runtime_error);
            auto readback = std::make_shared<Babylon::Graphics::Texture>(context);
            readback->Create2D(width, 1, false, 1, bgfx::TextureFormat::RGBA32F, BGFX_TEXTURE_READ_BACK);
            bgfx::TextureRegion source{};
            source.init(handle, 0, 0, width, 1);
            auto destination = source;
            destination.handle = readback->Handle();
            context.GetActiveEncoder()->blit(context.AcquireNewViewId(), destination, source);
            context.ReadTextureAsync(readback->Handle(), gsl::make_span(reinterpret_cast<uint8_t*>(pixels.data()), sizeof(pixels)))
                .then(arcana::inline_scheduler, arcana::cancellation::none(), [readback, &completed](arcana::expected<void, std::exception_ptr> result) {
                    if (result.has_error())
                    {
                        completed.set_exception(result.error());
                    }
                    else
                    {
                        completed.set_value();
                    }
                });
        }
        catch (...)
        {
            completed.set_exception(std::current_exception());
        }
    });
    while (future.wait_for(std::chrono::milliseconds{16}) != std::future_status::ready)
    {
        device.FinishRenderingCurrentFrame();
        device.StartRenderingCurrentFrame();
    }
    EXPECT_NO_THROW(future.get());
    for (size_t x = 0; x < width; ++x)
    {
        for (size_t channel = 0; channel < 4; ++channel)
        {
            EXPECT_NEAR(pixels[x * 4 + channel], colors[x][channel], 0.000001f) << x << ", " << channel;
        }
    }
    device.FinishRenderingCurrentFrame();
    RunOnRuntimeThread(runtime, [](Napi::Env env) {
        auto& context = Babylon::Graphics::DeviceContext::GetFromJavaScript(env);
        EXPECT_EQ(context.AcquireClearPaletteIndex({100.f, 0.f, 0.f, 1.f}), 0);
    });
    device.DisableRendering();
    device.EnableRendering();
    RunOnRuntimeThread(runtime, [](Napi::Env env) {
        auto& context = Babylon::Graphics::DeviceContext::GetFromJavaScript(env);
        EXPECT_EQ(context.AcquireClearPaletteIndex({200.f, 0.f, 0.f, 1.f}), 0);
    });
}

// The guarantee the fix relies on: acquiring a FrameCompletionScope blocks until a frame is live,
// and once acquired the encoder is valid and cannot be ended underneath the holder.
TEST(Device, FrameCompletionScopeProvidesEncoderOutsideFrame)
{
    Babylon::Graphics::Device device{g_deviceConfig};

    device.StartRenderingCurrentFrame();
    device.FinishRenderingCurrentFrame();

    Babylon::AppRuntime runtime{};

    Babylon::Graphics::DeviceContext* context{};
    RunOnRuntimeThread(runtime, [&device, &context](Napi::Env env) {
        device.AddToJavaScript(env);
        context = &Babylon::Graphics::DeviceContext::GetFromJavaScript(env);
    });
    ASSERT_NE(context, nullptr);

    // Model the NativeXr continuation: it wakes up on the runtime thread between frames and acquires
    // a scope before reading the encoder. The acquisition blocks until the test thread starts the next
    // frame below. Reading the encoder before holding a scope would race StartRenderingCurrentFrame.
    std::promise<bgfx::Encoder*> encoderUnderScope;
    auto encoderFuture = encoderUnderScope.get_future();
    runtime.Dispatch([context, &encoderUnderScope](Napi::Env) {
        Babylon::Graphics::FrameCompletionScope scope{context->AcquireFrameCompletionScope()};

        encoderUnderScope.set_value(context->GetActiveEncoder());
        // scope is released here, unblocking FinishRenderingCurrentFrame below.
    });

    // The runtime thread should still be blocked: nothing has opened the gate yet.
    EXPECT_EQ(encoderFuture.wait_for(std::chrono::milliseconds(100)), std::future_status::timeout)
        << "AcquireFrameCompletionScope must block while no frame is in flight";

    // Starting the frame publishes the encoder and then opens the gate, releasing the runtime thread.
    device.StartRenderingCurrentFrame();

    ASSERT_EQ(encoderFuture.wait_for(std::chrono::seconds(30)), std::future_status::ready)
        << "AcquireFrameCompletionScope never unblocked after the frame started";

    // FinishRenderingCurrentFrame waits for outstanding scopes, so it cannot have ended the encoder
    // while the runtime thread was holding one.
    device.FinishRenderingCurrentFrame();

    EXPECT_NE(encoderFuture.get(), nullptr)
        << "holding a FrameCompletionScope must guarantee a usable encoder; this is what lets the "
           "NativeXr framebuffer-creation clear run safely off-frame";
}

TEST(Device, QueuedFrameScopeCompletesBeforeFrameClosure)
{
    std::promise<void> finished;
    auto finishedFuture = finished.get_future();
    auto watchdog = std::async(std::launch::async, [&] {
        if (finishedFuture.wait_for(std::chrono::seconds{30}) != std::future_status::ready)
        {
            ADD_FAILURE() << "Queued frame-scope test exceeded its deadline";
            std::quick_exit(EXIT_FAILURE);
        }
    });
    auto stopWatchdog = gsl::finally([&] { finished.set_value(); });

    Babylon::Graphics::DeviceImpl device{g_deviceConfig};
    Babylon::Graphics::DeviceContext context{device};
    device.StartRenderingCurrentFrame();
    device.FinishRenderingCurrentFrame();

    constexpr size_t iterations = 100;
    size_t missedFrames{};
    for (size_t iteration = 0; iteration < iterations; ++iteration)
    {
        std::promise<void> released;
        auto releasedFuture = released.get_future();
        std::atomic<bool> admitted{};
        bool hasEncoder{};
        std::thread requester{[&] {
            {
                auto scope = context.AcquireFrameCompletionScope();
                hasEncoder = context.GetActiveEncoder() != nullptr;
                admitted = true;
            }
            released.set_value();
        }};

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
        while (Babylon::Graphics::DeviceImplTestAccess::WaitingFrameScopes(device) == 0 &&
               std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::yield();
        }
        const int waitingFrameScopes = Babylon::Graphics::DeviceImplTestAccess::WaitingFrameScopes(device);
        EXPECT_GT(waitingFrameScopes, 0) << "iteration " << iteration << ": the frame scope was not queued";
        if (waitingFrameScopes == 0)
        {
            device.StartRenderingCurrentFrame();
            releasedFuture.wait();
            device.FinishRenderingCurrentFrame();
            requester.join();
            return;
        }

        device.StartRenderingCurrentFrame();
        device.FinishRenderingCurrentFrame();
        const bool admittedInFrame = admitted.load();
        missedFrames += !admittedInFrame;
        if (!admittedInFrame)
        {
            // Recover on the old predicate so all iterations run and the blocked helper can be joined.
            device.StartRenderingCurrentFrame();
            releasedFuture.wait();
            device.FinishRenderingCurrentFrame();
        }
        requester.join();
        EXPECT_TRUE(hasEncoder) << "iteration " << iteration;
    }

    RecordProperty("iterations", iterations);
    RecordProperty("missedFrames", missedFrames);
    EXPECT_EQ(missedFrames, 0u) << missedFrames << "/" << iterations << " requesters missed their frame";
}

TEST(Device, ShutdownDrainsQueuedBackBufferClear)
{
    auto lifecycle = std::async(std::launch::async, [] {
        auto config = g_deviceConfig;
        // The shared test window belongs to the main thread, which is blocked below.
        config.Window = {};
        Babylon::Graphics::DeviceImpl device{config};
        auto& context = device.GetContext();
        device.StartRenderingCurrentFrame();
        device.FinishRenderingCurrentFrame();

        for (int iteration = 0; iteration < 2; ++iteration)
        {
            std::promise<void> cleared;
            auto clearedFuture = cleared.get_future();
            std::thread requester{[&] {
                auto scope = context.AcquireFrameCompletionScope();
                Babylon::Graphics::FrameBuffer backBuffer{context, BGFX_INVALID_HANDLE, 0, 0, true, true, true};
                backBuffer.Clear(*context.GetActiveEncoder(), BGFX_CLEAR_COLOR, 0.f, 0.f, 0.f, 1.f, 1.f, 0);
                EXPECT_THROW(device.UpdateDevice({}), std::runtime_error);
                cleared.set_value();
            }};

            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
            while (Babylon::Graphics::DeviceImplTestAccess::WaitingFrameScopes(device) == 0 &&
                   std::chrono::steady_clock::now() < deadline)
            {
                std::this_thread::yield();
            }
            if (Babylon::Graphics::DeviceImplTestAccess::WaitingFrameScopes(device) == 0)
            {
                ADD_FAILURE() << "The frame scope was not queued";
                device.StartRenderingCurrentFrame();
                device.FinishRenderingCurrentFrame();
                requester.join();
                return;
            }

            device.DisableRendering();
            EXPECT_EQ(clearedFuture.wait_for(std::chrono::seconds{0}), std::future_status::ready);
            requester.join();
            device.EnableRendering();
        }
    });

    if (lifecycle.wait_for(std::chrono::seconds{30}) != std::future_status::ready)
    {
        ADD_FAILURE() << "Shutdown did not drain the queued back-buffer clear";
        std::quick_exit(EXIT_FAILURE);
    }
    EXPECT_NO_THROW(lifecycle.get());
}
