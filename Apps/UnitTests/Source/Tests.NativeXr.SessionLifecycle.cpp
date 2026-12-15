#include <gtest/gtest.h>

#include <Babylon/AppRuntime.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Graphics/DeviceContext.h>
#include <Babylon/Graphics/FrameBuffer.h>
#include <Babylon/JsRuntimeScheduler.h>
#include <Babylon/Plugins/NativeXr.h>

#include <XR.h>
#include <arcana/threading/task.h>
#include <napi/env.h>
#include <napi/napi.h>

#include "../../../Plugins/NativeXr/Source/Constants.h"
#include "../../../Plugins/NativeXr/Source/XRRigidTransform.h"
#include "../../../Plugins/NativeXr/Source/XRPose.h"
#include "../../../Plugins/NativeXr/Source/XRRay.h"
#include "../../../Plugins/NativeXr/Source/XRReferenceSpace.h"
#include "../../../Plugins/NativeXr/Source/XRView.h"
#include "../../../Plugins/NativeXr/Source/XRViewerPose.h"
#include "../../../Plugins/NativeXr/Source/XRAnchor.h"
#include "../../../Plugins/NativeXr/Source/XRHitTestResult.h"
#include "../../../Plugins/NativeXr/Source/XRHitTestSource.h"
#include "../../../Plugins/NativeXr/Source/XRPlane.h"
#include "../../../Plugins/NativeXr/Source/XRMesh.h"
#include "../../../Plugins/NativeXr/Source/XRHand.h"
#include "../../../Plugins/NativeXr/Source/XRFrame.h"
#include "../../../Plugins/NativeXr/Source/NativeXrImpl.h"
#include "../../../Plugins/NativeXr/Source/XRSession.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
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

        static NativeXr::Impl& GetImpl(XRSession& session)
        {
            return *session.m_xr;
        }

        static void NotifySessionStateChanged(NativeXr::Impl& impl, bool isSessionActive)
        {
            impl.NotifySessionStateChanged(isSessionActive);
        }

        static bool GetCachedSessionActive(NativeXr::Impl& impl)
        {
            std::lock_guard<std::mutex> lock{impl.m_sessionStateChangedCallbackMutex};
            return impl.m_isSessionActive;
        }

#ifdef BABYLON_NATIVE_NATIVEXR_TEST_HOOKS
        static void SetAfterSessionStateSnapshotHook(NativeXr::Impl& impl, std::function<void()> hook)
        {
            impl.m_afterSessionStateSnapshotTestHook = std::move(hook);
        }
