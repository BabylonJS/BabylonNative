#pragma once

#include "NativeDataStream.h"
#include "PerFrameValue.h"
#include "Program.h"
#include "ShaderProvider.h"
#include "VertexArray.h"

#include <Babylon/JsRuntime.h>
#include <Babylon/JsRuntimeScheduler.h>

#include <Babylon/Graphics/DeviceContext.h>
#include <Babylon/Graphics/BgfxCallback.h>
#include <Babylon/Graphics/DynamicBufferPool.h>
#include <Babylon/Graphics/FrameBuffer.h>
#include <Babylon/Graphics/Texture.h>

#include <napi/napi.h>

#include <bgfx/bgfx.h>
#ifdef BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES
#include <bimg/bimg.h>
#include <bx/allocator.h>
#endif

#include <gsl/gsl>

#include <arcana/threading/cancellation.h>
#include <bitset>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <optional>

namespace Babylon
{
    class InstanceRepacker;
    class StorageBufferCopier;

    class NativeEngine final : public Napi::ObjectWrap<NativeEngine>
    {
        static constexpr auto JS_CLASS_NAME = "_NativeEngine";
        static constexpr auto JS_CONSTRUCTOR_NAME = "Engine";

    public:
        NativeEngine(const Napi::CallbackInfo& info);
        NativeEngine(const Napi::CallbackInfo& info, JsRuntime& runtime);
        ~NativeEngine();

        static void Initialize(Napi::Env env);

    private:
        void Dispose();

