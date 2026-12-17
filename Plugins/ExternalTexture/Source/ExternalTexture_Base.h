#pragma once

#include <Babylon/DebugTrace.h>
#include <Babylon/Graphics/RendererType.h>
#include <Babylon/Graphics/Texture.h>
#include <bgfx/bgfx.h>
#include <set>
#include <cassert>
#include <cmath>
#include <cstdint>

namespace Babylon::Plugins
{
    // The value bgfx wants as this texture's native handle. Defined per backend in
    // ExternalTexture_<API>.cpp: the pointer itself on D3D and Metal, and on OpenGL the GL
    // name rather than the address of the wrapper holding it.
    uintptr_t NativeTextureHandle(Graphics::TextureT ptr);

    struct NativeTextureOwnership
    {
        std::shared_ptr<void> Owner;
        std::shared_ptr<Graphics::NativeTextureOwnerCompletion> Completion;
    };

    // Optional ownership retained by Graphics::Texture while bgfx may reference the native
    // resource. D3D12 descriptors do not retain their resources, so that backend returns a
    // strong COM reference and a queue-fence completion object.
    NativeTextureOwnership GetNativeTextureOwnership(Graphics::TextureT ptr);

    class ExternalTexture::ImplBase
    {
    public:
        virtual ~ImplBase() = default;

        // Per the ExternalTexture public contract, all read-only accessors are called
        // only from the graphics thread, where they are serialized against Update() (also
        // graphics-thread). They do not need to lock against themselves; the mutex below
        // exists solely to bridge graphics-thread state to the JS thread for
        // CreateTexture / DestroyTexture.
        uint16_t Width() const { return m_info.Width; }
        uint16_t Height() const { return m_info.Height; }
        bgfx::TextureFormat::Enum Format() const { return m_info.Format; }
        bgfx::TextureFormat::Enum BlitFormat() const { return m_info.BlitFormat; }
        bool HasMips() const { return m_info.MipLevels != 1; }
        uint16_t NumLayers() const { return m_info.NumLayers; }
        uint64_t Flags() const { return GetTextureFlags(m_info.Format, m_info.Flags); }
        uint64_t BlitFlags() const { return GetTextureFlags(m_info.BlitFormat, m_info.BlitFlags); }

        // JS-thread entry points. These lock internally to read graphics-thread-written
        // state (m_info, derived m_ptr, m_textures) consistently and to mutate m_textures.
        // They contain no JS callouts, so the lock is never held across user-visible JS
        // execution -- preventing the recursive-mutex / finalizer-reentrancy bug class.
        Graphics::Texture* CreateTexture(Graphics::DeviceContext& context, std::optional<uint16_t> layerIndex);
        void DestroyTexture(Graphics::Texture* texture);

    protected:
        virtual uint64_t GetTextureFlags(bgfx::TextureFormat::Enum, uint64_t flags) const
        {
            return flags;
        }

        static bool IsFullMipChain(uint16_t mipLevel, uint16_t width, uint16_t height)
        {
            return mipLevel == static_cast<uint16_t>(std::floor(std::log2(std::max(static_cast<float>(width), static_cast<float>(height))) + 1));
        }

        static auto RenderTargetSamplesToBgfxRtFlag(uint64_t renderTargetSamples)
        {
            switch (renderTargetSamples)
            {
                case 2:
                    return BGFX_TEXTURE_RT_MSAA_X2;
                case 4:
                    return BGFX_TEXTURE_RT_MSAA_X4;
                case 8:
                    return BGFX_TEXTURE_RT_MSAA_X8;
                case 16:
                    return BGFX_TEXTURE_RT_MSAA_X16;
            }

            return BGFX_TEXTURE_RT;
        }

        // Recreates every registered Graphics::Texture with a fresh bgfx handle backed by
        // `ptr`. Caller must hold m_mutex (called from the locked region of Impl::Update).
        void UpdateTextures(Graphics::TextureT ptr, std::optional<uint16_t> layerIndex)
        {
            for (auto it = m_textures.begin(); it != m_textures.end();)
            {
                auto* texture = *it;
                if (!texture->IsValid())
                {
                    it = m_textures.erase(it);
                    continue;
                }

                auto ownership = GetNativeTextureOwnership(ptr);
                texture->Create2D(
                    Width(),
                    Height(),
                    HasMips(),
                    NumLayers(),
                    Format(),
                    Flags(),
                    NativeTextureHandle(ptr),
                    std::move(ownership.Owner),
                    BlitFormat(),
                    BlitFlags(),
                    std::move(ownership.Completion));
                texture->ViewFirstLayer(layerIndex.value_or(0));
                texture->ViewNumLayers(layerIndex.has_value() ? 1 : 0);
                ++it;
            }
        }

        struct Info
        {
            uint16_t Width{};
            uint16_t Height{};
            uint16_t MipLevels{};
            uint16_t NumLayers{};
            bgfx::TextureFormat::Enum Format{bgfx::TextureFormat::Unknown};
            uint64_t Flags{};
            bgfx::TextureFormat::Enum BlitFormat{bgfx::TextureFormat::Unknown};
            uint64_t BlitFlags{};
            // The format bgfx uses to track an imported handle. Native probes may need
            // this to avoid selecting a different bgfx format family for the same resource.
            bgfx::TextureFormat::Enum ImportedFormat{bgfx::TextureFormat::Unknown};
        };

        void ValidateReplacement(const Info& info) const
        {
            // Registered wrappers require initialized bgfx capabilities. Reject before
            // releasing the retained resource that still backs those wrappers.
            if (!m_textures.empty())
            {
                GetTextureFlags(info.Format, info.Flags);
                GetTextureFlags(info.BlitFormat, info.BlitFlags);
            }
        }

        Info m_info{};
        mutable std::mutex m_mutex{};

    private:
        std::set<Graphics::Texture*> m_textures{};
    };
}