#endif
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
        int SetDepthsNearFarCount{0};
        int SetPlaneDetectionCount{0};
        int TrySetFeaturePointCloudCount{0};
        int TrySetPreferredPlaneDetectorCount{0};
        int TrySetMeshDetectorCount{0};
        int TrySetPreferredMeshDetectorCount{0};
        int GetImageTrackingScoresCount{0};
        int CreateAugmentedImageDatabaseCount{0};
        bool DeferCreateSession{false};
        std::optional<arcana::task_completion_source<std::shared_ptr<xr::System::Session>, std::exception_ptr>> PendingCreateSession{};
        std::shared_ptr<xr::System::Session> DeferredSession{};
        std::function<void()> OnRequestEndSession{};
        std::function<void()> OnFrameRender{};
        std::function<void(std::optional<xr::Space>&, std::vector<xr::System::Session::Frame::InputSource>&)> OnPrepareFrame{};
        std::function<arcana::task<void, std::exception_ptr>(void*)> LastDeletedTextureCallback{};
        std::vector<std::string> DestructionOrder{};

        void Reset()
        {
            std::optional<arcana::task_completion_source<std::shared_ptr<xr::System::Session>, std::exception_ptr>> pendingCreateSession{};
            std::shared_ptr<xr::System::Session> deferredSession{};
            std::function<void()> onRequestEndSession{};
            std::function<void()> onFrameRender{};
            std::function<void(std::optional<xr::Space>&, std::vector<xr::System::Session::Frame::InputSource>&)> onPrepareFrame{};
            std::function<arcana::task<void, std::exception_ptr>(void*)> lastDeletedTextureCallback{};
            {
                std::lock_guard<std::mutex> lock{Mutex};
                CreateSessionCount = 0;
                RequestEndSessionCount = 0;
                FrameRenderCount = 0;
                SetDepthsNearFarCount = 0;
                SetPlaneDetectionCount = 0;
                TrySetFeaturePointCloudCount = 0;
                TrySetPreferredPlaneDetectorCount = 0;
                TrySetMeshDetectorCount = 0;
                TrySetPreferredMeshDetectorCount = 0;
                GetImageTrackingScoresCount = 0;
                CreateAugmentedImageDatabaseCount = 0;
                DeferCreateSession = false;
                pendingCreateSession.swap(PendingCreateSession);
                deferredSession.swap(DeferredSession);
                onRequestEndSession.swap(OnRequestEndSession);
                onFrameRender.swap(OnFrameRender);
                onPrepareFrame.swap(OnPrepareFrame);
                lastDeletedTextureCallback.swap(LastDeletedTextureCallback);
                DestructionOrder.clear();
            }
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

    System::~System()
    {
        auto& ctrl = GetFakeXrController();
        std::lock_guard<std::mutex> lock{ctrl.Mutex};
        ctrl.DestructionOrder.push_back("system");
    }

    bool System::IsInitialized() const
    {
        return m_impl->Initialized;
    }

    bool System::TryInitialize()
    {
        m_impl->Initialized = true;
        return true;
    }

    arcana::task<bool, std::exception_ptr> System::IsSessionSupportedAsync(SessionType)
    {
        return arcana::task_from_result<std::exception_ptr>(true);
    }

    uintptr_t System::GetNativeXrContext()
    {
        return 0;
    }

    std::string System::GetNativeXrContextType()
    {
        return {};
    }

    System::Session::Session(System&, void*, void*, std::function<void*()>)
        : m_impl{std::make_unique<Impl>()}
    {
    }

    System::Session::~Session()
    {
        auto& ctrl = GetFakeXrController();
        std::lock_guard<std::mutex> lock{ctrl.Mutex};
        ctrl.DestructionOrder.push_back("session");
    }

    void System::Session::SetDepthsNearFar(float, float)
    {
        auto& ctrl = GetFakeXrController();
        std::lock_guard<std::mutex> lock{ctrl.Mutex};
        ctrl.SetDepthsNearFarCount++;
    }

    void System::Session::SetPlaneDetectionEnabled(bool) const
    {
        auto& ctrl = GetFakeXrController();
        std::lock_guard<std::mutex> lock{ctrl.Mutex};
        ctrl.SetPlaneDetectionCount++;
    }

    bool System::Session::TrySetFeaturePointCloudEnabled(bool) const
    {
        auto& ctrl = GetFakeXrController();
        std::lock_guard<std::mutex> lock{ctrl.Mutex};
        ctrl.TrySetFeaturePointCloudCount++;
        return true;
    }

    bool System::Session::TrySetPreferredPlaneDetectorOptions(const GeometryDetectorOptions&)
    {
        auto& ctrl = GetFakeXrController();
        std::lock_guard<std::mutex> lock{ctrl.Mutex};
        ctrl.TrySetPreferredPlaneDetectorCount++;
        return true;
    }

    bool System::Session::TrySetMeshDetectorEnabled(const bool)
    {
        auto& ctrl = GetFakeXrController();
        std::lock_guard<std::mutex> lock{ctrl.Mutex};
        ctrl.TrySetMeshDetectorCount++;
        return true;
    }

    bool System::Session::TrySetPreferredMeshDetectorOptions(const GeometryDetectorOptions&)
    {
        auto& ctrl = GetFakeXrController();
        std::lock_guard<std::mutex> lock{ctrl.Mutex};
        ctrl.TrySetPreferredMeshDetectorCount++;
        return true;
    }

    std::vector<ImageTrackingScore>* System::Session::GetImageTrackingScores() const
    {
        auto& ctrl = GetFakeXrController();
        std::lock_guard<std::mutex> lock{ctrl.Mutex};
        ctrl.GetImageTrackingScoresCount++;
        return nullptr;
    }

    void System::Session::CreateAugmentedImageDatabase(const std::vector<ImageTrackingRequest>&) const
    {
        auto& ctrl = GetFakeXrController();
        std::lock_guard<std::mutex> lock{ctrl.Mutex};
        ctrl.CreateAugmentedImageDatabaseCount++;
    }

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
        std::function<void(std::optional<Space>&, std::vector<Frame::InputSource>&)> onPrepareFrame{};
        if (!m_impl->EndRequested)
        {
            auto& ctrl = GetFakeXrController();
            std::lock_guard<std::mutex> lock{ctrl.Mutex};
            ctrl.LastDeletedTextureCallback = std::move(deletedTextureAsyncCallback);
            onPrepareFrame = ctrl.OnPrepareFrame;
        }
        if (onPrepareFrame)
        {
            onPrepareFrame(m_impl->EyeTrackerSpace, m_impl->InputSources);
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

    void System::Session::Frame::GetHitTestResults(std::vector<HitResult>&, Ray, HitTestTrackableType) const
    {
    }

    Anchor System::Session::Frame::CreateAnchor(Pose, NativeAnchorPtr) const
    {
        return {};
    }

    Anchor System::Session::Frame::DeclareAnchor(NativeAnchorPtr) const
    {
        return {};
    }

    void System::Session::Frame::UpdateAnchor(Anchor&) const
    {
    }

    void System::Session::Frame::DeleteAnchor(Anchor&) const
    {
    }

    System::Session::Frame::SceneObject& System::Session::Frame::GetSceneObjectByID(SceneObject::Identifier) const
    {
        static SceneObject empty{};
        return empty;
    }

    System::Session::Frame::Plane& System::Session::Frame::GetPlaneByID(Plane::Identifier) const
    {
        static Plane empty{};
        return empty;
    }

    System::Session::Frame::Mesh& System::Session::Frame::GetMeshByID(Mesh::Identifier) const
    {
        static Mesh empty{};
        return empty;
    }

    System::Session::Frame::ImageTrackingResult& System::Session::Frame::GetImageTrackingResultByID(ImageTrackingResult::Identifier) const
    {
        static ImageTrackingResult empty{};
        return empty;
    }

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
    // Mirrors the watchdog in Tests.Device.FrameEncoder.cpp so a deadlock inside
    // FinishRenderingCurrentFrame() fails fast rather than timing out the CI job.
    struct ScopedTestWatchdog
    {
        std::promise<void> Finished{};
        std::future<void> FinishedFuture{Finished.get_future()};
        std::future<void> Watchdog{};

        explicit ScopedTestWatchdog(std::chrono::milliseconds timeout)
            : Watchdog{std::async(std::launch::async, [this, timeout] {
                if (FinishedFuture.wait_for(timeout) != std::future_status::ready)
                {
                    ADD_FAILURE() << "NativeXrSessionLifecycle exceeded its deadline";
                    std::quick_exit(EXIT_FAILURE);
                }
            })}
        {
        }

        ~ScopedTestWatchdog()
        {
            Finished.set_value();
            Watchdog.wait();
        }
    };

    void PumpFramesUntil(Babylon::Graphics::Device& device, const std::function<bool()>& done, std::chrono::milliseconds timeout = std::chrono::seconds{15})
    {
        ScopedTestWatchdog watchdog{timeout};
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (!done() && std::chrono::steady_clock::now() < deadline)
        {
            device.StartRenderingCurrentFrame();
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
            device.FinishRenderingCurrentFrame();
        }
    }

    void ApplyGarbageCollectionPressure(Napi::Env env)
    {
#if defined(JavaScript_h)
        JSGarbageCollect(Napi::GetContext(env));
#endif
        Napi::Eval(
            env,
            "(function() {"
            "  var garbage = [];"
            "  for (var i = 0; i < 4096; ++i) {"
            "    garbage.push({"
            "      idx: i,"
            "      text: 'gc-' + i,"
            "      fn: function() {"
            "        if (typeof __onGarbageClosureCalled === 'function') {"
            "          __onGarbageClosureCalled();"
            "        }"
            "        return i;"
            "      },"
            "      arr: [i, i + 1, i + 2, i + 3]"
            "    });"
            "  }"
            "  garbage.length = 0;"
            "})()",
            "gc-pressure.js");
#if defined(JavaScript_h)
        JSGarbageCollect(Napi::GetContext(env));
#endif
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
    const std::thread::id renderThreadId{std::this_thread::get_id()};
    std::atomic<bool> inlineContinuationRan{false};
    std::atomic<bool> inlineContinuationSawError{false};
    std::atomic<bool> inlineContinuationRanOnRenderThread{false};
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

                    auto deleteTask = deletedCb(texPtr);
                    // Mirrors ARCore/ARKit inline_scheduler cleanup continuations: even when
                    // DestroyRenderTexture throws, an expected-accepting inline continuation
                    // must still run on the render thread so GL/Metal texture cleanup executes.
                    deleteTask.then(arcana::inline_scheduler, arcana::cancellation::none(), [&, renderThreadId](const arcana::expected<void, std::exception_ptr>& expectedResult) {
                        inlineContinuationRan.store(true);
                        inlineContinuationSawError.store(expectedResult.has_error());
                        inlineContinuationRanOnRenderThread.store(std::this_thread::get_id() == renderThreadId);
                    });

                    deleteTask.then(*scheduler, arcana::cancellation::none(), [&, env, scheduler, deletedCb, texPtr](const arcana::expected<void, std::exception_ptr>& deleteResult) {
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
    EXPECT_TRUE(inlineContinuationRan.load());
    EXPECT_TRUE(inlineContinuationSawError.load());
    EXPECT_TRUE(inlineContinuationRanOnRenderThread.load());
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

TEST(NativeXrSessionLifecycle, XrSessionEndDispatchesEndEventWhenTextureDestroyThrows)
{
    ScopedFakeXrReset fakeXrGuard{};
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    device.FinishRenderingCurrentFrame();

    std::atomic<int> firstEndListenerCalls{0};
    std::atomic<int> secondEndListenerCalls{0};
    std::atomic<int> session2EndListenerCalls{0};
    std::atomic<int> destroyCalls{0};
    auto endOutcome = std::make_shared<TaskOutcome>();
    auto secondEndOutcome = std::make_shared<TaskOutcome>();
    std::optional<Babylon::Plugins::NativeXr> nativeXr{};

    {
        Babylon::AppRuntime runtime{};

        runtime.Dispatch([&](Napi::Env env) {
            device.AddToJavaScript(env);

            // Minimal JS NativeXRFrame constructor expected by XRFrame::New during XRSession construction.
            auto nativeObj = Babylon::JsRuntime::NativeObject::GetFromJavaScript(env);
            nativeObj.Set("NativeXRFrame", Napi::Eval(env, "(function(nativeImpl) { this._nativeImpl = nativeImpl; })", "NativeXRFrame.js"));

            nativeXr.emplace(Babylon::Plugins::NativeXr::Initialize(env));

            auto xr = env.Global().Get("navigator").As<Napi::Object>().Get("xr").As<Napi::Object>();
            auto xrRef = std::make_shared<Napi::ObjectReference>(Napi::Persistent(xr));
            auto requestSession = xr.Get("requestSession").As<Napi::Function>();
            auto sessionPromise = requestSession.Call(xr, {Napi::String::New(env, "immersive-vr"), Napi::Object::New(env)}).As<Napi::Object>();

            auto onSession1Ready = Napi::Function::New(env, [&, env, xrRef](const Napi::CallbackInfo& info) {
                auto jsSession = info[0].As<Napi::Object>();
                auto* cppSession = Babylon::Plugins::XRSession::Unwrap(jsSession);
                auto& impl = Babylon::Plugins::NativeXrImplTestAccess::GetImpl(*cppSession);

                auto createFn = Napi::Function::New(env, [](const Napi::CallbackInfo& cbInfo) { return cbInfo.Env().Undefined(); });
                auto destroyFn = Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) -> Napi::Value {
                    const int call = destroyCalls.fetch_add(1);
                    if (call == 0)
                    {
                        throw Napi::Error::New(cbInfo.Env(), "destroy texture failed");
                    }
                    return cbInfo.Env().Undefined();
                });
                cppSession->SetRenderTextureFunctions(createFn, destroyFn);

                Babylon::Plugins::NativeXrImplTestAccess::RegisterFakeViewTexture(
                    impl,
                    reinterpret_cast<void*>(uintptr_t{0x7001}),
                    reinterpret_cast<Babylon::Graphics::FrameBuffer*>(uintptr_t{0x8001}),
                    Napi::Object::New(env));
                Babylon::Plugins::NativeXrImplTestAccess::RegisterFakeViewTexture(
                    impl,
                    reinterpret_cast<void*>(uintptr_t{0x7002}),
                    reinterpret_cast<Babylon::Graphics::FrameBuffer*>(uintptr_t{0x8002}),
                    Napi::Object::New(env));

                auto addEventListener = jsSession.Get("addEventListener").As<Napi::Function>();
                auto jsSessionRef = std::make_shared<Napi::ObjectReference>(Napi::Persistent(jsSession));
                auto listener1Ref = std::make_shared<Napi::FunctionReference>();
                auto listener1 = Napi::Function::New(env, [&, jsSessionRef, listener1Ref](const Napi::CallbackInfo& cbInfo) {
                    firstEndListenerCalls.fetch_add(1);
                    // Exercise removeEventListener during end dispatch to verify snapshot iteration.
                    auto sessionObj = jsSessionRef->Value();
                    sessionObj.Get("removeEventListener").As<Napi::Function>().Call(sessionObj, {Napi::String::New(cbInfo.Env(), "end"), listener1Ref->Value()});
                    return cbInfo.Env().Undefined();
                });
                *listener1Ref = Napi::Persistent(listener1);
                auto listener2 = Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                    secondEndListenerCalls.fetch_add(1);
                    return cbInfo.Env().Undefined();
                });

                addEventListener.Call(jsSession, {Napi::String::New(env, "end"), listener1});
                addEventListener.Call(jsSession, {Napi::String::New(env, "end"), listener2});

                auto endPromise = jsSession.Get("end").As<Napi::Function>().Call(jsSession, {}).As<Napi::Object>();
                auto startSecondSession = [&, env, xrRef]() {
                    auto xrVal = xrRef->Value();
                    auto reqFn = xrVal.Get("requestSession").As<Napi::Function>();
                    auto session2Promise = reqFn.Call(xrVal, {Napi::String::New(env, "immersive-vr"), Napi::Object::New(env)}).As<Napi::Object>();
                    auto onSession2Ready = Napi::Function::New(env, [&, env](const Napi::CallbackInfo& s2Info) {
                        auto jsSession2 = s2Info[0].As<Napi::Object>();
                        auto end2Listener = Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                            session2EndListenerCalls.fetch_add(1);
                            return cbInfo.Env().Undefined();
                        });
                        jsSession2.Get("addEventListener").As<Napi::Function>().Call(jsSession2, {Napi::String::New(env, "end"), end2Listener});
                        auto end2Promise = jsSession2.Get("end").As<Napi::Function>().Call(jsSession2, {}).As<Napi::Object>();
                        end2Promise.Get("then").As<Napi::Function>().Call(
                            end2Promise,
                            {
                                Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                                    secondEndOutcome->HasError = false;
                                    secondEndOutcome->Settled.store(true);
                                    return cbInfo.Env().Undefined();
                                }),
                                Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                                    secondEndOutcome->HasError = true;
                                    secondEndOutcome->Settled.store(true);
                                    return cbInfo.Env().Undefined();
                                }),
                            });
                        return s2Info.Env().Undefined();
                    });
                    auto onSession2Error = Napi::Function::New(env, [&](const Napi::CallbackInfo& s2Err) {
                        secondEndOutcome->HasError = true;
                        secondEndOutcome->Settled.store(true);
                        return s2Err.Env().Undefined();
                    });
                    session2Promise.Get("then").As<Napi::Function>().Call(session2Promise, {onSession2Ready, onSession2Error});
                };

                endPromise.Get("then").As<Napi::Function>().Call(
                    endPromise,
                    {
                        Napi::Function::New(env, [&, startSecondSession](const Napi::CallbackInfo& cbInfo) {
                            endOutcome->HasError = false;
                            endOutcome->Settled.store(true);
                            startSecondSession();
                            return cbInfo.Env().Undefined();
                        }),
                        Napi::Function::New(env, [&, startSecondSession](const Napi::CallbackInfo& cbInfo) {
                            endOutcome->HasError = true;
                            if (cbInfo.Length() > 0 && cbInfo[0].IsObject())
                            {
                                auto errObj = cbInfo[0].As<Napi::Object>();
                                if (errObj.Has("message"))
                                {
                                    endOutcome->ErrorMessage = errObj.Get("message").ToString().Utf8Value();
                                }
                            }
                            endOutcome->Settled.store(true);
                            startSecondSession();
                            return cbInfo.Env().Undefined();
                        }),
                    });

                return info.Env().Undefined();
            });

            sessionPromise.Get("then").As<Napi::Function>().Call(sessionPromise, {onSession1Ready});
        });

        PumpFramesUntil(device, [&]() { return secondEndOutcome->Settled.load(); });

        std::promise<void> released;
        auto releasedFuture = released.get_future();
        runtime.Dispatch([&](Napi::Env) {
            nativeXr.reset();
            released.set_value();
        });
        PumpFramesUntil(device, [&]() { return releasedFuture.wait_for(std::chrono::milliseconds{0}) == std::future_status::ready; });
    }

    EXPECT_TRUE(endOutcome->Settled.load());
    EXPECT_TRUE(endOutcome->HasError);
    EXPECT_NE(endOutcome->ErrorMessage.find("destroy texture failed"), std::string::npos);
    EXPECT_EQ(destroyCalls.load(), 2);
    EXPECT_EQ(firstEndListenerCalls.load(), 1);
    EXPECT_EQ(secondEndListenerCalls.load(), 1);
    EXPECT_TRUE(secondEndOutcome->Settled.load());
    EXPECT_FALSE(secondEndOutcome->HasError);
    EXPECT_EQ(session2EndListenerCalls.load(), 1);
}

