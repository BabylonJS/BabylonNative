#include <gtest/gtest.h>

#include <Babylon/AppRuntime.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Graphics/DeviceContext.h>
#include <Babylon/Graphics/FrameBuffer.h>
#include <Babylon/JsRuntimeScheduler.h>
#include <Babylon/Plugins/NativeXr.h>

#include <XR.h>
#include <arcana/threading/task.h>
#include <napi/napi.h>

#include "../../../Plugins/NativeXr/Source/NativeXrImpl.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

extern Babylon::Graphics::Configuration g_deviceConfig;

namespace Babylon::Plugins
{
    struct NativeXrImplTestAccess
    {
        static void RegisterFakeViewTexture(NativeXr::Impl& impl, void* colorTexturePtr, Graphics::FrameBuffer* frameBufferPtr, Napi::Object jsTexture)
        {
            auto& viewConfig = impl.m_sessionState->TextureToViewConfigurationMap[colorTexturePtr];
            viewConfig.ColorTexturePointer = colorTexturePtr;
            viewConfig.FrameBuffers.push_back(frameBufferPtr);
            viewConfig.JsTextures[frameBufferPtr] = Napi::Persistent(jsTexture);
            viewConfig.Initialized = true;
        }

        static bool HasNoLiveJsState(const NativeXr::Impl& impl)
        {
            if (!impl.m_sessionState)
            {
                return true;
            }
            const auto& state = *impl.m_sessionState;
            return state.ActiveViewConfigurations.empty() &&
                   state.ViewConfigurationStartViewIdx.empty() &&
                   state.TextureToViewConfigurationMap.empty() &&
                   state.ScheduleFrameCallbacks.empty() &&
                   state.CreateRenderTexture.IsEmpty() &&
                   state.DestroyRenderTexture.IsEmpty();
        }
    };
}

namespace
{
    struct FakeXrController
    {
        std::mutex Mutex{};
        int CreateSessionCount{0};
        int RequestEndSessionCount{0};
        int FrameRenderCount{0};
        bool DeferCreateSession{false};
        std::optional<arcana::task_completion_source<std::shared_ptr<xr::System::Session>, std::exception_ptr>> PendingCreateSession{};
        std::shared_ptr<xr::System::Session> DeferredSession{};
        std::function<void()> OnRequestEndSession{};
        std::function<void()> OnFrameRender{};
        std::function<arcana::task<void, std::exception_ptr>(void*)> LastDeletedTextureCallback{};

        void Reset()
        {
            std::lock_guard<std::mutex> lock{Mutex};
            CreateSessionCount = 0;
            RequestEndSessionCount = 0;
            FrameRenderCount = 0;
            DeferCreateSession = false;
            PendingCreateSession.reset();
            DeferredSession.reset();
            OnRequestEndSession = nullptr;
            OnFrameRender = nullptr;
            LastDeletedTextureCallback = nullptr;
        }
    };

    FakeXrController& GetFakeXrController()
    {
        static FakeXrController controller{};
        return controller;
    }

    struct ScopedFakeXrReset
    {
        ScopedFakeXrReset()
        {
            GetFakeXrController().Reset();
        }
        ~ScopedFakeXrReset()
        {
            GetFakeXrController().Reset();
        }
    };
}

namespace xr
{
    struct System::Impl
    {
        bool Initialized{false};
    };

    struct System::Session::Impl
    {
        std::vector<Frame::View> Views{};
        std::vector<Frame::InputSource> InputSources{};
        std::vector<FeaturePoint> FeaturePointCloud{};
        std::optional<Space> EyeTrackerSpace{};
        bool EndRequested{false};
    };

    struct System::Session::Frame::Impl
    {
    };

    System::System(const char*)
        : m_impl{std::make_unique<Impl>()}
    {
    }

    System::~System() = default;

    bool System::IsInitialized() const
    {
        return m_impl->Initialized;
    }

    bool System::TryInitialize()
    {
        m_impl->Initialized = true;
        return true;
    }

