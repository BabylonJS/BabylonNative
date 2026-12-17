#include <Babylon/Graphics/RendererType.h>
#include "DeviceImpl.h"

#if defined(__linux__) && !defined(__ANDROID__)
#include "Shaders/essl/fs_scaled_back_buffer.h"
#include "Shaders/essl/vs_scaled_back_buffer.h"

#include <X11/Xlib.h>
#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <stdexcept>
#endif

namespace Babylon::Graphics
{
    const bgfx::RendererType::Enum DeviceImpl::s_bgfxRenderType = bgfx::RendererType::OpenGLES;

    PlatformInfo DeviceImpl::GetPlatformInfo() const
    {
        return {static_cast<DeviceT>(bgfx::getInternalData()->context)};
    }

    void DeviceImpl::RetainDevice(DeviceT)
    {
    }

    bool DeviceImpl::ReleaseDevice(DeviceT)
    {
        return false;
    }

    void DeviceImpl::ResizeRenderSurface(WindowT /*window*/, uint32_t /*width*/, uint32_t /*height*/)
    {
#if defined(__linux__) && !defined(__ANDROID__)
        // Hardware scaling is implemented with an offscreen render target so the host window
        // keeps its logical size.
#else
        // The surface size is managed elsewhere on this platform.
#endif
    }

#if defined(__linux__) && !defined(__ANDROID__)
    namespace
    {
        uint64_t GetRenderTargetFlags(uint32_t swapChainFlags)
        {
            switch (swapChainFlags & BGFX_SWAP_CHAIN_MSAA_MASK)
            {
                case 0:
                    return BGFX_TEXTURE_RT;
                case BGFX_SWAP_CHAIN_MSAA_X2:
                    return BGFX_TEXTURE_RT_MSAA_X2;
                case BGFX_SWAP_CHAIN_MSAA_X4:
                    return BGFX_TEXTURE_RT_MSAA_X4;
                case BGFX_SWAP_CHAIN_MSAA_X8:
                    return BGFX_TEXTURE_RT_MSAA_X8;
                case BGFX_SWAP_CHAIN_MSAA_X16:
                    return BGFX_TEXTURE_RT_MSAA_X16;
                default:
                    throw std::runtime_error{"Unsupported OpenGL swap-chain sample count."};
            }
        }
    }