TEST(NativeXrSessionLifecycle, XrSessionEndResolvesAndReportsExceptionWhenEndListenerThrows)
{
    ScopedFakeXrReset fakeXrGuard{};
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    device.FinishRenderingCurrentFrame();

    std::atomic<int> secondEndListenerCalls{0};
    std::mutex unhandledErrorsMutex{};
    std::vector<std::string> unhandledErrors{};
    auto endOutcome = std::make_shared<TaskOutcome>();
    auto secondEndOutcome = std::make_shared<TaskOutcome>();
    std::optional<Babylon::Plugins::NativeXr> nativeXr{};

    {
        Babylon::AppRuntime::Options options{};
        options.UnhandledExceptionHandler = [&](const Napi::Error& error) {
            std::lock_guard<std::mutex> lock{unhandledErrorsMutex};
            unhandledErrors.push_back(error.Message());
        };
        Babylon::AppRuntime runtime{options};

        runtime.Dispatch([&](Napi::Env env) {
            device.AddToJavaScript(env);

            auto nativeObj = Babylon::JsRuntime::NativeObject::GetFromJavaScript(env);
            nativeObj.Set("NativeXRFrame", Napi::Eval(env, "(function(nativeImpl) { this._nativeImpl = nativeImpl; })", "NativeXRFrame.js"));

            nativeXr.emplace(Babylon::Plugins::NativeXr::Initialize(env));

            auto xr = env.Global().Get("navigator").As<Napi::Object>().Get("xr").As<Napi::Object>();
            auto xrRef = std::make_shared<Napi::ObjectReference>(Napi::Persistent(xr));
            auto requestSession = xr.Get("requestSession").As<Napi::Function>();
            auto sessionPromise = requestSession.Call(xr, {Napi::String::New(env, "immersive-vr"), Napi::Object::New(env)}).As<Napi::Object>();

            auto onSession1Ready = Napi::Function::New(env, [&, env, xrRef](const Napi::CallbackInfo& info) {
                auto jsSession = info[0].As<Napi::Object>();
                auto addEventListener = jsSession.Get("addEventListener").As<Napi::Function>();

                auto throwingListener1 = Napi::Eval(env, "(function() { throw new Error('first end listener failed'); })", "throwing-end-listener-1.js");
                auto listener2 = Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                    secondEndListenerCalls.fetch_add(1);
                    return cbInfo.Env().Undefined();
                });
                auto throwingListener3 = Napi::Eval(env, "(function() { throw new Error('third end listener failed'); })", "throwing-end-listener-3.js");

                addEventListener.Call(jsSession, {Napi::String::New(env, "end"), throwingListener1});
                addEventListener.Call(jsSession, {Napi::String::New(env, "end"), listener2});
                addEventListener.Call(jsSession, {Napi::String::New(env, "end"), throwingListener3});

                auto endPromise = jsSession.Get("end").As<Napi::Function>().Call(jsSession, {}).As<Napi::Object>();
                auto startSecondSession = [&, env, xrRef]() {
                    auto xrVal = xrRef->Value();
                    auto reqFn = xrVal.Get("requestSession").As<Napi::Function>();
                    auto session2Promise = reqFn.Call(xrVal, {Napi::String::New(env, "immersive-vr"), Napi::Object::New(env)}).As<Napi::Object>();
                    auto onSession2Ready = Napi::Function::New(env, [&, env](const Napi::CallbackInfo& s2Info) {
                        auto jsSession2 = s2Info[0].As<Napi::Object>();
                        auto end2Promise = jsSession2.Get("end").As<Napi::Function>().Call(jsSession2, {}).As<Napi::Object>();
                        end2Promise.Get("then").As<Napi::Function>().Call(
                            end2Promise,
                            {
                                Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                                    secondEndOutcome->HasError = false;
                                    secondEndOutcome->Settled.store(true);
                                    return cbInfo.Env().Undefined();
                                }),
                                Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                                    secondEndOutcome->HasError = true;
                                    secondEndOutcome->Settled.store(true);
                                    return cbInfo.Env().Undefined();
                                }),
                            });
                        return s2Info.Env().Undefined();
                    });
                    auto onSession2Error = Napi::Function::New(env, [&](const Napi::CallbackInfo& s2Err) {
                        secondEndOutcome->HasError = true;
                        secondEndOutcome->Settled.store(true);
                        return s2Err.Env().Undefined();
                    });
                    session2Promise.Get("then").As<Napi::Function>().Call(session2Promise, {onSession2Ready, onSession2Error});
                };

                endPromise.Get("then").As<Napi::Function>().Call(
                    endPromise,
                    {
                        Napi::Function::New(env, [&, startSecondSession](const Napi::CallbackInfo& cbInfo) {
                            endOutcome->HasError = false;
                            endOutcome->Settled.store(true);
                            startSecondSession();
                            return cbInfo.Env().Undefined();
                        }),
                        Napi::Function::New(env, [&, startSecondSession](const Napi::CallbackInfo& cbInfo) {
                            endOutcome->HasError = true;
                            endOutcome->Settled.store(true);
                            startSecondSession();
                            return cbInfo.Env().Undefined();
                        }),
                    });

                return info.Env().Undefined();
            });

            sessionPromise.Get("then").As<Napi::Function>().Call(sessionPromise, {onSession1Ready});
        });

        PumpFramesUntil(device, [&]() { return secondEndOutcome->Settled.load(); });

        // Drain the runtime queue (including any dispatched listener exception reports) before teardown.
        std::promise<void> released;
        auto releasedFuture = released.get_future();
        runtime.Dispatch([&](Napi::Env) {
            nativeXr.reset();
            released.set_value();
        });
        PumpFramesUntil(device, [&]() { return releasedFuture.wait_for(std::chrono::milliseconds{0}) == std::future_status::ready; });
    }

    EXPECT_TRUE(endOutcome->Settled.load());
    EXPECT_FALSE(endOutcome->HasError);
    EXPECT_EQ(secondEndListenerCalls.load(), 1);
    EXPECT_TRUE(secondEndOutcome->Settled.load());
    EXPECT_FALSE(secondEndOutcome->HasError);
    {
        std::lock_guard<std::mutex> lock{unhandledErrorsMutex};
        ASSERT_EQ(unhandledErrors.size(), 2u);
        EXPECT_NE(unhandledErrors[0].find("first end listener failed"), std::string::npos);
        EXPECT_NE(unhandledErrors[1].find("third end listener failed"), std::string::npos);
    }
}

