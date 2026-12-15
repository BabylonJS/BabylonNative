#include <Babylon/Plugins/NativeXr.h>

#include <Babylon/JsRuntimeScheduler.h>

#include <XR.h>

#include <Babylon/Graphics/DeviceContext.h>
#include <Babylon/Graphics/FrameBuffer.h>
#include <napi/napi.h>
#include <napi/pointer.h>
#include <arcana/threading/task.h>
#include <arcana/tracing/trace_region.h>
#include <type_traits>
#include "NativeXrImpl.h"

namespace Babylon
{
    namespace
    {
        bgfx::TextureFormat::Enum XrTextureFormatToBgfxFormat(xr::TextureFormat format)
        {
            switch (format)
            {
                // Color Formats
                // NOTE: Use linear formats even though XR requests sRGB to match what happens on the web.
                //       WebGL shaders expect sRGB output while native shaders expect linear output.
            case xr::TextureFormat::BGRA8_SRGB:
                return bgfx::TextureFormat::BGRA8;
            case xr::TextureFormat::RGBA8_SRGB:
                return bgfx::TextureFormat::RGBA8;

                // Depth Formats
            case xr::TextureFormat::D24S8:
                return bgfx::TextureFormat::D24S8;
            case xr::TextureFormat::D16:
                return bgfx::TextureFormat::D16;

            default:
                throw std::runtime_error{ "Unsupported texture format" };
            }
        }
    }

    namespace Plugins
    {
        NativeXr::Impl::Impl(Napi::Env env)
            : m_env{env}
            , m_runtimeScheduler{Babylon::JsRuntime::GetFromJavaScript(env)}
        {
        }

        void NativeXr::Impl::UpdateWindow(void* windowPtr)
        {
            m_windowPtr = windowPtr;
        }

        void NativeXr::Impl::SetSessionStateChangedCallback(std::function<void(bool)> callback)
        {
            bool isSessionActive{false};
            std::function<void(bool)> callbackToNotify{};
            {
                std::lock_guard<std::mutex> lock{m_sessionStateChangedCallbackMutex};
                m_sessionStateChangedCallback = std::move(callback);
                isSessionActive = m_isSessionActive;
                callbackToNotify = m_sessionStateChangedCallback;
            }
#ifdef BABYLON_NATIVE_NATIVEXR_TEST_HOOKS
            if (m_afterSessionStateSnapshotTestHook)
            {
                m_afterSessionStateSnapshotTestHook();
            }
#endif
            if (callbackToNotify)
            {
                callbackToNotify(isSessionActive);
            }
        }

        void NativeXr::Impl::NotifySessionStateChanged(bool isSessionActive)
        {
            std::unique_lock<std::mutex> lock{m_sessionStateChangedCallbackMutex};
            m_isSessionActive = isSessionActive;
            auto sessionStateChangedCallback{m_sessionStateChangedCallback};
            lock.unlock();

            if (sessionStateChangedCallback)
            {
                sessionStateChangedCallback(isSessionActive);
            }
        }