    System::Session::Session(System&, void*, void*, std::function<void*()>)
        : m_impl{std::make_unique<Impl>()}
    {
    }

    System::Session::~Session() = default;

    arcana::task<std::shared_ptr<System::Session>, std::exception_ptr> System::Session::CreateAsync(System& system, void* graphicsDevice, void* commandQueue, std::function<void*()> windowProvider)
    {
        auto session = std::make_shared<Session>(system, graphicsDevice, commandQueue, std::move(windowProvider));
        auto& ctrl = GetFakeXrController();
        std::lock_guard<std::mutex> lock{ctrl.Mutex};
        ctrl.CreateSessionCount++;
        if (ctrl.DeferCreateSession)
        {
            ctrl.DeferCreateSession = false;
            ctrl.PendingCreateSession.emplace();
            ctrl.DeferredSession = std::move(session);
            return ctrl.PendingCreateSession->as_task();
        }
        return arcana::task_from_result<std::exception_ptr>(std::move(session));
    }

    std::unique_ptr<System::Session::Frame> System::Session::GetNextFrame(bool& shouldEndSession, bool& shouldRestartSession, std::function<arcana::task<void, std::exception_ptr>(void*)> deletedTextureAsyncCallback)
    {
        shouldRestartSession = false;
        shouldEndSession = m_impl->EndRequested;
        if (!m_impl->EndRequested)
        {
            auto& ctrl = GetFakeXrController();
            std::lock_guard<std::mutex> lock{ctrl.Mutex};
            ctrl.LastDeletedTextureCallback = std::move(deletedTextureAsyncCallback);
        }
        return std::make_unique<Frame>(*m_impl);
    }

    void System::Session::RequestEndSession()
    {
        m_impl->EndRequested = true;
        std::function<void()> hook{};
        {
            auto& ctrl = GetFakeXrController();
            std::lock_guard<std::mutex> lock{ctrl.Mutex};
            ctrl.RequestEndSessionCount++;
            hook = ctrl.OnRequestEndSession;
        }
        if (hook)
        {
            hook();
        }
    }

    System::Session::Frame::Frame(System::Session::Impl& sessionImpl)
        : Views{sessionImpl.Views}
        , InputSources{sessionImpl.InputSources}
        , FeaturePointCloud{sessionImpl.FeaturePointCloud}
        , EyeTrackerSpace{sessionImpl.EyeTrackerSpace}
        , IsTracking{true}
        , m_impl{std::make_unique<Impl>()}
    {
    }

    System::Session::Frame::~Frame() = default;

    void System::Session::Frame::Render()
    {
        std::function<void()> hook{};
        {
            auto& ctrl = GetFakeXrController();
            std::lock_guard<std::mutex> lock{ctrl.Mutex};
            ctrl.FrameRenderCount++;
            hook = ctrl.OnFrameRender;
        }
        if (hook)
        {
            hook();
        }
    }
}

namespace
{
    void PumpFramesUntil(Babylon::Graphics::Device& device, const std::function<bool()>& done, std::chrono::milliseconds timeout = std::chrono::seconds{15})
    {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (!done() && std::chrono::steady_clock::now() < deadline)
        {
            device.StartRenderingCurrentFrame();
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
            device.FinishRenderingCurrentFrame();
        }
    }

    struct TaskOutcome
    {
        std::atomic<bool> Settled{false};
        bool HasError{false};
        std::string ErrorMessage{};
    };
}

