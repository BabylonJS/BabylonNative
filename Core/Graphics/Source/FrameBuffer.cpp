#include <Babylon/Graphics/FrameBuffer.h>
#include "DeviceImpl.h"
#include <arcana/macros.h>
#include <cmath>

namespace
{
    // setViewClear accepts eight attachment indices.
    constexpr uint8_t MaxColorAttachments{8};

    std::optional<uint32_t> PackClearColor(const std::array<float, 4>& color)
    {
        uint32_t packed{};
        for (const float component : color)
        {
            if (!std::isfinite(component) || component < 0 || component > 1)
            {
                return std::nullopt;
            }
            const auto byte = static_cast<uint32_t>(std::round(component * 255.f));
            if (static_cast<float>(byte) / 255.f != component)
            {
                return std::nullopt;
            }
            packed = (packed << 8) | byte;
        }
        return packed;
    }

    // Babylon.js stores integer clear values through an Int32Array or Uint32Array, which maps non-finite values to zero.
    // clear() scales by 255 and truncates toward zero; clearAttachments() rounds with Math.round (halves toward
    // +infinity) and scales only unsigned attachments. The arithmetic is done in double like JavaScript, which is exact
    // for float32 inputs, so rounding matches at the edges (e.g. unsigned 0.699999988079071 clears to 178).
    std::array<float, 4> ToIntegerClearColor(const std::array<float, 4>& color, bool round, double scale)
    {
        std::array<float, 4> integerColor{};
        for (size_t i = 0; i < color.size(); ++i)
        {
            const double value = static_cast<double>(color[i]) * scale;
            if (std::isfinite(value))
            {
                integerColor[i] = static_cast<float>(round ? std::floor(value + 0.5) : std::trunc(value));
            }
        }
        return integerColor;
    }

    // Backends without bgfx clear-skip support would clamp UINT8_MAX into the palette.
    bool SupportsClearAttachmentMasking()
    {
        switch (bgfx::getRendererType())
        {
            case bgfx::RendererType::Direct3D11:
            case bgfx::RendererType::Direct3D12:
            case bgfx::RendererType::OpenGL:
            case bgfx::RendererType::OpenGLES:
            case bgfx::RendererType::Metal:
            case bgfx::RendererType::Vulkan:
                return true;
            default:
                return false;
        }
    }
}

namespace Babylon::Graphics
{
    FrameBuffer::FrameBuffer(DeviceContext& deviceContext, bgfx::FrameBufferHandle handle, uint16_t width, uint16_t height, bool defaultBackBuffer, bool hasDepth, bool hasStencil, int8_t depthStencilAttachmentIndex, bool isMultisampled, uint8_t depthOneVolumeAttachmentMask)
        : m_deviceContext{deviceContext}
        , m_deviceID{deviceContext.GetDeviceId()}
        , m_handle{handle}
        , m_width{width}
        , m_height{height}
        , m_defaultBackBuffer{defaultBackBuffer}
        // XR uses default framebuffer semantics but supplies an explicit render target.
        , m_useDeviceBackBuffer{defaultBackBuffer && !bgfx::isValid(handle)}
        , m_hasDepth{hasDepth}
        , m_hasStencil{hasStencil}
        , m_isMultisampled{isMultisampled}
        , m_depthOneVolumeAttachmentMask{depthOneVolumeAttachmentMask}
        , m_disposed{false}
        , m_depthStencilAttachmentIndex{depthStencilAttachmentIndex}
    {
    }

    FrameBuffer::~FrameBuffer()
    {
        Dispose();
    }

    void FrameBuffer::Dispose()
    {
        if (m_disposed)
        {
            return;
        }

        if (m_deviceID == m_deviceContext.GetDeviceId())
        {
            if (m_depthStencilAttachmentIndex >= 0)
            {
                bgfx::destroy(bgfx::getTexture(m_handle, m_depthStencilAttachmentIndex));
                m_depthStencilAttachmentIndex = -1;
            }

            if (bgfx::isValid(m_handle))
            {
                bgfx::destroy(m_handle);
                m_handle = BGFX_INVALID_HANDLE;
            }
        }

        m_generatedDepthStencil.reset();
        m_disposed = true;
    }

