#pragma once

#include <bgfx/bgfx.h>
#include <memory>
#include <mutex>
#include <vector>

namespace Babylon::Graphics
{
    class DeviceContext;
    class GeneratedDepthStencil;

    class NativeTextureOwnerCompletion
    {
    public:
        virtual ~NativeTextureOwnerCompletion() = default;
        virtual void RetireAfterGpuSubmission() = 0;
        virtual bool IsComplete() const = 0;
        virtual void Wait() const = 0;
    };

    class NativeTextureOwnerStore
    {
    public:
        using Entry = uint64_t;

        virtual ~NativeTextureOwnerStore() = default;
        virtual Entry Add(std::shared_ptr<void> owner) = 0;
        virtual void Remove(Entry entry) = 0;
    };

    class NativeTextureOwnerState final
    {
    public:
        NativeTextureOwnerState(
            std::shared_ptr<void> owner,
            std::shared_ptr<NativeTextureOwnerCompletion> completion,
            bgfx::TextureHandle handle);

        bgfx::TextureHandle InvalidateTextureHandle();
        bool IsTextureHandleValid() const;
        void TransferOwnerToStore(NativeTextureOwnerStore& store);
        bool RetireAfterGpuSubmission();
        bool IsComplete() const;
        void Wait() const;
        void Release();
        void Abandon();

    private:
        mutable std::mutex m_mutex{};
        std::shared_ptr<void> m_owner{};
        std::shared_ptr<NativeTextureOwnerCompletion> m_completion{};
        NativeTextureOwnerStore* m_store{};
        NativeTextureOwnerStore::Entry m_storeEntry{};
        bgfx::TextureHandle m_handle{bgfx::kInvalidHandle};
        bool m_retired{};
    };

    // This class is not thread-safe. Callers must serialize all access.
    class Texture final
    {
    public:
        // Cached sampler bindings follow recreated external textures without owning them.
        struct ExternalBinding
        {
            const Texture* Value{};
        };

        Texture(DeviceContext& deviceContext);
        ~Texture();

        Texture(const Texture&) = delete;
        Texture& operator=(const Texture&) = delete;

        void Dispose();

        bool IsValid() const;
        void GenerateMipMaps();

        // nativeTextureOwner retains a borrowed resource through disposal. An optional completion
        // object extends that ownership until the backend reports the destruction work complete.
        void Create2D(
            uint16_t width,
            uint16_t height,
            bool hasMips,
            uint16_t numLayers,
            bgfx::TextureFormat::Enum format,
            uint64_t flags,
            uintptr_t nativeTextureHandle = 0,
            std::shared_ptr<void> nativeTextureOwner = {},
            bgfx::TextureFormat::Enum blitFormat = bgfx::TextureFormat::Unknown,
            uint64_t blitFlags = BGFX_TEXTURE_NONE,
            std::shared_ptr<NativeTextureOwnerCompletion> nativeTextureOwnerCompletion = {});
        void Update2D(uint16_t layer, uint8_t mip, uint16_t x, uint16_t y, uint16_t width, uint16_t height, const bgfx::Memory* mem, uint16_t pitch = UINT16_MAX);

        void Create3D(uint16_t width, uint16_t height, uint16_t depth, bool hasMips, bgfx::TextureFormat::Enum format, uint64_t flags);
        void Update3D(uint8_t mip, uint16_t x, uint16_t y, uint16_t z, uint16_t width, uint16_t height, uint16_t depth, const bgfx::Memory* mem);

        void CreateCube(uint16_t size, bool hasMips, uint16_t numLayers, bgfx::TextureFormat::Enum format, uint64_t flags);
        void UpdateCube(uint16_t layer, uint8_t side, uint8_t mip, uint16_t x, uint16_t y, uint16_t width, uint16_t height, const bgfx::Memory* mem, uint16_t pitch = UINT16_MAX);

        // ownsHandle=true: Texture destroys the handle on Dispose (e.g. sampleable depth aliased from an FB).
        // ownsHandle=false: handle is owned elsewhere (framebuffer, external texture, canvas FB).
        void Attach(bgfx::TextureHandle handle, bool ownsHandle, uint16_t width, uint16_t height, bool hasMips, uint16_t numLayers, bgfx::TextureFormat::Enum format, uint64_t flags);

