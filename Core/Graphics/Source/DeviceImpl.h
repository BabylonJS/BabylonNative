#pragma once

#include <Babylon/Graphics/BgfxCallback.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Graphics/DeviceContext.h>

#include <arcana/containers/ticketed_collection.h>
#include <arcana/threading/dispatcher.h>
#include <arcana/threading/task.h>
#include <arcana/threading/affinity.h>

#include <napi/env.h>

#include <bgfx/bgfx.h>

#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <vector>

#ifdef GRAPHICS_BACK_BUFFER_SUPPORT
#include <winrt/base.h>
#endif

namespace Babylon::Graphics
{
    class DeviceImpl
    {
    public:
        // Native objects the caller keeps alive while the device uses them (see Device.h).
        enum class CallerObject
        {
            Window,
            Device,
            BackBufferColor,
            BackBufferDepthStencil,
        };

        DeviceImpl(const Configuration& config);
        virtual ~DeviceImpl();

        // Copy semantics
        DeviceImpl(const DeviceImpl&) = delete;
        DeviceImpl& operator=(const DeviceImpl&) = delete;

        // Move semantics
        DeviceImpl(DeviceImpl&&) noexcept = delete;
        DeviceImpl& operator=(DeviceImpl&&) noexcept = delete;

        /* ********** BEGIN DEVICE CONTRACT ********** */
        void UpdateWindow(WindowT window);
        void UpdateDevice(DeviceT device);
        void UpdateSize(size_t width, size_t height);
        void UpdateMSAA(uint8_t value);
        uint8_t GetMSAASamples() const;
        void UpdateAlphaPremultiplied(bool enabled);

#ifdef GRAPHICS_BACK_BUFFER_SUPPORT
        void UpdateBackBuffer(BackBufferColorT backBufferColor, BackBufferDepthStencilT backBufferDepthStencil);
#endif

        void AddToJavaScript(Napi::Env);
        static DeviceImpl& GetFromJavaScript(Napi::Env);

        Napi::Value CreateContext(Napi::Env);

        void SetRenderResetCallback(std::function<void()> callback);

        void EnableRendering();
        void DisableRendering();
        bool IsDeviceLost() const;

        void SetDiagnosticOutput(std::function<void(const char* output)> diagnosticOutput);

        void StartRenderingCurrentFrame();
        void FinishRenderingCurrentFrame();

        float GetHardwareScalingLevel() const;
        void SetHardwareScalingLevel(float level);

        float GetDevicePixelRatio() const;

        PlatformInfo GetPlatformInfo() const;

        uintptr_t GetId() const;
        bgfx::FrameBufferHandle GetBackBufferHandle() const;
        bool IsBackBufferMultisampled() const;

        /* ********** END DEVICE CONTRACT ********** */

        /* ********** BEGIN DEVICE CONTEXT CONTRACT ********** */

        size_t GetWidth() const { return m_state.Resolution.Width; }
        size_t GetHeight() const { return m_state.Resolution.Height; }
        uint32_t GetLastSubmittedFrameNumber() const { return m_lastSubmittedFrameNumber.load(); }

        continuation_scheduler<>& BeforeRenderScheduler();
        continuation_scheduler<>& AfterRenderScheduler();
        continuation_scheduler<>& FrameStartScheduler();

        void RequestScreenShot(BgfxCallback::ScreenShotCallback callback);

        void RequestCaptureNextFrame();

        arcana::task<void, std::exception_ptr> ReadTextureAsync(bgfx::TextureHandle handle, gsl::span<uint8_t> data, uint8_t mipLevel);

        using CaptureCallbackTicketT = arcana::ticketed_collection<std::function<void(const BgfxCallback::CaptureData&)>>::ticket;
        CaptureCallbackTicketT AddCaptureCallback(std::function<void(const BgfxCallback::CaptureData&)> callback);

        bgfx::ViewId AcquireNewViewId();
        bgfx::ViewId PeekNextViewId() const;
        uint32_t ViewIdGeneration() const;
        bgfx::VertexLayoutHandle CreateVertexLayout(const bgfx::VertexLayout& layout);
        uint8_t AcquireClearPaletteIndex(const std::array<float, 4>& color);

        // Throws "Too many views" when the current logical frame has acquired close to
        // the maximum number of bgfx views. Called from the JS thread at draw/clear
        // operation boundaries, before views run out mid-operation.
        void CheckViewBudget();

        // Unconditionally request a mid-frame bgfx flush when a FrameCompletionScope
        // is active. Used by Canvas GPU
        // readback so bgfx::readTexture can complete without waiting for the end of
        // the logical frame. Returns false when the render thread cannot service it.
        bool ForceMidFrameFlush();

        // Frame completion scope support
        void IncrementPendingFrameScopes();
        void DecrementPendingFrameScopes();