TEST(NativeXrSessionLifecycle, EndSessionWaitsForInFlightFrameAndAllowsRestart)
{
    ScopedFakeXrReset fakeXrGuard{};
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    device.FinishRenderingCurrentFrame();

    std::shared_ptr<Babylon::Plugins::NativeXr::Impl> impl{};
    std::atomic<bool> ready{false};
    std::atomic<bool> frameCallbackRan{false};
    std::atomic<bool> destroyRanAfterFrameRender{false};
    std::atomic<bool> destroyRanOnJsThread{false};
    std::atomic<bool> jsStateClearedBeforeRenderTeardown{false};
    std::atomic<int> destroyCallCount{0};
    std::thread::id jsThreadId{};
    std::atomic<int> frameRenderCountAtDestroy{-1};

    auto endOutcome = std::make_shared<TaskOutcome>();
    auto secondBeginOutcome = std::make_shared<TaskOutcome>();
    auto secondEndOutcome = std::make_shared<TaskOutcome>();

    {
        Babylon::AppRuntime runtime{};

        runtime.Dispatch([&](Napi::Env env) {
            jsThreadId = std::this_thread::get_id();
            device.AddToJavaScript(env);
            impl = std::make_shared<Babylon::Plugins::NativeXr::Impl>(env);
            auto scheduler = std::make_shared<Babylon::JsRuntimeScheduler>(Babylon::JsRuntime::GetFromJavaScript(env));

            {
                auto& ctrl = GetFakeXrController();
                std::lock_guard<std::mutex> lock{ctrl.Mutex};
                ctrl.OnRequestEndSession = [&]() {
                    jsStateClearedBeforeRenderTeardown.store(Babylon::Plugins::NativeXrImplTestAccess::HasNoLiveJsState(*impl));
                };
            }

            impl->BeginSessionAsync().then(*scheduler, arcana::cancellation::none(), [&, env, scheduler](const arcana::expected<void, std::exception_ptr>& beginResult) {
                ASSERT_FALSE(beginResult.has_error());

                auto createFn = Napi::Function::New(env, [](const Napi::CallbackInfo& info) { return info.Env().Undefined(); });
                auto destroyFn = Napi::Function::New(env, [&](const Napi::CallbackInfo& info) {
                    destroyCallCount.fetch_add(1);
                    destroyRanOnJsThread.store(std::this_thread::get_id() == jsThreadId);
                    int renders{};
                    {
                        auto& ctrl = GetFakeXrController();
                        std::lock_guard<std::mutex> lock{ctrl.Mutex};
                        renders = ctrl.FrameRenderCount;
                    }
                    frameRenderCountAtDestroy.store(renders);
                    destroyRanAfterFrameRender.store(renders >= 1);
                    return info.Env().Undefined();
                });
                impl->SetRenderTextureFunctions(createFn, destroyFn);

                auto fakeTex = Napi::Object::New(env);
                Babylon::Plugins::NativeXrImplTestAccess::RegisterFakeViewTexture(
                    *impl,
                    reinterpret_cast<void*>(uintptr_t{0x1001}),
                    reinterpret_cast<Babylon::Graphics::FrameBuffer*>(uintptr_t{0x2001}),
                    fakeTex);

                // Schedule frame 1. Inside frame 1's JS callback, schedule frame 2 (like WebXR requestAnimationFrame)
                // and immediately request session end while frame 1's EndFrame has not yet run on AfterRenderScheduler.
                impl->ScheduleFrame([&, env, scheduler](const std::shared_ptr<const xr::System::Session::Frame>&) {
                    frameCallbackRan.store(true);
                    impl->ScheduleFrame([](const std::shared_ptr<const xr::System::Session::Frame>&) {});
                    impl->EndSessionAsync().then(*scheduler, arcana::cancellation::none(), [&, env, scheduler](const arcana::expected<void, std::exception_ptr>& endResult) {
                        endOutcome->HasError = endResult.has_error();
                        endOutcome->Settled.store(true);
                        if (!endResult.has_error())
                        {
                            // Immediately start a second session after end() settles.
                            impl->BeginSessionAsync().then(*scheduler, arcana::cancellation::none(), [&, env, scheduler](const arcana::expected<void, std::exception_ptr>& begin2Result) {
                                secondBeginOutcome->HasError = begin2Result.has_error();
                                secondBeginOutcome->Settled.store(true);
                                impl->EndSessionAsync().then(*scheduler, arcana::cancellation::none(), [&, scheduler](const arcana::expected<void, std::exception_ptr>& end2Result) {
                                    secondEndOutcome->HasError = end2Result.has_error();
                                    secondEndOutcome->Settled.store(true);
                                });
                            });
                        }
                    });
                });
                ready.store(true);
            });
        });

        PumpFramesUntil(device, [&]() { return secondEndOutcome->Settled.load(); });

        // Release impl on the JS thread before tearing down runtime.
        std::promise<void> released;
        auto releasedFuture = released.get_future();
        runtime.Dispatch([&](Napi::Env) {
            impl.reset();
            released.set_value();
        });
        PumpFramesUntil(device, [&]() { return releasedFuture.wait_for(std::chrono::milliseconds{0}) == std::future_status::ready; });
    }

    EXPECT_TRUE(ready.load());
    EXPECT_TRUE(frameCallbackRan.load());
    EXPECT_TRUE(endOutcome->Settled.load());
    EXPECT_FALSE(endOutcome->HasError);
    EXPECT_EQ(destroyCallCount.load(), 1);
    EXPECT_TRUE(destroyRanOnJsThread.load());
    EXPECT_TRUE(destroyRanAfterFrameRender.load()) << "DestroyRenderTexture ran before in-flight Frame::Render() finished (renders=" << frameRenderCountAtDestroy.load() << ")";
    EXPECT_TRUE(jsStateClearedBeforeRenderTeardown.load());
    EXPECT_TRUE(secondBeginOutcome->Settled.load());
    EXPECT_FALSE(secondBeginOutcome->HasError);
    EXPECT_TRUE(secondEndOutcome->Settled.load());
    EXPECT_FALSE(secondEndOutcome->HasError);
}

