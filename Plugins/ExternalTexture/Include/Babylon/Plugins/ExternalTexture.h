#pragma once

#include <napi/env.h>
#include <Babylon/Graphics/RendererType.h>
#include <memory>
#include <optional>

namespace Babylon::Plugins
{
    // All operations of this class must be called from the graphics thread unless otherwise noted.
    // Construction and Update reject multisampled Metal textures, which bgfx cannot import as MSAA attachments.
    class ExternalTexture final
    {
    public:
        enum class Usage
        {
            Sampled,
            // Direct3D 11 only. The texture must be render-target capable and cannot be sampled.
            RenderTargetOnly,
        };

        ExternalTexture(Graphics::TextureT, std::optional<Graphics::TextureFormatT> = {});
        ExternalTexture(Graphics::TextureT, std::optional<Graphics::TextureFormatT>, Usage);
        ~ExternalTexture();

        // Copy semantics
        ExternalTexture(const ExternalTexture&);
        ExternalTexture& operator=(const ExternalTexture&);

        // Move semantics
        ExternalTexture(ExternalTexture&&) noexcept;
        ExternalTexture& operator=(ExternalTexture&&) noexcept;

        // Returns the width of the texture.
        uint32_t Width() const;

        // Returns the height of the texture.
        uint32_t Height() const;

        // Returns the underlying texture.
        Graphics::TextureT Get() const;

        // Creates a JavaScript value wrapping this external texture.
        // Wrap the returned value with `engine.wrapNativeTexture` on the JS side to get a Babylon.js `InternalTexture`.
        // Disposing the InternalTexture releases Babylon Native's rendering resources immediately;
        // otherwise they remain until JavaScript finalization. The external texture remains caller-owned.
        // If layerIndex is set, the JavaScript texture views only that array layer (single-slice); otherwise the entire texture.
        // This method must be called from the JavaScript thread. The caller must ensure no other thread
        // is concurrently calling any other operations on this object, including move operations.
        Napi::Value CreateForJavaScript(Napi::Env, std::optional<uint16_t> layerIndex = {}) const;

        // Deprecated: use CreateForJavaScript instead. Retained as a shim for existing consumers.
        // Returns a Promise that is already resolved with the value from CreateForJavaScript.
        // If layerIndex is set, the JavaScript texture views only that array layer (single-slice).
        [[deprecated("Use CreateForJavaScript instead.")]]
        Napi::Promise AddToContextAsync(Napi::Env, std::optional<uint16_t> layerIndex = {}) const;

        // Updates to a new texture, retaining the current usage unless explicitly overridden.
        // If layerIndex is set, views only that array layer (single-slice).
        // Do not call this concurrently with JavaScript use or disposal of a texture returned by CreateForJavaScript;
        // Graphics::Texture is not thread-safe, so Update must be serialized with those JavaScript operations.
        void Update(Graphics::TextureT, std::optional<Graphics::TextureFormatT> = {}, std::optional<uint16_t> layerIndex = {});
        void Update(Graphics::TextureT, std::optional<Graphics::TextureFormatT>, std::optional<uint16_t> layerIndex, Usage);

    private:
        class Impl;
        class ImplBase;

        std::shared_ptr<Impl> m_impl{};
    };
}