        // Active encoder for the current frame.
        void SetActiveEncoder(bgfx::Encoder* encoder);
        bgfx::Encoder* GetActiveEncoder() const;

        /* ********** END DEVICE CONTEXT CONTRACT ********** */

        // TODO: HACK
        DeviceContext& GetContext()
        {
            return m_context;
        }

    private:
        friend class FrameCompletionScope;
        friend struct DeviceImplTestAccess;
        friend void AcquireWindowReference(WindowT window);
        friend void ReleaseWindowReference(WindowT window);

        static const bgfx::RendererType::Enum s_bgfxRenderType;
        void ConfigureBgfxSwapChain(bgfx::SwapChain& swapChain, WindowT window);
        static void ConfigureBgfxRenderType(bgfx::Init& init);

        // Push the render resolution onto the native rendering surface so it
        // matches what bgfx renders into. Implemented per graphics API. The
        // window may be default-constructed (null) before UpdateWindow has run
        // (e.g. during construction), in which case there's nothing to size.
        void ResizeRenderSurface(WindowT window, uint32_t width, uint32_t height);

        // Take and drop the device's reference on a reference-counted window (CAMetalLayer on
        // Apple platforms, ANativeWindow on Android). No-ops for null and for other window types.
        // ReleaseWindow returns true when it dropped the last reference, which means the caller
        // released the window while the device still used it. It returns false when the platform
        // can't tell. Implemented per platform.
        static void RetainWindow(WindowT window);
        static bool ReleaseWindow(WindowT window);

        // Same as RetainWindow and ReleaseWindow, for the device passed in Configuration::Device and
        // UpdateDevice (COM objects on D3D11 and D3D12, MTL::Device on Metal). No-ops for OpenGL and
        // Vulkan. Implemented per renderer.
        static void RetainDevice(DeviceT device);
        static bool ReleaseDevice(DeviceT device);

        // Drop the device's reference and report the object if it was the last one.
        void ReleaseCallerWindow(WindowT window);
        void ReleaseCallerDevice(DeviceT device);

        // Reports an object the caller released while the device still used it: a debug assert,
        // and a warning through the diagnostic output once per object kind in release builds.
        // The device's own reference kept the object alive until then.
        void ReportReleasedByCaller(CallerObject object);

        // Receives reports instead of the assert and warning when set. Tests use it to check them.
        static std::function<void(CallerObject)> s_releasedByCallerHook;

        // Releases the windows that UpdateWindow replaced. bgfx runs on this thread, so once
        // bgfx::frame or bgfx::shutdown returns it has executed every queued command that used
        // them, and it holds its own reference on any window it still renders to. Call only on
        // the render thread after bgfx::frame or bgfx::shutdown.
        void ReleaseRetiredWindows();

        void UpdateBgfxState();
        void UpdateBgfxResolution();
        void UpdateBackBufferState();
        void DestroyBackBuffer();
#if defined(__linux__) && (defined(OPENGL) || defined(BABYLON_NATIVE_GRAPHICS_API_OPENGL))
        void UpdateScaledBackBuffer(bgfx::SwapChain& swapChain);
        void DestroyScaledBackBuffer();
        void PrepareScaledBackBufferReadback(bgfx::Encoder& encoder);
        bool RequestScaledBackBufferReadback();
        void CompleteScaledBackBufferReadbacks(uint32_t frameNumber);
        void PresentScaledBackBuffer(bgfx::Encoder& encoder);
#endif
        bool RequestScreenShots();
        void Frame();
        void ResetClearPalette();
        void CompleteReadTextureRequests(uint32_t frameNumber);
        void PerformMidFrameViewFlush();
        void CaptureCallback(const BgfxCallback::CaptureData&);

        arcana::affinity m_renderThreadAffinity{};
        bool m_rendering{};
        bool m_firstFrameStarted{};

        // Keep platform-owned display resources alive until after bgfx shutdown.
        std::unique_ptr<void, void (*)(void*)> m_nativeDisplay{nullptr, nullptr};

        // The single bgfx encoder for the current frame. Acquired in
        // StartRenderingCurrentFrame, ended in FinishRenderingCurrentFrame.
        // Read by all consumers via DeviceContext::GetActiveEncoder() → DeviceImpl::GetActiveEncoder().
        bgfx::Encoder* m_frameEncoder{nullptr};

        // Widened to uint32_t so that a run of failed acquisitions cannot wrap the counter
        // back into the valid view range. AcquireNewViewId saturates it at limits.maxViews,
        // so it is always safe to narrow back to a bgfx::ViewId.
        std::atomic<uint32_t> m_nextViewId{0};