TEST(NativeXrSessionLifecycle, SetSessionStateChangedCallbackReplaysSnapshotWithoutOverwritingActiveState)
{
    ScopedFakeXrReset fakeXrGuard{};
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    device.FinishRenderingCurrentFrame();

    std::shared_ptr<Babylon::Plugins::NativeXr::Impl> impl{};
    bool finalCallbackObservedActive{false};
    bool cachedActiveAfterInterleaving{false};
    std::mutex observedMutex{};
    std::vector<bool> observedStates{};

    {
        Babylon::AppRuntime runtime{};
        std::promise<void> initDone;
        auto initDoneFuture = initDone.get_future();
        runtime.Dispatch([&](Napi::Env env) {
            device.AddToJavaScript(env);
            impl = std::make_shared<Babylon::Plugins::NativeXr::Impl>(env);
            initDone.set_value();
        });
        PumpFramesUntil(device, [&]() { return initDoneFuture.wait_for(std::chrono::milliseconds{0}) == std::future_status::ready; });

        // Deterministically force NotifySessionStateChanged(true) to run after
        // SetSessionStateChangedCallback() snapshots m_isSessionActive == false and releases
        // m_sessionStateChangedCallbackMutex, but before it replays the snapshot. On the old
        // NotifySessionStateChanged(isSessionActive) implementation, that replay wrote false
        // back into m_isSessionActive every time.
        Babylon::Plugins::NativeXrImplTestAccess::NotifySessionStateChanged(*impl, false);
        {
            ScopedTestWatchdog watchdog{std::chrono::seconds{15}};
            std::promise<void> snapshotReleased{};
            auto snapshotReleasedFuture = snapshotReleased.get_future();
            std::promise<void> notifyCompleted{};
            auto notifyCompletedFuture = notifyCompleted.get_future();

            Babylon::Plugins::NativeXrImplTestAccess::SetAfterSessionStateSnapshotHook(*impl, [&]() {
                snapshotReleased.set_value();
                notifyCompletedFuture.wait();
            });

            std::thread notifier{[&]() {
                snapshotReleasedFuture.wait();
                Babylon::Plugins::NativeXrImplTestAccess::NotifySessionStateChanged(*impl, true);
                notifyCompleted.set_value();
            }};

            impl->SetSessionStateChangedCallback([&](bool active) {
                std::lock_guard<std::mutex> lock{observedMutex};
                observedStates.push_back(active);
            });
            notifier.join();
            Babylon::Plugins::NativeXrImplTestAccess::SetAfterSessionStateSnapshotHook(*impl, nullptr);
        }

        cachedActiveAfterInterleaving = Babylon::Plugins::NativeXrImplTestAccess::GetCachedSessionActive(*impl);
        impl->SetSessionStateChangedCallback([&](bool active) {
            finalCallbackObservedActive = active;
        });

        std::promise<void> released;
        auto releasedFuture = released.get_future();
        runtime.Dispatch([&](Napi::Env) {
            impl.reset();
            released.set_value();
        });
        PumpFramesUntil(device, [&]() { return releasedFuture.wait_for(std::chrono::milliseconds{0}) == std::future_status::ready; });
    }

    EXPECT_TRUE(cachedActiveAfterInterleaving);
    EXPECT_TRUE(finalCallbackObservedActive);
    {
        std::lock_guard<std::mutex> lock{observedMutex};
        // Worker notified true first, then main thread replayed the pre-activation snapshot (false).
        EXPECT_EQ(observedStates, (std::vector<bool>{true, false}));
    }
}

TEST(NativeXrSessionLifecycle, ImplDestructorDestroysSessionBeforeSystem)
{
    ScopedFakeXrReset fakeXrGuard{};
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    device.FinishRenderingCurrentFrame();

    std::shared_ptr<Babylon::Plugins::NativeXr::Impl> impl{};
    auto beginOutcome = std::make_shared<TaskOutcome>();

    {
        Babylon::AppRuntime runtime{};
        runtime.Dispatch([&](Napi::Env env) {
            device.AddToJavaScript(env);
            impl = std::make_shared<Babylon::Plugins::NativeXr::Impl>(env);
            auto scheduler = std::make_shared<Babylon::JsRuntimeScheduler>(Babylon::JsRuntime::GetFromJavaScript(env));

            impl->BeginSessionAsync().then(*scheduler, arcana::cancellation::none(), [beginOutcome, scheduler](const arcana::expected<void, std::exception_ptr>& result) {
                beginOutcome->HasError = result.has_error();
                beginOutcome->Settled.store(true);
            });
        });

        PumpFramesUntil(device, [&]() { return beginOutcome->Settled.load(); });
        ASSERT_FALSE(beginOutcome->HasError);

        {
            auto& ctrl = GetFakeXrController();
            std::lock_guard<std::mutex> lock{ctrl.Mutex};
            ctrl.DestructionOrder.clear();
        }

        // Destroy NativeXr::Impl while m_sessionState->Session is still active (e.g. runtime teardown
        // without an explicit EndSessionAsync()). The platform session must tear down before xr::System.
        std::promise<void> released;
        auto releasedFuture = released.get_future();
        runtime.Dispatch([&](Napi::Env) {
            impl.reset();
            released.set_value();
        });
        PumpFramesUntil(device, [&]() { return releasedFuture.wait_for(std::chrono::milliseconds{0}) == std::future_status::ready; });
    }

    auto& ctrl = GetFakeXrController();
    std::lock_guard<std::mutex> lock{ctrl.Mutex};
    EXPECT_EQ(ctrl.DestructionOrder, (std::vector<std::string>{"session", "system"}));
}

