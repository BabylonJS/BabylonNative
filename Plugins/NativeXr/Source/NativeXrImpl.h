#pragma once

#include <atomic>

namespace Babylon
{
    namespace Plugins
    {
        class NativeXr::Impl final : public std::enable_shared_from_this<NativeXr::Impl>
        {
        public:
            explicit Impl(Napi::Env);

            void UpdateWindow(void* windowPtr);
            void SetSessionStateChangedCallback(std::function<void(bool)> callback);

            arcana::task<void, std::exception_ptr> BeginSessionAsync();
            arcana::task<void, std::exception_ptr> EndSessionAsync();

            void ScheduleFrame(std::function<void(const std::shared_ptr<const xr::System::Session::Frame>&)>&& callback);

            void SetRenderTextureFunctions(const Napi::Function& createFunction, const Napi::Function& destroyFunction)
            {
                if (!m_sessionState || m_sessionEnding)
                {
                    return;
                }
                m_sessionState->CreateRenderTexture = Napi::Persistent(createFunction);
                m_sessionState->DestroyRenderTexture = Napi::Persistent(destroyFunction);
            }

            Napi::Value GetRenderTargetForViewIndex(uint32_t viewIndex) const
            {
                if (!m_sessionState || m_sessionEnding)
                {
                    return m_env.Null();
                }
                const auto& activeViewConfigs = m_sessionState->ActiveViewConfigurations;
                if (activeViewConfigs.size() <= viewIndex ||
                    activeViewConfigs[viewIndex] == nullptr ||
                    !activeViewConfigs[viewIndex]->Initialized)
                {
                    return m_env.Null();
                }

                const auto viewConfig = activeViewConfigs[viewIndex];
                const auto startViewIdx = m_sessionState->ViewConfigurationStartViewIdx[viewConfig];
                return viewConfig->JsTextures[viewConfig->FrameBuffers[viewIndex - startViewIdx]].Value();
            }

            void SetDepthsNarFar(float depthNear, float depthFar)
            {
                if (!m_sessionState || m_sessionEnding || !m_sessionState->Session)
                {
                    return;
                }
                m_sessionState->Session->SetDepthsNearFar(depthNear, depthFar);
            }

            void SetPlaneDetectionEnabled(bool enabled)
            {
                if (!m_sessionState || m_sessionEnding || !m_sessionState->Session)
                {
                    return;
                }
                m_sessionState->Session->SetPlaneDetectionEnabled(enabled);
            }

            bool TrySetFeaturePointCloudEnabled(bool enabled)
            {
                if (!m_sessionState || m_sessionEnding || !m_sessionState->Session)
                {
                    return false;
                }
                return m_sessionState->Session->TrySetFeaturePointCloudEnabled(enabled);
            }

            bool TrySetPreferredPlaneDetectorOptions(const xr::GeometryDetectorOptions& options)
            {
                if (!m_sessionState || m_sessionEnding || !m_sessionState->Session)
                {
                    return false;
                }
                return m_sessionState->Session->TrySetPreferredPlaneDetectorOptions(options);
            }

            bool TrySetMeshDetectorEnabled(const bool enabled)
            {
                if (!m_sessionState || m_sessionEnding || !m_sessionState->Session)
                {
                    return false;
                }
                return m_sessionState->Session->TrySetMeshDetectorEnabled(enabled);
            }

            bool TrySetPreferredMeshDetectorOptions(const xr::GeometryDetectorOptions& options)
            {
                if (!m_sessionState || m_sessionEnding || !m_sessionState->Session)
                {
                    return false;
                }
                return m_sessionState->Session->TrySetPreferredMeshDetectorOptions(options);
            }

            std::vector<xr::ImageTrackingScore>* GetImageTrackingScores()
            {
                if (!m_sessionState || m_sessionEnding || !m_sessionState->Session)
                {
                    return nullptr;
                }
                return m_sessionState->Session->GetImageTrackingScores();
            }

            void CreateAugmentedImageDatabase(const std::vector<xr::System::Session::ImageTrackingRequest>& requests)
            {
                if (!m_sessionState || m_sessionEnding || !m_sessionState->Session)
                {
                    return;
                }
                m_sessionState->Session->CreateAugmentedImageDatabase(requests);
            }

            uintptr_t GetNativeXrContext()
            {
                return m_system.GetNativeXrContext();
            }

            std::string GetNativeXrContextType()
            {
                return m_system.GetNativeXrContextType();
            }

        private:
            friend struct NativeXrImplTestAccess;

            Napi::Env m_env;
            JsRuntimeScheduler m_runtimeScheduler;
            std::mutex m_sessionStateChangedCallbackMutex{};
            std::function<void(bool)> m_sessionStateChangedCallback{};
            bool m_isSessionActive{false};
#ifdef BABYLON_NATIVE_NATIVEXR_TEST_HOOKS
            std::function<void()> m_afterSessionStateSnapshotTestHook{};
#endif
            void* m_windowPtr{};
            // Declare m_system before m_beginTask/m_endTask/m_sessionState so reverse member
            // destruction always tears down the active xr::System::Session before xr::System.
            xr::System m_system{};
            std::optional<arcana::task<void, std::exception_ptr>> m_beginTask{};
            arcana::task<void, std::exception_ptr> m_endTask{arcana::task_from_result<std::exception_ptr>()};
            bool m_sessionEnding{false};

            struct ViewConfiguration final
            {
                void* ColorTexturePointer{nullptr};
                void* DepthTexturePointer{nullptr};
                xr::Size ViewTextureSize{};
                std::vector<Graphics::FrameBuffer*> FrameBuffers{};
                std::map<Graphics::FrameBuffer*, Napi::ObjectReference> JsTextures{};
                bool Initialized{false};
            };

            struct SessionState final
            {
                explicit SessionState(Graphics::DeviceContext& graphicsContext)
                    : GraphicsContext{graphicsContext}
                {
                }

                Graphics::DeviceContext& GraphicsContext;
                Napi::FunctionReference CreateRenderTexture{};
                Napi::FunctionReference DestroyRenderTexture{};
                std::vector<ViewConfiguration*> ActiveViewConfigurations{};
                std::unordered_map<ViewConfiguration*, uint32_t> ViewConfigurationStartViewIdx{};
                std::unordered_map<void*, ViewConfiguration> TextureToViewConfigurationMap{};
                std::shared_ptr<xr::System::Session> Session{};
                std::shared_ptr<xr::System::Session::Frame> Frame{};
                arcana::cancellation_source CancellationSource{};
                std::shared_ptr<std::atomic_bool> Ended{std::make_shared<std::atomic_bool>(false)};
                bool FrameScheduled{false};
                std::vector<std::function<void(const std::shared_ptr<const xr::System::Session::Frame>&)>> ScheduleFrameCallbacks{};
                arcana::task<void, std::exception_ptr> PreviousFrameTask{arcana::task_from_result<std::exception_ptr>()};
                arcana::task<void, std::exception_ptr> FrameTask{arcana::task_from_result<std::exception_ptr>()};
            };

            std::unique_ptr<SessionState> m_sessionState{};

            void BeginFrame();
            void BeginUpdate();
            void EndUpdate();
            void EndFrame();

            void NotifySessionStateChanged(bool isSessionActive);
        };
    } // Plugins
} // Babylon