        // Incremented whenever m_nextViewId resets, including ordinary frame completion.
        // Cached view ids must be reacquired when this changes to preserve submission order
        // and avoid reusing a view assigned to different work in the next frame.
        std::atomic<uint32_t> m_viewIdGeneration{0};
        struct LayoutKey
        {
            uint16_t Stride{};
            std::array<uint16_t, bgfx::Attrib::Count> Offsets{};
            std::array<uint16_t, bgfx::Attrib::Count> Attributes{};

            bool operator<(const LayoutKey& other) const
            {
                return std::tie(Stride, Offsets, Attributes) < std::tie(other.Stride, other.Offsets, other.Attributes);
            }
        };

        void ReleaseFrameVertexLayouts();
        std::mutex m_frameVertexLayoutsMutex{};
        std::map<LayoutKey, bgfx::VertexLayoutHandle> m_frameVertexLayouts{};

        std::mutex m_clearPaletteMutex{};
        std::array<std::array<float, 4>, 16> m_clearPalette{};
        uint8_t m_clearPaletteSize{};

        std::atomic<bool> m_captureNextFrame{false};

        std::optional<arcana::cancellation_source> m_cancellationSource{};

        bgfx::FrameBufferHandle m_windowFrameBuffer{bgfx::kInvalidHandle};
        void* m_windowHandle{};
        void* m_displayHandle{};
#if defined(__linux__) && (defined(OPENGL) || defined(BABYLON_NATIVE_GRAPHICS_API_OPENGL))
        struct
        {
            bgfx::FrameBufferHandle FrameBuffer{bgfx::kInvalidHandle};
            bgfx::ProgramHandle Program{bgfx::kInvalidHandle};
            bgfx::UniformHandle Sampler{bgfx::kInvalidHandle};
            bgfx::VertexBufferHandle VertexBuffer{bgfx::kInvalidHandle};
            uint16_t RenderWidth{};
            uint16_t RenderHeight{};
            uint16_t WindowWidth{};
            uint16_t WindowHeight{};
            uint32_t Flags{};
            bgfx::TextureFormat::Enum ColorFormat{bgfx::TextureFormat::Count};
            bgfx::TextureFormat::Enum DepthStencilFormat{bgfx::TextureFormat::Count};
        } m_scaledBackBuffer;

        struct ScaledBackBufferReadback
        {
            bgfx::TextureHandle Texture{bgfx::kInvalidHandle};
            std::vector<uint8_t> Data{};
            uint32_t FrameNumber{UINT32_MAX};
            uint16_t Width{};
            uint16_t Height{};
            bgfx::TextureFormat::Enum Format{bgfx::TextureFormat::Count};
        };
        std::deque<ScaledBackBufferReadback> m_scaledBackBufferReadbacks{};
#endif
#ifdef GRAPHICS_BACK_BUFFER_SUPPORT
        void CreateExternalBackBuffer(const bgfx::SwapChain& descriptor);
        void DestroyExternalBackBuffer();
        void ReadExternalBackBuffer();

        // Drops one of the device's references on a back buffer view the caller supplied, and
        // reports the view if that was the last reference.
        template<typename ViewT>
        void ReleaseCallerView(winrt::com_ptr<ViewT>& view, CallerObject object)
        {
            if (view && view.detach()->Release() == 0)
            {
                ReportReleasedByCaller(object);
            }
        }

        struct
        {
            winrt::com_ptr<ID3D11RenderTargetView> Color;
            // The caller's depth view, or one the device created when only a color view is supplied.
            winrt::com_ptr<ID3D11DepthStencilView> Depth;
            bool DepthFromCaller{};
            winrt::com_ptr<ID3D11Texture2D> ColorTexture;
            winrt::com_ptr<ID3D11Texture2D> DepthTexture;
            bgfx::FrameBufferHandle FrameBuffer{bgfx::kInvalidHandle};
            bgfx::TextureHandle ColorHandle{bgfx::kInvalidHandle};
            bgfx::TextureHandle DepthHandle{bgfx::kInvalidHandle};
            uint32_t SampleCount{1};
        } m_externalBackBuffer;
#endif

        struct
        {
            // Mutable since const getters need to lock.
            mutable std::recursive_mutex Mutex{};

            // The native window/surface we render into. Cached as WindowT (the
            // handle in Bgfx.InitState.swapChain is type-erased to void* and
            // can't be cast back to WindowT portably) so ResizeRenderSurface can
            // push the render resolution onto the surface. Null until
            // UpdateWindow. The device holds a reference on it (see RetainWindow).
            WindowT Window{};

            // Windows replaced while bgfx is initialized. bgfx may still have a queued
            // createFrameBuffer that uses one of them, so their references are released by
            // ReleaseRetiredWindows after the next bgfx::frame or bgfx::shutdown.
            std::vector<WindowT> RetiredWindows{};