    void DeviceImpl::UpdateScaledBackBuffer(bgfx::SwapChain& swapChain)
    {
        if (m_state.Resolution.HardwareScalingLevel >= 1.0f || m_state.Window == WindowT{})
        {
            DestroyScaledBackBuffer();
            return;
        }

        std::unique_ptr<Display, decltype(&XCloseDisplay)> display{XOpenDisplay(nullptr), XCloseDisplay};
        if (!display)
        {
            throw std::runtime_error{"Failed to open X11 display for scaled OpenGL rendering."};
        }

        XWindowAttributes attributes{};
        if (XGetWindowAttributes(display.get(), m_state.Window, &attributes) == 0 ||
            attributes.width <= 0 || attributes.height <= 0)
        {
            throw std::runtime_error{"Failed to query the X11 window size for scaled OpenGL rendering."};
        }

        const uint32_t renderWidth = swapChain.width;
        const uint32_t renderHeight = swapChain.height;
        const uint32_t windowWidth = static_cast<uint32_t>(attributes.width);
        const uint32_t windowHeight = static_cast<uint32_t>(attributes.height);
        swapChain.width = windowWidth;
        swapChain.height = windowHeight;

        if (renderWidth > std::numeric_limits<uint16_t>::max() ||
            renderHeight > std::numeric_limits<uint16_t>::max() ||
            windowWidth > std::numeric_limits<uint16_t>::max() ||
            windowHeight > std::numeric_limits<uint16_t>::max())
        {
            throw std::runtime_error{"Scaled OpenGL render dimensions exceed bgfx limits."};
        }

        const uint32_t flags = swapChain.flags & BGFX_SWAP_CHAIN_MSAA_MASK;
        const auto colorFormat = swapChain.formatColor == bgfx::TextureFormat::Count
                                     ? bgfx::TextureFormat::BGRA8
                                     : swapChain.formatColor;
        if (m_scaledBackBuffer.RenderWidth == renderWidth &&
            m_scaledBackBuffer.RenderHeight == renderHeight &&
            m_scaledBackBuffer.WindowWidth == windowWidth &&
            m_scaledBackBuffer.WindowHeight == windowHeight &&
            m_scaledBackBuffer.Flags == flags &&
            m_scaledBackBuffer.ColorFormat == colorFormat &&
            m_scaledBackBuffer.DepthStencilFormat == swapChain.formatDepthStencil)
        {
            return;
        }

        DestroyScaledBackBuffer();

        const uint64_t textureFlags = GetRenderTargetFlags(swapChain.flags);
        const auto color = bgfx::createTexture2D(
            static_cast<uint16_t>(renderWidth), static_cast<uint16_t>(renderHeight), false, 1,
            colorFormat, textureFlags | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP);
        if (!bgfx::isValid(color))
        {
            throw std::runtime_error{"Failed to create the scaled OpenGL color buffer."};
        }

        bgfx::TextureHandle depth{bgfx::kInvalidHandle};
        if (swapChain.formatDepthStencil != bgfx::TextureFormat::Count)
        {
            depth = bgfx::createTexture2D(
                static_cast<uint16_t>(renderWidth), static_cast<uint16_t>(renderHeight), false, 1,
                swapChain.formatDepthStencil, textureFlags);
            if (!bgfx::isValid(depth))
            {
                bgfx::destroy(color);
                throw std::runtime_error{"Failed to create the scaled OpenGL depth buffer."};
            }
        }

        std::array<bgfx::Attachment, 2> attachments{};
        attachments[0].init(color);
        uint8_t attachmentCount{1};
        if (bgfx::isValid(depth))
        {
            attachments[attachmentCount++].init(depth, bgfx::Access::Write, 0, 1, 0, BGFX_ATTACHMENT_NONE);
        }
        const auto frameBuffer = bgfx::createFrameBuffer(attachmentCount, attachments.data(), true);
        if (!bgfx::isValid(frameBuffer))
        {
            bgfx::destroy(color);
            if (bgfx::isValid(depth))
            {
                bgfx::destroy(depth);
            }
            throw std::runtime_error{"Failed to create the scaled OpenGL frame buffer."};
        }

        const auto vertexShader = bgfx::createShader(bgfx::makeRef(vs_scaled_back_buffer_essl, sizeof(vs_scaled_back_buffer_essl)));
        const auto fragmentShader = bgfx::createShader(bgfx::makeRef(fs_scaled_back_buffer_essl, sizeof(fs_scaled_back_buffer_essl)));
        if (!bgfx::isValid(vertexShader) || !bgfx::isValid(fragmentShader))
        {
            if (bgfx::isValid(vertexShader))
            {
                bgfx::destroy(vertexShader);
            }
            if (bgfx::isValid(fragmentShader))
            {
                bgfx::destroy(fragmentShader);
            }
            bgfx::destroy(frameBuffer);
            throw std::runtime_error{"Failed to create the scaled OpenGL presentation shaders."};
        }
        const auto program = bgfx::createProgram(vertexShader, fragmentShader, true);
        if (!bgfx::isValid(program))
        {
            bgfx::destroy(frameBuffer);
            throw std::runtime_error{"Failed to create the scaled OpenGL presentation program."};
        }

        const auto sampler = bgfx::createUniform("s_scaledBackBuffer", bgfx::UniformType::Sampler);
        bgfx::VertexLayout layout{};
        layout.begin()
            .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
            .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
            .end();
        constexpr std::array<std::array<float, 5>, 3> vertices{{
            {-1.0f, -1.0f, 0.0f, 0.0f, 0.0f},
            {3.0f, -1.0f, 0.0f, 2.0f, 0.0f},
            {-1.0f, 3.0f, 0.0f, 0.0f, 2.0f},
        }};
        const auto vertexBuffer = bgfx::createVertexBuffer(bgfx::copy(vertices.data(), sizeof(vertices)), layout);
        if (!bgfx::isValid(sampler) || !bgfx::isValid(vertexBuffer))
        {
            if (bgfx::isValid(sampler))
            {
                bgfx::destroy(sampler);
            }
            if (bgfx::isValid(vertexBuffer))
            {
                bgfx::destroy(vertexBuffer);
            }
            bgfx::destroy(program);
            bgfx::destroy(frameBuffer);
            throw std::runtime_error{"Failed to create scaled OpenGL presentation resources."};
        }

        m_scaledBackBuffer.FrameBuffer = frameBuffer;
        m_scaledBackBuffer.Program = program;
        m_scaledBackBuffer.Sampler = sampler;
        m_scaledBackBuffer.VertexBuffer = vertexBuffer;
        m_scaledBackBuffer.RenderWidth = static_cast<uint16_t>(renderWidth);
        m_scaledBackBuffer.RenderHeight = static_cast<uint16_t>(renderHeight);
        m_scaledBackBuffer.WindowWidth = static_cast<uint16_t>(windowWidth);
        m_scaledBackBuffer.WindowHeight = static_cast<uint16_t>(windowHeight);
        m_scaledBackBuffer.Flags = flags;
        m_scaledBackBuffer.ColorFormat = colorFormat;
        m_scaledBackBuffer.DepthStencilFormat = swapChain.formatDepthStencil;
    }

    void DeviceImpl::DestroyScaledBackBuffer()
    {
        for (auto& readback : m_scaledBackBufferReadbacks)
        {
            if (bgfx::isValid(readback.Texture))
            {
                bgfx::destroy(readback.Texture);
            }
        }
        m_scaledBackBufferReadbacks.clear();
        if (bgfx::isValid(m_scaledBackBuffer.FrameBuffer))
        {
            bgfx::destroy(m_scaledBackBuffer.FrameBuffer);
        }
        if (bgfx::isValid(m_scaledBackBuffer.Program))
        {
            bgfx::destroy(m_scaledBackBuffer.Program);
        }
        if (bgfx::isValid(m_scaledBackBuffer.Sampler))
        {
            bgfx::destroy(m_scaledBackBuffer.Sampler);
        }
        if (bgfx::isValid(m_scaledBackBuffer.VertexBuffer))
        {
            bgfx::destroy(m_scaledBackBuffer.VertexBuffer);
        }
        m_scaledBackBuffer = {};
    }