TEST(NativeXrSessionLifecycle, PostEndSessionAccessorsAreSafeAndDoNotAffectNextSession)
{
    ScopedFakeXrReset fakeXrGuard{};
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    device.FinishRenderingCurrentFrame();

    std::atomic<bool> done{false};
    std::atomic<bool> postEndUpdateSettled{false};
    std::atomic<bool> postEndFeaturePointCloud{true};
    std::atomic<bool> postEndPlaneOptions{true};
    std::atomic<bool> postEndMeshDetector{true};
    std::atomic<bool> postEndMeshOptions{true};
    std::atomic<bool> postEndImageScoresUndefined{false};
    std::atomic<bool> postEndRenderTargetNull{false};
    std::atomic<int> staleSessionRafCalls{0};
    std::atomic<bool> secondSessionEndSettled{false};
    std::atomic<bool> secondSessionEndHasError{true};
    std::optional<Babylon::Plugins::NativeXr> nativeXr{};

    {
        Babylon::AppRuntime runtime{};

        runtime.Dispatch([&](Napi::Env env) {
            device.AddToJavaScript(env);

            auto nativeObj = Babylon::JsRuntime::NativeObject::GetFromJavaScript(env);
            nativeObj.Set("NativeXRFrame", Napi::Eval(env, "(function(nativeImpl) { this._nativeImpl = nativeImpl; })", "NativeXRFrame.js"));

            nativeXr.emplace(Babylon::Plugins::NativeXr::Initialize(env));

            auto xr = env.Global().Get("navigator").As<Napi::Object>().Get("xr").As<Napi::Object>();
            auto xrRef = std::make_shared<Napi::ObjectReference>(Napi::Persistent(xr));
            auto requestSession = xr.Get("requestSession").As<Napi::Function>();
            auto session1Promise = requestSession.Call(xr, {Napi::String::New(env, "immersive-vr"), Napi::Object::New(env)}).As<Napi::Object>();

            auto callAllAccessors = [&, env](Napi::Object jsSession, bool recordPostEndResults) {
                auto* cppSession = Babylon::Plugins::XRSession::Unwrap(jsSession);
                auto& impl = Babylon::Plugins::NativeXrImplTestAccess::GetImpl(*cppSession);

                auto renderState = Napi::Object::New(env);
                renderState.Set("depthNear", Napi::Number::New(env, 0.1));
                renderState.Set("depthFar", Napi::Number::New(env, 1000.0));
                auto updatePromise = jsSession.Get("updateRenderState").As<Napi::Function>().Call(jsSession, {renderState}).As<Napi::Object>();
                if (recordPostEndResults)
                {
                    updatePromise.Get("then").As<Napi::Function>().Call(
                        updatePromise,
                        {Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                            postEndUpdateSettled.store(true);
                            return cbInfo.Env().Undefined();
                        })});
                }

                auto planeState = Napi::Object::New(env);
                planeState.Set("enabled", Napi::Boolean::New(env, true));
                auto worldTracking = Napi::Object::New(env);
                worldTracking.Set("planeDetectionState", planeState);
                jsSession.Get("updateWorldTrackingState").As<Napi::Function>().Call(jsSession, {worldTracking});

                const bool fpc = jsSession.Get("trySetFeaturePointCloudEnabled").As<Napi::Function>().Call(jsSession, {Napi::Boolean::New(env, true)}).ToBoolean().Value();

                auto detectorOpts = Napi::Object::New(env);
                detectorOpts.Set("updateInterval", Napi::Number::New(env, 100));
                const bool planeOpts = jsSession.Get("trySetPreferredPlaneDetectorOptions").As<Napi::Function>().Call(jsSession, {detectorOpts}).ToBoolean().Value();
                const bool meshEnabled = jsSession.Get("trySetMeshDetectorEnabled").As<Napi::Function>().Call(jsSession, {Napi::Boolean::New(env, true)}).ToBoolean().Value();
                const bool meshOpts = jsSession.Get("trySetPreferredMeshDetectorOptions").As<Napi::Function>().Call(jsSession, {detectorOpts}).ToBoolean().Value();
                auto scores = jsSession.Get("getTrackedImageScores").As<Napi::Function>().Call(jsSession, {});
                auto renderTarget = cppSession->GetRenderTargetForEye("left");

                auto noopFn = Napi::Function::New(env, [](const Napi::CallbackInfo& cbInfo) { return cbInfo.Env().Undefined(); });
                cppSession->SetRenderTextureFunctions(noopFn, noopFn);
                impl.CreateAugmentedImageDatabase({});

                jsSession.Get("requestAnimationFrame").As<Napi::Function>().Call(jsSession, {Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                    staleSessionRafCalls.fetch_add(1);
                    return cbInfo.Env().Undefined();
                })});

                if (recordPostEndResults)
                {
                    postEndFeaturePointCloud.store(fpc);
                    postEndPlaneOptions.store(planeOpts);
                    postEndMeshDetector.store(meshEnabled);
                    postEndMeshOptions.store(meshOpts);
                    postEndImageScoresUndefined.store(scores.IsUndefined());
                    postEndRenderTargetNull.store(renderTarget.IsNull());
                }
            };

            auto onSession1Ready = Napi::Function::New(env, [&, env, xrRef, callAllAccessors](const Napi::CallbackInfo& info) {
                auto jsSession1 = info[0].As<Napi::Object>();
                auto jsSession1Ref = std::make_shared<Napi::ObjectReference>(Napi::Persistent(jsSession1));
                auto endPromise = jsSession1.Get("end").As<Napi::Function>().Call(jsSession1, {}).As<Napi::Object>();

                endPromise.Get("then").As<Napi::Function>().Call(
                    endPromise,
                    {Napi::Function::New(env, [&, env, xrRef, jsSession1Ref, callAllAccessors](const Napi::CallbackInfo& cbInfo) {
                        // Exercise every session accessor after end() while m_sessionState is null.
                        callAllAccessors(jsSession1Ref->Value(), true);

                        // Also exercise NativeXr::Impl directly while m_sessionState is null.
                        auto* cppSession1 = Babylon::Plugins::XRSession::Unwrap(jsSession1Ref->Value());
                        auto& impl = Babylon::Plugins::NativeXrImplTestAccess::GetImpl(*cppSession1);
                        impl.SetDepthsNarFar(0.1f, 1000.f);
                        impl.SetPlaneDetectionEnabled(true);
                        EXPECT_FALSE(impl.TrySetFeaturePointCloudEnabled(true));
                        EXPECT_FALSE(impl.TrySetPreferredPlaneDetectorOptions({}));
                        EXPECT_FALSE(impl.TrySetMeshDetectorEnabled(true));
                        EXPECT_FALSE(impl.TrySetPreferredMeshDetectorOptions({}));
                        EXPECT_EQ(impl.GetImageTrackingScores(), nullptr);
                        EXPECT_TRUE(impl.GetRenderTargetForViewIndex(0).IsNull());

                        // Start a second session and verify stale session1 calls do not reach session2.
                        auto xrVal = xrRef->Value();
                        auto reqFn = xrVal.Get("requestSession").As<Napi::Function>();
                        auto session2Promise = reqFn.Call(xrVal, {Napi::String::New(env, "immersive-vr"), Napi::Object::New(env)}).As<Napi::Object>();
                        session2Promise.Get("then").As<Napi::Function>().Call(
                            session2Promise,
                            {Napi::Function::New(env, [&, env, jsSession1Ref, callAllAccessors](const Napi::CallbackInfo& s2Info) {
                                auto jsSession2 = s2Info[0].As<Napi::Object>();
                                // Stale session1 must not forward calls to session2's active native session.
                                callAllAccessors(jsSession1Ref->Value(), false);

                                // Active session2 must still reach the native session.
                                auto renderState = Napi::Object::New(env);
                                renderState.Set("depthNear", Napi::Number::New(env, 0.2));
                                renderState.Set("depthFar", Napi::Number::New(env, 500.0));
                                jsSession2.Get("updateRenderState").As<Napi::Function>().Call(jsSession2, {renderState});

                                auto end2Promise = jsSession2.Get("end").As<Napi::Function>().Call(jsSession2, {}).As<Napi::Object>();
                                end2Promise.Get("then").As<Napi::Function>().Call(
                                    end2Promise,
                                    {
                                        Napi::Function::New(env, [&](const Napi::CallbackInfo& end2Info) {
                                            secondSessionEndHasError.store(false);
                                            secondSessionEndSettled.store(true);
                                            done.store(true);
                                            return end2Info.Env().Undefined();
                                        }),
                                        Napi::Function::New(env, [&](const Napi::CallbackInfo& end2Info) {
                                            secondSessionEndHasError.store(true);
                                            secondSessionEndSettled.store(true);
                                            done.store(true);
                                            return end2Info.Env().Undefined();
                                        }),
                                    });
                                return s2Info.Env().Undefined();
                            })});

                        return cbInfo.Env().Undefined();
                    })});

                return info.Env().Undefined();
            });

            session1Promise.Get("then").As<Napi::Function>().Call(session1Promise, {onSession1Ready});
        });

        PumpFramesUntil(device, [&]() { return done.load(); });

        std::promise<void> released;
        auto releasedFuture = released.get_future();
        runtime.Dispatch([&](Napi::Env) {
            nativeXr.reset();
            released.set_value();
        });
        PumpFramesUntil(device, [&]() { return releasedFuture.wait_for(std::chrono::milliseconds{0}) == std::future_status::ready; });
    }

    EXPECT_TRUE(done.load());
    EXPECT_TRUE(postEndUpdateSettled.load());
    EXPECT_FALSE(postEndFeaturePointCloud.load());
    EXPECT_FALSE(postEndPlaneOptions.load());
    EXPECT_FALSE(postEndMeshDetector.load());
    EXPECT_FALSE(postEndMeshOptions.load());
    EXPECT_TRUE(postEndImageScoresUndefined.load());
    EXPECT_TRUE(postEndRenderTargetNull.load());
    EXPECT_EQ(staleSessionRafCalls.load(), 0);
    EXPECT_TRUE(secondSessionEndSettled.load());
    EXPECT_FALSE(secondSessionEndHasError.load());

    auto& ctrl = GetFakeXrController();
    std::lock_guard<std::mutex> lock{ctrl.Mutex};
    // Only session2's updateRenderState should have reached xr::System::Session.
    EXPECT_EQ(ctrl.SetDepthsNearFarCount, 1);
    EXPECT_EQ(ctrl.SetPlaneDetectionCount, 0);
    EXPECT_EQ(ctrl.TrySetFeaturePointCloudCount, 0);
    EXPECT_EQ(ctrl.TrySetPreferredPlaneDetectorCount, 0);
    EXPECT_EQ(ctrl.TrySetMeshDetectorCount, 0);
    EXPECT_EQ(ctrl.TrySetPreferredMeshDetectorCount, 0);
    EXPECT_EQ(ctrl.GetImageTrackingScoresCount, 0);
    // Direct impl.CreateAugmentedImageDatabase({}) ran once while session2 was active.
    EXPECT_EQ(ctrl.CreateAugmentedImageDatabaseCount, 1);
}