    void FrameBuffer::SetGeneratedDepthStencil(std::shared_ptr<GeneratedDepthStencil> depthStencil)
    {
        m_generatedDepthStencil = std::move(depthStencil);
    }

    DepthStencilTexture FrameBuffer::ReleaseDepthStencil()
    {
        if (m_disposed || !m_generatedDepthStencil)
        {
            return {};
        }

        return m_generatedDepthStencil->Release();
    }

    GeneratedDepthStencil::GeneratedDepthStencil(DeviceContext& deviceContext, bgfx::TextureHandle handle, uint16_t width, uint16_t height, bgfx::TextureFormat::Enum format, uint64_t flags, uint16_t numLayers)
        : m_deviceContext{deviceContext}
        , m_deviceID{deviceContext.GetDeviceId()}
        , m_texture{handle, format, flags, numLayers}
        , m_width{width}
        , m_height{height}
    {
    }

    GeneratedDepthStencil::~GeneratedDepthStencil()
    {
        // Framebuffers hold their own bgfx references, so destroying this one never frees a texture still attached.
        if (!m_released && m_deviceID == m_deviceContext.GetDeviceId() && bgfx::isValid(m_texture.Handle))
        {
            bgfx::destroy(m_texture.Handle);
        }
    }

    bool GeneratedDepthStencil::Matches(uint16_t width, uint16_t height, bgfx::TextureFormat::Enum format, uint64_t flags, uint16_t numLayers) const
    {
        // A released texture is destroyed by its new owner, possibly while framebuffers still reference it.
        return !m_released && m_deviceID == m_deviceContext.GetDeviceId() && m_width == width && m_height == height &&
               m_texture.Format == format && m_texture.Flags == flags && m_texture.NumLayers == numLayers;
    }

    DepthStencilTexture GeneratedDepthStencil::Release()
    {
        if (m_released || m_deviceID != m_deviceContext.GetDeviceId() || !bgfx::isValid(m_texture.Handle))
        {
            return {};
        }

        m_released = true;
        return m_texture;
    }

    bgfx::FrameBufferHandle FrameBuffer::Handle() const
    {
        return m_useDeviceBackBuffer ? m_deviceContext.GetBackBufferHandle() : m_handle;
    }

    uint16_t FrameBuffer::Width() const
    {
        return (m_width == 0 ? static_cast<uint16_t>(m_deviceContext.GetWidth() / m_deviceContext.GetHardwareScalingLevel()) : m_width);
    }

    uint16_t FrameBuffer::Height() const
    {
        return (m_height == 0 ? static_cast<uint16_t>(m_deviceContext.GetHeight() / m_deviceContext.GetHardwareScalingLevel()) : m_height);
    }

    bool FrameBuffer::DefaultBackBuffer() const
    {
        return m_defaultBackBuffer;
    }

    bool FrameBuffer::IsMultisampled() const
    {
        // The window's sample count can change without recreating its wrapper.
        return m_defaultBackBuffer && !bgfx::isValid(m_handle) ? m_deviceContext.IsBackBufferMultisampled() : m_isMultisampled;
    }

    void FrameBuffer::Bind()
    {
        m_viewId.reset();
    }

    void FrameBuffer::Unbind()
    {
        if (m_depthOneVolumeAttachmentMask == 0 || !m_viewId.has_value())
        {
            return;
        }
        const auto view = m_deviceContext.AcquireNewViewId();
        bgfx::resetView(view);
        for (uint8_t attachment = 0; attachment < MaxColorAttachments; ++attachment)
        {
            if ((m_depthOneVolumeAttachmentMask & (1 << attachment)) != 0)
            {
                bgfx::TextureRegion source{};
                source.init(bgfx::getTexture(m_handle, attachment), 0, 0, Width(), Height());
                source.depth = 1;
                auto destination = source;
                destination.z = 1;
                m_deviceContext.GetActiveEncoder()->blit(view, destination, source);
            }
        }
    }