            // The device from Configuration::Device or UpdateDevice, also stored in
            // Bgfx.InitState.platformData.context. The device holds a reference on it (see
            // RetainDevice).
            DeviceT Device{};

#ifdef GRAPHICS_BACK_BUFFER_SUPPORT
            winrt::com_ptr<ID3D11RenderTargetView> BackBufferColor;
            winrt::com_ptr<ID3D11DepthStencilView> BackBufferDepthStencil;
#endif

            struct
            {
                bgfx::Init InitState{};
                bool Initialized{};
                bool Dirty{};
            } Bgfx{};

            struct
            {
                size_t Width{};  // in device-independent pixels
                size_t Height{}; // in device-independent pixels
                float HardwareScalingLevel{1.0f};
                float DevicePixelRatio{1.0f};
            } Resolution{};

            // Physical X11 sizes requested by ResizeRenderSurface whose ConfigureNotify has not
            // yet been consumed by the Vulkan backend.
            std::vector<std::pair<uint32_t, uint32_t>> PendingRenderSurfaceResizes{};
        } m_state;

        BgfxCallback m_bgfxCallback;

        continuation_dispatcher<> m_beforeRenderDispatcher{};
        continuation_dispatcher<> m_afterRenderDispatcher{};

        // Ticked by StartRenderingCurrentFrame(). NativeEngine and NativeXr schedule
        // requestAnimationFrame tasks here so they fire once per frame at the right time.
        continuation_dispatcher<> m_frameStartDispatcher{};

        // --- Frame synchronization between main thread and JS thread ---
        //
        // bgfx itself can handle concurrent bgfx::begin() and bgfx::frame() safely
        // (begin blocks on a mutex until frame releases it). However, BabylonNative needs
        // to ensure LOGICAL frame correctness: all encoder commands intended for frame N
        // must be submitted (bgfx::end) before bgfx::frame() for frame N runs, otherwise
        // draw calls are lost or appear in the wrong frame (causing flickering/artifacts).
        //
        // Solution: a blocking gate with a reference counter.
        //
        // m_frameBlocked (bool):
        //   - true  = JS cannot acquire new FrameCompletionScopes (blocks in IncrementPendingFrameScopes)
        //   - false = JS is free to acquire scopes and use encoders
        //   - Set to false in StartRenderingCurrentFrame (opens the gate)
        //   - Set to true in FinishRenderingCurrentFrame after all scopes are released (closes the gate)
        //   - Starts as true (no frame in progress at init)
        //
        // m_pendingFrameScopes (int):
        //   - Count of active FrameCompletionScope instances
        //   - FinishRenderingCurrentFrame waits for this to reach 0
        //   - Incremented by IncrementPendingFrameScopes (called by FrameCompletionScope constructor)
        //   - Decremented by DecrementPendingFrameScopes (called by FrameCompletionScope destructor)
        //
        // m_waitingFrameScopes (int):
        //   - Requests registered before waiting for the gate to open
        //   - FinishRenderingCurrentFrame waits until queued requesters are admitted,
        //     so a woken requester cannot be overtaken by frame closure
        //
        // m_frameSyncMutex + m_frameSyncCV:
        //   - Protects m_frameBlocked and the waiting/active scope counters
        //   - CV is waited on by: main thread (for scopes==0) and JS thread (for !blocked)
        //   - CV is notified by: JS thread (scope released) and main thread (unblocked)
        std::mutex m_frameSyncMutex{};
        std::condition_variable m_frameSyncCV{};
        int m_pendingFrameScopes{0};
        int m_waitingFrameScopes{0};
        bool m_frameBlocked{true};

        // Mid-frame flush handshake (guarded by m_frameSyncMutex):
        //   - JS thread sets m_flushRequested and waits on m_flushCompleteCV.
        //   - Render thread (parked in FinishRenderingCurrentFrame) services the
        //     request via PerformMidFrameViewFlush, clears the flag, and notifies.
        bool m_flushRequested{false};
        std::condition_variable m_flushCompleteCV{};

        std::mutex m_captureCallbacksMutex{};
        arcana::ticketed_collection<std::function<void(const BgfxCallback::CaptureData&)>> m_captureCallbacks{};

        std::mutex m_queuedScreenShotCallbacksMutex{};
        std::queue<BgfxCallback::ScreenShotCallback> m_queuedScreenShotCallbacks{};

        std::queue<std::pair<uint32_t, arcana::task_completion_source<void, std::exception_ptr>>> m_readTextureRequests{};
        std::atomic<uint32_t> m_lastSubmittedFrameNumber{};

        DeviceContext m_context;
        uintptr_t m_bgfxId = 0;
        std::function<void()> m_renderResetCallback;
    };
}