TEST(NativeXrSessionLifecycle, EventDispatchHandlesThrowingAndMutatingListeners)
{
    ScopedFakeXrReset fakeXrGuard{};
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    device.FinishRenderingCurrentFrame();

    std::atomic<int> frameNumber{0};
    {
        auto& ctrl = GetFakeXrController();
        std::lock_guard<std::mutex> lock{ctrl.Mutex};
        ctrl.OnPrepareFrame = [&](std::optional<xr::Space>& eyeTrackerSpace, std::vector<xr::System::Session::Frame::InputSource>& inputSources) {
            const int currentFrame = frameNumber.fetch_add(1);
            if (inputSources.empty())
            {
                inputSources.emplace_back();
                inputSources[0].TrackedThisFrame = true;
                inputSources[0].GamepadTrackedThisFrame = true;
                inputSources[0].GamepadObject.Buttons.resize(2);
            }
            if (currentFrame == 0)
            {
                // Frame 1: trigger eyetrackingstart, inputsourceschange (added), and selectstart.
                eyeTrackerSpace.emplace();
                inputSources[0].TrackedThisFrame = true;
                inputSources[0].GamepadObject.Buttons[0].Pressed = true;
            }
            else
            {
                // Frame 2: trigger eyetrackingend, select, and selectend.
                eyeTrackerSpace.reset();
                inputSources[0].TrackedThisFrame = true;
                inputSources[0].GamepadObject.Buttons[0].Pressed = false;
            }
        };
    }

    std::atomic<int> eyeStartListener2Calls{0};
    std::atomic<int> eyeStartDynamicallyAddedCalls{0};
    std::atomic<int> inputSourcesChangeListener2Calls{0};
    std::atomic<int> selectStartListener2Calls{0};
    std::atomic<int> eyeEndListener2Calls{0};
    std::atomic<int> selectListener2Calls{0};
    std::atomic<int> selectEndListener1Calls{0};
    std::atomic<int> frame1RafCalls{0};
    std::atomic<int> frame2RafCalls{0};
    std::mutex unhandledErrorsMutex{};
    std::vector<std::string> unhandledErrors{};
    auto endOutcome = std::make_shared<TaskOutcome>();
    std::optional<Babylon::Plugins::NativeXr> nativeXr{};

    {
        Babylon::AppRuntime::Options options{};
        options.UnhandledExceptionHandler = [&](const Napi::Error& error) {
            std::lock_guard<std::mutex> lock{unhandledErrorsMutex};
            unhandledErrors.push_back(error.Message());
        };
        Babylon::AppRuntime runtime{options};

        runtime.Dispatch([&](Napi::Env env) {
            device.AddToJavaScript(env);

            auto nativeObj = Babylon::JsRuntime::NativeObject::GetFromJavaScript(env);
            nativeObj.Set("NativeXRFrame", Napi::Eval(env, "(function(nativeImpl) { this._nativeImpl = nativeImpl; })", "NativeXRFrame.js"));

            nativeXr.emplace(Babylon::Plugins::NativeXr::Initialize(env));

            auto xr = env.Global().Get("navigator").As<Napi::Object>().Get("xr").As<Napi::Object>();
            auto requestSession = xr.Get("requestSession").As<Napi::Function>();
            auto sessionPromise = requestSession.Call(xr, {Napi::String::New(env, "immersive-vr"), Napi::Object::New(env)}).As<Napi::Object>();

            auto onSessionReady = Napi::Function::New(env, [&, env](const Napi::CallbackInfo& info) {
                auto jsSession = info[0].As<Napi::Object>();
                auto jsSessionRef = std::make_shared<Napi::ObjectReference>(Napi::Persistent(jsSession));
                auto addEventListener = jsSession.Get("addEventListener").As<Napi::Function>();

                // eyetrackingstart: listener 1 mutates listeners (removes itself and adds another) and throws;
                // listener 2 must still run; listener 3 also throws and is reported separately.
                auto eyeStart1Ref = std::make_shared<Napi::FunctionReference>();
                auto eyeStartDynamic = Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                    eyeStartDynamicallyAddedCalls.fetch_add(1);
                    return cbInfo.Env().Undefined();
                });
                auto eyeStartDynamicRef = std::make_shared<Napi::FunctionReference>(Napi::Persistent(eyeStartDynamic));
                auto eyeStart1 = Napi::Function::New(env, [&, jsSessionRef, eyeStart1Ref, eyeStartDynamicRef](const Napi::CallbackInfo& cbInfo) -> Napi::Value {
                    auto sessionObj = jsSessionRef->Value();
                    sessionObj.Get("removeEventListener").As<Napi::Function>().Call(sessionObj, {Napi::String::New(cbInfo.Env(), "eyetrackingstart"), eyeStart1Ref->Value()});
                    sessionObj.Get("addEventListener").As<Napi::Function>().Call(sessionObj, {Napi::String::New(cbInfo.Env(), "eyetrackingstart"), eyeStartDynamicRef->Value()});
                    throw Napi::Error::New(cbInfo.Env(), "eye start listener 1 failed");
                });
                *eyeStart1Ref = Napi::Persistent(eyeStart1);
                auto eyeStart2 = Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                    eyeStartListener2Calls.fetch_add(1);
                    return cbInfo.Env().Undefined();
                });
                auto eyeStart3 = Napi::Eval(env, "(function() { throw new Error('eye start listener 3 failed'); })", "eye-start-3.js");
                addEventListener.Call(jsSession, {Napi::String::New(env, "eyetrackingstart"), eyeStart1});
                addEventListener.Call(jsSession, {Napi::String::New(env, "eyetrackingstart"), eyeStart2});
                addEventListener.Call(jsSession, {Napi::String::New(env, "eyetrackingstart"), eyeStart3});

                // inputsourceschange: listener 1 removes itself and throws; listener 2 must still run.
                auto inputChange1Ref = std::make_shared<Napi::FunctionReference>();
                auto inputChange1 = Napi::Function::New(env, [jsSessionRef, inputChange1Ref](const Napi::CallbackInfo& cbInfo) -> Napi::Value {
                    auto sessionObj = jsSessionRef->Value();
                    sessionObj.Get("removeEventListener").As<Napi::Function>().Call(sessionObj, {Napi::String::New(cbInfo.Env(), "inputsourceschange"), inputChange1Ref->Value()});
                    throw Napi::Error::New(cbInfo.Env(), "inputsourceschange listener 1 failed");
                });
                *inputChange1Ref = Napi::Persistent(inputChange1);
                auto inputChange2 = Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                    inputSourcesChangeListener2Calls.fetch_add(1);
                    return cbInfo.Env().Undefined();
                });
                addEventListener.Call(jsSession, {Napi::String::New(env, "inputsourceschange"), inputChange1});
                addEventListener.Call(jsSession, {Napi::String::New(env, "inputsourceschange"), inputChange2});

                // selectstart: listener 1 removes itself and throws; listener 2 must still run.
                auto selectStart1Ref = std::make_shared<Napi::FunctionReference>();
                auto selectStart1 = Napi::Function::New(env, [jsSessionRef, selectStart1Ref](const Napi::CallbackInfo& cbInfo) -> Napi::Value {
                    auto sessionObj = jsSessionRef->Value();
                    sessionObj.Get("removeEventListener").As<Napi::Function>().Call(sessionObj, {Napi::String::New(cbInfo.Env(), "selectstart"), selectStart1Ref->Value()});
                    throw Napi::Error::New(cbInfo.Env(), "selectstart listener 1 failed");
                });
                *selectStart1Ref = Napi::Persistent(selectStart1);
                auto selectStart2 = Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                    selectStartListener2Calls.fetch_add(1);
                    return cbInfo.Env().Undefined();
                });
                addEventListener.Call(jsSession, {Napi::String::New(env, "selectstart"), selectStart1});
                addEventListener.Call(jsSession, {Napi::String::New(env, "selectstart"), selectStart2});

                // eyetrackingend, select, selectend on frame 2.
                auto eyeEnd1 = Napi::Eval(env, "(function() { throw new Error('eye end listener 1 failed'); })", "eye-end-1.js");
                auto eyeEnd2 = Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                    eyeEndListener2Calls.fetch_add(1);
                    return cbInfo.Env().Undefined();
                });
                addEventListener.Call(jsSession, {Napi::String::New(env, "eyetrackingend"), eyeEnd1});
                addEventListener.Call(jsSession, {Napi::String::New(env, "eyetrackingend"), eyeEnd2});

                auto select1 = Napi::Eval(env, "(function() { throw new Error('select listener 1 failed'); })", "select-1.js");
                auto select2 = Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                    selectListener2Calls.fetch_add(1);
                    return cbInfo.Env().Undefined();
                });
                auto selectEnd1 = Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                    selectEndListener1Calls.fetch_add(1);
                    return cbInfo.Env().Undefined();
                });
                addEventListener.Call(jsSession, {Napi::String::New(env, "select"), select1});
                addEventListener.Call(jsSession, {Napi::String::New(env, "select"), select2});
                addEventListener.Call(jsSession, {Napi::String::New(env, "selectend"), selectEnd1});

                auto frame2Callback = Napi::Function::New(env, [&, env, jsSessionRef](const Napi::CallbackInfo& cbInfo) {
                    frame2RafCalls.fetch_add(1);
                    auto sessionObj = jsSessionRef->Value();
                    auto endPromise = sessionObj.Get("end").As<Napi::Function>().Call(sessionObj, {}).As<Napi::Object>();
                    endPromise.Get("then").As<Napi::Function>().Call(
                        endPromise,
                        {
                            Napi::Function::New(env, [&](const Napi::CallbackInfo& endInfo) {
                                endOutcome->HasError = false;
                                endOutcome->Settled.store(true);
                                return endInfo.Env().Undefined();
                            }),
                            Napi::Function::New(env, [&](const Napi::CallbackInfo& endInfo) {
                                endOutcome->HasError = true;
                                endOutcome->Settled.store(true);
                                return endInfo.Env().Undefined();
                            }),
                        });
                    return cbInfo.Env().Undefined();
                });
                auto frame2CallbackRef = std::make_shared<Napi::FunctionReference>(Napi::Persistent(frame2Callback));

                auto frame1Callback = Napi::Function::New(env, [&, jsSessionRef, frame2CallbackRef](const Napi::CallbackInfo& cbInfo) {
                    frame1RafCalls.fetch_add(1);
                    auto sessionObj = jsSessionRef->Value();
                    sessionObj.Get("requestAnimationFrame").As<Napi::Function>().Call(sessionObj, {frame2CallbackRef->Value()});
                    return cbInfo.Env().Undefined();
                });

                jsSession.Get("requestAnimationFrame").As<Napi::Function>().Call(jsSession, {frame1Callback});
                return info.Env().Undefined();
            });

            sessionPromise.Get("then").As<Napi::Function>().Call(sessionPromise, {onSessionReady});
        });

        PumpFramesUntil(device, [&]() { return endOutcome->Settled.load(); });

        // Drain any remaining runtime dispatches before teardown.
        std::promise<void> released;
        auto releasedFuture = released.get_future();
        runtime.Dispatch([&](Napi::Env) {
            nativeXr.reset();
            released.set_value();
        });
        PumpFramesUntil(device, [&]() { return releasedFuture.wait_for(std::chrono::milliseconds{0}) == std::future_status::ready; });
    }

    EXPECT_TRUE(endOutcome->Settled.load());
    EXPECT_FALSE(endOutcome->HasError);
    EXPECT_EQ(eyeStartListener2Calls.load(), 1);
    EXPECT_EQ(eyeStartDynamicallyAddedCalls.load(), 0);
    EXPECT_EQ(inputSourcesChangeListener2Calls.load(), 1);
    EXPECT_EQ(selectStartListener2Calls.load(), 1);
    EXPECT_EQ(eyeEndListener2Calls.load(), 1);
    EXPECT_EQ(selectListener2Calls.load(), 1);
    EXPECT_EQ(selectEndListener1Calls.load(), 1);
    EXPECT_EQ(frame1RafCalls.load(), 1);
    EXPECT_EQ(frame2RafCalls.load(), 1);
    {
        std::lock_guard<std::mutex> lock{unhandledErrorsMutex};
        ASSERT_EQ(unhandledErrors.size(), 6u);
        EXPECT_NE(unhandledErrors[0].find("eye start listener 1 failed"), std::string::npos);
        EXPECT_NE(unhandledErrors[1].find("eye start listener 3 failed"), std::string::npos);
        EXPECT_NE(unhandledErrors[2].find("inputsourceschange listener 1 failed"), std::string::npos);
        EXPECT_NE(unhandledErrors[3].find("selectstart listener 1 failed"), std::string::npos);
        EXPECT_NE(unhandledErrors[4].find("eye end listener 1 failed"), std::string::npos);
        EXPECT_NE(unhandledErrors[5].find("select listener 1 failed"), std::string::npos);
    }
}