    void FrameBuffer::Clear(bgfx::Encoder& encoder, uint16_t flags, float r, float g, float b, float a, float depth, uint8_t stencil, uint8_t colorAttachmentMask, bool ignoreScissor, ClearOperation operation)
    {
        // An enabled scissor that covers nothing (see GetBgfxScissor) clears nothing. bgfx would
        // raise its zero-size view rect to 1x1, outside the target, so skip the clear instead.
        if (!ignoreScissor && (m_desiredScissor.Width == 0.0f || m_desiredScissor.Height == 0.0f) &&
            !(m_desiredScissor.X == 0.0f && m_desiredScissor.Y == 0.0f && m_desiredScissor.Width == 0.0f && m_desiredScissor.Height == 0.0f))
        {
            return;
        }

        const bool maskColorAttachments{colorAttachmentMask != UINT8_MAX && bgfx::isValid(m_handle) && SupportsClearAttachmentMasking()};
        const bool hasAttachmentInfo{bgfx::isValid(m_handle)};
        const uint8_t clearedAttachments{static_cast<uint8_t>((maskColorAttachments ? colorAttachmentMask : UINT8_MAX) & (hasAttachmentInfo ? m_colorAttachmentMask : UINT8_MAX))};
        const uint8_t signedAttachments{static_cast<uint8_t>(hasAttachmentInfo ? clearedAttachments & m_signedIntegerColorAttachmentMask : 0)};
        const uint8_t unsignedAttachments{static_cast<uint8_t>(hasAttachmentInfo ? clearedAttachments & m_unsignedIntegerColorAttachmentMask : 0)};
        const uint8_t normalizedAttachments{static_cast<uint8_t>(clearedAttachments & ~(signedAttachments | unsignedAttachments))};
        const std::array<float, 4> color{r, g, b, a};
        const auto packedColor = maskColorAttachments || (signedAttachments | unsignedAttachments) != 0 ? std::nullopt : PackClearColor(color);
        const bool usePalette = (flags & BGFX_CLEAR_COLOR) != 0 && !packedColor.has_value();

        // Only attachments being cleared take palette entries; there are 16 per physical frame.
        const bool clearAttachments{operation == ClearOperation::ClearAttachments};
        const auto acquire = [&](uint8_t attachments, const std::array<float, 4>& paletteColor) {
            return usePalette && attachments != 0 ? m_deviceContext.AcquireClearPaletteIndex(paletteColor) : uint8_t{};
        };
        const auto paletteIndex = acquire(normalizedAttachments, color);
        const auto signedPaletteIndex = acquire(signedAttachments, ToIntegerClearColor(color, clearAttachments, clearAttachments ? 1.0 : 255.0));
        const auto unsignedPaletteIndex = acquire(unsignedAttachments, ToIntegerClearColor(color, clearAttachments, 255.0));

        // BGFX requires us to create a new viewID, this will ensure that the view gets cleared.
        m_viewId = m_deviceContext.AcquireNewViewId();
        m_viewIdGeneration = m_deviceContext.ViewIdGeneration();

        bgfx::setViewMode(m_viewId.value(), bgfx::ViewMode::Sequential);
        // Float palette entries preserve HDR clears and per-attachment masks.
        if (usePalette)
        {
            uint8_t indices[MaxColorAttachments];
            for (uint8_t attachment = 0; attachment < MaxColorAttachments; ++attachment)
            {
                const uint8_t bit = static_cast<uint8_t>(1 << attachment);
                indices[attachment] = (clearedAttachments & bit) == 0    ? UINT8_MAX
                                      : (signedAttachments & bit) != 0   ? signedPaletteIndex
                                      : (unsignedAttachments & bit) != 0 ? unsignedPaletteIndex
                                                                         : paletteIndex;
            }
            bgfx::setViewClear(m_viewId.value(), flags, depth, stencil,
                indices[0], indices[1], indices[2], indices[3], indices[4], indices[5], indices[6], indices[7]);
        }
        else
        {
            bgfx::setViewClear(m_viewId.value(), flags, packedColor.value_or(0), depth, stencil);
        }
        bgfx::setViewFrameBuffer(m_viewId.value(), Handle());

        // If a scissor is not set, WebGL clears the entire screen, so set the view rect to cover the entire screen
        // before clearing to match WebGL's behavior; otherwise BGFX will only clear the view rect.
        //
        // If a scissor is set, we need to set the BGFX view rect to match it before clearing.
        // We set the view rect instead of the view scissor because BGFX clears after the view rect is set and before
        // the view scissor is set.
        //
        // Note that the view rect and view scissor are reset to the desired dimensions before the encoder is submitted.
        if (ignoreScissor || (m_desiredScissor.X == 0.0f && m_desiredScissor.Y == 0.0f && m_desiredScissor.Width == 0.0f && m_desiredScissor.Height == 0.0f))
        {
            bgfx::setViewRect(m_viewId.value(), 0, 0, Width(), Height());
            m_bgfxViewPort = {0, 0, 1, 1};
        }
        else
        {
            const Rect scissor{ToTargetRect(m_desiredScissor, static_cast<float>(Height()))};
            bgfx::setViewRect(
                m_viewId.value(),
                static_cast<uint16_t>(scissor.X),
                static_cast<uint16_t>(scissor.Y),
                static_cast<uint16_t>(scissor.Width),
                static_cast<uint16_t>(scissor.Height));

            // Kept in the desired (unmirrored) space it is compared against.
            m_bgfxViewPort = {
                m_desiredScissor.X / Width(),
                m_desiredScissor.Y / Height(),
                m_desiredScissor.Width / Width(),
                m_desiredScissor.Height / Height(),
            };
        }

        // Reset the scissor rect now that we have a new view.
        bgfx::setViewScissor(m_viewId.value());
        m_bgfxScissor = {};

        // Keep texture bindings and uniform writes (including OpenGL sampler indices) across the empty draw.
        constexpr uint8_t discardFlags{BGFX_DISCARD_ALL & ~(BGFX_DISCARD_BINDINGS | BGFX_DISCARD_STATE)};
        encoder.discard(discardFlags);
        encoder.submit(m_viewId.value(), BGFX_INVALID_HANDLE, 0, discardFlags);
    }