        void Dispose(const Napi::CallbackInfo& info);
#ifdef BABYLON_NATIVE_NATIVEENGINE_TEST_HOOKS
        void DisposeDrainTestSchedule(const Napi::CallbackInfo& info);
#ifdef BABYLON_NATIVE_NATIVEENGINE_NAPI_REMOVE_WRAP_TEST_HOOK
        void TextureContinuationTestArm(const Napi::CallbackInfo& info);
#endif
#endif
        void RequestAnimationFrame(const Napi::CallbackInfo& info);
        Napi::Value CreateVertexArray(const Napi::CallbackInfo& info);
        void DeleteVertexArray(NativeDataStream::Reader& data);
        void BindVertexArray(NativeDataStream::Reader& data);
        Napi::Value CreateIndexBuffer(const Napi::CallbackInfo& info);
        void DeleteIndexBuffer(NativeDataStream::Reader& data);
        void RecordIndexBuffer(const Napi::CallbackInfo& info);
        void UpdateDynamicIndexBuffer(const Napi::CallbackInfo& info);
        Napi::Value CreateVertexBuffer(const Napi::CallbackInfo& info);
        void DeleteVertexBuffer(NativeDataStream::Reader& data);
        void RecordVertexBuffer(const Napi::CallbackInfo& info);
        void UpdateDynamicVertexBuffer(const Napi::CallbackInfo& info);
        void ReadTransformFeedbackBuffer(const Napi::CallbackInfo& info);
        Napi::Value CreateProgram(const Napi::CallbackInfo& info);
        Napi::Value CreateProgramAsync(const Napi::CallbackInfo& info);
        Napi::Value GetUniforms(const Napi::CallbackInfo& info);
        Napi::Value GetAttributes(const Napi::CallbackInfo& info);
        void SetProgram(NativeDataStream::Reader& data);
        void DeleteProgram(NativeDataStream::Reader& data);
        void SetState(NativeDataStream::Reader& data);
        void SetZOffset(NativeDataStream::Reader& data);
        void SetZOffsetUnits(NativeDataStream::Reader& data);
        void SetDepthTest(NativeDataStream::Reader& data);
        void SetDepthWrite(NativeDataStream::Reader& data);
        void SetColorWrite(NativeDataStream::Reader& data);
        void SetBlendMode(NativeDataStream::Reader& data);
        void SetBlendEquation(NativeDataStream::Reader& data);
        void SetAlphaToCoverage(NativeDataStream::Reader& data);
        void SetMatrix(NativeDataStream::Reader& data);
        void SetInt(NativeDataStream::Reader& data);
        void SetIntArray(NativeDataStream::Reader& data);
        void SetIntArray2(NativeDataStream::Reader& data);
        void SetIntArray3(NativeDataStream::Reader& data);
        void SetIntArray4(NativeDataStream::Reader& data);
        void SetFloatArray(NativeDataStream::Reader& data);
        void SetFloatArray2(NativeDataStream::Reader& data);
        void SetFloatArray3(NativeDataStream::Reader& data);
        void SetFloatArray4(NativeDataStream::Reader& data);
        void SetMatrices(NativeDataStream::Reader& data);
        void SetMatrix3x3(NativeDataStream::Reader& data);
        void SetMatrix2x2(NativeDataStream::Reader& data);
        void SetFloat(NativeDataStream::Reader& data);
        void SetFloat2(NativeDataStream::Reader& data);
        void SetFloat3(NativeDataStream::Reader& data);
        void SetFloat4(NativeDataStream::Reader& data);
        Napi::Value CreateTexture(const Napi::CallbackInfo& info);
        void InitializeTexture(const Napi::CallbackInfo& info);
        void LoadTexture(const Napi::CallbackInfo& info);
        void CopyTexture(NativeDataStream::Reader& data);
        void LoadRawTexture(const Napi::CallbackInfo& info);
        void UpdateTextureData(const Napi::CallbackInfo& info);
        void LoadRawTexture2DArray(const Napi::CallbackInfo& info);
        void LoadRawTexture3D(const Napi::CallbackInfo& info);
        void LoadCubeTexture(const Napi::CallbackInfo& info);
        void LoadCubeTextureWithMips(const Napi::CallbackInfo& info);
        Napi::Value GetTextureWidth(const Napi::CallbackInfo& info);
        Napi::Value GetTextureHeight(const Napi::CallbackInfo& info);
        Napi::Value GetTextureLayerCount(const Napi::CallbackInfo& info);
        void SetTextureSampling(NativeDataStream::Reader& data);
        void SetTextureWrapMode(NativeDataStream::Reader& data);
        void SetTextureAnisotropicLevel(NativeDataStream::Reader& data);
        void SetTextureComparisonFunction(const Napi::CallbackInfo& info);
        void SetTexture(NativeDataStream::Reader& data);
        void UnsetTexture(NativeDataStream::Reader& data);
        void DiscardAllTextures(NativeDataStream::Reader& data);
        void DeleteTexture(NativeDataStream::Reader& data);
        void DeleteTextureOld(const Napi::CallbackInfo& info);
        void ReleaseTexture(Graphics::Texture* texture);
        Napi::Value ReadTexture(const Napi::CallbackInfo& info);
        Napi::Value ReadTexture2(const Napi::CallbackInfo& info);
        Napi::Value ReadTextureImpl(const Napi::CallbackInfo& info, bool preserveFloat);
        Napi::Value CreateFrameBuffer(const Napi::CallbackInfo& info);
        Napi::Value ShareFrameBufferDepthStencil(const Napi::CallbackInfo& info);
        Napi::Value CreateMultiFrameBuffer(const Napi::CallbackInfo& info);
        Napi::Value CreateFrameBufferImpl(Napi::Env env, gsl::span<Graphics::Texture* const> colorTextures, uint16_t width, uint16_t height, bool generateStencilBuffer, bool generateDepth, uint32_t samples, uint16_t layer = 0, uint16_t mip = 0, gsl::span<const uint16_t> perAttachmentLayers = {}, Graphics::Texture* explicitDepthTexture = nullptr, uint8_t autoGenerateMipMask = UINT8_MAX, Graphics::Texture* depthStencilTexture = nullptr);
        void DeleteFrameBuffer(NativeDataStream::Reader& data);
        void BindFrameBuffer(NativeDataStream::Reader& data);
        void UnbindFrameBuffer(NativeDataStream::Reader& data);
        void GenerateMipMaps(NativeDataStream::Reader& data);
        VertexBuffer::InstanceDataLayout GetInstanceDataLayout() const;
        void DrawIndexed(NativeDataStream::Reader& data);
        void DrawIndexedInstanced(NativeDataStream::Reader& data);
        void DrawIndexedImpl(NativeDataStream::Reader& data, bool instanced);
        void Draw(NativeDataStream::Reader& data);
        void DrawInstanced(NativeDataStream::Reader& data);
        void DrawImpl(NativeDataStream::Reader& data, bool instanced);
        void DrawTransformFeedback(NativeDataStream::Reader& data);
        void Clear(NativeDataStream::Reader& data);
        void Clear2(NativeDataStream::Reader& data);
        void ClearImpl(NativeDataStream::Reader& data, bool hasAttachmentMask);
        Napi::Value GetRenderWidth(const Napi::CallbackInfo& info);
        Napi::Value GetRenderHeight(const Napi::CallbackInfo& info);
        Napi::Value GetHardwareScalingLevel(const Napi::CallbackInfo& info);
        void SetHardwareScalingLevel(const Napi::CallbackInfo& info);
        Napi::Value CreateImageBitmap(const Napi::CallbackInfo& info);
        Napi::Value ResizeImageBitmap(const Napi::CallbackInfo& info);
        void GetFrameBufferData(const Napi::CallbackInfo& info);
        void SetRenderResetCallback(const Napi::CallbackInfo& info);
        void SetStencil(NativeDataStream::Reader& data);
        void SetStencil2(NativeDataStream::Reader& data);
        void SetStencilImpl(NativeDataStream::Reader& data, bool hasComparisonMask);
        void SetViewPort(NativeDataStream::Reader& data);
        void SetScissor(NativeDataStream::Reader& data);
        void SetCommandDataStream(const Napi::CallbackInfo& info);
        void SubmitCommandsIfPending(const Napi::CallbackInfo& info);
        void SubmitCommands(const Napi::CallbackInfo& info);
        void PopulateFrameStats(const Napi::CallbackInfo& info);
        void BeginFrame(const Napi::CallbackInfo&);
        void EndFrame(const Napi::CallbackInfo&);
        void DrawInternal(bgfx::Encoder* encoder, uint32_t fillMode, const VertexBuffer::InstanceDataLayout& instanceDataLayout);