        arcana::task<void, std::exception_ptr> NativeXr::Impl::BeginSessionAsync()
        {
            if (m_beginTask)
            {
                return arcana::task_from_error<void>(std::make_exception_ptr(std::runtime_error{"There is already an immersive XR session either currently active or in the process of being set up. There can only be one immersive XR session at a time."}));
            }

            Graphics::DeviceContext& context = Graphics::DeviceContext::GetFromJavaScript(m_env);

            assert(m_sessionState == nullptr);
            m_sessionState = std::make_unique<SessionState>(context);

            arcana::task_completion_source<void, std::exception_ptr> beginCompletion{};
            m_beginTask.emplace(beginCompletion.as_task());

            // Don't try to start a session while a previous session is still ending.
            m_endTask
                .then(context.AfterRenderScheduler(), arcana::cancellation::none(), [this, thisRef{shared_from_this()}](const arcana::expected<void, std::exception_ptr>&) {
                    if (!m_system.IsInitialized() && !m_system.TryInitialize())
                    {
                        throw std::runtime_error{"Failed to initialize xr system."};
                    }

                    return xr::System::Session::CreateAsync(m_system, bgfx::getInternalData()->context, bgfx::getInternalData()->queue, [this, thisRef{shared_from_this()}] { return m_windowPtr; })
                        .then(m_sessionState->GraphicsContext.AfterRenderScheduler(), arcana::cancellation::none(), [this, thisRef{shared_from_this()}](std::shared_ptr<xr::System::Session> session) {
                            m_sessionState->Session = std::move(session);
                            try
                            {
                                NotifySessionStateChanged(true);
                            }
                            catch (...)
                            {
                                {
                                    std::lock_guard<std::mutex> lock{m_sessionStateChangedCallbackMutex};
                                    m_isSessionActive = false;
                                }
                                m_sessionState->Session.reset();
                                throw;
                            }
                        });
                })
                .then(arcana::inline_scheduler, arcana::cancellation::none(), [runtimeScheduler{m_runtimeScheduler}, this, thisRef{shared_from_this()}, beginCompletion](arcana::expected<void, std::exception_ptr> result) mutable {
                    auto completion = std::make_shared<arcana::task_completion_source<void, std::exception_ptr>>(std::move(beginCompletion));
                    auto finishBegin = [this, thisRef{std::move(thisRef)}, completion{std::move(completion)}, result{std::move(result)}]() {
                        if (result.has_error() && !m_sessionEnding)
                        {
                            m_sessionState.reset();
                            m_beginTask.reset();
                        }
                        completion->complete(result);
                    };
                    static_assert(std::is_invocable_v<const decltype(finishBegin)&>);
                    runtimeScheduler(std::move(finishBegin));
                });

            return m_beginTask.value();
        }