        bgfx::TextureHandle Handle() const;
        uint16_t Width() const;
        uint16_t Height() const;
        bool HasMips() const;
        bool IsCube() const;
        bool Is3D() const;
        uint16_t NumLayers() const;
        uint16_t Depth() const;
        bgfx::TextureFormat::Enum Format() const;
        uint64_t Flags() const;
        const std::shared_ptr<ExternalBinding>& GetExternalBinding() const;
        bgfx::TextureFormat::Enum BlitFormat() const;
        uint64_t BlitFlags() const;
        uint32_t SamplerFlags() const;
        void SamplerFlags(uint32_t);
        uint8_t SamplerMaxLod() const;
        void SamplerMaxLod(uint8_t);

        // View sub-range used at bind time to select a single array slice of a multi-layer
        // texture (bgfx setTexture view API). ViewNumLayers == 0 means "no override; bind whole texture".
        uint16_t ViewFirstLayer() const;
        void ViewFirstLayer(uint16_t);
        uint16_t ViewNumLayers() const;
        void ViewNumLayers(uint16_t);

        // View id reserved (by the Canvas polyfill) for the canvas->texture blit that fills
        // this texture, together with the view-id generation it was reserved in. UINT16_MAX
        // means "unset"; a generation mismatch means a mid-frame view flush has since reset the
        // view counter and the reservation no longer orders before later views. In both cases
        // consumers fall back to a freshly peeked view.
        bgfx::ViewId BlitViewId() const { return m_blitViewId; }
        uint32_t BlitViewIdGeneration() const { return m_blitViewIdGeneration; }
        void BlitViewId(bgfx::ViewId viewId, uint32_t generation)
        {
            m_blitViewId = viewId;
            m_blitViewIdGeneration = generation;
        }

        // Generated depth/stencil shared by the framebuffers that render into this texture's faces or layers.
        // Held weakly, so it lives exactly as long as one of those framebuffers.
        std::shared_ptr<GeneratedDepthStencil> FindLayerDepthStencil(uint16_t width, uint16_t height, bgfx::TextureFormat::Enum format, uint64_t flags, uint16_t numLayers);
        void AddLayerDepthStencil(const std::shared_ptr<GeneratedDepthStencil>& depthStencil);

    private:
        void SetMetadata(
            uint16_t width,
            uint16_t height,
            uint16_t depth,
            bool hasMips,
            bool isCube,
            bool is3D,
            uint16_t numLayers,
            bgfx::TextureFormat::Enum format,
            uint64_t flags);

        bgfx::TextureHandle m_handle{bgfx::kInvalidHandle};
        bool m_ownsHandle{false};
        std::shared_ptr<NativeTextureOwnerState> m_nativeTextureOwnerState{};
        std::shared_ptr<ExternalBinding> m_externalBinding{};
        uint16_t m_width{0};
        uint16_t m_height{0};
        bool m_hasMips{false};
        bool m_isCube{false};
        bool m_is3D{false};
        uint16_t m_numLayers{0};
        uint16_t m_depth{0};
        bgfx::TextureFormat::Enum m_format{bgfx::TextureFormat::Enum::Unknown};
        uint64_t m_flags{BGFX_TEXTURE_NONE};
        bgfx::TextureFormat::Enum m_blitFormat{bgfx::TextureFormat::Enum::Unknown};
        uint64_t m_blitFlags{BGFX_TEXTURE_NONE};
        uint32_t m_samplerFlags{BGFX_SAMPLER_NONE};
        uint8_t m_samplerMaxLod{UINT8_MAX};
        uint16_t m_viewFirstLayer{0};
        uint16_t m_viewNumLayers{0};
        bgfx::ViewId m_blitViewId{UINT16_MAX};
        uint32_t m_blitViewIdGeneration{0};
        std::vector<std::weak_ptr<GeneratedDepthStencil>> m_layerDepthStencils{};
        uintptr_t m_deviceID;
        DeviceContext& m_deviceContext;
    };
}