        // Repack before setting draw bindings because the compute dispatch resets pending state.
        bgfx::DynamicVertexBufferHandle RepackStorageInstances(VertexArray* vertexArray,
            const VertexBuffer::InstanceDataLayout& instanceDataLayout, uint32_t instanceCount);

        // Copies GPU storage whose element stride differs from the stride the vertex array draws
        // the buffer with into storage with the draw stride. Same call-order rule as above.
        void MatchStorageVertexStrides(bgfx::Encoder* encoder, VertexArray& vertexArray);

        bgfx::Encoder* GetEncoder();
        Graphics::FrameBuffer& GetBoundFrameBuffer();
        void BindWithScissor(Graphics::FrameBuffer& frameBuffer);
        void ResetDefaultFrameBuffer();

        std::shared_ptr<arcana::cancellation_source> m_cancellationSource{};

        // Tracks in-flight threadpool work that touches graphics resources (bgfx handles,
        // textures, the shader provider). Cancellation only short-circuits scheduling, so a
        // task already running on a threadpool thread keeps going; Dispose() drains these
        // before teardown frees the resources they reference.
        struct AsyncTaskTracker
        {
            // RAII token: increments the in-flight count on construction and decrements it
            // (notifying any waiter) on destruction. Counting is tied to the token's lifetime
            // so the Enter/Leave pair can never be split by an exception.
            struct Scope
            {
                explicit Scope(std::shared_ptr<AsyncTaskTracker> tracker);
                ~Scope();
                Scope(const Scope&) = delete;
                Scope& operator=(const Scope&) = delete;

            private:
                std::shared_ptr<AsyncTaskTracker> m_tracker;
            };

            // Blocks until the in-flight count reaches zero.
            void Wait();

        private:
            std::mutex m_mutex{};
            std::condition_variable m_condition{};
            uint32_t m_count{};
        };

        std::shared_ptr<AsyncTaskTracker> m_asyncTaskTracker{std::make_shared<AsyncTaskTracker>()};