TEST(NativeXrSessionLifecycle, EndSessionThrowingTextureDestroyCleansJsStateAndAllowsRestart)
{
    ScopedFakeXrReset fakeXrGuard{};
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    device.FinishRenderingCurrentFrame();

    std::shared_ptr<Babylon::Plugins::NativeXr::Impl> impl{};
    std::atomic<int> destroyCalls{0};
    std::atomic<bool> jsStateClearedBeforeRenderTeardown{false};
    std::vector<bool> sessionStateNotifications{};
    std::mutex notificationsMutex{};

    auto endOutcome = std::make_shared<TaskOutcome>();
    auto secondBeginOutcome = std::make_shared<TaskOutcome>();
    auto secondEndOutcome = std::make_shared<TaskOutcome>();

    {
        Babylon::AppRuntime runtime{};

        runtime.Dispatch([&](Napi::Env env) {
            device.AddToJavaScript(env);
            impl = std::make_shared<Babylon::Plugins::NativeXr::Impl>(env);
            auto scheduler = std::make_shared<Babylon::JsRuntimeScheduler>(Babylon::JsRuntime::GetFromJavaScript(env));
            impl->SetSessionStateChangedCallback([&](bool active) {
                std::lock_guard<std::mutex> lock{notificationsMutex};
                sessionStateNotifications.push_back(active);
            });

            {
                auto& ctrl = GetFakeXrController();
                std::lock_guard<std::mutex> lock{ctrl.Mutex};
                ctrl.OnRequestEndSession = [&]() {
                    jsStateClearedBeforeRenderTeardown.store(Babylon::Plugins::NativeXrImplTestAccess::HasNoLiveJsState(*impl));
                };
            }

            impl->BeginSessionAsync().then(*scheduler, arcana::cancellation::none(), [&, env, scheduler](const arcana::expected<void, std::exception_ptr>& beginResult) {
                ASSERT_FALSE(beginResult.has_error());

                auto createFn = Napi::Function::New(env, [](const Napi::CallbackInfo& info) { return info.Env().Undefined(); });
                auto destroyFn = Napi::Function::New(env, [&](const Napi::CallbackInfo& info) -> Napi::Value {
                    const int call = destroyCalls.fetch_add(1);
                    if (call == 0)
                    {
                        throw Napi::Error::New(info.Env(), "destroy texture failed");
                    }
                    return info.Env().Undefined();
                });
                impl->SetRenderTextureFunctions(createFn, destroyFn);

                // Register two textures so the first throw must not prevent the second from being cleaned up.
                Babylon::Plugins::NativeXrImplTestAccess::RegisterFakeViewTexture(
                    *impl,
                    reinterpret_cast<void*>(uintptr_t{0x3001}),
                    reinterpret_cast<Babylon::Graphics::FrameBuffer*>(uintptr_t{0x4001}),
                    Napi::Object::New(env));
                Babylon::Plugins::NativeXrImplTestAccess::RegisterFakeViewTexture(
                    *impl,
                    reinterpret_cast<void*>(uintptr_t{0x3002}),
                    reinterpret_cast<Babylon::Graphics::FrameBuffer*>(uintptr_t{0x4002}),
                    Napi::Object::New(env));

                impl->EndSessionAsync().then(*scheduler, arcana::cancellation::none(), [&, env, scheduler](const arcana::expected<void, std::exception_ptr>& endResult) {
                    endOutcome->HasError = endResult.has_error();
                    if (endResult.has_error())
                    {
                        try
                        {
                            std::rethrow_exception(endResult.error());
                        }
                        catch (const std::exception& ex)
                        {
                            endOutcome->ErrorMessage = ex.what();
                        }
                    }
                    endOutcome->Settled.store(true);

                    // Even after EndSessionAsync failed, starting a subsequent session must succeed.
                    impl->BeginSessionAsync().then(*scheduler, arcana::cancellation::none(), [&, env, scheduler](const arcana::expected<void, std::exception_ptr>& begin2Result) {
                        secondBeginOutcome->HasError = begin2Result.has_error();
                        secondBeginOutcome->Settled.store(true);
                        impl->EndSessionAsync().then(*scheduler, arcana::cancellation::none(), [&, scheduler](const arcana::expected<void, std::exception_ptr>& end2Result) {
                            secondEndOutcome->HasError = end2Result.has_error();
                            secondEndOutcome->Settled.store(true);
                        });
                    });
                });
            });
        });

        PumpFramesUntil(device, [&]() { return secondEndOutcome->Settled.load(); });

        std::promise<void> released;
        auto releasedFuture = released.get_future();
        runtime.Dispatch([&](Napi::Env) {
            impl.reset();
            released.set_value();
        });
        PumpFramesUntil(device, [&]() { return releasedFuture.wait_for(std::chrono::milliseconds{0}) == std::future_status::ready; });
    }

    EXPECT_TRUE(endOutcome->Settled.load());
    EXPECT_TRUE(endOutcome->HasError);
    EXPECT_NE(endOutcome->ErrorMessage.find("destroy texture failed"), std::string::npos);
    EXPECT_EQ(destroyCalls.load(), 2);
    EXPECT_TRUE(jsStateClearedBeforeRenderTeardown.load());
    EXPECT_TRUE(secondBeginOutcome->Settled.load());
    EXPECT_FALSE(secondBeginOutcome->HasError);
    EXPECT_TRUE(secondEndOutcome->Settled.load());
    EXPECT_FALSE(secondEndOutcome->HasError);
    {
        std::lock_guard<std::mutex> lock{notificationsMutex};
        // Initial callback (false), session 1 active (true), session 1 ended (false), session 2 active (true), session 2 ended (false).
        ASSERT_GE(sessionStateNotifications.size(), 5u);
        EXPECT_FALSE(sessionStateNotifications.back());
    }
}