    void DeviceImpl::PrepareScaledBackBufferReadback(bgfx::Encoder& encoder)
    {
        if (!bgfx::isValid(m_scaledBackBuffer.FrameBuffer))
        {
            return;
        }

        bool requested{};
        {
            std::scoped_lock lock{m_queuedScreenShotCallbacksMutex};
            requested = !m_queuedScreenShotCallbacks.empty();
        }
        {
            std::scoped_lock lock{m_captureCallbacksMutex};
            requested = requested || !m_captureCallbacks.empty();
        }
        if (!requested)
        {
            return;
        }

        const auto texture = bgfx::createTexture2D(
            m_scaledBackBuffer.RenderWidth, m_scaledBackBuffer.RenderHeight, false, 1,
            m_scaledBackBuffer.ColorFormat, BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
        if (!bgfx::isValid(texture))
        {
            throw std::runtime_error{"Failed to create the scaled OpenGL readback texture."};
        }

        bgfx::TextureRegion destination{};
        destination.init(texture, 0, 0, m_scaledBackBuffer.RenderWidth, m_scaledBackBuffer.RenderHeight);
        bgfx::TextureRegion source{};
        source.init(bgfx::getTexture(m_scaledBackBuffer.FrameBuffer), 0, 0,
            m_scaledBackBuffer.RenderWidth, m_scaledBackBuffer.RenderHeight);
        encoder.blit(AcquireNewViewId(), destination, source);

        ScaledBackBufferReadback readback{};
        readback.Texture = texture;
        readback.Data.resize(
            static_cast<size_t>(m_scaledBackBuffer.RenderWidth) *
            m_scaledBackBuffer.RenderHeight * 4);
        readback.Width = m_scaledBackBuffer.RenderWidth;
        readback.Height = m_scaledBackBuffer.RenderHeight;
        readback.Format = m_scaledBackBuffer.ColorFormat;
        m_scaledBackBufferReadbacks.emplace_back(std::move(readback));
    }

    bool DeviceImpl::RequestScaledBackBufferReadback()
    {
        if (!bgfx::isValid(m_scaledBackBuffer.FrameBuffer))
        {
            return false;
        }

        const auto pending = std::find_if(
            m_scaledBackBufferReadbacks.begin(), m_scaledBackBufferReadbacks.end(),
            [](const auto& readback) { return readback.FrameNumber == UINT32_MAX; });
        if (pending == m_scaledBackBufferReadbacks.end())
        {
            throw std::runtime_error{"Scaled OpenGL screenshot was not prepared before frame submission."};
        }
        bgfx::TextureRegion region{};
        region.init(pending->Texture);
        pending->FrameNumber = bgfx::read(region, pending->Data.data());
        return true;
    }

    void DeviceImpl::CompleteScaledBackBufferReadbacks(uint32_t frameNumber)
    {
        if (m_bgfxCallback.IsDeviceLost())
        {
            for (auto& readback : m_scaledBackBufferReadbacks)
            {
                bgfx::destroy(readback.Texture);
            }
            m_scaledBackBufferReadbacks.clear();
            return;
        }

        while (!m_scaledBackBufferReadbacks.empty())
        {
            auto& readback = m_scaledBackBufferReadbacks.front();
            if (readback.FrameNumber == UINT32_MAX || readback.FrameNumber > frameNumber)
            {
                return;
            }

            m_bgfxCallback.CompleteScreenShot(BgfxCallback::CaptureData{
                readback.Width,
                readback.Height,
                static_cast<uint32_t>(readback.Width) * 4,
                readback.Format,
                true,
                readback.Data.data(),
                static_cast<uint32_t>(readback.Data.size()),
            });
            bgfx::destroy(readback.Texture);
            m_scaledBackBufferReadbacks.pop_front();
        }
    }

    void DeviceImpl::PresentScaledBackBuffer(bgfx::Encoder& encoder)
    {
        if (!bgfx::isValid(m_scaledBackBuffer.FrameBuffer) ||
            !bgfx::isValid(m_windowFrameBuffer))
        {
            return;
        }

        const auto view = AcquireNewViewId();
        bgfx::resetView(view);
        bgfx::setViewFrameBuffer(view, m_windowFrameBuffer);
        bgfx::setViewRect(view, 0, 0, m_scaledBackBuffer.WindowWidth, m_scaledBackBuffer.WindowHeight);
        bgfx::setViewMode(view, bgfx::ViewMode::Sequential);
        encoder.discard(BGFX_DISCARD_ALL);
        encoder.setVertexBuffer(0, m_scaledBackBuffer.VertexBuffer);
        encoder.setTexture(0, m_scaledBackBuffer.Sampler, bgfx::getTexture(m_scaledBackBuffer.FrameBuffer),
            BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP);
        encoder.setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
        encoder.submit(view, m_scaledBackBuffer.Program);
    }
#endif
}