TEST(NativeXrSessionLifecycle, EventDispatchSkipsLaterListenerRemovedDuringSameDispatch)
{
    ScopedFakeXrReset fakeXrGuard{};
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    device.FinishRenderingCurrentFrame();

    std::atomic<int> frameNumber{0};
    {
        auto& ctrl = GetFakeXrController();
        std::lock_guard<std::mutex> lock{ctrl.Mutex};
        ctrl.OnPrepareFrame = [&](std::optional<xr::Space>& eyeTrackerSpace, std::vector<xr::System::Session::Frame::InputSource>&) {
            const int currentFrame = frameNumber.fetch_add(1);
            if (currentFrame == 0)
            {
                // Frame 1: trigger first eyetrackingstart dispatch.
                eyeTrackerSpace.emplace();
            }
            else if (currentFrame == 1)
            {
                // Frame 2: trigger eyetrackingend so Frame 3 can dispatch eyetrackingstart again.
                eyeTrackerSpace.reset();
            }
            else
            {
                // Frame 3: trigger second eyetrackingstart dispatch.
                eyeTrackerSpace.emplace();
            }
        };
    }

    std::atomic<int> eyeListenerACalls{0};
    std::atomic<int> eyeListenerBCalls{0};
    std::atomic<int> eyeListenerCCalls{0};
    std::atomic<int> eyeListenerDCalls{0};
    std::atomic<int> eyeListenerBCallsAfterFrame1{-1};
    std::atomic<int> eyeListenerCCallsAfterFrame1{-1};
    std::atomic<int> endListener1Calls{0};
    std::atomic<int> endListener2Calls{0};
    std::atomic<int> endListener3Calls{0};
    std::mutex unhandledErrorsMutex{};
    std::vector<std::string> unhandledErrors{};
    auto endOutcome = std::make_shared<TaskOutcome>();
    std::optional<Babylon::Plugins::NativeXr> nativeXr{};

    {
        Babylon::AppRuntime::Options options{};
        options.UnhandledExceptionHandler = [&](const Napi::Error& error) {
            std::lock_guard<std::mutex> lock{unhandledErrorsMutex};
            unhandledErrors.push_back(error.Message());
        };
        Babylon::AppRuntime runtime{options};

        runtime.Dispatch([&](Napi::Env env) {
            device.AddToJavaScript(env);

            auto nativeObj = Babylon::JsRuntime::NativeObject::GetFromJavaScript(env);
            nativeObj.Set("NativeXRFrame", Napi::Eval(env, "(function(nativeImpl) { this._nativeImpl = nativeImpl; })", "NativeXRFrame.js"));

            nativeXr.emplace(Babylon::Plugins::NativeXr::Initialize(env));

            auto xr = env.Global().Get("navigator").As<Napi::Object>().Get("xr").As<Napi::Object>();
            auto requestSession = xr.Get("requestSession").As<Napi::Function>();
            auto sessionPromise = requestSession.Call(xr, {Napi::String::New(env, "immersive-vr"), Napi::Object::New(env)}).As<Napi::Object>();

            auto onSessionReady = Napi::Function::New(env, [&, env](const Napi::CallbackInfo& info) {
                auto jsSession = info[0].As<Napi::Object>();
                auto jsSessionRef = std::make_shared<Napi::ObjectReference>(Napi::Persistent(jsSession));
                auto addEventListener = jsSession.Get("addEventListener").As<Napi::Function>();

                auto eyeB = Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                    eyeListenerBCalls.fetch_add(1);
                    return cbInfo.Env().Undefined();
                });
                auto eyeBRef = std::make_shared<Napi::FunctionReference>(Napi::Persistent(eyeB));

                auto eyeC = Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                    eyeListenerCCalls.fetch_add(1);
                    return cbInfo.Env().Undefined();
                });
                auto eyeCRef = std::make_shared<Napi::FunctionReference>(Napi::Persistent(eyeC));

                auto eyeA = Napi::Function::New(env, [&, jsSessionRef, eyeBRef, eyeCRef](const Napi::CallbackInfo& cbInfo) {
                    const int callIndex = eyeListenerACalls.fetch_add(1);
                    if (callIndex == 0)
                    {
                        auto sessionObj = jsSessionRef->Value();
                        auto removeFn = sessionObj.Get("removeEventListener").As<Napi::Function>();
                        auto addFn = sessionObj.Get("addEventListener").As<Napi::Function>();
                        // Remove later listener B permanently.
                        removeFn.Call(sessionObj, {Napi::String::New(cbInfo.Env(), "eyetrackingstart"), eyeBRef->Value()});
                        // Remove later listener C and re-add it: C must not run in this dispatch,
                        // but must run on the subsequent eyetrackingstart dispatch.
                        removeFn.Call(sessionObj, {Napi::String::New(cbInfo.Env(), "eyetrackingstart"), eyeCRef->Value()});
                        addFn.Call(sessionObj, {Napi::String::New(cbInfo.Env(), "eyetrackingstart"), eyeCRef->Value()});
                    }
                    return cbInfo.Env().Undefined();
                });

                auto eyeD = Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                    eyeListenerDCalls.fetch_add(1);
                    return cbInfo.Env().Undefined();
                });

                addEventListener.Call(jsSession, {Napi::String::New(env, "eyetrackingstart"), eyeA});
                addEventListener.Call(jsSession, {Napi::String::New(env, "eyetrackingstart"), eyeB});
                addEventListener.Call(jsSession, {Napi::String::New(env, "eyetrackingstart"), eyeC});
                addEventListener.Call(jsSession, {Napi::String::New(env, "eyetrackingstart"), eyeD});

                auto end2 = Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                    endListener2Calls.fetch_add(1);
                    return cbInfo.Env().Undefined();
                });
                auto end2Ref = std::make_shared<Napi::FunctionReference>(Napi::Persistent(end2));

                auto end1 = Napi::Function::New(env, [&, jsSessionRef, end2Ref](const Napi::CallbackInfo& cbInfo) {
                    endListener1Calls.fetch_add(1);
                    auto sessionObj = jsSessionRef->Value();
                    sessionObj.Get("removeEventListener").As<Napi::Function>().Call(sessionObj, {Napi::String::New(cbInfo.Env(), "end"), end2Ref->Value()});
                    return cbInfo.Env().Undefined();
                });

                auto end3 = Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                    endListener3Calls.fetch_add(1);
                    return cbInfo.Env().Undefined();
                });

                addEventListener.Call(jsSession, {Napi::String::New(env, "end"), end1});
                addEventListener.Call(jsSession, {Napi::String::New(env, "end"), end2});
                addEventListener.Call(jsSession, {Napi::String::New(env, "end"), end3});

                auto frame3Callback = Napi::Function::New(env, [&, env, jsSessionRef](const Napi::CallbackInfo& cbInfo) {
                    auto sessionObj = jsSessionRef->Value();
                    auto endPromise = sessionObj.Get("end").As<Napi::Function>().Call(sessionObj, {}).As<Napi::Object>();
                    endPromise.Get("then").As<Napi::Function>().Call(
                        endPromise,
                        {
                            Napi::Function::New(env, [&](const Napi::CallbackInfo& endInfo) {
                                endOutcome->HasError = false;
                                endOutcome->Settled.store(true);
                                return endInfo.Env().Undefined();
                            }),
                            Napi::Function::New(env, [&](const Napi::CallbackInfo& endInfo) {
                                endOutcome->HasError = true;
                                endOutcome->Settled.store(true);
                                return endInfo.Env().Undefined();
                            }),
                        });
                    return cbInfo.Env().Undefined();
                });
                auto frame3CallbackRef = std::make_shared<Napi::FunctionReference>(Napi::Persistent(frame3Callback));

                auto frame2Callback = Napi::Function::New(env, [jsSessionRef, frame3CallbackRef](const Napi::CallbackInfo& cbInfo) {
                    auto sessionObj = jsSessionRef->Value();
                    sessionObj.Get("requestAnimationFrame").As<Napi::Function>().Call(sessionObj, {frame3CallbackRef->Value()});
                    return cbInfo.Env().Undefined();
                });
                auto frame2CallbackRef = std::make_shared<Napi::FunctionReference>(Napi::Persistent(frame2Callback));

                auto frame1Callback = Napi::Function::New(env, [&, jsSessionRef, frame2CallbackRef](const Napi::CallbackInfo& cbInfo) {
                    eyeListenerBCallsAfterFrame1.store(eyeListenerBCalls.load());
                    eyeListenerCCallsAfterFrame1.store(eyeListenerCCalls.load());
                    auto sessionObj = jsSessionRef->Value();
                    sessionObj.Get("requestAnimationFrame").As<Napi::Function>().Call(sessionObj, {frame2CallbackRef->Value()});
                    return cbInfo.Env().Undefined();
                });

                jsSession.Get("requestAnimationFrame").As<Napi::Function>().Call(jsSession, {frame1Callback});
                return info.Env().Undefined();
            });

            sessionPromise.Get("then").As<Napi::Function>().Call(sessionPromise, {onSessionReady});
        });

        PumpFramesUntil(device, [&]() { return endOutcome->Settled.load(); });

        std::promise<void> released;
        auto releasedFuture = released.get_future();
        runtime.Dispatch([&](Napi::Env) {
            nativeXr.reset();
            released.set_value();
        });
        PumpFramesUntil(device, [&]() { return releasedFuture.wait_for(std::chrono::milliseconds{0}) == std::future_status::ready; });
    }

    EXPECT_TRUE(endOutcome->Settled.load());
    EXPECT_FALSE(endOutcome->HasError);
    EXPECT_EQ(eyeListenerACalls.load(), 2);
    EXPECT_EQ(eyeListenerBCallsAfterFrame1.load(), 0);
    EXPECT_EQ(eyeListenerBCalls.load(), 0);
    EXPECT_EQ(eyeListenerCCallsAfterFrame1.load(), 0);
    EXPECT_EQ(eyeListenerCCalls.load(), 1);
    EXPECT_EQ(eyeListenerDCalls.load(), 2);
    EXPECT_EQ(endListener1Calls.load(), 1);
    EXPECT_EQ(endListener2Calls.load(), 0);
    EXPECT_EQ(endListener3Calls.load(), 1);
    {
        std::lock_guard<std::mutex> lock{unhandledErrorsMutex};
        EXPECT_TRUE(unhandledErrors.empty());
    }
}

