#pragma once

#include <Babylon/JsRuntime.h>
#include <Babylon/Graphics/Platform.h>
#include <Babylon/Graphics/RendererType.h>

#include <future>
#include <memory>

namespace Babylon::Graphics
{
    enum class DepthStencilFormat
    {
        // Do not create a depth/stencil texture.
        None,

        // Create a 32-bit depth texture with no stencil.
        Depth32,

        // Create a combined 24-bit depth and 8-bit stencil texture.
        Depth24Stencil8,
    };

    // Native object lifetimes
    //
    // The caller owns the native objects it passes to the device: Configuration::Device, Window,
    // BackBufferColor and BackBufferDepthStencil, and the objects passed to UpdateDevice,
    // UpdateWindow and UpdateBackBuffer. The caller keeps each one valid until the device is
    // destroyed, or until the matching Update call replaces it and the next
    // FinishRenderingCurrentFrame or DisableRendering returns. While rendering is disabled, the
    // device stops using a replaced object when the Update call returns.
    //
    // As a safety net, the device also holds its own reference on reference-counted objects (COM
    // and WinRT objects, Metal objects, CAMetalLayer and ANativeWindow), so an object released too
    // early stays alive instead of being used after it's freed. HWND and X11 windows, and OpenGL
    // and Vulkan handles, can't be retained. When the device drops its reference and can tell it
    // was the last one (the Direct3D device and back buffer views, and Metal objects), it reports
    // the misuse with a debug assert and a warning through the diagnostic output, once per kind of
    // object.
    struct Configuration
    {
        // Custom device to use instead of creating one internally. See the native object lifetimes
        // above.
        DeviceT Device{};

        // The platform specific window. See the native object lifetimes above.
        WindowT Window{};

#ifdef GRAPHICS_BACK_BUFFER_SUPPORT
        // Color back buffer to use instead of creating one internally. See the native object
        // lifetimes above.
        // @remarks Only available for D3D11.
        BackBufferColorT BackBufferColor{};

        // Depth stencil back buffer to use instead of creating one internally. See the native
        // object lifetimes above.
        // @remarks Only available for D3D11. BackBufferDepthStencilFormat is ignored when specified.
        // With a window and no BackBufferColor, only writable, non-array, mip-0 views are supported.
        BackBufferDepthStencilT BackBufferDepthStencil{};
#endif

        // The resolution width in device-independent pixels (a.k.a., dp or dip).
        // @remarks The rendering width is computed from this value divided by the hardware scaling level.
        size_t Width{};

        // The resolution height in device-independent pixels (a.k.a., dp or dip).
        // @remarks The rendering height is computed from this value divided by the hardware scaling level.
        size_t Height{};

        // MSAA sample values can be 2, 4, 8 or 16. Other values will disable MSAA.
        uint8_t MSAASamples{};

        // When enabled, back buffer will be premultiplied with alpha value.
        bool AlphaPremultiplied{};

        // Format to use when creating the depth/stencil texture for the back buffer.
        // Specify DepthStencilFormat::None to not create a depth/stencil texture.
        DepthStencilFormat BackBufferDepthStencilFormat{DepthStencilFormat::Depth24Stencil8};
    };

    class DeviceImpl;

    // Deprecated: DeviceUpdate is a no-op compatibility shim. Frame synchronization
    // is now handled by FrameCompletionScope inside StartRenderingCurrentFrame/
    // FinishRenderingCurrentFrame. This class will be removed in a future PR.
    class DeviceUpdate
    {
    public:
        [[deprecated("DeviceUpdate is a no-op; frame synchronization is handled by "
                     "StartRenderingCurrentFrame/FinishRenderingCurrentFrame.")]]
        void Start() {}

        [[deprecated("DeviceUpdate is a no-op; frame synchronization is handled by "
                     "StartRenderingCurrentFrame/FinishRenderingCurrentFrame.")]]
        void Finish() {}

        [[deprecated("DeviceUpdate is a no-op; frame synchronization is handled by "
                     "StartRenderingCurrentFrame/FinishRenderingCurrentFrame.")]]
        void RequestFinish(std::function<void()> onFinishCallback)
        {
            onFinishCallback();
        }
    };

    class Device
    {
    public:
        explicit Device(const Configuration& config);
        ~Device();

        // Move semantics
        Device(Device&&) noexcept;
        Device& operator=(Device&&) noexcept;

        // Note: This API contract is subject to change in coming versions.
        // Features and functionalities will be added and
        // method and structure might change.

        // Switches the rendering surface at the next frame boundary without recreating the device.
        // See the native object lifetimes above Configuration.
        void UpdateWindow(WindowT window);

        // Sets the underlying graphics device used for rendering. The new device takes effect on
        // the next EnableRendering call. See the native object lifetimes above Configuration.
        //
        // Only valid when rendering is disabled -- i.e. before the first EnableRendering /
        // StartRenderingCurrentFrame call, or after a DisableRendering call. Throws
        // std::runtime_error otherwise.
        void UpdateDevice(DeviceT device);

        void UpdateSize(size_t width, size_t height);
        void UpdateMSAA(uint8_t value);
        void UpdateAlphaPremultiplied(bool enabled);

#ifdef GRAPHICS_BACK_BUFFER_SUPPORT
        // Changes take effect at the next frame boundary. See the native object lifetimes above
        // Configuration. The same depth-view restrictions as Configuration::BackBufferDepthStencil
        // apply.
        void UpdateBackBuffer(BackBufferColorT backBufferColor, BackBufferDepthStencilT backBufferDepthStencil = {});
#endif

        void AddToJavaScript(Napi::Env);

        Napi::Value CreateContext(Napi::Env);

        void EnableRendering();
        void DisableRendering();

        // Thread-safe. Remains true after loss until rendering is successfully reinitialized.
        // When false, the initial headless Noop renderer is not considered a lost device.
        // After loss, the host must stop rendering, disable rendering, replace the device,
        // and re-enable rendering. Without replacement, bgfx renders through Noop.
        // Pending readbacks are canceled, not replayed after recovery. New readbacks
        // are rejected while the device is lost.
        bool IsDeviceLost() const;

        [[deprecated("DeviceUpdate is a no-op; remove GetUpdate/Start/Finish calls.")]]
        DeviceUpdate GetUpdate(const char* /*updateName*/) { return {}; }

        void StartRenderingCurrentFrame();
        void FinishRenderingCurrentFrame();

        void SetDiagnosticOutput(std::function<void(const char* output)> outputFunction);

        float GetHardwareScalingLevel();
        void SetHardwareScalingLevel(float level);

        float GetDevicePixelRatio() const;

        PlatformInfo GetPlatformInfo() const;

    private:
        std::unique_ptr<DeviceImpl> m_impl{};
    };
}