        arcana::task<void, std::exception_ptr> NativeXr::Impl::EndSessionAsync()
        {
            if (m_sessionEnding || !m_beginTask)
            {
                return m_endTask;
            }

            assert(m_beginTask);

            // Publish the shared task before cancellation can synchronously request another end.
            arcana::task_completion_source<void, std::exception_ptr> endCompletion{};
            m_endTask = endCompletion.as_task();
            m_sessionEnding = true;

            if (m_sessionState)
            {
                m_sessionState->Ended->store(true);
                m_sessionState->CancellationSource.cancel();
            }

            Graphics::DeviceContext& context = Graphics::DeviceContext::GetFromJavaScript(m_env);

            // Don't try to end the session while it is still starting, and wait for any
            // in-flight frame to finish before mutating JS render-target maps or releasing
            // N-API references on the JS thread.
            m_beginTask
                ->then(arcana::inline_scheduler, arcana::cancellation::none(), [this, thisRef{shared_from_this()}](const arcana::expected<void, std::exception_ptr>&) -> arcana::task<void, std::exception_ptr> {
                    if (!m_sessionState)
                    {
                        return arcana::task_from_result<std::exception_ptr>();
                    }
                    m_sessionState->Ended->store(true);
                    m_sessionState->CancellationSource.cancel();
                    auto previousFrameTask = m_sessionState->PreviousFrameTask;
                    auto frameTask = m_sessionState->FrameTask;
                    return previousFrameTask.then(arcana::inline_scheduler, arcana::cancellation::none(), [frameTask](const arcana::expected<void, std::exception_ptr>&) {
                        return frameTask;
                    });
                })
                .then(arcana::inline_scheduler, arcana::cancellation::none(), [runtimeScheduler{m_runtimeScheduler}, this, thisRef{shared_from_this()}](const arcana::expected<void, std::exception_ptr>&) -> arcana::task<void, std::exception_ptr> {
                    auto jsCleanupCompletion = std::make_shared<arcana::task_completion_source<void, std::exception_ptr>>();
                    auto jsCleanupTask = jsCleanupCompletion->as_task();
                    auto cleanupJsState = [this, thisRef{std::move(thisRef)}, jsCleanupCompletion{std::move(jsCleanupCompletion)}]() {
                        if (!m_sessionState)
                        {
                            jsCleanupCompletion->complete();
                            return;
                        }
                        auto textureMap{std::move(m_sessionState->TextureToViewConfigurationMap)};
                        auto destroyRenderTexture{std::move(m_sessionState->DestroyRenderTexture)};
                        m_sessionState->ActiveViewConfigurations.clear();
                        m_sessionState->ViewConfigurationStartViewIdx.clear();
                        m_sessionState->TextureToViewConfigurationMap.clear();
                        m_sessionState->ScheduleFrameCallbacks.clear();
                        m_sessionState->CreateRenderTexture.Reset();
                        m_sessionState->DestroyRenderTexture.Reset();

                        std::exception_ptr firstError{};
                        if (!destroyRenderTexture.IsEmpty())
                        {
                            for (auto& entry : textureMap)
                            {
                                auto& viewConfig = entry.second;
                                for (const auto& frameBuffer : viewConfig.FrameBuffers)
                                {
                                    const auto itJs = viewConfig.JsTextures.find(frameBuffer);
                                    if (itJs != viewConfig.JsTextures.end() && !itJs->second.IsEmpty())
                                    {
                                        try
                                        {
                                            destroyRenderTexture.Call({itJs->second.Value()});
                                        }
                                        catch (const Napi::Error& error)
                                        {
                                            if (!firstError)
                                            {
                                                // Convert on the JS thread so no Napi::ObjectReference crosses to the render thread.
                                                firstError = std::make_exception_ptr(std::runtime_error{error.Message()});
                                            }
                                        }
                                        catch (...)
                                        {
                                            if (!firstError)
                                            {
                                                firstError = std::current_exception();
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        if (firstError)
                        {
                            jsCleanupCompletion->complete(arcana::make_unexpected(firstError));
                        }
                        else
                        {
                            jsCleanupCompletion->complete();
                        }
                    };
                    static_assert(std::is_invocable_v<const decltype(cleanupJsState)&>);
                    runtimeScheduler(std::move(cleanupJsState));
                    return jsCleanupTask;
                })
                .then(context.AfterRenderScheduler(), arcana::cancellation::none(), [this, thisRef{shared_from_this()}](const arcana::expected<void, std::exception_ptr>& jsCleanupResult) -> arcana::expected<void, std::exception_ptr> {
                    std::exception_ptr renderError{};
                    if (m_sessionState && m_sessionState->Session)
                    {
                        assert(m_sessionState->Frame == nullptr);
                        try
                        {
                            m_sessionState->Session->RequestEndSession();

                            bool shouldEndSession{};
                            bool shouldRestartSession{};
                            do
                            {
                                // Block and burn frames until XR successfully shuts down.
                                m_sessionState->Frame = m_sessionState->Session->GetNextFrame(shouldEndSession, shouldRestartSession);
                                if (m_sessionState->Frame)
                                {
                                    m_sessionState->Frame->Render();
                                    m_sessionState->Frame.reset();
                                }
                            }
                            while (!shouldEndSession);
                        }
                        catch (...)
                        {
                            renderError = std::current_exception();
                        }

                        m_sessionState->Frame.reset();
                        m_sessionState->Session.reset();
                    }

                    try
                    {
                        NotifySessionStateChanged(false);
                    }
                    catch (...)
                    {
                        if (!renderError)
                        {
                            renderError = std::current_exception();
                        }
                    }

                    if (jsCleanupResult.has_error())
                    {
                        return jsCleanupResult;
                    }
                    if (renderError)
                    {
                        return arcana::make_unexpected(renderError);
                    }
                    return arcana::expected<void, std::exception_ptr>::make_valid();
                })
                .then(arcana::inline_scheduler, arcana::cancellation::none(), [runtimeScheduler{m_runtimeScheduler}, this, thisRef{shared_from_this()}, endCompletion](arcana::expected<void, std::exception_ptr> result) mutable {
                    auto completion = std::make_shared<arcana::task_completion_source<void, std::exception_ptr>>(std::move(endCompletion));
                    auto finishEnd = [this, thisRef{std::move(thisRef)}, completion{std::move(completion)}, result{std::move(result)}]() {
                        m_sessionState.reset();
                        m_beginTask.reset();
                        m_sessionEnding = false;
                        m_endTask = arcana::task_from_result<std::exception_ptr>();
                        completion->complete(result);
                    };
                    static_assert(std::is_invocable_v<const decltype(finishEnd)&>);
                    runtimeScheduler(std::move(finishEnd));
                });

            return m_endTask;
        }

        void NativeXr::Impl::ScheduleFrame(std::function<void(const std::shared_ptr<const xr::System::Session::Frame>&)>&& callback)
        {
            if (!m_sessionState || m_sessionEnding || m_sessionState->FrameScheduled)
            {
                return;
            }

            m_sessionState->FrameScheduled = true;

            // REVIEW: This should technically be before the check for m_frameScheduled, but for some
            // reason requestAnimationFrame is being called twice when starting XR.
            m_sessionState->ScheduleFrameCallbacks.emplace_back(callback);

            m_sessionState->PreviousFrameTask = std::move(m_sessionState->FrameTask);
            m_sessionState->FrameTask = arcana::make_task(m_sessionState->GraphicsContext.FrameStartScheduler(), m_sessionState->CancellationSource, [this, thisRef{shared_from_this()}] {
                BeginFrame();

                arcana::make_task(m_runtimeScheduler, m_sessionState->CancellationSource, [this, frameScope{std::make_shared<Graphics::FrameCompletionScope>(m_sessionState->GraphicsContext.AcquireFrameCompletionScope())}, thisRef{shared_from_this()}]() {
                    m_sessionState->FrameScheduled = false;

                    BeginUpdate();

                    {
                        arcana::trace_region scheduleRegion{"NativeXR::ScheduleFrame invoke JS callbacks"};
                        auto callbacks{std::move(m_sessionState->ScheduleFrameCallbacks)};
                        for (auto& callback : callbacks)
                        {
                            callback(m_sessionState->Frame);
                        }
                    }

                    EndUpdate();
                }).then(arcana::inline_scheduler, m_sessionState->CancellationSource, [this, thisRef{shared_from_this()}](const arcana::expected<void, std::exception_ptr>& result) {
                      if (!m_sessionState->CancellationSource.cancelled() && result.has_error())
                      {
                          Napi::Error::New(m_env, result.error()).ThrowAsJavaScriptException();
                      }
                  });

                // Queue EndFrame on this frame's AfterRender tick now, rather than as a continuation of the JS task.
                // The frame completion scope acquired above keeps that tick from running until the JS task is done,
                // but arcana releases the scope before running the task's continuations. A continuation could
                // therefore be queued after the render thread drained AfterRender, and EndFrame would then consume the
                // next frame and leave that frame's EndFrame without an active frame.
                return arcana::make_task(m_sessionState->GraphicsContext.AfterRenderScheduler(), arcana::cancellation::none(), [this, thisRef{shared_from_this()}] {
                    EndFrame();
                });
            });
        }

        void NativeXr::Impl::BeginFrame()
        {
            assert(m_sessionState != nullptr);
            assert(m_sessionState->Session != nullptr);

            arcana::trace_region beginFrameRegion{"NativeXR::BeginFrame"};

            auto& graphicsContext = m_sessionState->GraphicsContext;
            bool shouldEndSession{};
            bool shouldRestartSession{};
            m_sessionState->Frame = m_sessionState->Session->GetNextFrame(shouldEndSession, shouldRestartSession, [this, thisRef{shared_from_this()}, &graphicsContext](void* texturePointer) {
                return arcana::make_task(m_runtimeScheduler, arcana::cancellation::none(), [this, texturePointer, thisRef]() -> arcana::expected<void, std::exception_ptr> {
                    if (!m_sessionState)
                    {
                        return arcana::expected<void, std::exception_ptr>::make_valid();
                    }
                    const auto itViewConfig{m_sessionState->TextureToViewConfigurationMap.find(texturePointer)};
                    if (itViewConfig != m_sessionState->TextureToViewConfigurationMap.end())
                    {
                        auto viewConfig{std::move(itViewConfig->second)};
                        m_sessionState->TextureToViewConfigurationMap.erase(itViewConfig);
                        if (!m_sessionState->DestroyRenderTexture.IsEmpty())
                        {
                            std::exception_ptr firstError{};
                            for (const auto& frameBuffer : viewConfig.FrameBuffers)
                            {
                                const auto itJs{viewConfig.JsTextures.find(frameBuffer)};
                                if (itJs != viewConfig.JsTextures.end() && !itJs->second.IsEmpty())
                                {
                                    try
                                    {
                                        m_sessionState->DestroyRenderTexture.Call({itJs->second.Value()});
                                    }
                                    catch (const Napi::Error& error)
                                    {
                                        if (!firstError)
                                        {
                                            // Convert on the JS thread so no Napi::ObjectReference crosses to the render thread.
                                            firstError = std::make_exception_ptr(std::runtime_error{error.Message()});
                                        }
                                    }
                                    catch (...)
                                    {
                                        if (!firstError)
                                        {
                                            firstError = std::current_exception();
                                        }
                                    }
                                }
                            }
                            if (firstError)
                            {
                                return arcana::make_unexpected(firstError);
                            }
                        }
                    }
                    return arcana::expected<void, std::exception_ptr>::make_valid();
                }).then(graphicsContext.AfterRenderScheduler(), arcana::cancellation::none(), [] {}); // Ensure continuations run on the render thread if they use inline_scheduler.
            });

            // Ending a session outside of calls to EndSessionAsync() is currently not supported.
            assert(!shouldEndSession);
            assert(m_sessionState->Frame != nullptr);
        }

        void NativeXr::Impl::BeginUpdate()
        {
            arcana::trace_region beginUpdateRegion{"NativeXR::BeginUpdate"};

            m_sessionState->ActiveViewConfigurations.resize(m_sessionState->Frame->Views.size());
            for (uint32_t viewIdx = 0; viewIdx < m_sessionState->Frame->Views.size(); viewIdx++)
            {
                const auto& view = m_sessionState->Frame->Views[viewIdx];
                const auto& it{m_sessionState->TextureToViewConfigurationMap.find(view.ColorTexturePointer)};

                if (it == m_sessionState->TextureToViewConfigurationMap.end() ||
                    it->second.ViewTextureSize.Width != view.ColorTextureSize.Width ||
                    it->second.ViewTextureSize.Height != view.ColorTextureSize.Height ||
                    it->second.ViewTextureSize.Depth != view.ColorTextureSize.Depth)
                {
                    auto& viewConfig = m_sessionState->TextureToViewConfigurationMap[view.ColorTexturePointer] = {};
                    m_sessionState->ActiveViewConfigurations[viewIdx] = &viewConfig;
                    m_sessionState->ViewConfigurationStartViewIdx[&viewConfig] = viewIdx;

                    viewConfig.ColorTexturePointer = view.ColorTexturePointer;
                    viewConfig.DepthTexturePointer = view.DepthTexturePointer;
                    viewConfig.ViewTextureSize = view.ColorTextureSize;

                    // If a texture width or height is 0, bgfx will assert (can't create 0 sized texture). Asserting here instead of deeper in bgfx rendering.
                    // Depth (numLayers) can be 0, bgfx will just reinterpret it as max(numLayers, 1).
                    assert(view.ColorTexturePointer != nullptr);
                    assert(view.DepthTexturePointer != nullptr);
                    assert(view.ColorTextureSize.Width != 0);
                    assert(view.ColorTextureSize.Height != 0);
                    assert(view.ColorTextureSize.Width == view.DepthTextureSize.Width);
                    assert(view.ColorTextureSize.Height == view.DepthTextureSize.Height);
                    assert(view.ColorTextureSize.Depth == view.DepthTextureSize.Depth);

                    const auto textureWidth = static_cast<uint16_t>(view.ColorTextureSize.Width);
                    const auto textureHeight = static_cast<uint16_t>(view.ColorTextureSize.Height);
                    const auto textureLayers = std::max(static_cast<uint16_t>(1), static_cast<uint16_t>(view.ColorTextureSize.Depth));

                    // Create bgfx handles that directly import the runtime-owned XR textures. The declared
                    // dimensions and layers are used to determine the viewport and per-eye array slices.
                    auto colorTextureFormat = XrTextureFormatToBgfxFormat(view.ColorTextureFormat);
                    auto colorTexture = bgfx::createTexture2D(
                        textureWidth,
                        textureHeight,
                        false,
                        textureLayers,
                        colorTextureFormat,
                        BGFX_TEXTURE_RT,
                        nullptr,
                        reinterpret_cast<uintptr_t>(viewConfig.ColorTexturePointer));
                    m_sessionState->GraphicsContext.AddTexture(colorTexture, textureWidth, textureHeight, false, textureLayers, colorTextureFormat);

                    auto depthTextureFormat = XrTextureFormatToBgfxFormat(view.DepthTextureFormat);
                    auto depthTexture = bgfx::createTexture2D(
                        textureWidth,
                        textureHeight,
                        false,
                        textureLayers,
                        depthTextureFormat,
                        BGFX_TEXTURE_RT,
                        nullptr,
                        reinterpret_cast<uintptr_t>(viewConfig.DepthTexturePointer));
                    m_sessionState->GraphicsContext.AddTexture(depthTexture, textureWidth, textureHeight, false, textureLayers, depthTextureFormat);

                    auto requiresAppClear = view.RequiresAppClear;

                    // Wait for the current bgfx frame to submit the external texture creation commands
                    // before publishing framebuffers that reference those handles.
                    arcana::make_task(m_sessionState->GraphicsContext.AfterRenderScheduler(), arcana::cancellation::none(), [] {})
                        .then(arcana::inline_scheduler, arcana::cancellation::none(), [runtimeScheduler{m_runtimeScheduler}, this, thisRef{shared_from_this()}, sessionEnded{m_sessionState->Ended}, colorTexture, depthTexture, colorTextureFormat, requiresAppClear, &viewConfig](arcana::expected<void, std::exception_ptr> result) mutable {
                            auto publishFrameBuffers = [this, thisRef{std::move(thisRef)}, sessionEnded{std::move(sessionEnded)}, colorTexture, depthTexture, colorTextureFormat, requiresAppClear, &viewConfig, result{std::move(result)}]() {
                                try
                                {
                                    if (sessionEnded->load() || !m_sessionState || m_sessionState->CancellationSource.cancelled())
                                    {
                                        return;
                                    }
                                    if (result.has_error())
                                    {
                                        std::rethrow_exception(result.error());
                                    }
                                    const auto eyeCount = std::max(static_cast<uint16_t>(1), static_cast<uint16_t>(viewConfig.ViewTextureSize.Depth));
                                    // Old framebuffers remain in the resource table.
                                    viewConfig.FrameBuffers.resize(eyeCount);

                                    // This continuation runs on the runtime thread, and the task it is chained from ran on
                                    // AfterRenderScheduler, i.e. after FinishRenderingCurrentFrame already ended the frame
                                    // encoder and submitted the frame. The FrameCompletionScope held by ScheduleFrame belongs
                                    // to that earlier task and has been released by now, so there is normally no frame in
                                    // flight here and GetActiveEncoder() returns null.
                                    //
                                    // Unconditionally acquire a scope so the implicit clears below always run against a live,
                                    // lifetime-protected frame:
                                    //   - between frames, acquisition blocks until StartRenderingCurrentFrame has published
                                    //     an encoder;
                                    //   - during a frame, acquisition does not block, but holding the scope keeps
                                    //     FinishRenderingCurrentFrame from ending the encoder underneath us.
                                    // Acquiring only when the encoder is null would leave the second case unsynchronized:
                                    // FinishRenderingCurrentFrame only waits for outstanding scopes, so with none held it can
                                    // call bgfx::end() concurrently with the clear. Without any scope the clear dereferenced a
                                    // null encoder and crashed (#1767).
                                    Graphics::FrameCompletionScope clearScope{m_sessionState->GraphicsContext.AcquireFrameCompletionScope()};

                                    bgfx::Encoder* clearEncoder = m_sessionState->GraphicsContext.GetActiveEncoder();

                                    for (uint16_t eyeIdx = 0; eyeIdx < eyeCount; eyeIdx++)
                                    {
                                        // See NativeEngine::CreateFrameBuffer: gate BGFX_ATTACHMENT_AUTO_GEN_MIPS on format caps and
                                        // always pass BGFX_ATTACHMENT_NONE for depth (depth formats don't support autogen mips).
                                        const bgfx::Caps* caps = bgfx::getCaps();
                                        const uint8_t colorAttachmentFlags = 0 != (caps->formats[colorTextureFormat] & BGFX_CAPS_FORMAT_TEXTURE_MIP_AUTOGEN)
                                                                                 ? BGFX_ATTACHMENT_AUTO_GEN_MIPS
                                                                                 : BGFX_ATTACHMENT_NONE;

                                        std::array<bgfx::Attachment, 2> attachments{};
                                        attachments[0].init(colorTexture, bgfx::Access::Write, eyeIdx, 1, 0, colorAttachmentFlags);
                                        attachments[1].init(depthTexture, bgfx::Access::Write, eyeIdx, 1, 0, BGFX_ATTACHMENT_NONE);

                                        auto frameBufferHandle = bgfx::createFrameBuffer(static_cast<uint8_t>(attachments.size()), attachments.data(), false);

                                        const auto frameBufferPtr = new Graphics::FrameBuffer(
                                            m_sessionState->GraphicsContext,
                                            frameBufferHandle,
                                            static_cast<uint16_t>(viewConfig.ViewTextureSize.Width),
                                            static_cast<uint16_t>(viewConfig.ViewTextureSize.Height),
                                            true,
                                            true,
                                            true);

                                        auto& frameBuffer = *frameBufferPtr;

                                        // WebXR, at least in its current implementation, specifies an implicit default clear to black.
                                        // https://immersive-web.github.io/webxr/#xrwebgllayer-interface
                                        // clearEncoder is only null if the scope above could not produce a frame (shutdown, or
                                        // bgfx::begin failing); skip the clear rather than dereference it.
                                        if (clearEncoder != nullptr)
                                        {
                                            frameBuffer.Clear(*clearEncoder, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH | BGFX_CLEAR_STENCIL, 0.f, 0.f, 0.f, 0.f, 1.0f, 0);
                                        }

                                        viewConfig.FrameBuffers[eyeIdx] = frameBufferPtr;

                                        auto jsWidth{Napi::Value::From(m_env, viewConfig.ViewTextureSize.Width)};
                                        auto jsHeight{Napi::Value::From(m_env, viewConfig.ViewTextureSize.Height)};
                                        auto jsFrameBuffer{Napi::Pointer<Graphics::FrameBuffer>::Create(m_env, frameBufferPtr, Napi::NapiPointerDeleter(frameBufferPtr))};
                                        viewConfig.JsTextures[frameBufferPtr] = Napi::Persistent(m_sessionState->CreateRenderTexture.Call({jsWidth, jsHeight, jsFrameBuffer}).As<Napi::Object>());
                                        // OpenXR doesn't pre-clear textures, and so we need to make sure the render target gets cleared before rendering the scene.
                                        // ARCore and ARKit effectively pre-clear by pre-compositing the camera feed.
                                        if (requiresAppClear)
                                        {
                                            viewConfig.JsTextures[frameBufferPtr].Set("skipInitialClear", false);
                                        }
                                    }
                                    viewConfig.Initialized = true;
                                }
                                catch (...)
                                {
                                    Napi::Error::New(m_env, std::current_exception()).ThrowAsJavaScriptException();
                                }
                            };
                            static_assert(std::is_invocable_v<const decltype(publishFrameBuffers)&>);
                            runtimeScheduler(std::move(publishFrameBuffers));
                        });
                }
                else
                {
                    auto& viewConfig = it->second;
                    m_sessionState->ActiveViewConfigurations[viewIdx] = &viewConfig;
                    m_sessionState->ViewConfigurationStartViewIdx.try_emplace(&viewConfig, viewIdx);
                }
            }
        }

        void NativeXr::Impl::EndUpdate()
        {
            arcana::trace_region endUpdateRegion{"NativeXR::EndUpdate"};
            m_sessionState->ActiveViewConfigurations.clear();
            m_sessionState->ViewConfigurationStartViewIdx.clear();
        }

        void NativeXr::Impl::EndFrame()
        {
            assert(m_sessionState != nullptr);
            assert(m_sessionState->Session != nullptr);
            assert(m_sessionState->Frame != nullptr);

            arcana::trace_region endFrameRegion{"NativeXR::EndFrame"};

            m_sessionState->Frame->Render();
            m_sessionState->Frame.reset();
        }
    } // Plugins
} // Babylon