TEST(NativeXrSessionLifecycle, EventDispatchKeepsListenersAliveUnderGarbageCollectionPressure)
{
    ScopedFakeXrReset fakeXrGuard{};
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    device.FinishRenderingCurrentFrame();

    {
        auto& ctrl = GetFakeXrController();
        std::lock_guard<std::mutex> lock{ctrl.Mutex};
        ctrl.OnPrepareFrame = [](std::optional<xr::Space>&, std::vector<xr::System::Session::Frame::InputSource>& inputSources) {
            if (inputSources.empty())
            {
                inputSources.emplace_back();
                inputSources[0].TrackedThisFrame = true;
                inputSources[0].GamepadTrackedThisFrame = true;
                inputSources[0].GamepadObject.Buttons.resize(2);
            }
            inputSources[0].TrackedThisFrame = true;
            inputSources[0].GamepadObject.Buttons[0].Pressed = true;
        };
    }

    std::atomic<int> removerCalls{0};
    std::atomic<int> removedListenerCalls{0};
    std::atomic<int> garbageClosureCalls{0};
    std::atomic<int> survivorCalls{0};
    std::atomic<int> validEventArgChecks{0};
    std::mutex unhandledErrorsMutex{};
    std::vector<std::string> unhandledErrors{};
    auto endOutcome = std::make_shared<TaskOutcome>();
    std::optional<Babylon::Plugins::NativeXr> nativeXr{};

    {
        Babylon::AppRuntime::Options options{};
        options.UnhandledExceptionHandler = [&](const Napi::Error& error) {
            std::lock_guard<std::mutex> lock{unhandledErrorsMutex};
            unhandledErrors.push_back(error.Message());
        };
        Babylon::AppRuntime runtime{options};

        runtime.Dispatch([&](Napi::Env env) {
            device.AddToJavaScript(env);

            auto nativeObj = Babylon::JsRuntime::NativeObject::GetFromJavaScript(env);
            nativeObj.Set("NativeXRFrame", Napi::Eval(env, "(function(nativeImpl) { this._nativeImpl = nativeImpl; })", "NativeXRFrame.js"));

            env.Global().Set("__triggerGc", Napi::Function::New(env, [](const Napi::CallbackInfo& cbInfo) {
                ApplyGarbageCollectionPressure(cbInfo.Env());
                return cbInfo.Env().Undefined();
            }));
            env.Global().Set("__onRemover", Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                removerCalls.fetch_add(1);
                return cbInfo.Env().Undefined();
            }));
            env.Global().Set("__onRemovedListener", Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                removedListenerCalls.fetch_add(1);
                return cbInfo.Env().Undefined();
            }));
            env.Global().Set("__onGarbageClosureCalled", Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                garbageClosureCalls.fetch_add(1);
                return cbInfo.Env().Undefined();
            }));
            env.Global().Set("__onSurvivor", Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                survivorCalls.fetch_add(1);
                return cbInfo.Env().Undefined();
            }));
            env.Global().Set("__onValidEventArg", Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                validEventArgChecks.fetch_add(1);
                return cbInfo.Env().Undefined();
            }));
            env.Global().Set("__onEndSettled", Napi::Function::New(env, [&](const Napi::CallbackInfo& cbInfo) {
                endOutcome->HasError = cbInfo[0].ToBoolean().Value();
                endOutcome->Settled.store(true);
                return cbInfo.Env().Undefined();
            }));

            nativeXr.emplace(Babylon::Plugins::NativeXr::Initialize(env));

            // Register all listeners purely from JavaScript so no C++ Napi::FunctionReference
            // in the test accidentally roots removed listeners or inline surviving listeners.
            Napi::Eval(
                env,
                "(function() {"
                "  function attachGcTestListeners(session, eventName, checkEventArg) {"
                "    var removedTargets = [];"
                "    var remover = null;"
                "    var removerPayload = { label: 'remover-' + eventName };"
                "    remover = function() {"
                "      for (var i = 0; i < removedTargets.length; ++i) {"
                "        session.removeEventListener(eventName, removedTargets[i]);"
                "      }"
                "      removedTargets = null;"
                "      session.removeEventListener(eventName, remover);"
                "      remover = null;"
                "      __triggerGc();"
                "      if (removerPayload.label === 'remover-' + eventName) {"
                "        __onRemover();"
                "      }"
                "    };"
                "    session.addEventListener(eventName, remover);"
                "    for (var i = 0; i < 64; ++i) {"
                "      var target = (function(index) {"
                "        var payload = { id: index, data: [index, index + 1, index + 2, index + 3] };"
                "        return function() {"
                "          if (payload.id >= 0) { __onRemovedListener(); }"
                "        };"
                "      })(i);"
                "      removedTargets.push(target);"
                "      session.addEventListener(eventName, target);"
                "    }"
                "    session.addEventListener(eventName, (function(name) {"
                "      var survivorPayload = { tag: 'survivor-' + name };"
                "      return function(ev) {"
                "        if (survivorPayload.tag === 'survivor-' + name) {"
                "          __onSurvivor();"
                "        }"
                "        if (checkEventArg && checkEventArg(ev)) {"
                "          __onValidEventArg();"
                "        }"
                "      };"
                "    })(eventName));"
                "  }"
                "  navigator.xr.requestSession('immersive-vr', {}).then(function(session) {"
                "    attachGcTestListeners(session, 'inputsourceschange', function(ev) {"
                "      return !!(ev && ev.added && ev.added.length === 1 && ev.removed && ev.removed.length === 0);"
                "    });"
                "    attachGcTestListeners(session, 'selectstart', function(ev) {"
                "      return !!(ev && ev.inputSource && ev.frame);"
                "    });"
                "    attachGcTestListeners(session, 'end', null);"
                "    session.requestAnimationFrame(function() {"
                "      session.end().then("
                "        function() { __onEndSettled(false); },"
                "        function() { __onEndSettled(true); }"
                "      );"
                "    });"
                "  });"
                "})()",
                "event-dispatch-gc-pressure.js");
        });

        PumpFramesUntil(device, [&]() { return endOutcome->Settled.load(); });

        std::promise<void> released;
        auto releasedFuture = released.get_future();
        runtime.Dispatch([&](Napi::Env) {
            nativeXr.reset();
            released.set_value();
        });
        PumpFramesUntil(device, [&]() { return releasedFuture.wait_for(std::chrono::milliseconds{0}) == std::future_status::ready; });
    }

    EXPECT_TRUE(endOutcome->Settled.load());
    EXPECT_FALSE(endOutcome->HasError);
    EXPECT_EQ(removerCalls.load(), 3);
    EXPECT_EQ(removedListenerCalls.load(), 0);
    EXPECT_EQ(garbageClosureCalls.load(), 0);
    EXPECT_EQ(survivorCalls.load(), 3);
    EXPECT_EQ(validEventArgChecks.load(), 2);
    {
        std::lock_guard<std::mutex> lock{unhandledErrorsMutex};
        EXPECT_TRUE(unhandledErrors.empty());
    }
}