    void FrameBuffer::SetViewPort(float x, float y, float width, float height)
    {
        m_desiredViewPort = {x, y, width, height};
        SetBgfxViewPortAndScissor(m_desiredViewPort, m_desiredScissor);
    }

    void FrameBuffer::SetScissor(float x, float y, float width, float height)
    {
        m_desiredScissor = GetBgfxScissor(x, y, width, height);
        SetBgfxViewPortAndScissor(m_desiredViewPort, m_desiredScissor);
    }

    void FrameBuffer::InheritScissor(float x, float y, float width, float height)
    {
        m_desiredScissor = GetBgfxScissor(x, y, width, height);
    }

    void FrameBuffer::Submit(bgfx::Encoder& encoder, bgfx::ProgramHandle programHandle, uint8_t flags)
    {
        SetBgfxViewPortAndScissor(m_desiredViewPort, m_desiredScissor);
        encoder.submit(m_viewId.value(), programHandle, 0, flags);
    }

    void FrameBuffer::Compute(bgfx::Encoder& encoder, bgfx::ProgramHandle programHandle, uint32_t numX, uint32_t numY, uint32_t numZ)
    {
        // Each dispatch gets its own view, so views run it after earlier work on this frame buffer, and
        // bgfx unbinds its storage buffers before the next one binds them the other way round (D3D11
        // drops a read binding of a buffer that is still bound for writing). Taking a view also moves
        // the next draw on this frame buffer to a later view (see SetBgfxViewPortAndScissor).
        const bgfx::ViewId viewId = m_deviceContext.AcquireNewViewId();
        bgfx::resetView(viewId);
        encoder.dispatch(viewId, programHandle, numX, numY, numZ);
    }

    void FrameBuffer::Blit(bgfx::Encoder& encoder, bgfx::TextureHandle dst, uint16_t dstX, uint16_t dstY, bgfx::TextureHandle src, uint16_t srcX, uint16_t srcY, uint16_t width, uint16_t height)
    {
        // In order for Blit to work properly we need to force the creation of a new ViewID.
        SetBgfxViewPortAndScissor(m_desiredViewPort, m_desiredScissor);

        // bgfx blit now takes TextureRegion pairs. UINT16_MAX was the old "whole texture"
        // sentinel; zero width/height now means "rest of mip from x/y".
        const uint16_t regionWidth{width == UINT16_MAX ? static_cast<uint16_t>(0) : width};
        const uint16_t regionHeight{height == UINT16_MAX ? static_cast<uint16_t>(0) : height};

        bgfx::TextureRegion dstRegion{};
        dstRegion.init(dst, dstX, dstY, regionWidth, regionHeight);
        bgfx::TextureRegion srcRegion{};
        srcRegion.init(src, srcX, srcY, regionWidth, regionHeight);
        encoder.blit(m_viewId.value(), dstRegion, srcRegion);
    }