TEST(NativeXrSessionLifecycle, DeletedTextureCallbackSafeOnThrowAndAfterEndSession)
{
    ScopedFakeXrReset fakeXrGuard{};
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    device.FinishRenderingCurrentFrame();

    std::shared_ptr<Babylon::Plugins::NativeXr::Impl> impl{};
    std::atomic<int> destroyCalls{0};
    auto delete1Outcome = std::make_shared<TaskOutcome>();
    auto staleDeleteOutcome = std::make_shared<TaskOutcome>();

    {
        Babylon::AppRuntime runtime{};

        runtime.Dispatch([&](Napi::Env env) {
            device.AddToJavaScript(env);
            impl = std::make_shared<Babylon::Plugins::NativeXr::Impl>(env);
            auto scheduler = std::make_shared<Babylon::JsRuntimeScheduler>(Babylon::JsRuntime::GetFromJavaScript(env));

            impl->BeginSessionAsync().then(*scheduler, arcana::cancellation::none(), [&, env, scheduler](const arcana::expected<void, std::exception_ptr>& beginResult) {
                ASSERT_FALSE(beginResult.has_error());

                auto createFn = Napi::Function::New(env, [](const Napi::CallbackInfo& info) { return info.Env().Undefined(); });
                auto destroyFn = Napi::Function::New(env, [&](const Napi::CallbackInfo& info) -> Napi::Value {
                    const int call = destroyCalls.fetch_add(1);
                    if (call == 0)
                    {
                        throw Napi::Error::New(info.Env(), "deleted callback boom");
                    }
                    return info.Env().Undefined();
                });
                impl->SetRenderTextureFunctions(createFn, destroyFn);

                void* texPtr = reinterpret_cast<void*>(uintptr_t{0x5001});
                Babylon::Plugins::NativeXrImplTestAccess::RegisterFakeViewTexture(
                    *impl,
                    texPtr,
                    reinterpret_cast<Babylon::Graphics::FrameBuffer*>(uintptr_t{0x6001}),
                    Napi::Object::New(env));
                Babylon::Plugins::NativeXrImplTestAccess::RegisterFakeViewTexture(
                    *impl,
                    texPtr,
                    reinterpret_cast<Babylon::Graphics::FrameBuffer*>(uintptr_t{0x6002}),
                    Napi::Object::New(env));

                // Run one frame so BeginFrame registers LastDeletedTextureCallback.
                impl->ScheduleFrame([&, env, scheduler, texPtr](const std::shared_ptr<const xr::System::Session::Frame>&) {
                    std::function<arcana::task<void, std::exception_ptr>(void*)> deletedCb{};
                    {
                        auto& ctrl = GetFakeXrController();
                        std::lock_guard<std::mutex> lock{ctrl.Mutex};
                        deletedCb = ctrl.LastDeletedTextureCallback;
                    }
                    ASSERT_TRUE(static_cast<bool>(deletedCb));

                    deletedCb(texPtr).then(*scheduler, arcana::cancellation::none(), [&, env, scheduler, deletedCb, texPtr](const arcana::expected<void, std::exception_ptr>& deleteResult) {
                        delete1Outcome->HasError = deleteResult.has_error();
                        delete1Outcome->Settled.store(true);

                        impl->EndSessionAsync().then(*scheduler, arcana::cancellation::none(), [&, env, scheduler, deletedCb, texPtr](const arcana::expected<void, std::exception_ptr>&) {
                            // Invoke the callback again after the session has ended; must be a safe no-op.
                            deletedCb(texPtr).then(*scheduler, arcana::cancellation::none(), [&, scheduler](const arcana::expected<void, std::exception_ptr>& staleResult) {
                                staleDeleteOutcome->HasError = staleResult.has_error();
                                staleDeleteOutcome->Settled.store(true);
                            });
                        });
                    });
                });
            });
        });

        PumpFramesUntil(device, [&]() { return staleDeleteOutcome->Settled.load(); });

        std::promise<void> released;
        auto releasedFuture = released.get_future();
        runtime.Dispatch([&](Napi::Env) {
            impl.reset();
            released.set_value();
        });
        PumpFramesUntil(device, [&]() { return releasedFuture.wait_for(std::chrono::milliseconds{0}) == std::future_status::ready; });
    }

    EXPECT_TRUE(delete1Outcome->Settled.load());
    EXPECT_TRUE(delete1Outcome->HasError);
    EXPECT_EQ(destroyCalls.load(), 2);
    EXPECT_TRUE(staleDeleteOutcome->Settled.load());
    EXPECT_FALSE(staleDeleteOutcome->HasError);
}