        // Returns an RAII token whose destruction marks the tracked task complete. Call on the
        // JS thread and capture the token into the graphics-touching lambda; it decrements when
        // the lambda runs or is discarded on cancellation.
        std::shared_ptr<void> TrackAsyncTask();

        ShaderProvider m_shaderProvider{};

        Program* m_currentProgram{nullptr};

        JsRuntime& m_runtime;
        Graphics::DeviceContext& m_deviceContext;

        JsRuntimeScheduler m_runtimeScheduler;

        void ScheduleRequestAnimationFrameCallbacks();
        bool m_requestAnimationFrameCallbacksScheduled{};

        // Match WebGL's initial rasterizer state: culling disabled and counter-clockwise front faces.
        uint64_t m_engineState{(BGFX_STATE_DEFAULT & ~BGFX_STATE_CULL_MASK) | BGFX_STATE_FRONT_CCW};
        uint32_t m_stencilState{BGFX_STENCIL_TEST_ALWAYS | BGFX_STENCIL_FUNC_REF(0) | BGFX_STENCIL_FUNC_RMASK(UINT8_MAX) | BGFX_STENCIL_OP_FAIL_S_KEEP | BGFX_STENCIL_OP_FAIL_Z_KEEP | BGFX_STENCIL_OP_PASS_Z_REPLACE};

        template<int size, typename arrayType>
        void SetTypeArrayN(const UniformInfo& uniformInfo, const uint32_t elementLength, const arrayType& array);

        template<int size>
        void SetIntArrayN(NativeDataStream::Reader& data);

        template<int size>
        void SetFloatArrayN(NativeDataStream::Reader& data);

        template<int size>
        void SetFloatN(NativeDataStream::Reader& data);

        template<int size>
        void SetMatrixN(NativeDataStream::Reader& data);

        // Scratch storage preserves alignment when reading matrix data.
        std::vector<float> m_scratch{};

        std::vector<Napi::FunctionReference> m_requestAnimationFrameCallbacks{};

        VertexArray* m_boundVertexArray{};
        Graphics::DynamicBufferPool m_instanceDataBufferPool;
        std::unique_ptr<InstanceRepacker> m_instanceRepacker{};
        // Copies a storage buffer into an R32F image for readTransformFeedbackBuffer; created on first use.
        std::shared_ptr<Program> m_bufferReadbackProgram{};
        std::unique_ptr<StorageBufferCopier> m_storageBufferCopier{};
        Graphics::FrameBuffer m_defaultFrameBuffer;
        Graphics::FrameBuffer* m_boundFrameBuffer{};
        // Last scissor set by JS, in WebGL's bottom-left origin. All zero means disabled, matching COMMAND_SETSCISSOR.
        struct ScissorRect
        {
            float X{};
            float Y{};
            float Width{};
            float Height{};
        };
        ScissorRect m_scissor{};
        PerFrameValue<bool> m_boundFrameBufferNeedsRebinding;

        // WebGL resets the drawing buffer's depth and stencil at the start of every frame.
        PerFrameValue<bool> m_defaultFrameBufferNeedsReset;

        // Cache texture changes until submission so each sampler uniform is written only once per draw.
        struct BoundTexture
        {
            bgfx::TextureHandle Texture{bgfx::kInvalidHandle};
            uint32_t Flags{};
            uint16_t FirstLayer{};
            uint16_t NumLayers{};
            uint8_t MaxLod{UINT8_MAX};
            float PointSampleHeight{};
            std::shared_ptr<const Graphics::Texture::ExternalBinding> ExternalBinding{};

            float GetPointSampleHeight() const;
        };
        std::map<uint8_t, BoundTexture> m_boundTextures{};
        std::bitset<UINT8_MAX + 1> m_boundExternalTextureStages{};
        void ValidateBoundTextures() const;
        void ApplyBoundTextures(bgfx::Encoder* encoder);

        // TODO: This should be changed to a non-owning ref once multi-update is available.
        NativeDataStream* m_commandStream{};
        Napi::ObjectReference m_jsCommandStream{};
        Napi::ObjectReference m_nativeCommandStream{};

        // JavaScript feature information used for backwards compatibility.
        struct
        {
            bool NonFloatVertexBuffers{};
        } m_jsInfo;
    };
}