    void FrameBuffer::SetStencil(bgfx::Encoder& encoder, uint32_t stencilState)
    {
        encoder.setStencil(m_hasStencil ? stencilState : 0);
    }

    // Returns the given scissor rect converted to the rect used by BGFX.
    Rect FrameBuffer::GetBgfxScissor(float x, float y, float width, float height) const
    {
        // If the given args are all zero then the scissor is being disabled.
        if (x == 0.0f && y == 0.0f && width == 0.0f && height == 0.0f)
        {
            return Rect{};
        }

        x = std::round(x);
        y = std::round(y);
        width = std::round(width);
        height = std::round(height);

        if (x < 0.0f)
        {
            width += x;
            x = 0.0f;
        }

        if (y < 0.0f)
        {
            height += y;
            y = 0.0f;
        }

        if (Width() < x + width)
        {
            width = Width() - x;
        }

        if (Height() < y + height)
        {
            height = Height() - y;
        }

        // Covers nothing. Use an empty rect at the far corner: an all-zero rect would disable
        // the scissor, and a negative size would wrap to the full target when cast to uint16_t.
        if (width <= 0.0f || height <= 0.0f)
        {
            return Rect{static_cast<float>(Width()), static_cast<float>(Height()), 0.0f, 0.0f};
        }

        y = (Height() - y) - height;

        return Rect{x, y, width, height};
    }

    void FrameBuffer::SetBgfxViewPortAndScissor(const Rect& viewPort, const Rect& scissor)
    {
        // A texture initialization clear may have inserted a view since our last draw.
        if (m_viewId.has_value() && m_viewId.value() + 1u == m_deviceContext.PeekNextViewId() &&
            m_viewIdGeneration == m_deviceContext.ViewIdGeneration() &&
            viewPort.Equals(m_bgfxViewPort) && scissor.Equals(m_bgfxScissor))
        {
            return;
        }

        m_viewId = m_deviceContext.AcquireNewViewId();
        m_viewIdGeneration = m_deviceContext.ViewIdGeneration();

        bgfx::setViewMode(m_viewId.value(), bgfx::ViewMode::Sequential);
        bgfx::setViewClear(m_viewId.value(), BGFX_CLEAR_NONE, 0, 1.0f, 0);
        bgfx::setViewFrameBuffer(m_viewId.value(), Handle());

        m_bgfxViewPort = viewPort;
        const Rect targetViewPort{ToTargetRect(viewPort, 1.0f)};
        bgfx::setViewRect(m_viewId.value(),
            static_cast<uint16_t>(targetViewPort.X * Width()),
            static_cast<uint16_t>(targetViewPort.Y * Height()),
            static_cast<uint16_t>(targetViewPort.Width * Width()),
            static_cast<uint16_t>(targetViewPort.Height * Height()));

        m_bgfxScissor = scissor;
        const Rect targetScissor{ToTargetRect(scissor, static_cast<float>(Height()))};
        bgfx::setViewScissor(
            m_viewId.value(),
            static_cast<uint16_t>(targetScissor.X),
            static_cast<uint16_t>(targetScissor.Y),
            static_cast<uint16_t>(targetScissor.Width),
            static_cast<uint16_t>(targetScissor.Height));
    }

    Rect FrameBuffer::ToTargetRect(const Rect& rect, float height) const
    {
        // Rects are kept top-left; GL-row-order targets store GL's bottom row first.
        if (!m_glRowOrder || (rect.Width == 0.0f && rect.Height == 0.0f))
        {
            return rect;
        }
        return Rect{rect.X, height - rect.Y - rect.Height, rect.Width, rect.Height};
    }

    bool Rect::Equals(const Rect& other) const
    {
        return std::abs(X - other.X) < std::numeric_limits<float>::epsilon() &&
               std::abs(Y - other.Y) < std::numeric_limits<float>::epsilon() &&
               std::abs(Width - other.Width) < std::numeric_limits<float>::epsilon() &&
               std::abs(Height - other.Height) < std::numeric_limits<float>::epsilon();
    }
}