TEST(NativeXrSessionLifecycle, EndSessionDuringBeginSessionAllowsRestart)
{
    ScopedFakeXrReset fakeXrGuard{};
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    device.FinishRenderingCurrentFrame();

    {
        auto& ctrl = GetFakeXrController();
        std::lock_guard<std::mutex> lock{ctrl.Mutex};
        ctrl.DeferCreateSession = true;
    }

    std::shared_ptr<Babylon::Plugins::NativeXr::Impl> impl{};
    auto endOutcome = std::make_shared<TaskOutcome>();
    auto secondBeginOutcome = std::make_shared<TaskOutcome>();
    auto secondEndOutcome = std::make_shared<TaskOutcome>();

    {
        Babylon::AppRuntime runtime{};

        runtime.Dispatch([&](Napi::Env env) {
            device.AddToJavaScript(env);
            impl = std::make_shared<Babylon::Plugins::NativeXr::Impl>(env);
            auto scheduler = std::make_shared<Babylon::JsRuntimeScheduler>(Babylon::JsRuntime::GetFromJavaScript(env));

            // Start session 1, then immediately request end before CreateAsync completes.
            (void)impl->BeginSessionAsync();
            impl->EndSessionAsync().then(*scheduler, arcana::cancellation::none(), [&, env, scheduler](const arcana::expected<void, std::exception_ptr>& endResult) {
                endOutcome->HasError = endResult.has_error();
                endOutcome->Settled.store(true);
                if (!endResult.has_error())
                {
                    impl->BeginSessionAsync().then(*scheduler, arcana::cancellation::none(), [&, env, scheduler](const arcana::expected<void, std::exception_ptr>& begin2Result) {
                        secondBeginOutcome->HasError = begin2Result.has_error();
                        secondBeginOutcome->Settled.store(true);
                        impl->EndSessionAsync().then(*scheduler, arcana::cancellation::none(), [&, scheduler](const arcana::expected<void, std::exception_ptr>& end2Result) {
                            secondEndOutcome->HasError = end2Result.has_error();
                            secondEndOutcome->Settled.store(true);
                        });
                    });
                }
            });
        });

        // Pump until CreateAsync has been invoked and parked, then complete it.
        PumpFramesUntil(device, [&]() {
            auto& ctrl = GetFakeXrController();
            std::lock_guard<std::mutex> lock{ctrl.Mutex};
            return ctrl.PendingCreateSession.has_value();
        });

        {
            std::optional<arcana::task_completion_source<std::shared_ptr<xr::System::Session>, std::exception_ptr>> completion{};
            std::shared_ptr<xr::System::Session> session{};
            {
                auto& ctrl = GetFakeXrController();
                std::lock_guard<std::mutex> lock{ctrl.Mutex};
                completion = std::move(ctrl.PendingCreateSession);
                ctrl.PendingCreateSession.reset();
                session = std::move(ctrl.DeferredSession);
            }
            ASSERT_TRUE(completion.has_value());
            ASSERT_NE(session, nullptr);
            completion->complete(std::move(session));
        }

        PumpFramesUntil(device, [&]() { return secondEndOutcome->Settled.load(); });

        std::promise<void> released;
        auto releasedFuture = released.get_future();
        runtime.Dispatch([&](Napi::Env) {
            impl.reset();
            released.set_value();
        });
        PumpFramesUntil(device, [&]() { return releasedFuture.wait_for(std::chrono::milliseconds{0}) == std::future_status::ready; });
    }

    EXPECT_TRUE(endOutcome->Settled.load());
    EXPECT_FALSE(endOutcome->HasError);
    EXPECT_TRUE(secondBeginOutcome->Settled.load());
    EXPECT_FALSE(secondBeginOutcome->HasError);
    EXPECT_TRUE(secondEndOutcome->Settled.load());
    EXPECT_FALSE(secondEndOutcome->HasError);
}
