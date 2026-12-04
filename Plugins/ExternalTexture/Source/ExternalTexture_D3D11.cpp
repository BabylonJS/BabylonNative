#include <Babylon/Plugins/ExternalTexture.h>
#include <Babylon/Graphics/DeviceQueries.h>
#include <Babylon/Graphics/DeviceContext.h>
#include <Babylon/Graphics/Texture.h>
#include <napi/pointer.h>
#include <bx/bx.h>
#include <winrt/base.h>

#include <string>

#include "ExternalTexture_Base.h"

namespace Babylon::Plugins
{
    uintptr_t NativeTextureHandle(Graphics::TextureT ptr)
    {
        return reinterpret_cast<uintptr_t>(ptr);
    }

    class ExternalTexture::Impl final : public ImplBase
    {
    public:
        // Implemented in ExternalTexture_Shared.h
        Impl(Graphics::TextureT, std::optional<Graphics::TextureFormatT>);
        void Update(Graphics::TextureT, std::optional<Graphics::TextureFormatT>, std::optional<uint16_t>);

        Graphics::TextureT Get() const
        {
            return m_ptr.get();
        }

    private:
        static void GetInfo(Graphics::TextureT ptr, std::optional<Graphics::TextureFormatT> overrideFormat, Info& info)
        {
            // bgfx tracks an imported D3D11 texture using the override/view format. During
            // the native blit probe, retain that format so typeless resources do not
            // resolve to an unrelated bgfx family (for example R32_TYPELESS to D16F).
            const bool preserveImportedFormat{
                !overrideFormat.has_value() && info.ImportedFormat != bgfx::TextureFormat::Unknown};
            if (preserveImportedFormat)
            {
                info.Format = info.ImportedFormat;
            }

            winrt::com_ptr<ID3D11Resource> resource;
            resource.copy_from(ptr);

            D3D11_RESOURCE_DIMENSION type;
            resource->GetType(&type);
            if (type != D3D11_RESOURCE_DIMENSION_TEXTURE2D)
            {
                throw std::runtime_error{"Unsupported texture type"};
            }

            D3D11_TEXTURE2D_DESC desc;
            resource.as<ID3D11Texture2D>()->GetDesc(&desc);

            const bool sampled = (desc.BindFlags & D3D11_BIND_SHADER_RESOURCE) != 0;
            if (!sampled)
            {
                if ((desc.BindFlags & D3D11_BIND_RENDER_TARGET) == 0)
                {
                    throw std::runtime_error{"Render-target-only external textures require D3D11_BIND_RENDER_TARGET"};
                }
                info.Flags |= BGFX_TEXTURE_RT_WRITE_ONLY;
            }

            info.Width = static_cast<uint16_t>(desc.Width);
            info.Height = static_cast<uint16_t>(desc.Height);
            info.MipLevels = static_cast<uint16_t>(desc.MipLevels);
            info.NumLayers = static_cast<uint16_t>(desc.ArraySize);

            if ((desc.BindFlags & D3D11_BIND_RENDER_TARGET) != 0)
            {
                info.Flags |= RenderTargetSamplesToBgfxRtFlag(desc.SampleDesc.Count);

                if (desc.SampleDesc.Count > 1 && sampled)
                {
                    info.Flags |= BGFX_TEXTURE_MSAA_SAMPLE;
                }
            }

            DXGI_FORMAT targetFormat = overrideFormat.has_value() ? overrideFormat.value() : desc.Format;
            // Without an override, a typeless color resource holds linear data.
            switch (targetFormat)
            {
                case DXGI_FORMAT_R8G8B8A8_TYPELESS:
                    targetFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
                    break;
                case DXGI_FORMAT_B8G8R8A8_TYPELESS:
                    targetFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
                    break;
                default:
                    break;
            }
            if (const auto format = Graphics::D3D11TextureFormats::TryGetBgfxTextureFormat(targetFormat))
            {
                if (!preserveImportedFormat)
                {
                    info.Format = format->Format;
                }
                if (format->Srgb)
                {
                    info.Flags |= BGFX_TEXTURE_SRGB;
                }
            }

            if (info.Format == bgfx::TextureFormat::Unknown)
            {
                throw std::runtime_error{"ExternalTexture: unsupported Direct3D 11 texture format " + std::to_string(targetFormat)};
            }
        }

        void Set(Graphics::TextureT ptr)
        {
            m_ptr.copy_from(ptr);
        }

        winrt::com_ptr<ID3D11Resource> m_ptr{};
    };
}

#include "ExternalTexture_Shared.h"
