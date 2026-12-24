#include "NativeEngine.h"

#include <Babylon/Graphics/Texture.h>

#include <map>
#include <string>

#include "JsConsoleLogger.h"
#include "InstanceRepacker.h"
#include "StorageBufferCopier.h"
#include "StorageBuffer.h"

#include <arcana/threading/task.h>
#include <arcana/threading/task_schedulers.h>
#include <arcana/macros.h>
#include <arcana/tracing/trace_region.h>

#include <napi/env.h>
#include <napi/pointer.h>

#include <bgfx/bgfx.h>
#include <bimg/bimg.h>
#include <bx/error.h>
#include <bx/pixelformat.h>
#include <bx/platform.h>

namespace bgfx
{
    // Internal bgfx API used to report framebuffer validation failures.
    void isFrameBufferValid(uint8_t _num, const Attachment* _attachment, bx::Error* _err);
}

#ifdef BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES
#include <Babylon/Graphics/ImageFormat.h>
#include <bimg/decode.h>
#include <bimg/encode.h>

#include <stb/stb_image_resize2.h>
#include <bx/math.h>
#include <bx/error.h>
#endif

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <optional>
#include <array>
#include <utility>
#include <vector>

#ifdef BABYLON_NATIVE_NATIVEENGINE_TEST_HOOKS
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#endif
namespace Babylon
{
    namespace
    {
        constexpr uint32_t NATIVE_ENGINE_PROTOCOL_VERSION = 9;
        constexpr uint8_t CUBE_FACE_COUNT = 6;
        constexpr uint8_t LAST_CUBE_FACE = CUBE_FACE_COUNT - 1;
        constexpr uint32_t BUFFER_READBACK_TEXTURE_WIDTH = 256;
        constexpr uint32_t BUFFER_READBACK_WORKGROUP_SIZE = 64;
        constexpr size_t MAXIMUM_COLOR_ATTACHMENTS = 8;
        constexpr size_t MAXIMUM_FRAME_BUFFER_ATTACHMENTS = MAXIMUM_COLOR_ATTACHMENTS + 1;
        // COMMAND_CLEAR2 flag above the 8-bit attachment mask; set by clearAttachments().
        constexpr uint32_t CLEAR_ATTACHMENTS_OPERATION = 0x100;
        constexpr uint32_t STENCIL_MASK = UINT8_MAX;
        constexpr size_t FRAME_BUFFER_VALIDATION_MESSAGE_LENGTH = 512;
        constexpr size_t TRANSFORM_FEEDBACK_LAYOUT_COMPONENT_COUNT = 4;
        constexpr uint32_t TRANSFORM_FEEDBACK_BUFFER_ENCODING_SCALE = 16;
        constexpr uint32_t TRANSFORM_FEEDBACK_TYPE_ENCODING_SCALE = 2;
        constexpr double NO_CUBE_FACE = -1;
        constexpr size_t RGB_COMPONENT_COUNT = 3;
        constexpr size_t RGBA_COMPONENT_COUNT = 4;
        constexpr uint16_t MINIMUM_3D_TEXTURE_LAYER_COUNT = 2;
        constexpr uint16_t HALF_FLOAT_ONE_BITS = 0x3C00;
        constexpr uint32_t FLOAT_ONE_BITS = 0x3F800000;

        // Texture dimensions are uint16_t, but some GPUs (e.g. Mali-G715) report 65536. Clamp to the
        // largest power of two that fits, so callers that size textures to the limit (e.g. the Gaussian
        // splatting data atlas width) get a texture as wide as they asked for.
        uint32_t MaxTextureSize()
        {
            return std::min<uint32_t>(bgfx::getCaps()->limits.maxTextureSize, 1u << 15);
        }

        // Transform feedback is emulated with a compute shader that binds every input buffer and the
        // output buffer as storage blocks. OpenGL ES 3.1 only guarantees 4 of them, so check the limit
        // too; without it Babylon.js falls back to CPU particles.
        bool TransformFeedbackSupported()
        {
            const bgfx::Caps* caps = bgfx::getCaps();
            return (caps->supported & BGFX_CAPS_COMPUTE) != 0 &&
                   caps->limits.maxComputeBindings >= Graphics::TRANSFORM_FEEDBACK_MAX_INPUT_BUFFERS + 1;
        }

        enum class TextureComparisonFunction : uint32_t
        {
            Disabled = 0,
            Never = 0x0200,
            Less = 0x0201,
            Equal = 0x0202,
            LessOrEqual = 0x0203,
            Greater = 0x0204,
            NotEqual = 0x0205,
            GreaterOrEqual = 0x0206,
            Always = 0x0207,
        };

        enum class RenderTargetSampleCount : uint32_t
        {
            X2 = 2,
            X4 = 4,
            X8 = 8,
            X16 = 16,
        };

        float ComputePointSampleHeight(const Graphics::Texture& texture, uint32_t samplerFlags, uint8_t samplerMaxLod)
        {
            const auto filters = samplerFlags & (BGFX_SAMPLER_MIN_MASK | BGFX_SAMPLER_MAG_MASK);
            return filters == (BGFX_SAMPLER_MIN_POINT | BGFX_SAMPLER_MAG_POINT) &&
                           (!texture.HasMips() || samplerMaxLod == 0)
                       ? static_cast<float>(texture.Height())
                       : 0.0f;
        }

        uint32_t ReadUnsignedInteger(const Napi::Value& value, const char* name, uint32_t maximum, uint32_t minimum = 0, bool truncate = false)
        {
            double number = value.As<Napi::Number>().DoubleValue();
            if (truncate)
            {
                number = std::trunc(number);
            }
            if (!std::isfinite(number) || number < minimum || number > maximum || std::floor(number) != number)
            {
                throw Napi::RangeError::New(value.Env(), std::string{name} + " must be a finite integer between " +
                    std::to_string(minimum) + " and " + std::to_string(maximum));
            }
            return static_cast<uint32_t>(number);
        }

        bool OptionalBool(const Napi::CallbackInfo& info, size_t index, bool defaultValue = false)
        {
            return info.Length() > index && !info[index].IsUndefined()
                ? info[index].As<Napi::Boolean>().Value()
                : defaultValue;
        }

        uint32_t OptionalUint32(const Napi::CallbackInfo& info, size_t index, uint32_t defaultValue = 0)
        {
            return info.Length() > index && !info[index].IsUndefined()
                ? info[index].As<Napi::Number>().Uint32Value()
                : defaultValue;
        }

        namespace TextureSampling
        {
            constexpr uint32_t SAMPLER_MAG_POINT = BGFX_SAMPLER_MAG_POINT;
            constexpr uint32_t SAMPLER_MAG_LINEAR = 0;
            constexpr uint32_t SAMPLER_MIN_POINT = BGFX_SAMPLER_MIN_POINT;
            constexpr uint32_t SAMPLER_MIN_LINEAR = 0;
            constexpr uint32_t SAMPLER_MIP_POINT = BGFX_SAMPLER_MIP_POINT;
            constexpr uint32_t SAMPLER_MIP_LINEAR = 0;
            // Native command-stream marker, stripped before passing sampler flags to bgfx.
            constexpr uint32_t SAMPLER_MIP_IGNORE = 0x00000800;
            static_assert((SAMPLER_MIP_IGNORE & BGFX_SAMPLER_BITS_MASK) == 0);

            // clang-format off
            // Names, as in constants.ts are MAG_MIN(_MIP?)     MAG                     MIN                         MIP
            constexpr uint32_t NEAREST_NEAREST =                SAMPLER_MAG_POINT   |   SAMPLER_MIN_POINT     |     SAMPLER_MIP_IGNORE    ;
            constexpr uint32_t LINEAR_LINEAR =                  SAMPLER_MAG_LINEAR  |   SAMPLER_MIN_LINEAR    |     SAMPLER_MIP_IGNORE    ;
            constexpr uint32_t LINEAR_LINEAR_MIPLINEAR =        SAMPLER_MAG_LINEAR  |   SAMPLER_MIN_LINEAR    |     SAMPLER_MIP_LINEAR    ;
            constexpr uint32_t NEAREST_NEAREST_MIPNEAREST =     SAMPLER_MAG_POINT   |   SAMPLER_MIN_POINT     |     SAMPLER_MIP_POINT     ;
            constexpr uint32_t NEAREST_LINEAR_MIPNEAREST =      SAMPLER_MAG_POINT   |   SAMPLER_MIN_LINEAR    |     SAMPLER_MIP_POINT     ;
            constexpr uint32_t NEAREST_LINEAR_MIPLINEAR =       SAMPLER_MAG_POINT   |   SAMPLER_MIN_LINEAR    |     SAMPLER_MIP_LINEAR    ;
            constexpr uint32_t NEAREST_LINEAR =                 SAMPLER_MAG_POINT   |   SAMPLER_MIN_LINEAR    |     SAMPLER_MIP_IGNORE    ;
            constexpr uint32_t NEAREST_NEAREST_MIPLINEAR =      SAMPLER_MAG_POINT   |   SAMPLER_MIN_POINT     |     SAMPLER_MIP_LINEAR    ;
            constexpr uint32_t LINEAR_NEAREST_MIPNEAREST =      SAMPLER_MAG_LINEAR  |   SAMPLER_MIN_POINT     |     SAMPLER_MIP_POINT     ;
            constexpr uint32_t LINEAR_NEAREST_MIPLINEAR =       SAMPLER_MAG_LINEAR  |   SAMPLER_MIN_POINT     |     SAMPLER_MIP_LINEAR    ;
            constexpr uint32_t LINEAR_LINEAR_MIPNEAREST =       SAMPLER_MAG_LINEAR  |   SAMPLER_MIN_LINEAR    |     SAMPLER_MIP_POINT     ;
            constexpr uint32_t LINEAR_NEAREST =                 SAMPLER_MAG_LINEAR  |   SAMPLER_MIN_POINT     |     SAMPLER_MIP_IGNORE    ;
            // clang-format on
        }

        namespace AlphaMode
        {
            constexpr uint64_t DISABLE = 0x0;
            constexpr uint64_t ADD = BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_ZERO, BGFX_STATE_BLEND_ONE);
            constexpr uint64_t COMBINE = BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA, BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_ONE);
            constexpr uint64_t SUBTRACT = BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_ZERO, BGFX_STATE_BLEND_INV_SRC_COLOR, BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_ONE);
            constexpr uint64_t MULTIPLY = BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_DST_COLOR, BGFX_STATE_BLEND_ZERO, BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_ONE);
            constexpr uint64_t MAXIMIZED = BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_COLOR, BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_ONE);
            constexpr uint64_t ONEONE = BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_ZERO, BGFX_STATE_BLEND_ONE);
            constexpr uint64_t ONEONE_ONEONE = BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_ONE);
            constexpr uint64_t LAYER_ACCUMULATE = BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA, BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA);
            constexpr uint64_t PREMULTIPLIED = BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA, BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_ONE);
            constexpr uint64_t PREMULTIPLIED_PORTERDUFF = BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA, BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA);
            constexpr uint64_t INTERPOLATE = BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_FACTOR, BGFX_STATE_BLEND_INV_FACTOR, BGFX_STATE_BLEND_FACTOR, BGFX_STATE_BLEND_INV_FACTOR);
            constexpr uint64_t SCREENMODE = BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_COLOR, BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA);
            constexpr uint64_t REPLACE_COLOR = BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_ZERO, BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA);
        }

        // Matches BABYLON.Constants.ALPHA_EQUATION_* (not bgfx's internal equation indices).
        namespace AlphaEquation
        {
            constexpr uint32_t ADD = 0;
            constexpr uint32_t SUBTRACT = 1;
            constexpr uint32_t REVERSE_SUBTRACT = 2;
            constexpr uint32_t MAX = 3;
            constexpr uint32_t MIN = 4;
            constexpr uint32_t DARKEN = 5;
        }

        constexpr bool IsFloatTextureFormat(bgfx::TextureFormat::Enum format)
        {
            switch (format)
            {
                case bgfx::TextureFormat::R16F:
                case bgfx::TextureFormat::RG16F:
                case bgfx::TextureFormat::RGBA16F:
                case bgfx::TextureFormat::R32F:
                case bgfx::TextureFormat::RG32F:
                case bgfx::TextureFormat::RGBA32F:
                case bgfx::TextureFormat::RGB9E5F:
                case bgfx::TextureFormat::RG11B10F:
                case bgfx::TextureFormat::D16F:
                case bgfx::TextureFormat::D24F:
                case bgfx::TextureFormat::D32F:
                    return true;
                default:
                    return false;
            }
        }

        void FlipImage(gsl::span<uint8_t> image, uint32_t height)
        {
            const size_t rowPitch{image.size() / height};

            // Allocate one scratch row per flip without retaining peak readback size.
            std::vector<uint8_t> buffer(rowPitch);
            for (size_t row = 0; row < height / 2; row++)
            {
                uint8_t* frontPtr{image.data() + (row * rowPitch)};
                uint8_t* backPtr{image.data() + ((height - row - 1) * rowPitch)};

                std::memcpy(buffer.data(), frontPtr, rowPitch);
                std::memcpy(frontPtr, backPtr, rowPitch);
                std::memcpy(backPtr, buffer.data(), rowPitch);
            }
        }

        gsl::span<const uint8_t> GetArrayBufferViewData(const Napi::Value& value, const char* methodName)
        {
            if (value.IsTypedArray())
            {
                const auto view{value.As<Napi::TypedArray>()};
                return {static_cast<const uint8_t*>(view.ArrayBuffer().Data()) + view.ByteOffset(), view.ByteLength()};
            }

            if (value.IsDataView())
            {
                // Chakra's napi_get_dataview_info rejects DataViews constructed in JavaScript. Reading the
                // standard properties works across all supported engines.
                const auto view{value.As<Napi::Object>()};
                const auto bufferValue{view.Get("buffer")};
                if (!bufferValue.IsArrayBuffer())
                {
                    throw Napi::TypeError::New(value.Env(), std::string{methodName} + " received a DataView without an ArrayBuffer");
                }

                const auto buffer{bufferValue.As<Napi::ArrayBuffer>()};
                const auto byteOffset{static_cast<size_t>(view.Get("byteOffset").As<Napi::Number>().Int64Value())};
                const auto byteLength{static_cast<size_t>(view.Get("byteLength").As<Napi::Number>().Int64Value())};
                if (byteOffset > buffer.ByteLength() || byteLength > buffer.ByteLength() - byteOffset)
                {
                    throw Napi::RangeError::New(value.Env(), std::string{methodName} + " received a DataView outside its ArrayBuffer");
                }

                return {static_cast<const uint8_t*>(buffer.Data()) + byteOffset, byteLength};
            }

            throw Napi::TypeError::New(value.Env(), std::string{methodName} + " data must be null, undefined, a TypedArray, or a DataView");
        }

        // WebGL ignores trailing upload bytes and accepts RGB sources for formats stored as RGBA.
        // Widen tightly packed RGB data with an opaque alpha when necessary.
        gsl::span<const uint8_t> ResolveRawUpload(gsl::span<const uint8_t> data, uint64_t requiredSize, uint64_t texelCount,
            bgfx::TextureFormat::Enum format, std::vector<uint8_t>& storage)
        {
            if (requiredSize != 0 && data.size() >= requiredSize)
            {
                return data.first(static_cast<size_t>(requiredSize));
            }

            uint32_t componentBytes{0};
            uint32_t alpha{0};
            switch (format)
            {
                case bgfx::TextureFormat::RGBA8:
                    componentBytes = sizeof(uint8_t);
                    alpha = UINT8_MAX;
                    break;
                case bgfx::TextureFormat::RGBA8S:
                    componentBytes = sizeof(int8_t);
                    alpha = INT8_MAX;
                    break;
                case bgfx::TextureFormat::RGBA8I:
                case bgfx::TextureFormat::RGBA8U:
                    componentBytes = sizeof(uint8_t);
                    alpha = 1;
                    break;
                case bgfx::TextureFormat::RGBA16:
                    componentBytes = sizeof(uint16_t);
                    alpha = UINT16_MAX;
                    break;
                case bgfx::TextureFormat::RGBA16S:
                    componentBytes = sizeof(int16_t);
                    alpha = INT16_MAX;
                    break;
                case bgfx::TextureFormat::RGBA16F:
                    componentBytes = sizeof(uint16_t);
                    alpha = HALF_FLOAT_ONE_BITS;
                    break;
                case bgfx::TextureFormat::RGBA16I:
                case bgfx::TextureFormat::RGBA16U:
                    componentBytes = sizeof(uint16_t);
                    alpha = 1;
                    break;
                case bgfx::TextureFormat::RGBA32F:
                    componentBytes = sizeof(float);
                    alpha = FLOAT_ONE_BITS;
                    break;
                case bgfx::TextureFormat::RGBA32I:
                case bgfx::TextureFormat::RGBA32U:
                    componentBytes = sizeof(uint32_t);
                    alpha = 1;
                    break;
                default:
                    return {};
            }

            if (texelCount == 0 || data.size() != texelCount * RGB_COMPONENT_COUNT * componentBytes || texelCount * RGBA_COMPONENT_COUNT * componentBytes != requiredSize)
            {
                return {};
            }

            storage.resize(static_cast<size_t>(requiredSize));
            const size_t rgbBytes{RGB_COMPONENT_COUNT * componentBytes};
            for (size_t texel = 0; texel < texelCount; ++texel)
            {
                uint8_t* destination{storage.data() + texel * RGBA_COMPONENT_COUNT * componentBytes};
                std::memcpy(destination, data.data() + texel * rgbBytes, rgbBytes);
                std::memcpy(destination + rgbBytes, &alpha, componentBytes);
            }
            return storage;
        }

        // Builds the mip levels after firstLevel from a full level like gl.generateMipmap, which box-filters
        // linear values (bimg's mip generator applies a gamma curve). Calls uploadLevel(level, width, height, bytes, size).
        template<typename UploadLevelT>
        void GenerateBoxFilteredMips(Napi::Env env, bimg::TextureFormat::Enum format, uint32_t width, uint32_t height, const uint8_t* data,
            uint8_t firstLevel, uint8_t numMips, UploadLevelT&& uploadLevel)
        {
            auto& allocator{Graphics::DeviceContext::GetDefaultAllocator()};
            using ImagePtr = std::unique_ptr<bimg::ImageContainer, decltype(&bimg::imageFree)>;
            ImagePtr source{bimg::imageAlloc(&allocator, format, static_cast<uint16_t>(width), static_cast<uint16_t>(height), 0, 1, false, false, data), bimg::imageFree};
            ImagePtr converted{source ? bimg::imageConvert(&allocator, bimg::TextureFormat::RGBA32F, *source, false) : nullptr, bimg::imageFree};
            if (!converted)
            {
                throw Napi::Error::New(env, std::string{"Cannot generate mips for format "} + bimg::getName(format));
            }

            const float* levelSource{static_cast<const float*>(converted->m_data)};
            std::vector<float> levelTexels;
            uint32_t levelWidth{width};
            uint32_t levelHeight{height};
            for (uint8_t level = static_cast<uint8_t>(firstLevel + 1); level < numMips; ++level)
            {
                const uint32_t nextWidth{std::max(1u, levelWidth >> 1)};
                const uint32_t nextHeight{std::max(1u, levelHeight >> 1)};
                std::vector<float> next(static_cast<size_t>(nextWidth) * nextHeight * RGBA_COMPONENT_COUNT);
                for (uint32_t row = 0; row < nextHeight; ++row)
                {
                    for (uint32_t column = 0; column < nextWidth; ++column)
                    {
                        const double sourceX0{static_cast<double>(column) * levelWidth / nextWidth};
                        const double sourceX1{static_cast<double>(column + 1) * levelWidth / nextWidth};
                        const double sourceY0{static_cast<double>(row) * levelHeight / nextHeight};
                        const double sourceY1{static_cast<double>(row + 1) * levelHeight / nextHeight};
                        const uint32_t firstX{static_cast<uint32_t>(std::floor(sourceX0))};
                        const uint32_t endX{std::min(levelWidth, static_cast<uint32_t>(std::ceil(sourceX1)))};
                        const uint32_t firstY{static_cast<uint32_t>(std::floor(sourceY0))};
                        const uint32_t endY{std::min(levelHeight, static_cast<uint32_t>(std::ceil(sourceY1)))};
                        for (uint32_t channel = 0; channel < RGBA_COMPONENT_COUNT; ++channel)
                        {
                            const auto at = [&](uint32_t sx, uint32_t sy) { return levelSource[(static_cast<size_t>(sy) * levelWidth + sx) * RGBA_COMPONENT_COUNT + channel]; };
                            float weightedValue{0.0f};
                            float totalWeight{0.0f};
                            for (uint32_t sourceY = firstY; sourceY < endY; ++sourceY)
                            {
                                const float yWeight{static_cast<float>(
                                    std::min(sourceY1, static_cast<double>(sourceY + 1)) - std::max(sourceY0, static_cast<double>(sourceY)))};
                                for (uint32_t sourceX = firstX; sourceX < endX; ++sourceX)
                                {
                                    const float xWeight{static_cast<float>(
                                        std::min(sourceX1, static_cast<double>(sourceX + 1)) - std::max(sourceX0, static_cast<double>(sourceX)))};
                                    const float weight{xWeight * yWeight};
                                    weightedValue += at(sourceX, sourceY) * weight;
                                    totalWeight += weight;
                                }
                            }
                            next[(static_cast<size_t>(row) * nextWidth + column) * RGBA_COMPONENT_COUNT + channel] = weightedValue / totalWeight;
                        }
                    }
                }
                levelTexels = std::move(next);
                levelSource = levelTexels.data();
                levelWidth = nextWidth;
                levelHeight = nextHeight;

                const auto levelSize{static_cast<uint32_t>(bimg::imageGetSize(nullptr, static_cast<uint16_t>(levelWidth), static_cast<uint16_t>(levelHeight), 1, false, false, 1, format))};
                std::vector<uint8_t> levelBytes(levelSize);
                if (!bimg::imageConvert(&allocator, levelBytes.data(), format, levelSource, bimg::TextureFormat::RGBA32F, levelWidth, levelHeight, 1))
                {
                    throw Napi::Error::New(env, std::string{"Cannot convert generated mips to format "} + bimg::getName(format));
                }
                uploadLevel(level, static_cast<uint16_t>(levelWidth), static_cast<uint16_t>(levelHeight), levelBytes.data(), levelSize);
            }
        }

#ifdef BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES
        constexpr size_t SPHERICAL_HARMONIC_COEFFICIENT_COUNT = 9;
        constexpr size_t SPHERICAL_POLYNOMIAL_COEFFICIENT_COUNT = 9;
        constexpr size_t SPHERICAL_POLYNOMIAL_VALUE_COUNT = SPHERICAL_POLYNOMIAL_COEFFICIENT_COUNT * RGB_COMPONENT_COUNT;
        constexpr uint32_t BITS_PER_BYTE = 8;

        static_assert(static_cast<bgfx::TextureFormat::Enum>(bimg::TextureFormat::Count) == bgfx::TextureFormat::Count);
        static_assert(static_cast<bgfx::TextureFormat::Enum>(bimg::TextureFormat::RGBA8) == bgfx::TextureFormat::RGBA8);
        static_assert(static_cast<bgfx::TextureFormat::Enum>(bimg::TextureFormat::RGB8) == bgfx::TextureFormat::RGB8);

        bgfx::TextureFormat::Enum Cast(bimg::TextureFormat::Enum format)
        {
            return static_cast<bgfx::TextureFormat::Enum>(format);
        }

        using TransformFn = void (*)(const uint8_t*, uint8_t*);
        void TransformImage(const bimg::ImageContainer* src, bimg::ImageContainer* dst, TransformFn transformFn)
        {
            const uint8_t* srcData{static_cast<const uint8_t*>(src->m_data)};
            const uint8_t srcBytesPerPixel{static_cast<uint8_t>(bimg::getBitsPerPixel(src->m_format) / BITS_PER_BYTE)};
            const uint8_t* srcDataEnd{srcData + src->m_size};

            uint8_t* dstData{static_cast<uint8_t*>(dst->m_data)};
            const uint8_t dstBytesPerPixel{static_cast<uint8_t>(bimg::getBitsPerPixel(dst->m_format) / BITS_PER_BYTE)};
            const uint8_t* dstDataEnd{dstData + dst->m_size};

            while (srcData < srcDataEnd && dstData < dstDataEnd)
            {
                transformFn(srcData, dstData);
                srcData += srcBytesPerPixel;
                dstData += dstBytesPerPixel;
            }
        }

        std::function<std::pair<uint32_t, uint32_t>(uint32_t x, uint32_t y)> GetPixelMapper(bimg::Orientation::Enum orientation, uint32_t width, uint32_t height)
        {
            // clang-format off
            switch (orientation)
            {
                case bimg::Orientation::R0: return [](uint32_t x, uint32_t y) { return std::make_pair(x, y); };
                case bimg::Orientation::R90: return [height](uint32_t x, uint32_t y) { return std::make_pair(height - y - 1, x); };
                case bimg::Orientation::R180: return [width, height](uint32_t x, uint32_t y) { return std::make_pair(width - x - 1, height - y - 1); };
                case bimg::Orientation::R270: return [width](uint32_t x, uint32_t y) { return std::make_pair(y, width - x - 1); };
                case bimg::Orientation::HFlip: return [width](uint32_t x, uint32_t y) { return std::make_pair(width - x - 1, y); };
                case bimg::Orientation::HFlipR90: return [width, height](uint32_t x, uint32_t y) { return std::make_pair(height - y - 1, width - x - 1); };
                case bimg::Orientation::HFlipR270: return [](uint32_t x, uint32_t y) { return std::make_pair(y, x); };
                case bimg::Orientation::VFlip: return [height](uint32_t x, uint32_t y) { return std::make_pair(x, height - y - 1); };
                default: throw std::runtime_error{"Unexpected image orientation."};
            }
            // clang-format on
        }

        using RGBA8ImageData = gsl::span<uint32_t>;
        void ReorientImage(RGBA8ImageData image, uint32_t& width, uint32_t& height, bimg::Orientation::Enum orientation)
        {
            if (orientation == bimg::Orientation::R0)
            {
                return;
            }
            if (orientation == bimg::Orientation::VFlip)
            {
                FlipImage(gsl::make_span(reinterpret_cast<uint8_t*>(image.data()), image.size_bytes()), height);
                return;
            }

            uint32_t newWidth = width;
            uint32_t newHeight = height;
            if (orientation == bimg::Orientation::R90 || orientation == bimg::Orientation::R270 || orientation == bimg::Orientation::HFlipR90 || orientation == bimg::Orientation::HFlipR270)
            {
                std::swap(newWidth, newHeight);
            }

            std::vector<uint32_t> buffer(image.size());
            auto mapPixel = GetPixelMapper(orientation, width, height);
            for (uint32_t y = 0; y < height; y++)
            {
                for (uint32_t x = 0; x < width; x++)
                {
                    const RGBA8ImageData::size_type index = y * width + x;
                    const std::pair<uint32_t, uint32_t> mappedPixel{mapPixel(x, y)};
                    const RGBA8ImageData::size_type newIndex = mappedPixel.second * newWidth + mappedPixel.first;
                    buffer[newIndex] = image[index];
                }
            }

            std::memcpy(image.data(), buffer.data(), image.size_bytes());
            width = newWidth;
            height = newHeight;
        }

        uint32_t ReadLittleEndianUint32(gsl::span<const uint8_t> data, size_t offset)
        {
            if (offset + sizeof(uint32_t) > data.size())
            {
                return 0;
            }

            return static_cast<uint32_t>(data[offset]) |
                   static_cast<uint32_t>(data[offset + 1]) << 8 |
                   static_cast<uint32_t>(data[offset + 2]) << 16 |
                   static_cast<uint32_t>(data[offset + 3]) << 24;
        }

        uint8_t GetDdsAuthoredMipCount(gsl::span<const uint8_t> data)
        {
            constexpr uint32_t DdsMagic{0x20534444};
            constexpr uint32_t DdsCapsMipmap{0x400000};
            constexpr size_t DdsMipCountOffset{28};
            constexpr size_t DdsCapsOffset{108};

            if (ReadLittleEndianUint32(data, 0) != DdsMagic)
            {
                return 0;
            }

            const uint32_t mipCount{(ReadLittleEndianUint32(data, DdsCapsOffset) & DdsCapsMipmap) != 0
                                        ? std::max(1u, ReadLittleEndianUint32(data, DdsMipCountOffset))
                                        : 1u};
            return static_cast<uint8_t>(std::min<uint32_t>(mipCount, UINT8_MAX));
        }

        bimg::ImageContainer* ParseImage(bx::AllocatorI& allocator, gsl::span<uint8_t> data, uint8_t* authoredMipCount = nullptr)
        {
            const uint8_t ddsAuthoredMipCount{GetDdsAuthoredMipCount(data)};
            // ErrorIgnore makes imageParse return nullptr for invalid images instead of asserting.
            bx::ErrorIgnore parseError;
            bimg::ImageContainer* image{bimg::imageParse(&allocator, data.data(), static_cast<uint32_t>(data.size()), bimg::TextureFormat::Count, &parseError)};
            if (image == nullptr)
            {
                throw std::runtime_error{"Failed to parse image."};
            }

            image = Graphics::Require2DImage(image);
            if (image == nullptr)
            {
                throw std::runtime_error{"Image is not a single 2D image."};
            }

            image = Graphics::NormalizePngImage(allocator, image);
            if (image == nullptr)
            {
                throw std::runtime_error{"Failed to normalize PNG image."};
            }

            assert(image->m_offset == 0);

            if (authoredMipCount != nullptr)
            {
                *authoredMipCount = ddsAuthoredMipCount == 0
                                        ? image->m_numMips
                                        : std::min(ddsAuthoredMipCount, image->m_numMips);
            }

            if (image->m_format == bimg::TextureFormat::R8 ||
                image->m_format == bimg::TextureFormat::RG8)
            {
                static const TransformFn UnpackR8{[](const uint8_t* src, uint8_t* dst) { dst[0] = dst[1] = dst[2] = src[0]; dst[3] = 1; }};
                static const TransformFn UnpackRG8{[](const uint8_t* src, uint8_t* dst) { dst[0] = dst[1] = dst[2] = src[0]; dst[3] = src[1]; }};

                // bimg loads grayscale textures with and without alpha as R8 and RG8 respectively.
                // Unpack to RGB and RGBA such that RGB is the grayscale and the A is the alpha.
                bimg::ImageContainer* oldImage{image};
                image = bimg::imageAlloc(&allocator, bimg::TextureFormat::RGBA8, static_cast<uint16_t>(image->m_width), static_cast<uint16_t>(image->m_height), /*depth*/ 0, 1, false, false);
                TransformImage(oldImage, image, oldImage->m_format == bimg::TextureFormat::R8 ? UnpackR8 : UnpackRG8);
                bimg::imageFree(oldImage);
            }

            // If the image has a non-zero orientation (e.g. via jpeg metadata), take this into account by updating the orientation of the underlying image data.
            if (image->m_orientation != bimg::Orientation::R0)
            {
                // Convert from RGB8 to RGBA8.
                if (image->m_format == bimg::TextureFormat::RGB8)
                {
                    bimg::ImageContainer* oldImage{image};
                    image = bimg::imageConvert(&allocator, bimg::TextureFormat::RGBA8, *image, false);
                    image->m_orientation = oldImage->m_orientation;
                    bimg::imageFree(oldImage);
                }

                // If the image is RGBA8, update the image data according to the orientation.
                // Other formats could be handled in the future, but this should at least cover jpeg images.
                if (image->m_format == bimg::TextureFormat::RGBA8)
                {
                    assert(bimg::getBitsPerPixel(image->m_format) == sizeof(uint32_t) * BITS_PER_BYTE);
                    ReorientImage(gsl::make_span(static_cast<uint32_t*>(image->m_data), image->m_size / sizeof(uint32_t)), image->m_width, image->m_height, image->m_orientation);
                }
            }

            return image;
        }

        std::array<float, 16> DecodeBcSnormBlock(const uint8_t* data)
        {
            const auto endpoint = [](uint8_t value) {
                return std::max(-127, static_cast<int32_t>(static_cast<int8_t>(value)));
            };
            const int32_t endpoint0{endpoint(data[0])};
            const int32_t endpoint1{endpoint(data[1])};
            std::array<int32_t, 8> palette{endpoint0, endpoint1};
            if (endpoint0 > endpoint1)
            {
                for (int32_t index = 1; index <= 6; ++index)
                {
                    palette[index + 1] = ((7 - index) * endpoint0 + index * endpoint1) / 7;
                }
            }
            else
            {
                for (int32_t index = 1; index <= 4; ++index)
                {
                    palette[index + 1] = ((5 - index) * endpoint0 + index * endpoint1) / 5;
                }
                palette[6] = -127;
                palette[7] = 127;
            }

            uint64_t indices{};
            for (uint32_t byte = 0; byte < 6; ++byte)
            {
                indices |= static_cast<uint64_t>(data[byte + 2]) << (byte * BITS_PER_BYTE);
            }

            std::array<float, 16> decoded{};
            for (uint32_t texel = 0; texel < decoded.size(); ++texel)
            {
                decoded[texel] = static_cast<float>(palette[(indices >> (texel * 3)) & 7]) / 127.0f;
            }
            return decoded;
        }

        void DecodeCompressedSnormMip(
            bx::AllocatorI& allocator,
            bimg::TextureFormat::Enum format,
            const bimg::ImageMip& source,
            const bimg::ImageMip& destination)
        {
            const uint32_t width{destination.m_width};
            const uint32_t height{destination.m_height};
            float* output{const_cast<float*>(reinterpret_cast<const float*>(destination.m_data))};

            if (format == bimg::TextureFormat::BC4S || format == bimg::TextureFormat::BC5S)
            {
                const uint32_t blocksWide{(width + 3) / 4};
                const uint32_t blocksHigh{(height + 3) / 4};
                const uint32_t blockSize{format == bimg::TextureFormat::BC4S ? 8u : 16u};
                const auto* input{static_cast<const uint8_t*>(source.m_data)};
                for (uint32_t blockY = 0; blockY < blocksHigh; ++blockY)
                {
                    for (uint32_t blockX = 0; blockX < blocksWide; ++blockX)
                    {
                        const uint8_t* block{input + (blockY * blocksWide + blockX) * blockSize};
                        const auto red{DecodeBcSnormBlock(block)};
                        const auto green{format == bimg::TextureFormat::BC5S
                                             ? DecodeBcSnormBlock(block + 8)
                                             : std::array<float, 16>{}};
                        for (uint32_t localY = 0; localY < 4; ++localY)
                        {
                            const uint32_t y{blockY * 4 + localY};
                            if (y >= height)
                            {
                                continue;
                            }
                            for (uint32_t localX = 0; localX < 4; ++localX)
                            {
                                const uint32_t x{blockX * 4 + localX};
                                if (x >= width)
                                {
                                    continue;
                                }
                                const uint32_t blockTexel{localY * 4 + localX};
                                float* pixel{output + (y * width + x) * RGBA_COMPONENT_COUNT};
                                pixel[0] = red[blockTexel];
                                pixel[1] = green[blockTexel];
                                pixel[2] = 0.0f;
                                pixel[3] = 1.0f;
                            }
                        }
                    }
                }
                return;
            }

            std::vector<uint8_t> rgba8(static_cast<size_t>(width) * height * RGBA_COMPONENT_COUNT);
            bimg::imageDecodeToRgba8(&allocator, rgba8.data(), source.m_data, width, height, width * RGBA_COMPONENT_COUNT, format);
            const bimg::ImageBlockInfo& blockInfo{bimg::getBlockInfo(format)};
            const std::array<uint8_t, RGBA_COMPONENT_COUNT> channelBits{
                blockInfo.rBits, blockInfo.gBits, blockInfo.bBits, blockInfo.aBits};
            for (size_t texel = 0; texel < static_cast<size_t>(width) * height; ++texel)
            {
                for (size_t channel = 0; channel < RGB_COMPONENT_COUNT; ++channel)
                {
                    output[texel * RGBA_COMPONENT_COUNT + channel] = channelBits[channel] == 0
                                                                         ? 0.0f
                                                                         : static_cast<float>(rgba8[texel * RGBA_COMPONENT_COUNT + channel]) * (2.0f / 255.0f) - 1.0f;
                }
                output[texel * RGBA_COMPONENT_COUNT + 3] = 1.0f;
            }
        }

        bimg::ImageContainer* ConvertCompressedSnormImage(
            bx::AllocatorI& allocator,
            const bimg::ImageContainer& image,
            bool convertMips)
        {
            const uint8_t mipCount{convertMips ? image.m_numMips : uint8_t{1}};
            bimg::ImageContainer* converted{bimg::imageAlloc(&allocator, bimg::TextureFormat::RGBA32F,
                static_cast<uint16_t>(image.m_width), static_cast<uint16_t>(image.m_height), 0, 1, false, mipCount > 1)};
            if (converted == nullptr)
            {
                return nullptr;
            }

            converted->m_numMips = mipCount;
            converted->m_orientation = image.m_orientation;
            converted->m_parser = image.m_parser;
            converted->m_hasAlpha = image.m_hasAlpha;
            converted->m_srgb = image.m_srgb;
            for (uint8_t mip = 0; mip < mipCount; ++mip)
            {
                bimg::ImageMip sourceMip{};
                bimg::ImageMip destinationMip{};
                if (!bimg::imageGetRawData(image, 0, mip, image.m_data, image.m_size, sourceMip) ||
                    !bimg::imageGetRawData(*converted, 0, mip, converted->m_data, converted->m_size, destinationMip))
                {
                    bimg::imageFree(converted);
                    return nullptr;
                }
                DecodeCompressedSnormMip(allocator, image.m_format, sourceMip, destinationMip);
            }
            return converted;
        }

        // Consumes image and returns it converted to dstFormat, or throws.
        bimg::ImageContainer* ConvertImage(bx::AllocatorI& allocator, bimg::ImageContainer* image, bimg::TextureFormat::Enum dstFormat, bool convertMips, const char* purpose)
        {
            const bimg::TextureFormat::Enum srcFormat{image->m_format};
            const bimg::ImageBlockInfo& blockInfo{bimg::getBlockInfo(srcFormat)};
            const bool compressedSnorm{bimg::isCompressed(srcFormat) &&
                                       bx::EncodingType::Enum(blockInfo.encoding) == bx::EncodingType::Snorm};
            bimg::ImageContainer* converted{dstFormat == bimg::TextureFormat::RGBA32F && compressedSnorm
                                                ? ConvertCompressedSnormImage(allocator, *image, convertMips)
                                                : bimg::imageConvert(&allocator, dstFormat, *image, convertMips)};
            bimg::imageFree(image);

            if (converted == nullptr)
            {
                throw std::runtime_error{std::string{"Failed to convert "} + bimg::getName(srcFormat) + " image to " +
                                         bimg::getName(dstFormat) + " for " + purpose + "."};
            }

            return converted;
        }

        bimg::ImageContainer* CompletePartialMipChain(
            bx::AllocatorI& allocator,
            bimg::ImageContainer* image,
            uint8_t authoredMipCount,
            bool srgb)
        {
            const uint8_t fullMipCount{image->m_numMips};
            if (authoredMipCount == 0 || authoredMipCount >= fullMipCount)
            {
                return image;
            }

            if (image->m_format != bimg::TextureFormat::RGBA8 &&
                image->m_format != bimg::TextureFormat::RGBA32F)
            {
                const bimg::ImageBlockInfo& blockInfo{bimg::getBlockInfo(image->m_format)};
                const bool highPrecision{bimg::isFloat(image->m_format) ||
                                         bx::EncodingType::Enum(blockInfo.encoding) == bx::EncodingType::Snorm ||
                                         blockInfo.rBits > 8 || blockInfo.gBits > 8 || blockInfo.bBits > 8 || blockInfo.aBits > 8};

                image->m_numMips = authoredMipCount;
                image = ConvertImage(allocator, image,
                    highPrecision ? bimg::TextureFormat::RGBA32F : bimg::TextureFormat::RGBA8,
                    true, "completing a partial mip chain");
                image->m_numMips = fullMipCount;
            }

            bimg::ImageMip lastAuthoredMip{};
            if (!bimg::imageGetRawData(*image, 0, authoredMipCount - 1, image->m_data, image->m_size, lastAuthoredMip))
            {
                throw std::runtime_error{"Failed to get the last authored mip for partial mip-chain generation."};
            }

            bimg::ImageContainer* source{bimg::imageAlloc(&allocator, image->m_format,
                static_cast<uint16_t>(lastAuthoredMip.m_width), static_cast<uint16_t>(lastAuthoredMip.m_height),
                0, 1, false, false, lastAuthoredMip.m_data)};
            if (source == nullptr)
            {
                throw std::runtime_error{"Failed to allocate the source for partial mip-chain generation."};
            }
            bimg::ImageContainer* generated{bimg::imageGenerateMips(&allocator, *source, srgb)};
            bimg::imageFree(source);
            if (generated == nullptr)
            {
                throw std::runtime_error{"Failed to generate missing image mips."};
            }

            uint8_t destinationMip{authoredMipCount};
            for (uint8_t generatedMip = 1;
                generatedMip < generated->m_numMips && destinationMip < fullMipCount;
                ++generatedMip, ++destinationMip)
            {
                bimg::ImageMip sourceMip{};
                bimg::ImageMip destination{};
                if (!bimg::imageGetRawData(*generated, 0, generatedMip, generated->m_data, generated->m_size, sourceMip) ||
                    !bimg::imageGetRawData(*image, 0, destinationMip, image->m_data, image->m_size, destination))
                {
                    bimg::imageFree(generated);
                    throw std::runtime_error{"Failed to access generated image mips."};
                }
                if (sourceMip.m_size != destination.m_size)
                {
                    bimg::imageFree(generated);
                    throw std::runtime_error{"Generated image mip has an unexpected size."};
                }
                std::memcpy(const_cast<uint8_t*>(destination.m_data), sourceMip.m_data, destination.m_size);
            }
            if (destinationMip != fullMipCount)
            {
                bimg::imageFree(generated);
                throw std::runtime_error{"Failed to generate a complete image mip chain."};
            }
            bimg::imageFree(generated);
            return image;
        }

        // Returns a non-null image, or throws if any conversion step fails. Throwing rather than
        // returning null keeps every caller safe by default: the async load paths run inside arcana
        // tasks, which capture the exception and route it to their JavaScript onError callback,
        // and the one synchronous caller translates it into a Napi::Error. Returning null instead
        // would be silently dereferenced by LoadTextureFromImage / LoadCubeTextureFromImages.
        bimg::ImageContainer* PrepareImage(
            bx::AllocatorI& allocator,
            bimg::ImageContainer* image,
            bool invertY,
            bool srgb,
            bool generateMips,
            uint8_t authoredMipCount = 0)
        {
            // Any bgfx format can reach this point: raw texture uploads pass whatever format the
            // JavaScript side requested (e.g. R32F, RG8, RG16, R16S, B5G6R5), and DDS/KTX files
            // arrive with their own (possibly block-compressed) mip chain.
            assert(!bimg::isVolume(*image));
            assert(image->m_numLayers == 1);
            assert(image->m_cubeMap == false);

            image = CompletePartialMipChain(allocator, image, authoredMipCount, srgb);

            // Image data is upright, (0, 0) is the top-left texel. Flip it when the requested
            // orientation doesn't match the renderer's texture origin.
            if (bgfx::getCaps()->originBottomLeft ? invertY : !invertY)
            {
                if (bimg::isCompressed(image->m_format))
                {
                    // Block-compressed rows can't be flipped in place, decode first.
                    const bimg::ImageBlockInfo& blockInfo{bimg::getBlockInfo(image->m_format)};
                    const bool preserveSignedOrFloat{bimg::isFloat(image->m_format) ||
                                                     bx::EncodingType::Enum(blockInfo.encoding) == bx::EncodingType::Snorm};
                    image = ConvertImage(allocator, image,
                        preserveSignedOrFloat ? bimg::TextureFormat::RGBA32F : bimg::TextureFormat::RGBA8,
                        true, "flipping");
                }

                for (uint8_t mip = 0; mip < image->m_numMips; ++mip)
                {
                    bimg::ImageMip imageMip{};
                    if (!bimg::imageGetRawData(*image, 0, mip, image->m_data, image->m_size, imageMip))
                    {
                        throw std::runtime_error{std::string{"Failed to get mip "} + std::to_string(mip) + " of " +
                                                 bimg::getName(image->m_format) + " image for flipping."};
                    }

                    FlipImage({const_cast<uint8_t*>(imageMip.m_data), imageMip.m_size}, imageMip.m_height);
                }
            }

            if (srgb && !bgfx::isTextureValid(1, false, 1, Cast(image->m_format), BGFX_TEXTURE_SRGB))
            {
                image = ConvertImage(allocator, image, bimg::TextureFormat::RGBA8, true, "sRGB upload");
                assert(bgfx::isTextureValid(1, false, 1, Cast(image->m_format), BGFX_TEXTURE_SRGB));
            }

            if (generateMips && image->m_numMips == 1)
            {
                // bimg::imageGenerateMips only supports RGBA8 and RGBA32F source data; for any
                // other format it returns NULL. Convert first so mip generation (and the
                // subsequent GPU upload) succeeds. Float formats and formats with more than 8 bits
                // per channel (e.g. R32F, RG16, R16S) are promoted to RGBA32F to preserve range;
                // everything else - including RG8, RGB8, BGRA8, B5G6R5 and block-compressed formats
                // such as BC1/DXT1 - is decoded to RGBA8. Images that already carry a mip chain
                // (DDS/KTX) keep it.
                if (image->m_format != bimg::TextureFormat::RGBA8 &&
                    image->m_format != bimg::TextureFormat::RGBA32F)
                {
                    const bimg::ImageBlockInfo& blockInfo{bimg::getBlockInfo(image->m_format)};
                    const bool highPrecision{bimg::isFloat(image->m_format) ||
                                             bx::EncodingType::Enum(blockInfo.encoding) == bx::EncodingType::Snorm ||
                                             blockInfo.rBits > 8 || blockInfo.gBits > 8 || blockInfo.bBits > 8 || blockInfo.aBits > 8};

                    image = ConvertImage(allocator, image, highPrecision ? bimg::TextureFormat::RGBA32F : bimg::TextureFormat::RGBA8, false, "mip generation");
                }

                bimg::ImageContainer* oldImage{image};
                image = bimg::imageGenerateMips(&allocator, *image, srgb);
                bimg::imageFree(oldImage);

                if (image == nullptr)
                {
                    throw std::runtime_error{"Failed to generate mips for image."};
                }
            }

            return image;
        }

        void LoadTextureFromImage(Graphics::Texture* texture, bimg::ImageContainer* image, bool srgb)
        {
            if (texture->IsValid())
            {
                if (texture->Width() != image->m_width || texture->Height() != image->m_height)
                {
                    throw std::runtime_error{"Cannot update texture from image of different size"};
                }
            }
            else
            {
                uint64_t flags = srgb ? BGFX_TEXTURE_SRGB : BGFX_TEXTURE_NONE;
                texture->Create2D(static_cast<uint16_t>(image->m_width), static_cast<uint16_t>(image->m_height), (image->m_numMips > 1), 1, Cast(image->m_format), flags);
            }

            for (uint8_t mip = 0, numMips = image->m_numMips; mip < numMips; ++mip)
            {
                bimg::ImageMip imageMip{};
                if (bimg::imageGetRawData(*image, 0, mip, image->m_data, image->m_size, imageMip))
                {
                    bgfx::ReleaseFn releaseFn{};
                    if (mip == image->m_numMips - 1)
                    {
                        releaseFn = [](void*, void* userData) {
                            bimg::imageFree(static_cast<bimg::ImageContainer*>(userData));
                        };
                    }

                    const bgfx::Memory* mem{bgfx::makeRef(imageMip.m_data, imageMip.m_size, releaseFn, image)};
                    texture->Update2D(0, mip, 0, 0, static_cast<uint16_t>(imageMip.m_width), static_cast<uint16_t>(imageMip.m_height), mem);
                }
            }
        }

        void LoadCubeTextureFromImages(Graphics::Texture* texture, std::vector<bimg::ImageContainer*>& images, bool srgb)
        {
            const bimg::ImageContainer* firstImage{images.front()};
            assert(firstImage->m_width == firstImage->m_height);
            uint32_t size{firstImage->m_width};

            if (texture->IsValid())
            {
                if (texture->Width() != size || texture->Height() != size)
                {
                    throw std::runtime_error{"Cannot update texture from image of different size"};
                }
            }
            else
            {
                bool hasMips = images.size() > CUBE_FACE_COUNT || firstImage->m_numMips > 1;
                bgfx::TextureFormat::Enum format = Cast(firstImage->m_format);
                uint64_t flags = srgb ? BGFX_TEXTURE_SRGB : BGFX_TEXTURE_NONE;
                texture->CreateCube(static_cast<uint16_t>(size), hasMips, 1, format, flags);
            }

            if (images.size() > CUBE_FACE_COUNT)
            {
                assert(images.size() % CUBE_FACE_COUNT == 0);
                const uint8_t numMips{static_cast<uint8_t>(images.size() / CUBE_FACE_COUNT)};
                for (uint8_t side = 0; side < CUBE_FACE_COUNT; ++side)
                {
                    for (uint8_t mip = 0; mip < numMips; ++mip)
                    {
                        bimg::ImageContainer* image{images[(side * numMips) + mip]};

                        if (bgfx::getCaps()->originBottomLeft)
                        {
                            FlipImage({static_cast<uint8_t*>(image->m_data), image->m_size}, image->m_height);
                        }

                        bgfx::ReleaseFn releaseFn{[](void*, void* userData) {
                            bimg::imageFree(static_cast<bimg::ImageContainer*>(userData));
                        }};

                        const bgfx::Memory* mem{bgfx::makeRef(image->m_data, image->m_size, releaseFn, image)};
                        texture->UpdateCube(0, side, mip, 0, 0, static_cast<uint16_t>(image->m_width), static_cast<uint16_t>(image->m_height), mem);
                    }
                }
            }
            else
            {
                for (uint8_t side = 0; side < CUBE_FACE_COUNT; ++side)
                {
                    bimg::ImageContainer* image{images[side]};
                    for (uint8_t mip = 0, numMips = image->m_numMips; mip < numMips; ++mip)
                    {
                        bimg::ImageMip imageMip{};
                        if (bimg::imageGetRawData(*image, 0, mip, image->m_data, image->m_size, imageMip))
                        {
                            if (bgfx::getCaps()->originBottomLeft)
                            {
                                FlipImage({const_cast<uint8_t*>(imageMip.m_data), imageMip.m_size}, imageMip.m_height);
                            }

                            bgfx::ReleaseFn releaseFn{};
                            if (mip == image->m_numMips - 1)
                            {
                                releaseFn = [](void*, void* userData) {
                                    bimg::imageFree(static_cast<bimg::ImageContainer*>(userData));
                                };
                            }

                            const bgfx::Memory* mem{bgfx::makeRef(imageMip.m_data, imageMip.m_size, releaseFn, image)};
                            texture->UpdateCube(0, side, mip, 0, 0, static_cast<uint16_t>(imageMip.m_width), static_cast<uint16_t>(imageMip.m_height), mem);
                        }
                    }
                }
            }
        }
        // Parse a single self-contained cubemap container (e.g. .dds / .ktx /
        // .ktx2) that already holds all six faces and their mip chain. bimg
        // decodes these natively, so there is no need to split into six images
        // on the JS side. Unlike ParseImage (which targets single-face 2D images
        // and asserts !m_cubeMap), this keeps the container as-is.
        bimg::ImageContainer* ParseCubeImage(bx::AllocatorI& allocator, gsl::span<uint8_t> data)
        {
            bx::ErrorIgnore parseError;
            bimg::ImageContainer* image{bimg::imageParse(&allocator, data.data(), static_cast<uint32_t>(data.size()), bimg::TextureFormat::Count, &parseError)};
            if (image == nullptr)
            {
                throw std::runtime_error{"Failed to parse cube image."};
            }

            if (!image->m_cubeMap)
            {
                bimg::imageFree(image);
                throw std::runtime_error{"Image is not a cubemap."};
            }

            return image;
        }

        // Port of Babylon.js CubeMapToSphericalPolynomialTools.ConvertCubeMapToSphericalPolynomial.
        // Prefiltered .dds environments need diffuse-IBL spherical harmonics, which Babylon's WebGL
        // path computes on the CPU from the top-mip faces. The native engine cannot read cube faces
        // back from the GPU (_readTexturePixels throws for cube faces), so we compute the harmonics
        // here from the bimg-decoded top mip. Returns the 9x3 polynomial coefficients in
        // SphericalPolynomial.FromArray order: x, y, z, xx, yy, zz, yz, zx, xy.
        std::array<float, SPHERICAL_POLYNOMIAL_VALUE_COUNT> ComputeCubeSphericalPolynomial(bx::AllocatorI& allocator, bimg::ImageContainer* image)
        {
            std::array<float, SPHERICAL_POLYNOMIAL_VALUE_COUNT> result{};

            bimg::ImageContainer* f32{bimg::imageConvert(&allocator, bimg::TextureFormat::RGBA32F, *image, false)};
            if (f32 == nullptr)
            {
                return result;
            }

            const uint32_t size{f32->m_width};
            constexpr double pi{3.14159265358979323846};

            // Face orientations matching Babylon's _FileFaces, indexed by bimg cube side order
            // (+X, -X, +Y, -Y, +Z, -Z): worldAxisForNormal, worldAxisForFileX, worldAxisForFileY.
            struct FaceAxes
            {
                double n[RGB_COMPONENT_COUNT];
                double fx[RGB_COMPONENT_COUNT];
                double fy[RGB_COMPONENT_COUNT];
            };
            static const FaceAxes faces[CUBE_FACE_COUNT] = {
                {{1, 0, 0}, {0, 0, -1}, {0, -1, 0}},  // +X right
                {{-1, 0, 0}, {0, 0, 1}, {0, -1, 0}},  // -X left
                {{0, 1, 0}, {1, 0, 0}, {0, 0, 1}},    // +Y up
                {{0, -1, 0}, {1, 0, 0}, {0, 0, -1}},  // -Y down
                {{0, 0, 1}, {1, 0, 0}, {0, -1, 0}},   // +Z front
                {{0, 0, -1}, {-1, 0, 0}, {0, -1, 0}}, // -Z back
            };

            const double shConst[SPHERICAL_HARMONIC_COEFFICIENT_COUNT] = {
                std::sqrt(1.0 / (4.0 * pi)),
                -std::sqrt(3.0 / (4.0 * pi)),
                std::sqrt(3.0 / (4.0 * pi)),
                -std::sqrt(3.0 / (4.0 * pi)),
                std::sqrt(15.0 / (4.0 * pi)),
                -std::sqrt(15.0 / (4.0 * pi)),
                std::sqrt(5.0 / (16.0 * pi)),
                -std::sqrt(15.0 / (4.0 * pi)),
                std::sqrt(15.0 / (16.0 * pi)),
            };
            const double cosKernel[SPHERICAL_HARMONIC_COEFFICIENT_COUNT] = {pi, 2.0 * pi / 3.0, 2.0 * pi / 3.0, 2.0 * pi / 3.0, pi / 4.0, pi / 4.0, pi / 4.0, pi / 4.0, pi / 4.0};

            const auto areaElement = [](double x, double y) { return std::atan2(x * y, std::sqrt(x * x + y * y + 1.0)); };

            double sh[SPHERICAL_HARMONIC_COEFFICIENT_COUNT][RGB_COMPONENT_COUNT] = {};
            double totalSolidAngle{0.0};

            const double du{2.0 / static_cast<double>(size)};
            const double halfTexel{0.5 * du};
            const double minUV{halfTexel - 1.0};
            const double maxHdri{4096.0};

            for (uint16_t side = 0; side < CUBE_FACE_COUNT; ++side)
            {
                bimg::ImageMip mip{};
                if (!bimg::imageGetRawData(*f32, side, 0, f32->m_data, f32->m_size, mip))
                {
                    continue;
                }

                const float* data{reinterpret_cast<const float*>(mip.m_data)};
                const FaceAxes& f{faces[side]};

                double v{minUV};
                for (uint32_t y = 0; y < size; ++y)
                {
                    double u{minUV};
                    for (uint32_t x = 0; x < size; ++x)
                    {
                        double dir[RGB_COMPONENT_COUNT] = {
                            f.fx[0] * u + f.fy[0] * v + f.n[0],
                            f.fx[1] * u + f.fy[1] * v + f.n[1],
                            f.fx[2] * u + f.fy[2] * v + f.n[2],
                        };
                        const double len{std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2])};
                        dir[0] /= len;
                        dir[1] /= len;
                        dir[2] /= len;

                        const double deltaSolidAngle{
                            areaElement(u - halfTexel, v - halfTexel) -
                            areaElement(u - halfTexel, v + halfTexel) -
                            areaElement(u + halfTexel, v - halfTexel) +
                            areaElement(u + halfTexel, v + halfTexel)};

                        const size_t idx{(static_cast<size_t>(y) * size + x) * RGBA_COMPONENT_COUNT};
                        double rgb[RGB_COMPONENT_COUNT] = {data[idx + 0], data[idx + 1], data[idx + 2]};
                        for (size_t c = 0; c < RGB_COMPONENT_COUNT; ++c)
                        {
                            if (std::isnan(rgb[c]))
                            {
                                rgb[c] = 0.0;
                            }
                            rgb[c] = rgb[c] < 0.0 ? 0.0 : (rgb[c] > maxHdri ? maxHdri : rgb[c]);
                        }

                        const double trig[SPHERICAL_HARMONIC_COEFFICIENT_COUNT] = {
                            1.0,
                            dir[1],
                            dir[2],
                            dir[0],
                            dir[0] * dir[1],
                            dir[1] * dir[2],
                            3.0 * dir[2] * dir[2] - 1.0,
                            dir[0] * dir[2],
                            dir[0] * dir[0] - dir[1] * dir[1],
                        };
                        for (size_t lm = 0; lm < SPHERICAL_HARMONIC_COEFFICIENT_COUNT; ++lm)
                        {
                            const double basis{shConst[lm] * trig[lm] * deltaSolidAngle};
                            sh[lm][0] += rgb[0] * basis;
                            sh[lm][1] += rgb[1] * basis;
                            sh[lm][2] += rgb[2] * basis;
                        }
                        totalSolidAngle += deltaSolidAngle;
                        u += du;
                    }
                    v += du;
                }
            }

            bimg::imageFree(f32);

            if (totalSolidAngle <= 0.0)
            {
                return result;
            }

            // scaleInPlace(correction) + convertIncidentRadianceToIrradiance + convertIrradianceToLambertianRadiance.
            const double correction{(4.0 * pi) / totalSolidAngle};
            for (size_t lm = 0; lm < SPHERICAL_HARMONIC_COEFFICIENT_COUNT; ++lm)
            {
                const double scale{correction * cosKernel[lm] / pi};
                sh[lm][0] *= scale;
                sh[lm][1] *= scale;
                sh[lm][2] *= scale;
            }

            // SphericalPolynomial.FromHarmonics (updateFromHarmonics then *1/pi).
            for (size_t c = 0; c < RGB_COMPONENT_COUNT; ++c)
            {
                const double l00{sh[0][c]}, l1_1{sh[1][c]}, l10{sh[2][c]}, l11{sh[3][c]};
                const double l2_2{sh[4][c]}, l2_1{sh[5][c]}, l20{sh[6][c]}, l21{sh[7][c]}, l22{sh[8][c]};
                const double invPi{1.0 / pi};
                result[0 * RGB_COMPONENT_COUNT + c] = static_cast<float>(-1.02333 * l11 * invPi);                                     // x
                result[1 * RGB_COMPONENT_COUNT + c] = static_cast<float>(-1.02333 * l1_1 * invPi);                                    // y
                result[2 * RGB_COMPONENT_COUNT + c] = static_cast<float>(1.02333 * l10 * invPi);                                      // z
                result[3 * RGB_COMPONENT_COUNT + c] = static_cast<float>((0.886277 * l00 - 0.247708 * l20 + 0.429043 * l22) * invPi); // xx
                result[4 * RGB_COMPONENT_COUNT + c] = static_cast<float>((0.886277 * l00 - 0.247708 * l20 - 0.429043 * l22) * invPi); // yy
                result[5 * RGB_COMPONENT_COUNT + c] = static_cast<float>((0.886277 * l00 + 0.495417 * l20) * invPi);                  // zz
                result[6 * RGB_COMPONENT_COUNT + c] = static_cast<float>(-0.858086 * l2_1 * invPi);                                   // yz
                result[7 * RGB_COMPONENT_COUNT + c] = static_cast<float>(-0.858086 * l21 * invPi);                                    // zx
                result[8 * RGB_COMPONENT_COUNT + c] = static_cast<float>(0.858086 * l2_2 * invPi);                                    // xy
            }

            return result;
        }

        void LoadCubeTextureFromContainer(Graphics::Texture* texture, bimg::ImageContainer* image, bool srgb)
        {
            assert(image->m_cubeMap);
            assert(image->m_width == image->m_height);
            const uint32_t size{image->m_width};

            if (texture->IsValid())
            {
                if (texture->Width() != size || texture->Height() != size)
                {
                    bimg::imageFree(image);
                    throw std::runtime_error{"Cannot update texture from image of different size"};
                }
            }
            else
            {
                const bool hasMips{image->m_numMips > 1};
                const bgfx::TextureFormat::Enum format{Cast(image->m_format)};
                const uint64_t flags{srgb ? BGFX_TEXTURE_SRGB : BGFX_TEXTURE_NONE};
                texture->CreateCube(static_cast<uint16_t>(size), hasMips, 1, format, flags);
            }

            // Every (side, mip) view points into the single container's backing
            // store, so the allocation is released exactly once, after bgfx has
            // consumed the final upload.
            const uint8_t numMips{static_cast<uint8_t>(image->m_numMips)};
            for (uint8_t side = 0; side < CUBE_FACE_COUNT; ++side)
            {
                for (uint8_t mip = 0; mip < numMips; ++mip)
                {
                    bimg::ImageMip imageMip{};
                    if (bimg::imageGetRawData(*image, side, mip, image->m_data, image->m_size, imageMip))
                    {
                        bgfx::ReleaseFn releaseFn{};
                        if (side == LAST_CUBE_FACE && mip == numMips - 1)
                        {
                            releaseFn = [](void*, void* userData) {
                                bimg::imageFree(static_cast<bimg::ImageContainer*>(userData));
                            };
                        }

                        const bgfx::Memory* mem{bgfx::makeRef(imageMip.m_data, imageMip.m_size, releaseFn, image)};
                        texture->UpdateCube(0, side, mip, 0, 0, static_cast<uint16_t>(imageMip.m_width), static_cast<uint16_t>(imageMip.m_height), mem);
                    }
                }
            }
        }
#endif // BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES

        auto RenderTargetSamplesToBgfxRtFlag(uint32_t renderTargetSamples)
        {
            switch (static_cast<RenderTargetSampleCount>(renderTargetSamples))
            {
                case RenderTargetSampleCount::X2:
                    return BGFX_TEXTURE_RT_MSAA_X2;
                case RenderTargetSampleCount::X4:
                    return BGFX_TEXTURE_RT_MSAA_X4;
                case RenderTargetSampleCount::X8:
                    return BGFX_TEXTURE_RT_MSAA_X8;
                case RenderTargetSampleCount::X16:
                    return BGFX_TEXTURE_RT_MSAA_X16;
            }

            return BGFX_TEXTURE_RT;
        }

        constexpr bool RequiresPrimitiveExpansion(uint32_t fillMode)
        {
            return fillMode == static_cast<uint32_t>(PrimitiveModeExpansion::Mode::LineLoop) || fillMode == static_cast<uint32_t>(PrimitiveModeExpansion::Mode::TriangleFan);
        }

        using CommandFunctionPointerT = void (NativeEngine::*)(NativeDataStream::Reader&);
    }

    void BABYLON_API NativeEngine::Initialize(Napi::Env env)
    {
        Napi::HandleScope scope{env};

        auto limits = bgfx::getCaps()->limits;

        Napi::Function func = DefineClass(
            env,
            JS_CLASS_NAME,
            {
                // This must match the version in nativeEngine.ts
                StaticValue("PROTOCOL_VERSION", Napi::Number::From(env, NATIVE_ENGINE_PROTOCOL_VERSION)),

                StaticValue("CAPS_LIMITS_MAX_TEXTURE_SIZE", Napi::Number::From(env, MaxTextureSize())),
                StaticValue("CAPS_LIMITS_MAX_TEXTURE_LAYERS", Napi::Number::From(env, limits.maxTextureLayers)),
                StaticValue("CAPS_ORIGIN_BOTTOM_LEFT", Napi::Boolean::From(env, bgfx::getCaps()->originBottomLeft)),
                // Renderers known to clear integer color attachments with integer values and never blend them.
                StaticValue("CAPS_INTEGER_COLOR_ATTACHMENTS", Napi::Boolean::From(env, [] {
                    switch (bgfx::getRendererType())
                    {
                        case bgfx::RendererType::Vulkan:
                            // bgfx disables blending only on the integer attachments, so the attachment blend
                            // states differ, which Vulkan allows only with the independentBlend feature.
                            return 0 != (bgfx::getCaps()->supported & BGFX_CAPS_BLEND_INDEPENDENT);
                        case bgfx::RendererType::Direct3D11:
                        case bgfx::RendererType::Direct3D12:
                        case bgfx::RendererType::Metal:
                        case bgfx::RendererType::OpenGL:
                        case bgfx::RendererType::OpenGLES:
                            return true;
                        default:
                            return false;
                    }
                }())),

                StaticValue("TEXTURE_NEAREST_NEAREST", Napi::Number::From(env, TextureSampling::NEAREST_NEAREST)),
                StaticValue("TEXTURE_LINEAR_LINEAR", Napi::Number::From(env, TextureSampling::LINEAR_LINEAR)),
                StaticValue("TEXTURE_LINEAR_LINEAR_MIPLINEAR", Napi::Number::From(env, TextureSampling::LINEAR_LINEAR_MIPLINEAR)),
                StaticValue("TEXTURE_NEAREST_NEAREST_MIPNEAREST", Napi::Number::From(env, TextureSampling::NEAREST_NEAREST_MIPNEAREST)),
                StaticValue("TEXTURE_NEAREST_LINEAR_MIPNEAREST", Napi::Number::From(env, TextureSampling::NEAREST_LINEAR_MIPNEAREST)),
                StaticValue("TEXTURE_NEAREST_LINEAR_MIPLINEAR", Napi::Number::From(env, TextureSampling::NEAREST_LINEAR_MIPLINEAR)),
                StaticValue("TEXTURE_NEAREST_LINEAR", Napi::Number::From(env, TextureSampling::NEAREST_LINEAR)),
                StaticValue("TEXTURE_NEAREST_NEAREST_MIPLINEAR", Napi::Number::From(env, TextureSampling::NEAREST_NEAREST_MIPLINEAR)),
                StaticValue("TEXTURE_LINEAR_NEAREST_MIPNEAREST", Napi::Number::From(env, TextureSampling::LINEAR_NEAREST_MIPNEAREST)),
                StaticValue("TEXTURE_LINEAR_NEAREST_MIPLINEAR", Napi::Number::From(env, TextureSampling::LINEAR_NEAREST_MIPLINEAR)),
                StaticValue("TEXTURE_LINEAR_LINEAR_MIPNEAREST", Napi::Number::From(env, TextureSampling::LINEAR_LINEAR_MIPNEAREST)),
                StaticValue("TEXTURE_LINEAR_NEAREST", Napi::Number::From(env, TextureSampling::LINEAR_NEAREST)),

                StaticValue("DEPTH_TEST_LESS", Napi::Number::From(env, BGFX_STATE_DEPTH_TEST_LESS)),
                StaticValue("DEPTH_TEST_LEQUAL", Napi::Number::From(env, BGFX_STATE_DEPTH_TEST_LEQUAL)),
                StaticValue("DEPTH_TEST_EQUAL", Napi::Number::From(env, BGFX_STATE_DEPTH_TEST_EQUAL)),
                StaticValue("DEPTH_TEST_GEQUAL", Napi::Number::From(env, BGFX_STATE_DEPTH_TEST_GEQUAL)),
                StaticValue("DEPTH_TEST_GREATER", Napi::Number::From(env, BGFX_STATE_DEPTH_TEST_GREATER)),
                StaticValue("DEPTH_TEST_NOTEQUAL", Napi::Number::From(env, BGFX_STATE_DEPTH_TEST_NOTEQUAL)),
                StaticValue("DEPTH_TEST_NEVER", Napi::Number::From(env, BGFX_STATE_DEPTH_TEST_NEVER)),
                StaticValue("DEPTH_TEST_ALWAYS", Napi::Number::From(env, BGFX_STATE_DEPTH_TEST_ALWAYS)),

                StaticValue("CLEAR_FLAG_COLOR", Napi::Number::From(env, BGFX_CLEAR_COLOR)),
                StaticValue("CLEAR_FLAG_DEPTH", Napi::Number::From(env, BGFX_CLEAR_DEPTH)),
                StaticValue("CLEAR_FLAG_STENCIL", Napi::Number::From(env, BGFX_CLEAR_STENCIL)),

                StaticValue("ADDRESS_MODE_WRAP", Napi::Number::From(env, 0)),
                StaticValue("ADDRESS_MODE_MIRROR", Napi::Number::From(env, BGFX_SAMPLER_U_MIRROR)),
                StaticValue("ADDRESS_MODE_CLAMP", Napi::Number::From(env, BGFX_SAMPLER_U_CLAMP)),
                StaticValue("ADDRESS_MODE_BORDER", Napi::Number::From(env, BGFX_SAMPLER_U_BORDER)),
                StaticValue("ADDRESS_MODE_MIRROR_ONCE", Napi::Number::From(env, BGFX_SAMPLER_U_MIRROR)),

                StaticValue("TEXTURE_FORMAT_BC1", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::BC1))),
                StaticValue("TEXTURE_FORMAT_BC2", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::BC2))),
                StaticValue("TEXTURE_FORMAT_BC3", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::BC3))),
                StaticValue("TEXTURE_FORMAT_BC4", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::BC4))),
                StaticValue("TEXTURE_FORMAT_BC5", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::BC5))),
                StaticValue("TEXTURE_FORMAT_BC6H", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::BC6H))),
                StaticValue("TEXTURE_FORMAT_BC7", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::BC7))),
                StaticValue("TEXTURE_FORMAT_ETC1", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::ETC1))),
                StaticValue("TEXTURE_FORMAT_ETC2", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::ETC2))),
                StaticValue("TEXTURE_FORMAT_ETC2A", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::ETC2A))),
                StaticValue("TEXTURE_FORMAT_ETC2A1", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::ETC2A1))),
                StaticValue("TEXTURE_FORMAT_PTC12", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::PTC12))),
                StaticValue("TEXTURE_FORMAT_PTC14", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::PTC14))),
                StaticValue("TEXTURE_FORMAT_PTC12A", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::PTC12A))),
                StaticValue("TEXTURE_FORMAT_PTC14A", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::PTC14A))),
                StaticValue("TEXTURE_FORMAT_PTC22", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::PTC22))),
                StaticValue("TEXTURE_FORMAT_PTC24", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::PTC24))),
                StaticValue("TEXTURE_FORMAT_ATC", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::ATC))),
                StaticValue("TEXTURE_FORMAT_ATCE", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::ATCE))),
                StaticValue("TEXTURE_FORMAT_ATCI", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::ATCI))),
                StaticValue("TEXTURE_FORMAT_ASTC4x4", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::ASTC4x4))),
                StaticValue("TEXTURE_FORMAT_ASTC5x4", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::ASTC5x4))),
                StaticValue("TEXTURE_FORMAT_ASTC5x5", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::ASTC5x5))),
                StaticValue("TEXTURE_FORMAT_ASTC6x5", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::ASTC6x5))),
                StaticValue("TEXTURE_FORMAT_ASTC6x6", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::ASTC6x6))),
                StaticValue("TEXTURE_FORMAT_ASTC8x5", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::ASTC8x5))),
                StaticValue("TEXTURE_FORMAT_ASTC8x6", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::ASTC8x6))),
                StaticValue("TEXTURE_FORMAT_ASTC8x8", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::ASTC8x8))),
                StaticValue("TEXTURE_FORMAT_ASTC10x5", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::ASTC10x5))),
                StaticValue("TEXTURE_FORMAT_ASTC10x6", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::ASTC10x6))),
                StaticValue("TEXTURE_FORMAT_ASTC10x8", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::ASTC10x8))),
                StaticValue("TEXTURE_FORMAT_ASTC10x10", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::ASTC10x10))),
                StaticValue("TEXTURE_FORMAT_ASTC12x10", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::ASTC12x10))),
                StaticValue("TEXTURE_FORMAT_ASTC12x12", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::ASTC12x12))),

                StaticValue("TEXTURE_FORMAT_R1", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::R1))),
                StaticValue("TEXTURE_FORMAT_A8", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::A8))),
                StaticValue("TEXTURE_FORMAT_R8", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::R8))),
                StaticValue("TEXTURE_FORMAT_R8I", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::R8I))),
                StaticValue("TEXTURE_FORMAT_R8U", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::R8U))),
                StaticValue("TEXTURE_FORMAT_R8S", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::R8S))),
                StaticValue("TEXTURE_FORMAT_R16", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::R16))),
                StaticValue("TEXTURE_FORMAT_R16I", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::R16I))),
                StaticValue("TEXTURE_FORMAT_R16U", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::R16U))),
                StaticValue("TEXTURE_FORMAT_R16F", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::R16F))),
                StaticValue("TEXTURE_FORMAT_R16S", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::R16S))),
                StaticValue("TEXTURE_FORMAT_R32I", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::R32I))),
                StaticValue("TEXTURE_FORMAT_R32U", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::R32U))),
                StaticValue("TEXTURE_FORMAT_R32F", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::R32F))),
                StaticValue("TEXTURE_FORMAT_RG8", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RG8))),
                StaticValue("TEXTURE_FORMAT_RG8I", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RG8I))),
                StaticValue("TEXTURE_FORMAT_RG8U", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RG8U))),
                StaticValue("TEXTURE_FORMAT_RG8S", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RG8S))),
                StaticValue("TEXTURE_FORMAT_RG16", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RG16))),
                StaticValue("TEXTURE_FORMAT_RG16I", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RG16I))),
                StaticValue("TEXTURE_FORMAT_RG16U", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RG16U))),
                StaticValue("TEXTURE_FORMAT_RG16F", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RG16F))),
                StaticValue("TEXTURE_FORMAT_RG16S", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RG16S))),
                StaticValue("TEXTURE_FORMAT_RG32I", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RG32I))),
                StaticValue("TEXTURE_FORMAT_RG32U", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RG32U))),
                StaticValue("TEXTURE_FORMAT_RG32F", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RG32F))),
                StaticValue("TEXTURE_FORMAT_RGB8", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RGB8))),
                StaticValue("TEXTURE_FORMAT_RGB8I", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RGB8I))),
                StaticValue("TEXTURE_FORMAT_RGB8U", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RGB8U))),
                StaticValue("TEXTURE_FORMAT_RGB8S", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RGB8S))),
                StaticValue("TEXTURE_FORMAT_RGB9E5F", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RGB9E5F))),
                StaticValue("TEXTURE_FORMAT_BGRA8", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::BGRA8))),
                StaticValue("TEXTURE_FORMAT_RGBA8", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RGBA8))),
                StaticValue("TEXTURE_FORMAT_RGBA8I", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RGBA8I))),
                StaticValue("TEXTURE_FORMAT_RGBA8U", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RGBA8U))),
                StaticValue("TEXTURE_FORMAT_RGBA8S", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RGBA8S))),
                StaticValue("TEXTURE_FORMAT_RGBA16", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RGBA16))),
                StaticValue("TEXTURE_FORMAT_RGBA16I", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RGBA16I))),
                StaticValue("TEXTURE_FORMAT_RGBA16U", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RGBA16U))),
                StaticValue("TEXTURE_FORMAT_RGBA16F", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RGBA16F))),
                StaticValue("TEXTURE_FORMAT_RGBA16S", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RGBA16S))),
                StaticValue("TEXTURE_FORMAT_RGBA32I", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RGBA32I))),
                StaticValue("TEXTURE_FORMAT_RGBA32U", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RGBA32U))),
                StaticValue("TEXTURE_FORMAT_RGBA32F", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RGBA32F))),
                StaticValue("TEXTURE_FORMAT_B5G6R5", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::B5G6R5))),
                StaticValue("TEXTURE_FORMAT_R5G6B5", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::R5G6B5))),
                StaticValue("TEXTURE_FORMAT_BGRA4", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::BGRA4))),
                StaticValue("TEXTURE_FORMAT_RGBA4", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RGBA4))),
                StaticValue("TEXTURE_FORMAT_BGR5A1", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::BGR5A1))),
                StaticValue("TEXTURE_FORMAT_RGB5A1", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RGB5A1))),
                StaticValue("TEXTURE_FORMAT_RGB10A2", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RGB10A2))),
                StaticValue("TEXTURE_FORMAT_RG11B10F", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::RG11B10F))),

                StaticValue("TEXTURE_FORMAT_D16", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::D16))),
                StaticValue("TEXTURE_FORMAT_D24", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::D24))),
                StaticValue("TEXTURE_FORMAT_D24S8", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::D24S8))),
                StaticValue("TEXTURE_FORMAT_D32", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::D32))),
                StaticValue("TEXTURE_FORMAT_D16F", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::D16F))),
                StaticValue("TEXTURE_FORMAT_D24F", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::D24F))),
                StaticValue("TEXTURE_FORMAT_D32F", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::D32F))),
                StaticValue("TEXTURE_FORMAT_D0S8", Napi::Number::From(env, static_cast<uint32_t>(bgfx::TextureFormat::D0S8))),

                StaticValue("ATTRIB_TYPE_INT8", Napi::Number::From(env, static_cast<uint32_t>(bgfx::AttribType::Int8))),
                StaticValue("ATTRIB_TYPE_UINT8", Napi::Number::From(env, static_cast<uint32_t>(bgfx::AttribType::Uint8))),
                StaticValue("ATTRIB_TYPE_INT16", Napi::Number::From(env, static_cast<uint32_t>(bgfx::AttribType::Int16))),
                StaticValue("ATTRIB_TYPE_UINT16", Napi::Number::From(env, static_cast<uint32_t>(bgfx::AttribType::Uint16))),
                StaticValue("ATTRIB_TYPE_FLOAT", Napi::Number::From(env, static_cast<uint32_t>(bgfx::AttribType::Float))),

                StaticValue("ALPHA_DISABLE", Napi::Number::From(env, AlphaMode::DISABLE)),
                StaticValue("ALPHA_ADD", Napi::Number::From(env, AlphaMode::ADD)),
                StaticValue("ALPHA_COMBINE", Napi::Number::From(env, AlphaMode::COMBINE)),
                StaticValue("ALPHA_SUBTRACT", Napi::Number::From(env, AlphaMode::SUBTRACT)),
                StaticValue("ALPHA_MULTIPLY", Napi::Number::From(env, AlphaMode::MULTIPLY)),
                StaticValue("ALPHA_MAXIMIZED", Napi::Number::From(env, AlphaMode::MAXIMIZED)),
                StaticValue("ALPHA_ONEONE", Napi::Number::From(env, AlphaMode::ONEONE)),
                StaticValue("ALPHA_ONEONE_ONEONE", Napi::Number::From(env, AlphaMode::ONEONE_ONEONE)),
                StaticValue("ALPHA_LAYER_ACCUMULATE", Napi::Number::From(env, AlphaMode::LAYER_ACCUMULATE)),
                StaticValue("ALPHA_PREMULTIPLIED", Napi::Number::From(env, AlphaMode::PREMULTIPLIED)),
                StaticValue("ALPHA_PREMULTIPLIED_PORTERDUFF", Napi::Number::From(env, AlphaMode::PREMULTIPLIED_PORTERDUFF)),
                StaticValue("ALPHA_INTERPOLATE", Napi::Number::From(env, AlphaMode::INTERPOLATE)),
                StaticValue("ALPHA_SCREENMODE", Napi::Number::From(env, AlphaMode::SCREENMODE)),
                StaticValue("ALPHA_REPLACE_COLOR", Napi::Number::From(env, AlphaMode::REPLACE_COLOR)),

                StaticValue("ALPHA_EQUATION_ADD", Napi::Number::From(env, AlphaEquation::ADD)),
                StaticValue("ALPHA_EQUATION_SUBTRACT", Napi::Number::From(env, AlphaEquation::SUBTRACT)),
                StaticValue("ALPHA_EQUATION_REVERSE_SUBTRACT", Napi::Number::From(env, AlphaEquation::REVERSE_SUBTRACT)),
                StaticValue("ALPHA_EQUATION_MAX", Napi::Number::From(env, AlphaEquation::MAX)),
                StaticValue("ALPHA_EQUATION_MIN", Napi::Number::From(env, AlphaEquation::MIN)),
                StaticValue("ALPHA_EQUATION_DARKEN", Napi::Number::From(env, AlphaEquation::DARKEN)),

                StaticValue("STENCIL_TEST_LESS", Napi::Number::From(env, BGFX_STENCIL_TEST_LESS)),
                StaticValue("STENCIL_TEST_LEQUAL", Napi::Number::From(env, BGFX_STENCIL_TEST_LEQUAL)),
                StaticValue("STENCIL_TEST_EQUAL", Napi::Number::From(env, BGFX_STENCIL_TEST_EQUAL)),
                StaticValue("STENCIL_TEST_GEQUAL", Napi::Number::From(env, BGFX_STENCIL_TEST_GEQUAL)),
                StaticValue("STENCIL_TEST_GREATER", Napi::Number::From(env, BGFX_STENCIL_TEST_GREATER)),
                StaticValue("STENCIL_TEST_NOTEQUAL", Napi::Number::From(env, BGFX_STENCIL_TEST_NOTEQUAL)),
                StaticValue("STENCIL_TEST_NEVER", Napi::Number::From(env, BGFX_STENCIL_TEST_NEVER)),
                StaticValue("STENCIL_TEST_ALWAYS", Napi::Number::From(env, BGFX_STENCIL_TEST_ALWAYS)),

                StaticValue("STENCIL_OP_FAIL_S_ZERO", Napi::Number::From(env, BGFX_STENCIL_OP_FAIL_S_ZERO)),
                StaticValue("STENCIL_OP_FAIL_S_KEEP", Napi::Number::From(env, BGFX_STENCIL_OP_FAIL_S_KEEP)),
                StaticValue("STENCIL_OP_FAIL_S_REPLACE", Napi::Number::From(env, BGFX_STENCIL_OP_FAIL_S_REPLACE)),
                StaticValue("STENCIL_OP_FAIL_S_INCR", Napi::Number::From(env, BGFX_STENCIL_OP_FAIL_S_INCR)),
                StaticValue("STENCIL_OP_FAIL_S_INCRSAT", Napi::Number::From(env, BGFX_STENCIL_OP_FAIL_S_INCRSAT)),
                StaticValue("STENCIL_OP_FAIL_S_DECR", Napi::Number::From(env, BGFX_STENCIL_OP_FAIL_S_DECR)),
                StaticValue("STENCIL_OP_FAIL_S_DECRSAT", Napi::Number::From(env, BGFX_STENCIL_OP_FAIL_S_DECRSAT)),
                StaticValue("STENCIL_OP_FAIL_S_INVERT", Napi::Number::From(env, BGFX_STENCIL_OP_FAIL_S_INVERT)),

                StaticValue("STENCIL_OP_FAIL_Z_ZERO", Napi::Number::From(env, BGFX_STENCIL_OP_FAIL_Z_ZERO)),
                StaticValue("STENCIL_OP_FAIL_Z_KEEP", Napi::Number::From(env, BGFX_STENCIL_OP_FAIL_Z_KEEP)),
                StaticValue("STENCIL_OP_FAIL_Z_REPLACE", Napi::Number::From(env, BGFX_STENCIL_OP_FAIL_Z_REPLACE)),
                StaticValue("STENCIL_OP_FAIL_Z_INCR", Napi::Number::From(env, BGFX_STENCIL_OP_FAIL_Z_INCR)),
                StaticValue("STENCIL_OP_FAIL_Z_INCRSAT", Napi::Number::From(env, BGFX_STENCIL_OP_FAIL_Z_INCRSAT)),
                StaticValue("STENCIL_OP_FAIL_Z_DECR", Napi::Number::From(env, BGFX_STENCIL_OP_FAIL_Z_DECR)),
                StaticValue("STENCIL_OP_FAIL_Z_DECRSAT", Napi::Number::From(env, BGFX_STENCIL_OP_FAIL_Z_DECRSAT)),
                StaticValue("STENCIL_OP_FAIL_Z_INVERT", Napi::Number::From(env, BGFX_STENCIL_OP_FAIL_Z_INVERT)),

                StaticValue("STENCIL_OP_PASS_Z_ZERO", Napi::Number::From(env, BGFX_STENCIL_OP_PASS_Z_ZERO)),
                StaticValue("STENCIL_OP_PASS_Z_KEEP", Napi::Number::From(env, BGFX_STENCIL_OP_PASS_Z_KEEP)),
                StaticValue("STENCIL_OP_PASS_Z_REPLACE", Napi::Number::From(env, BGFX_STENCIL_OP_PASS_Z_REPLACE)),
                StaticValue("STENCIL_OP_PASS_Z_INCR", Napi::Number::From(env, BGFX_STENCIL_OP_PASS_Z_INCR)),
                StaticValue("STENCIL_OP_PASS_Z_INCRSAT", Napi::Number::From(env, BGFX_STENCIL_OP_PASS_Z_INCRSAT)),
                StaticValue("STENCIL_OP_PASS_Z_DECR", Napi::Number::From(env, BGFX_STENCIL_OP_PASS_Z_DECR)),
                StaticValue("STENCIL_OP_PASS_Z_DECRSAT", Napi::Number::From(env, BGFX_STENCIL_OP_PASS_Z_DECRSAT)),
                StaticValue("STENCIL_OP_PASS_Z_INVERT", Napi::Number::From(env, BGFX_STENCIL_OP_PASS_Z_INVERT)),

                StaticValue("COMMAND_DELETEVERTEXARRAY", Napi::FunctionPointer::Create(env, &NativeEngine::DeleteVertexArray)),
                StaticValue("COMMAND_DELETEINDEXBUFFER", Napi::FunctionPointer::Create(env, &NativeEngine::DeleteIndexBuffer)),
                StaticValue("COMMAND_DELETEVERTEXBUFFER", Napi::FunctionPointer::Create(env, &NativeEngine::DeleteVertexBuffer)),
                StaticValue("COMMAND_SETPROGRAM", Napi::FunctionPointer::Create(env, &NativeEngine::SetProgram)),
                StaticValue("COMMAND_DELETEPROGRAM", Napi::FunctionPointer::Create(env, &NativeEngine::DeleteProgram)),
                StaticValue("COMMAND_SETMATRICES", Napi::FunctionPointer::Create(env, &NativeEngine::SetMatrices)),
                StaticValue("COMMAND_SETMATRIX", Napi::FunctionPointer::Create(env, &NativeEngine::SetMatrix)),
                StaticValue("COMMAND_SETMATRIX3X3", Napi::FunctionPointer::Create(env, &NativeEngine::SetMatrix3x3)),
                StaticValue("COMMAND_SETMATRIX2X2", Napi::FunctionPointer::Create(env, &NativeEngine::SetMatrix2x2)),
                StaticValue("COMMAND_SETINT", Napi::FunctionPointer::Create(env, &NativeEngine::SetInt)),
                StaticValue("COMMAND_SETINTARRAY", Napi::FunctionPointer::Create(env, &NativeEngine::SetIntArray)),
                StaticValue("COMMAND_SETINTARRAY2", Napi::FunctionPointer::Create(env, &NativeEngine::SetIntArray2)),
                StaticValue("COMMAND_SETINTARRAY3", Napi::FunctionPointer::Create(env, &NativeEngine::SetIntArray3)),
                StaticValue("COMMAND_SETINTARRAY4", Napi::FunctionPointer::Create(env, &NativeEngine::SetIntArray4)),
                StaticValue("COMMAND_SETFLOATARRAY", Napi::FunctionPointer::Create(env, &NativeEngine::SetFloatArray)),
                StaticValue("COMMAND_SETFLOATARRAY2", Napi::FunctionPointer::Create(env, &NativeEngine::SetFloatArray2)),
                StaticValue("COMMAND_SETFLOATARRAY3", Napi::FunctionPointer::Create(env, &NativeEngine::SetFloatArray3)),
                StaticValue("COMMAND_SETFLOATARRAY4", Napi::FunctionPointer::Create(env, &NativeEngine::SetFloatArray4)),
                StaticValue("COMMAND_SETTEXTURESAMPLING", Napi::FunctionPointer::Create(env, &NativeEngine::SetTextureSampling)),
                StaticValue("COMMAND_SETTEXTUREWRAPMODE", Napi::FunctionPointer::Create(env, &NativeEngine::SetTextureWrapMode)),
                StaticValue("COMMAND_SETTEXTUREANISOTROPICLEVEL", Napi::FunctionPointer::Create(env, &NativeEngine::SetTextureAnisotropicLevel)),
                StaticValue("COMMAND_SETTEXTURE", Napi::FunctionPointer::Create(env, &NativeEngine::SetTexture)),
                StaticValue("COMMAND_UNSETTEXTURE", Napi::FunctionPointer::Create(env, &NativeEngine::UnsetTexture)),
                StaticValue("COMMAND_DISCARDALLTEXTURES", Napi::FunctionPointer::Create(env, &NativeEngine::DiscardAllTextures)),
                StaticValue("COMMAND_DELETETEXTURE", Napi::FunctionPointer::Create(env, &NativeEngine::DeleteTexture)),
                StaticValue("COMMAND_BINDVERTEXARRAY", Napi::FunctionPointer::Create(env, &NativeEngine::BindVertexArray)),
                StaticValue("COMMAND_SETSTATE", Napi::FunctionPointer::Create(env, &NativeEngine::SetState)),
                StaticValue("COMMAND_SETZOFFSET", Napi::FunctionPointer::Create(env, &NativeEngine::SetZOffset)),
                StaticValue("COMMAND_SETZOFFSETUNITS", Napi::FunctionPointer::Create(env, &NativeEngine::SetZOffsetUnits)),
                StaticValue("COMMAND_SETDEPTHTEST", Napi::FunctionPointer::Create(env, &NativeEngine::SetDepthTest)),
                StaticValue("COMMAND_SETDEPTHWRITE", Napi::FunctionPointer::Create(env, &NativeEngine::SetDepthWrite)),
                StaticValue("COMMAND_SETCOLORWRITE", Napi::FunctionPointer::Create(env, &NativeEngine::SetColorWrite)),
                StaticValue("COMMAND_SETBLENDMODE", Napi::FunctionPointer::Create(env, &NativeEngine::SetBlendMode)),
                StaticValue("COMMAND_SETBLENDEQUATION", Napi::FunctionPointer::Create(env, &NativeEngine::SetBlendEquation)),
                StaticValue("COMMAND_SETALPHATOCOVERAGE", Napi::FunctionPointer::Create(env, &NativeEngine::SetAlphaToCoverage)),
                StaticValue("COMMAND_SETFLOAT", Napi::FunctionPointer::Create(env, &NativeEngine::SetFloat)),
                StaticValue("COMMAND_SETFLOAT2", Napi::FunctionPointer::Create(env, &NativeEngine::SetFloat2)),
                StaticValue("COMMAND_SETFLOAT3", Napi::FunctionPointer::Create(env, &NativeEngine::SetFloat3)),
                StaticValue("COMMAND_SETFLOAT4", Napi::FunctionPointer::Create(env, &NativeEngine::SetFloat4)),
                StaticValue("COMMAND_BINDFRAMEBUFFER", Napi::FunctionPointer::Create(env, &NativeEngine::BindFrameBuffer)),
                StaticValue("COMMAND_UNBINDFRAMEBUFFER", Napi::FunctionPointer::Create(env, &NativeEngine::UnbindFrameBuffer)),
                StaticValue("COMMAND_GENERATEMIPMAPS", Napi::FunctionPointer::Create(env, &NativeEngine::GenerateMipMaps)),
                StaticValue("COMMAND_DELETEFRAMEBUFFER", Napi::FunctionPointer::Create(env, &NativeEngine::DeleteFrameBuffer)),
                StaticValue("COMMAND_DRAWINDEXED", Napi::FunctionPointer::Create(env, &NativeEngine::DrawIndexed)),
                StaticValue("COMMAND_DRAWINDEXEDINSTANCED", Napi::FunctionPointer::Create(env, &NativeEngine::DrawIndexedInstanced)),
                StaticValue("COMMAND_DRAW", Napi::FunctionPointer::Create(env, &NativeEngine::Draw)),
                StaticValue("COMMAND_DRAWINSTANCED", Napi::FunctionPointer::Create(env, &NativeEngine::DrawInstanced)),
                StaticValue("COMMAND_DRAWTRANSFORMFEEDBACK", TransformFeedbackSupported() ? Napi::FunctionPointer::Create(env, &NativeEngine::DrawTransformFeedback) : env.Undefined()),
                StaticValue("COMMAND_CLEAR", Napi::FunctionPointer::Create(env, &NativeEngine::Clear)),
                StaticValue("COMMAND_CLEAR2", Napi::FunctionPointer::Create(env, &NativeEngine::Clear2)),
                // OR into the COMMAND_CLEAR2 attachment mask to clear integer attachments like WebGL clearAttachments().
                StaticValue("CLEAR_ATTACHMENTS_OPERATION", Napi::Number::From(env, CLEAR_ATTACHMENTS_OPERATION)),
                StaticValue("COMMAND_SETSTENCIL", Napi::FunctionPointer::Create(env, &NativeEngine::SetStencil)),
                StaticValue("COMMAND_SETSTENCIL2", Napi::FunctionPointer::Create(env, &NativeEngine::SetStencil2)),
                StaticValue("COMMAND_SETVIEWPORT", Napi::FunctionPointer::Create(env, &NativeEngine::SetViewPort)),
                StaticValue("COMMAND_SETSCISSOR", Napi::FunctionPointer::Create(env, &NativeEngine::SetScissor)),
                StaticValue("COMMAND_COPYTEXTURE", Napi::FunctionPointer::Create(env, &NativeEngine::CopyTexture)),

                InstanceValue("supportsPrimitiveModeExpansion", Napi::Boolean::From(env, true)),
                // bgfx resolves multisampled render targets into mipmapped storage before generating mips.
                InstanceValue("supportsMultisampledMipmaps", Napi::Boolean::From(env, true)),
                InstanceValue("supportsDynamicTextureMipMaps", Napi::Boolean::From(env, 0 != (bgfx::getCaps()->formats[bgfx::TextureFormat::RGBA8] & BGFX_CAPS_FORMAT_TEXTURE_MIP_AUTOGEN))),
                // There is no navigator.userAgent to sniff, so report mobile hosts explicitly.
                InstanceValue("isMobile", Napi::Boolean::From(env, BX_PLATFORM_ANDROID || BX_PLATFORM_IOS)),
                InstanceMethod("dispose", &NativeEngine::Dispose),
#ifdef BABYLON_NATIVE_NATIVEENGINE_TEST_HOOKS
                InstanceMethod("_disposeDrainTestSchedule", &NativeEngine::DisposeDrainTestSchedule),
#ifdef BABYLON_NATIVE_NATIVEENGINE_NAPI_REMOVE_WRAP_TEST_HOOK
                InstanceMethod("_textureContinuationTestArm", &NativeEngine::TextureContinuationTestArm),
#endif
#endif

                InstanceMethod("requestAnimationFrame", &NativeEngine::RequestAnimationFrame),

                InstanceMethod("createVertexArray", &NativeEngine::CreateVertexArray),

                InstanceMethod("createIndexBuffer", &NativeEngine::CreateIndexBuffer),
                InstanceMethod("recordIndexBuffer", &NativeEngine::RecordIndexBuffer),
                InstanceMethod("updateDynamicIndexBuffer", &NativeEngine::UpdateDynamicIndexBuffer),

                InstanceMethod("createVertexBuffer", &NativeEngine::CreateVertexBuffer),
                InstanceMethod("recordVertexBuffer", &NativeEngine::RecordVertexBuffer),
                InstanceMethod("updateDynamicVertexBuffer", &NativeEngine::UpdateDynamicVertexBuffer),
                InstanceMethod("readTransformFeedbackBuffer", &NativeEngine::ReadTransformFeedbackBuffer),

                InstanceMethod("createProgram", &NativeEngine::CreateProgram),
                InstanceMethod("createProgramAsync", &NativeEngine::CreateProgramAsync),
                InstanceMethod("getUniforms", &NativeEngine::GetUniforms),
                InstanceMethod("getAttributes", &NativeEngine::GetAttributes),

                InstanceMethod("createTexture", &NativeEngine::CreateTexture),
                InstanceMethod("initializeTexture", &NativeEngine::InitializeTexture),
                InstanceMethod("loadTexture", &NativeEngine::LoadTexture),
                InstanceMethod("loadRawTexture", &NativeEngine::LoadRawTexture),
                InstanceMethod("updateTextureData", &NativeEngine::UpdateTextureData),
                InstanceMethod("loadRawTexture2DArray", &NativeEngine::LoadRawTexture2DArray),
                InstanceMethod("loadRawTexture3D", &NativeEngine::LoadRawTexture3D),
                InstanceMethod("loadCubeTexture", &NativeEngine::LoadCubeTexture),
                InstanceMethod("loadCubeTextureWithMips", &NativeEngine::LoadCubeTextureWithMips),
                InstanceMethod("getTextureWidth", &NativeEngine::GetTextureWidth),
                InstanceMethod("getTextureHeight", &NativeEngine::GetTextureHeight),
                InstanceMethod("getTextureLayerCount", &NativeEngine::GetTextureLayerCount),
                InstanceMethod("setTextureComparisonFunction", &NativeEngine::SetTextureComparisonFunction),
                InstanceMethod("deleteTexture", &NativeEngine::DeleteTextureOld),
                InstanceMethod("readTexture", &NativeEngine::ReadTexture),
                InstanceMethod("readTexture2", &NativeEngine::ReadTexture2),

                InstanceMethod("createImageBitmap", &NativeEngine::CreateImageBitmap),
                InstanceMethod("resizeImageBitmap", &NativeEngine::ResizeImageBitmap),

                InstanceMethod("createFrameBuffer", &NativeEngine::CreateFrameBuffer),
                InstanceMethod("shareFrameBufferDepthStencil", &NativeEngine::ShareFrameBufferDepthStencil),
                InstanceMethod("createMultiFrameBuffer", &NativeEngine::CreateMultiFrameBuffer),

                InstanceMethod("getRenderWidth", &NativeEngine::GetRenderWidth),
                InstanceMethod("getRenderHeight", &NativeEngine::GetRenderHeight),
                InstanceMethod("getHardwareScalingLevel", &NativeEngine::GetHardwareScalingLevel),
                InstanceMethod("setHardwareScalingLevel", &NativeEngine::SetHardwareScalingLevel),

                InstanceMethod("setCommandDataStream", &NativeEngine::SetCommandDataStream),
                InstanceMethod("submitCommands", &NativeEngine::SubmitCommands),

                InstanceMethod("populateFrameStats", &NativeEngine::PopulateFrameStats),
                InstanceMethod("beginFrame", &NativeEngine::BeginFrame),
                InstanceMethod("endFrame", &NativeEngine::EndFrame),

                // setDeviceLostCallback is a deprecated alias. Prefer setRenderResetCallback.
                InstanceMethod("setRenderResetCallback", &NativeEngine::SetRenderResetCallback),
                InstanceMethod("setDeviceLostCallback", &NativeEngine::SetRenderResetCallback),

            });

        JsRuntime::NativeObject::GetFromJavaScript(env).Set(JS_CONSTRUCTOR_NAME, func);
    }

    NativeEngine::NativeEngine(const Napi::CallbackInfo& info)
        : NativeEngine(info, JsRuntime::GetFromJavaScript(info.Env()))
    {
    }

    NativeEngine::NativeEngine(const Napi::CallbackInfo& info, JsRuntime& runtime)
        : Napi::ObjectWrap<NativeEngine>{info}
        , m_cancellationSource{std::make_shared<arcana::cancellation_source>()}
        , m_runtime{runtime}
        , m_deviceContext{Graphics::DeviceContext::GetFromJavaScript(info.Env())}
        , m_runtimeScheduler{runtime}
        , m_instanceDataBufferPool{m_deviceContext}
        , m_defaultFrameBuffer{m_deviceContext, BGFX_INVALID_HANDLE, 0, 0, true, true, true}
        , m_boundFrameBuffer{&m_defaultFrameBuffer}
        , m_boundFrameBufferNeedsRebinding{m_deviceContext, m_cancellationSource, true}
        , m_defaultFrameBufferNeedsReset{m_deviceContext, m_cancellationSource, true}
    {
        if (!info[0].IsUndefined())
        {
            auto jsInfo = info[0].As<Napi::Object>();
            m_jsInfo.NonFloatVertexBuffers = jsInfo.Get("nonFloatVertexBuffers").As<Napi::Boolean>();
        }
    }

#ifdef BABYLON_NATIVE_NATIVEENGINE_TEST_HOOKS
    // Test-only state for _disposeDrainTestSchedule. The scheduled task stays in flight until the
    // test releases it, and Dispose on the scheduling engine records when its drain starts and returns.
    struct DisposeDrainTestState
    {
        std::mutex Mutex{};
        std::condition_variable Condition{};
        const NativeEngine* Engine{};
        bool TaskStarted{};
        bool TaskReleased{};
        bool TaskFinished{};
        bool DisposeStarted{};
        bool DisposeReturned{};
        bool TaskFinishedBeforeDisposeReturned{};
#ifdef BABYLON_NATIVE_NATIVEENGINE_NAPI_REMOVE_WRAP_TEST_HOOK
        const arcana::cancellation_source* TextureCancellationSource{};
        bool TextureContinuationArmed{};
        bool TextureContinuationStarted{};
        bool TextureContinuationReleased{};
        bool TextureContinuationDispatched{};
#endif
    };

    static DisposeDrainTestState& GetDisposeDrainTestState()
    {
        static DisposeDrainTestState state{};
        return state;
    }

    template<typename PredicateT>
    static bool WaitForDisposeDrainTestState(uint32_t timeoutMilliseconds, PredicateT predicate)
    {
        auto& state = GetDisposeDrainTestState();
        std::unique_lock lock{state.Mutex};
        return state.Condition.wait_for(lock, std::chrono::milliseconds{timeoutMilliseconds}, [&state, &predicate]() { return predicate(state); });
    }

    static void UpdateDisposeDrainTestState(const std::function<void(DisposeDrainTestState&)>& update)
    {
        auto& state = GetDisposeDrainTestState();
        {
            std::scoped_lock lock{state.Mutex};
            update(state);
        }
        state.Condition.notify_all();
    }
#endif

    NativeEngine::~NativeEngine()
    {
        Dispose();
    }

    void NativeEngine::Dispose()
    {
        m_deviceContext.SetRenderResetCallback(nullptr);

        m_cancellationSource->cancel();

#ifdef BABYLON_NATIVE_NATIVEENGINE_TEST_HOOKS
        bool disposeDrainTestEngine{};
        UpdateDisposeDrainTestState([this, &disposeDrainTestEngine](DisposeDrainTestState& state) {
            disposeDrainTestEngine = state.Engine == this;
            state.DisposeStarted = state.DisposeStarted || disposeDrainTestEngine;
        });
#endif

        // Cancellation doesn't stop work already running on a threadpool thread, so wait for
        // any in-flight graphics tasks to finish before teardown frees the resources they use.
        m_asyncTaskTracker->Wait();

#ifdef BABYLON_NATIVE_NATIVEENGINE_TEST_HOOKS
        if (disposeDrainTestEngine)
        {
            UpdateDisposeDrainTestState([](DisposeDrainTestState& state) {
                state.Engine = nullptr;
                state.DisposeReturned = true;
            });
        }
#endif
    }

    NativeEngine::AsyncTaskTracker::Scope::Scope(std::shared_ptr<AsyncTaskTracker> tracker)
        : m_tracker{std::move(tracker)}
    {
        std::lock_guard<std::mutex> lock{m_tracker->m_mutex};
        ++m_tracker->m_count;
    }

    NativeEngine::AsyncTaskTracker::Scope::~Scope()
    {
        {
            std::lock_guard<std::mutex> lock{m_tracker->m_mutex};
            --m_tracker->m_count;
        }
        m_tracker->m_condition.notify_all();
    }

    void NativeEngine::AsyncTaskTracker::Wait()
    {
        std::unique_lock<std::mutex> lock{m_mutex};
        m_condition.wait(lock, [this]() { return m_count == 0; });
    }

    std::shared_ptr<void> NativeEngine::TrackAsyncTask()
    {
        return std::make_shared<AsyncTaskTracker::Scope>(m_asyncTaskTracker);
    }

    void NativeEngine::Dispose(const Napi::CallbackInfo& /*info*/)
    {
        Dispose();
    }

    void NativeEngine::RequestAnimationFrame(const Napi::CallbackInfo& info)
    {
        auto callback{info[0].As<Napi::Function>()};

        m_requestAnimationFrameCallbacks.emplace_back(Napi::Persistent(callback));
        ScheduleRequestAnimationFrameCallbacks();
    }

    Napi::Value NativeEngine::CreateVertexArray(const Napi::CallbackInfo& info)
    {
        VertexArray* vertexArray = new VertexArray{m_deviceContext};
        return Napi::Pointer<VertexArray>::Create(info.Env(), vertexArray, Napi::NapiPointerDeleter(vertexArray));
    }

    void NativeEngine::DeleteVertexArray(NativeDataStream::Reader& data)
    {
        VertexArray* vertexArray = data.ReadPointer<VertexArray>();
        if (m_instanceRepacker != nullptr)
        {
            m_instanceRepacker->Forget(vertexArray);
        }
        vertexArray->Dispose();

        // Like WebGL's deleteVertexArray, deleting the bound vertex array unbinds it; the JS
        // pointer's finalizer may free it later, so the binding must not outlive the deletion.
        if (m_boundVertexArray == vertexArray)
        {
            m_boundVertexArray = nullptr;
        }
    }

    void NativeEngine::BindVertexArray(NativeDataStream::Reader& data)
    {
        m_boundVertexArray = data.ReadPointer<VertexArray>();
    }

    Napi::Value NativeEngine::CreateIndexBuffer(const Napi::CallbackInfo& info)
    {
        const Napi::ArrayBuffer dataBuffer = info[0].As<Napi::ArrayBuffer>();
        const uint32_t dataByteOffset = info[1].As<Napi::Number>().Uint32Value();
        const uint32_t dataByteLength = info[2].As<Napi::Number>().Uint32Value();
        const bool is32Bits = info[3].As<Napi::Boolean>().Value();
        const bool dynamic = info[4].As<Napi::Boolean>().Value();

        const uint16_t flags = (is32Bits ? BGFX_BUFFER_INDEX32 : 0);
        IndexBuffer* indexBuffer = new IndexBuffer{m_deviceContext, gsl::make_span(static_cast<uint8_t*>(dataBuffer.Data()) + dataByteOffset, dataByteLength), flags, dynamic};
        return Napi::Pointer<IndexBuffer>::Create(info.Env(), indexBuffer, Napi::NapiPointerDeleter(indexBuffer));
    }

    void NativeEngine::DeleteIndexBuffer(NativeDataStream::Reader& data)
    {
        data.ReadPointer<IndexBuffer>()->Dispose();
    }

    void NativeEngine::RecordIndexBuffer(const Napi::CallbackInfo& info)
    {
        VertexArray* vertexArray = info[0].As<Napi::Pointer<VertexArray>>().Get();
        IndexBuffer* indexBuffer = info[1].As<Napi::Pointer<IndexBuffer>>().Get();

        try
        {
            vertexArray->RecordIndexBuffer(indexBuffer);
        }
        catch (std::exception& ex)
        {
            JsConsoleLogger::LogError(info.Env(), ex.what());
        }
        catch (...)
        {
            JsConsoleLogger::LogError(info.Env(), "Failed to record index buffer");
        }
    }

    void NativeEngine::UpdateDynamicIndexBuffer(const Napi::CallbackInfo& info)
    {
        IndexBuffer* indexBuffer = info[0].As<Napi::Pointer<IndexBuffer>>().Get();
        const Napi::ArrayBuffer dataBuffer = info[1].As<Napi::ArrayBuffer>();
        const uint32_t dataByteOffset = info[2].As<Napi::Number>().Uint32Value();
        const uint32_t dataByteLength = info[3].As<Napi::Number>().Uint32Value();
        const uint32_t startingIndex = info[4].As<Napi::Number>().Uint32Value();

        try
        {
            indexBuffer->Update(gsl::make_span(static_cast<uint8_t*>(dataBuffer.Data()) + dataByteOffset, dataByteLength), startingIndex);
        }
        catch (std::exception& ex)
        {
            JsConsoleLogger::LogError(info.Env(), ex.what());
        }
        catch (...)
        {
            JsConsoleLogger::LogError(info.Env(), "Failed to update index buffer");
        }
    }

    Napi::Value NativeEngine::CreateVertexBuffer(const Napi::CallbackInfo& info)
    {
        const Napi::ArrayBuffer dataBuffer = info[0].As<Napi::ArrayBuffer>();
        const uint32_t dataByteOffset = info[1].As<Napi::Number>().Uint32Value();
        const uint32_t dataByteLength = info[2].As<Napi::Number>().Uint32Value();
        const bool dynamic = info[3].As<Napi::Boolean>().Value();

        VertexBuffer* vertexBuffer = new VertexBuffer(m_deviceContext, gsl::make_span(static_cast<uint8_t*>(dataBuffer.Data()) + dataByteOffset, dataByteLength), dynamic);
        return Napi::Pointer<VertexBuffer>::Create(info.Env(), vertexBuffer, Napi::NapiPointerDeleter(vertexBuffer));
    }

    void NativeEngine::DeleteVertexBuffer(NativeDataStream::Reader& data)
    {
        data.ReadPointer<VertexBuffer>()->Dispose();
    }

    void NativeEngine::RecordVertexBuffer(const Napi::CallbackInfo& info)
    {
        VertexArray* vertexArray = info[0].As<Napi::Pointer<VertexArray>>().Get();
        VertexBuffer* vertexBuffer = info[1].As<Napi::Pointer<VertexBuffer>>().Get();
        const uint32_t location = info[2].As<Napi::Number>().Uint32Value();
        const uint32_t byteOffset = info[3].As<Napi::Number>().Uint32Value();
        const uint32_t byteStride = info[4].As<Napi::Number>().Uint32Value();
        const uint32_t numElements = info[5].As<Napi::Number>().Uint32Value();
        const uint32_t type = info[6].As<Napi::Number>().Uint32Value();
        const bool normalized = info[7].As<Napi::Boolean>().Value();
        const uint32_t divisor = info[8].As<Napi::Number>().Uint32Value();

        if (!m_jsInfo.NonFloatVertexBuffers)
        {
            auto rendererType = bgfx::getCaps()->rendererType;

            // clang-format off
            bool nonFloatVertexBuffers = !normalized
                && (rendererType == bgfx::RendererType::Direct3D11 ||
                    rendererType == bgfx::RendererType::Direct3D12 ||
                    rendererType == bgfx::RendererType::Vulkan)
                && (type == bgfx::AttribType::Int8 ||
                    type == bgfx::AttribType::Uint8 ||
                    type == bgfx::AttribType::Uint10 ||
                    type == bgfx::AttribType::Int16 ||
                    type == bgfx::AttribType::Uint16);
            // clang-format on

            if (nonFloatVertexBuffers)
            {
                JsConsoleLogger::LogError(info.Env(), "Non-normalized, non-float vertex buffer is not supported for D3D11, D3D12, and Vulkan. Please update to a newer version of Babylon.js.");
                return;
            }
        }

        try
        {
            vertexArray->RecordVertexBuffer(vertexBuffer, location, byteOffset, byteStride, numElements, type, normalized, divisor);
        }
        catch (std::exception& ex)
        {
            JsConsoleLogger::LogError(info.Env(), ex.what());
        }
        catch (...)
        {
            JsConsoleLogger::LogError(info.Env(), "Failed to record vertex buffer");
        }
    }

    void NativeEngine::UpdateDynamicVertexBuffer(const Napi::CallbackInfo& info)
    {
        VertexBuffer* vertexBuffer = info[0].As<Napi::Pointer<VertexBuffer>>().Get();
        const Napi::ArrayBuffer dataBuffer = info[1].As<Napi::ArrayBuffer>();
        const uint32_t dataByteOffset = info[2].As<Napi::Number>().Uint32Value();
        const uint32_t dataByteLength = info[3].As<Napi::Number>().Uint32Value();
        const uint32_t vertexByteOffset = info[4].IsUndefined() ? 0 : info[4].As<Napi::Number>().Uint32Value();

        // Queued draws snapshot instance data when decoded, so drain them
        // before updating. Keep this outside the update error handler so
        // command errors propagate like an explicit submitCommands call.
        SubmitCommandsIfPending(info);

        try
        {
            vertexBuffer->Update(gsl::make_span(static_cast<uint8_t*>(dataBuffer.Data()) + dataByteOffset, dataByteLength), vertexByteOffset);
        }
        catch (std::exception& ex)
        {
            JsConsoleLogger::LogError(info.Env(), ex.what());
        }
        catch (...)
        {
            JsConsoleLogger::LogError(info.Env(), "Failed to update vertex buffer");
        }
    }

    // WebGL's getBufferSubData after transform feedback is synchronous; ANGLE stalls on the GPU. Do the same:
    // copy the captured storage buffer into an R32F image, read it back and run mid-frame flushes until the
    // read completes.
    void NativeEngine::ReadTransformFeedbackBuffer(const Napi::CallbackInfo& info)
    {
        VertexBuffer* vertexBuffer = info[0].As<Napi::Pointer<VertexBuffer>>().Get();
        const Napi::ArrayBuffer target = info[1].As<Napi::ArrayBuffer>();
        const uint32_t targetByteOffset = info[2].As<Napi::Number>().Uint32Value();
        const uint32_t targetByteLength = info[3].As<Napi::Number>().Uint32Value();
        if (static_cast<uint64_t>(targetByteOffset) + targetByteLength > target.ByteLength())
        {
            throw Napi::RangeError::New(info.Env(), "readTransformFeedbackBuffer target range is out of bounds");
        }
        if (!TransformFeedbackSupported())
        {
            throw Napi::Error::New(info.Env(), "readTransformFeedbackBuffer requires transform feedback support");
        }

        SubmitCommandsIfPending(info);

        StorageBuffer& storage = vertexBuffer->PromoteToGpuStorage();
        if (targetByteLength > storage.ByteLength())
        {
            throw Napi::RangeError::New(info.Env(), "readTransformFeedbackBuffer source range is out of bounds");
        }
        const uint32_t count = targetByteLength / static_cast<uint32_t>(sizeof(float));
        if (count == 0)
        {
            return;
        }

        const uint32_t height = (count + BUFFER_READBACK_TEXTURE_WIDTH - 1) / BUFFER_READBACK_TEXTURE_WIDTH;
        if (height > MaxTextureSize())
        {
            throw Napi::RangeError::New(info.Env(), "readTransformFeedbackBuffer buffer is too large");
        }

        if (m_bufferReadbackProgram == nullptr)
        {
            static constexpr const char* BUFFER_READBACK_SHADER_SOURCE = R"(#version 310 es
precision highp float;
precision highp int;
#define READBACK_WORKGROUP_SIZE 64
#define READBACK_TEXTURE_WIDTH 256u
layout(local_size_x = READBACK_WORKGROUP_SIZE, local_size_y = 1, local_size_z = 1) in;
layout(std430, binding = 0) readonly buffer Source { float sourceData[]; };
layout(r32f, binding = 1) writeonly uniform highp image2D destination;
uniform vec4 readbackCount;
void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= uint(readbackCount.x)) { return; }
    imageStore(destination, ivec2(int(i % READBACK_TEXTURE_WIDTH), int(i / READBACK_TEXTURE_WIDTH)), vec4(sourceData[i], 0.0, 0.0, 0.0));
}
)";
            auto program = std::make_shared<Program>(m_deviceContext);
            program->InitializeCompute(m_shaderProvider.GetCompute(BUFFER_READBACK_SHADER_SOURCE));
            m_bufferReadbackProgram = std::move(program);
        }

        // Keeps the render thread parked in FinishRenderingCurrentFrame so ForceMidFrameFlush can run.
        auto frameScope = m_deviceContext.AcquireFrameCompletionScope();

        const bgfx::TextureHandle texture = bgfx::createTexture2D(static_cast<uint16_t>(BUFFER_READBACK_TEXTURE_WIDTH), static_cast<uint16_t>(height),
            /*hasMips*/ false, /*numLayers*/ 1, bgfx::TextureFormat::R32F, BGFX_TEXTURE_COMPUTE_WRITE);
        const bgfx::TextureHandle readbackTexture = bgfx::createTexture2D(static_cast<uint16_t>(BUFFER_READBACK_TEXTURE_WIDTH), static_cast<uint16_t>(height),
            /*hasMips*/ false, /*numLayers*/ 1, bgfx::TextureFormat::R32F, BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
        const auto destroyTextures = gsl::finally([texture, readbackTexture] {
            if (bgfx::isValid(texture))
            {
                bgfx::destroy(texture);
            }
            if (bgfx::isValid(readbackTexture))
            {
                bgfx::destroy(readbackTexture);
            }
        });
        if (!bgfx::isValid(texture) || !bgfx::isValid(readbackTexture))
        {
            throw Napi::Error::New(info.Env(), "readTransformFeedbackBuffer could not allocate a readback texture");
        }

        bgfx::Encoder* encoder = GetEncoder();
        // An explicit count instead of .length(): Metal would need unbound buffer-size constants for it.
        const float readbackCount[4]{static_cast<float>(count), 0.0f, 0.0f, 0.0f};
        encoder->setUniform(m_bufferReadbackProgram->GetUniformInfo("readbackCount")->Handle, readbackCount);
        encoder->setImage(1, texture, 0, bgfx::Access::Write, bgfx::TextureFormat::R32F);
        storage.SetCompute(encoder, 0, bgfx::Access::Read);
        GetBoundFrameBuffer().Compute(*encoder, m_bufferReadbackProgram->Handle(), (count + BUFFER_READBACK_WORKGROUP_SIZE - 1) / BUFFER_READBACK_WORKGROUP_SIZE, 1, 1);
        bgfx::TextureRegion destinationRegion{};
        destinationRegion.init(readbackTexture);
        bgfx::TextureRegion sourceRegion{};
        sourceRegion.init(texture);
        encoder->blit(m_deviceContext.AcquireNewViewId(), destinationRegion, sourceRegion);

        // The read may complete after this call if it times out, so the continuation shares ownership of the pixels.
        struct Readback
        {
            std::vector<uint8_t> Pixels;
            std::atomic<bool> Done{false};
            std::atomic<bool> Failed{false};
        };
        auto readback = std::make_shared<Readback>();
        readback->Pixels.resize(static_cast<size_t>(BUFFER_READBACK_TEXTURE_WIDTH) * height * sizeof(float));
        m_deviceContext.ReadTextureAsync(readbackTexture, readback->Pixels)
            .then(arcana::inline_scheduler, arcana::cancellation::none(), [readback](const arcana::expected<void, std::exception_ptr>& result) {
                readback->Failed = result.has_error();
                readback->Done = true;
            });

        constexpr int MAX_FLUSHES = 8;
        for (int flush = 0; flush < MAX_FLUSHES && !readback->Done; ++flush)
        {
            if (!m_deviceContext.ForceMidFrameFlush())
            {
                break;
            }
        }

        if (!readback->Done || readback->Failed)
        {
            throw Napi::Error::New(info.Env(), "readTransformFeedbackBuffer could not read the buffer back");
        }

        std::memcpy(static_cast<uint8_t*>(target.Data()) + targetByteOffset, readback->Pixels.data(), static_cast<size_t>(count) * sizeof(float));
    }

    namespace
    {
        std::vector<std::string> ReadTransformFeedbackVaryings(const Napi::CallbackInfo& info, size_t index)
        {
            std::vector<std::string> varyings;
            if (info.Length() > index && info[index].IsArray())
            {
                const auto array = info[index].As<Napi::Array>();
                for (uint32_t element = 0; element < array.Length(); ++element)
                {
                    varyings.push_back(array.Get(element).As<Napi::String>().Utf8Value());
                }
            }
            return varyings;
        }
    }

    Napi::Value NativeEngine::CreateProgram(const Napi::CallbackInfo& info)
    {
        const std::string vertexSource = info[0].As<Napi::String>().Utf8Value();
        const std::string fragmentSource = info[1].As<Napi::String>().Utf8Value();
        const std::vector<std::string> varyings = ReadTransformFeedbackVaryings(info, 2);
        Program* program = new Program{m_deviceContext};
        Napi::Value jsProgram = Napi::Pointer<Program>::Create(info.Env(), program, Napi::NapiPointerDeleter(program));
        try
        {
            if (!varyings.empty())
            {
                program->InitializeTransformFeedback(m_shaderProvider.GetTransformFeedback(vertexSource, varyings));
            }
            else
            {
                program->SetSources(vertexSource, fragmentSource);
                program->Initialize(m_shaderProvider.Get(vertexSource, fragmentSource));
            }
        }
        catch (const std::exception& ex)
        {
            throw Napi::Error::New(info.Env(), ex.what());
        }
        return jsProgram;
    }

    Napi::Value NativeEngine::CreateProgramAsync(const Napi::CallbackInfo& info)
    {
        std::string vertexSource = info[0].As<Napi::String>().Utf8Value();
        std::string fragmentSource = info[1].As<Napi::String>().Utf8Value();
        const Napi::Function onSuccess = info[2].As<Napi::Function>();
        const Napi::Function onError = info[3].As<Napi::Function>();
        std::vector<std::string> varyings = ReadTransformFeedbackVaryings(info, 4);

        Program* program = new Program{m_deviceContext};
        Napi::Value jsProgram = Napi::Pointer<Program>::Create(info.Env(), program, Napi::NapiPointerDeleter(program));

        if (varyings.empty())
        {
            program->SetSources(vertexSource, fragmentSource);
        }

        struct JavaScriptState final
        {
            decltype(Napi::Persistent(jsProgram)) Program;
            Napi::FunctionReference OnSuccess;
            Napi::FunctionReference OnError;
        };
        auto jsState{std::make_unique<JavaScriptState>(JavaScriptState{
            Napi::Persistent(jsProgram),
            Napi::Persistent(onSuccess),
            Napi::Persistent(onError)})};

        arcana::make_task(arcana::threadpool_scheduler, *m_cancellationSource,
            [this, vertexSource = std::move(vertexSource), fragmentSource = std::move(fragmentSource), varyings = std::move(varyings), program, cancellationSource{m_cancellationSource}, asyncTaskScope{TrackAsyncTask()}]() {
                // DeleteProgram can win while this worker is queued; avoid compiling an unusable program.
                if (cancellationSource->cancelled() || program->IsDisposed())
                {
                    return;
                }
                if (!varyings.empty())
                {
                    program->InitializeTransformFeedback(m_shaderProvider.GetTransformFeedback(vertexSource, varyings));
                }
                else
                {
                    program->Initialize(m_shaderProvider.Get(vertexSource, fragmentSource));
                }
            })
            .then(arcana::inline_scheduler, arcana::cancellation::none(), [runtimeScheduler{m_runtimeScheduler}, program, jsState{std::move(jsState)}, cancellationSource{m_cancellationSource}](arcana::expected<void, std::exception_ptr> result) mutable {
                runtimeScheduler.DispatchWithJavaScriptState(std::move(jsState), [program, cancellationSource{std::move(cancellationSource)}, result{std::move(result)}](JavaScriptState& jsState) mutable {
                    // Covers deletions that have already been submitted: Babylon.js sends COMMAND_DELETEPROGRAM
                    // through the command buffer, so a deletion still pending submission is not visible here and
                    // onSuccess fires as before (harmless, the effect is disposed). Once deletion is visible, the
                    // callbacks are intentionally never called, so nothing waiting on the pipeline (onCompiled,
                    // whenCompiledAsync) resolves. This matches WebGL, where _isRenderingStateCompiled
                    // (thinEngine.functions.ts) returns early on _isDisposed. Reporting an error instead would make
                    // Babylon.js treat disposal as a compile failure, logging and recompiling fallbacks.
                    if (program->IsDisposed())
                    {
                        return;
                    }
                    if (cancellationSource->cancelled())
                    {
                        return;
                    }
                    if (result.has_error())
                    {
                        jsState.OnError.Call({Napi::Error::New(jsState.OnError.Env(), result.error()).Value()});
                    }
                    else
                    {
                        jsState.OnSuccess.Call({});
                    }
                });
            });

        return jsProgram;
    }

    Napi::Value NativeEngine::GetUniforms(const Napi::CallbackInfo& info)
    {
        const Program* program = info[0].As<Napi::Pointer<Program>>().Get();
        const Napi::Array names = info[1].As<Napi::Array>();

        const auto length{names.Length()};
        auto uniforms{Napi::Array::New(info.Env(), length)};
        for (uint32_t index = 0; index < length; ++index)
        {
            if (names[index].IsString())
            {
                const auto name{names[index].As<Napi::String>().Utf8Value()};
                const UniformInfo* uniformInfo = program->GetUniformInfo(name);
                if (uniformInfo != nullptr)
                {
                    uniforms[index] = Napi::Pointer<UniformInfo>::Create(info.Env(), uniformInfo);
                    continue;
                }
            }

            uniforms[index] = info.Env().Null();
        }

        return uniforms;
    }

    Napi::Value NativeEngine::GetAttributes(const Napi::CallbackInfo& info)
    {
        const Program* program = info[0].As<Napi::Pointer<Program>>().Get();
        const Napi::Array names = info[1].As<Napi::Array>();

        const auto& attributeLocations = program->VertexAttributeLocations();

        auto length = names.Length();
        auto attributes = Napi::Array::New(info.Env(), length);
        for (uint32_t index = 0; index < length; ++index)
        {
            const std::string name = names[index].As<Napi::String>().Utf8Value();
            const auto it = attributeLocations.find(name);
            int location = (it == attributeLocations.end() ? -1 : gsl::narrow_cast<int>(it->second));
            attributes[index] = Napi::Value::From(info.Env(), location);
        }

        return attributes;
    }

    void NativeEngine::SetProgram(NativeDataStream::Reader& data)
    {
        m_currentProgram = data.ReadPointer<Program>();
    }

    void NativeEngine::SetState(NativeDataStream::Reader& data)
    {
        const bool culling = data.ReadUint32();
        // TODO: zOffset
        /*const float zOffset =*/data.ReadFloat32();
        /*const float zOffsetUnits =*/data.ReadFloat32();
        const bool cullBackFaces = data.ReadUint32();
        const bool reverseSide = data.ReadUint32();

        m_engineState &= ~(BGFX_STATE_CULL_MASK | BGFX_STATE_FRONT_CCW);
        m_engineState |= reverseSide ? 0 : BGFX_STATE_FRONT_CCW;

        if (culling)
        {
            m_engineState |= cullBackFaces ? BGFX_STATE_CULL_CCW : BGFX_STATE_CULL_CW;
        }
    }

    void NativeEngine::DeleteProgram(NativeDataStream::Reader& data)
    {
        data.ReadPointer<Program>()->Dispose();
    }

    void NativeEngine::SetZOffset(NativeDataStream::Reader& data)
    {
        // Depth offset (WebGL polygonOffset factor) is not applied yet. bgfx exposes per-draw depth bias via
        // Encoder::setDepthControl, but its constant/slope units differ per backend and need mapping from WebGL's
        // polygonOffset semantics plus validation coverage first (#1053). Until then the argument is only consumed.
        /*const auto zOffset =*/data.ReadFloat32();
    }

    void NativeEngine::SetZOffsetUnits(NativeDataStream::Reader& data)
    {
        // Depth offset (WebGL polygonOffset units) is not applied yet; see SetZOffset.
        /*const auto zOffsetUnits =*/data.ReadFloat32();
    }

    void NativeEngine::SetDepthTest(NativeDataStream::Reader& data)
    {
        const auto depthTest = data.ReadUint32();

        m_engineState &= ~BGFX_STATE_DEPTH_TEST_MASK;
        m_engineState |= depthTest;
    }

    void NativeEngine::SetDepthWrite(NativeDataStream::Reader& data)
    {
        const auto enable = static_cast<bool>(data.ReadUint32());

        m_engineState &= ~BGFX_STATE_WRITE_Z;
        m_engineState |= enable ? BGFX_STATE_WRITE_Z : 0;
    }

    void NativeEngine::SetColorWrite(NativeDataStream::Reader& data)
    {
        const auto enable = static_cast<bool>(data.ReadUint32());

        m_engineState &= ~(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A);
        m_engineState |= enable ? (BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A) : 0;
    }

    void NativeEngine::SetBlendMode(NativeDataStream::Reader& data)
    {
        const auto blendMode = data.ReadUint32();

        m_engineState &= ~BGFX_STATE_BLEND_MASK;
        m_engineState |= blendMode;
    }

    void NativeEngine::SetBlendEquation(NativeDataStream::Reader& data)
    {
        // OIT depth peeling requires MAX blending, not just blend factors.
        const auto equation = data.ReadUint32();

        m_engineState &= ~BGFX_STATE_BLEND_EQUATION_MASK;
        switch (equation)
        {
            case AlphaEquation::ADD:
                // BGFX_STATE_BLEND_EQUATION_ADD is 0
                break;
            case AlphaEquation::SUBTRACT:
                m_engineState |= BGFX_STATE_BLEND_EQUATION(BGFX_STATE_BLEND_EQUATION_SUB);
                break;
            case AlphaEquation::REVERSE_SUBTRACT:
                m_engineState |= BGFX_STATE_BLEND_EQUATION(BGFX_STATE_BLEND_EQUATION_REVSUB);
                break;
            case AlphaEquation::MAX:
                m_engineState |= BGFX_STATE_BLEND_EQUATION(BGFX_STATE_BLEND_EQUATION_MAX);
                break;
            case AlphaEquation::MIN:
                m_engineState |= BGFX_STATE_BLEND_EQUATION(BGFX_STATE_BLEND_EQUATION_MIN);
                break;
            case AlphaEquation::DARKEN:
                // MIN for RGB, ADD for alpha — matches Constants.ALPHA_EQUATION_DARKEN.
                m_engineState |= BGFX_STATE_BLEND_EQUATION_SEPARATE(BGFX_STATE_BLEND_EQUATION_MIN, BGFX_STATE_BLEND_EQUATION_ADD);
                break;
            default:
                break;
        }
    }

    void NativeEngine::SetAlphaToCoverage(NativeDataStream::Reader& data)
    {
        const auto enable = static_cast<bool>(data.ReadUint32());

        m_engineState &= ~BGFX_STATE_BLEND_ALPHA_TO_COVERAGE;
        m_engineState |= enable ? BGFX_STATE_BLEND_ALPHA_TO_COVERAGE : 0;
    }

    void NativeEngine::SetInt(NativeDataStream::Reader& data)
    {
        const auto& uniformInfo{*data.ReadPointer<UniformInfo>()};
        const float values[] = {static_cast<float>(data.ReadInt32()), 0.f, 0.f, 0.f};
        m_currentProgram->SetUniform(uniformInfo.Handle, values);
    }

    template<int size, typename arrayType>
    void NativeEngine::SetTypeArrayN(const UniformInfo& uniformInfo, const uint32_t elementLength, const arrayType& array)
    {
        m_scratch.clear();
        for (uint32_t index = 0; index < elementLength; index += size)
        {
            const float values[] = {
                static_cast<float>(array[index]),
                (size > 1) ? static_cast<float>(array[index + 1]) : 0.f,
                (size > 2) ? static_cast<float>(array[index + 2]) : 0.f,
                (size > 3) ? static_cast<float>(array[index + 3]) : 0.f,
            };
            m_scratch.insert(m_scratch.end(), values, values + 4);
        }

        m_currentProgram->SetUniform(uniformInfo.Handle, m_scratch, elementLength / size);
    }

    template<int size>
    void NativeEngine::SetFloatN(NativeDataStream::Reader& data)
    {
        const auto& uniformInfo = *data.ReadPointer<UniformInfo>();
        const float values[] = {
            data.ReadFloat32(),
            (size > 1) ? data.ReadFloat32() : 0.f,
            (size > 2) ? data.ReadFloat32() : 0.f,
            (size > 3) ? data.ReadFloat32() : 0.f,
        };

        m_currentProgram->SetUniform(uniformInfo.Handle, values);
    }

    template<int size>
    void NativeEngine::SetMatrixN(NativeDataStream::Reader& data)
    {
        const auto& uniformInfo{*data.ReadPointer<UniformInfo>()};
        const auto matrix{data.ReadFloat32Array()};

        assert(matrix.size() == size * size);

        if constexpr (size < 3)
        {
            std::array<float, 16> matrixValues{};
            size_t index = 0;
            for (int line = 0; line < size; line++)
            {
                for (int col = 0; col < size; col++)
                {
                    matrixValues[line * 4 + col] = matrix[index++];
                }
            }
            m_currentProgram->SetUniform(uniformInfo.Handle, matrixValues);
        }
        else
        {
            m_currentProgram->SetUniform(uniformInfo.Handle, matrix);
        }
    }

    template<int size>
    void NativeEngine::SetIntArrayN(NativeDataStream::Reader& data)
    {
        const auto& uniformInfo{*data.ReadPointer<UniformInfo>()};
        const auto array{data.ReadInt32Array()};
        SetTypeArrayN<size>(uniformInfo, static_cast<uint32_t>(array.size()), array);
    }

    void NativeEngine::SetIntArray(NativeDataStream::Reader& data)
    {
        SetIntArrayN<1>(data);
    }

    void NativeEngine::SetIntArray2(NativeDataStream::Reader& data)
    {
        SetIntArrayN<2>(data);
    }

    void NativeEngine::SetIntArray3(NativeDataStream::Reader& data)
    {
        SetIntArrayN<3>(data);
    }

    void NativeEngine::SetIntArray4(NativeDataStream::Reader& data)
    {
        SetIntArrayN<4>(data);
    }

    template<int size>
    void NativeEngine::SetFloatArrayN(NativeDataStream::Reader& data)
    {
        const auto& uniformInfo{*data.ReadPointer<UniformInfo>()};
        const auto array{data.ReadFloat32Array()};
        SetTypeArrayN<size>(uniformInfo, static_cast<uint32_t>(array.size()), array);
    }

    void NativeEngine::SetFloatArray(NativeDataStream::Reader& data)
    {
        SetFloatArrayN<1>(data);
    }

    void NativeEngine::SetFloatArray2(NativeDataStream::Reader& data)
    {
        SetFloatArrayN<2>(data);
    }

    void NativeEngine::SetFloatArray3(NativeDataStream::Reader& data)
    {
        SetFloatArrayN<3>(data);
    }

    void NativeEngine::SetFloatArray4(NativeDataStream::Reader& data)
    {
        SetFloatArrayN<4>(data);
    }

    void NativeEngine::SetMatrices(NativeDataStream::Reader& data)
    {
        auto& uniform{*data.ReadPointer<UniformInfo>()};
        auto matrices{data.ReadFloat32Array()};

        assert(matrices.size() % 16 == 0);

        m_currentProgram->SetUniform(uniform.Handle, matrices, matrices.size() / 16);
    }

    void NativeEngine::SetMatrix2x2(NativeDataStream::Reader& data)
    {
        SetMatrixN<2>(data);
    }

    void NativeEngine::SetMatrix3x3(NativeDataStream::Reader& data)
    {
        SetMatrixN<3>(data);
    }

    void NativeEngine::SetMatrix(NativeDataStream::Reader& data)
    {
        SetMatrixN<4>(data);
    }

    void NativeEngine::SetFloat(NativeDataStream::Reader& data)
    {
        SetFloatN<1>(data);
    }

    void NativeEngine::SetFloat2(NativeDataStream::Reader& data)
    {
        SetFloatN<2>(data);
    }

    void NativeEngine::SetFloat3(NativeDataStream::Reader& data)
    {
        SetFloatN<3>(data);
    }

    void NativeEngine::SetFloat4(NativeDataStream::Reader& data)
    {
        SetFloatN<4>(data);
    }

    Napi::Value NativeEngine::CreateTexture(const Napi::CallbackInfo& info)
    {
        Graphics::Texture* texture = new Graphics::Texture(m_deviceContext);
        return Napi::Pointer<Graphics::Texture>::Create(info.Env(), texture, Napi::NapiPointerDeleter(texture));
    }

    void NativeEngine::InitializeTexture(const Napi::CallbackInfo& info)
    {
        const auto texture = info[0].As<Napi::Pointer<Graphics::Texture>>().Get();
        const auto widthValue = info[1].As<Napi::Number>();
        const auto heightValue = info[2].As<Napi::Number>();
        const uint32_t maxDimension = MaxTextureSize();
        // Render-target ratios can be fractional; preserve WebGL's integer-size conversion.
        const uint16_t width = static_cast<uint16_t>(ReadUnsignedInteger(widthValue, "Texture width", maxDimension, 1, /*truncate*/ true));
        const uint16_t height = static_cast<uint16_t>(ReadUnsignedInteger(heightValue, "Texture height", maxDimension, 1, /*truncate*/ true));
        const bool hasMips = info[3].As<Napi::Boolean>();
        const double formatValue = info[4].As<Napi::Number>().DoubleValue();
        if (!std::isfinite(formatValue) || formatValue < 0 || formatValue >= static_cast<double>(bgfx::TextureFormat::Count) ||
            std::floor(formatValue) != formatValue)
        {
            throw Napi::Error::New(info.Env(), "Invalid texture format " + info[4].ToString().Utf8Value() +
                ": expected a finite integer in [0, " + std::to_string(bgfx::TextureFormat::Count) + ")");
        }
        auto format = static_cast<bgfx::TextureFormat::Enum>(formatValue);
        const bool renderTarget = info[5].As<Napi::Boolean>();
        const bool srgb = info[6].As<Napi::Boolean>();
        const uint32_t samples = OptionalUint32(info, 7, 1);
        const bool isCube = OptionalBool(info, 8);
        // This value carries volume depth for 3D textures and array layers otherwise.
        const uint16_t numLayers = (info.Length() > 9 && !info[9].IsUndefined()) ? static_cast<uint16_t>(ReadUnsignedInteger(info[9], "Texture layer/depth count", UINT16_MAX)) : 1;
        const bool is3D = OptionalBool(info, 10);
        if (isCube && samples > 1)
        {
            throw Napi::Error::New(info.Env(), "Multisampled cube render targets are not supported");
        }

        auto flags = BGFX_TEXTURE_NONE;
        if (renderTarget)
        {
            // RT and the MSAA levels are values in the same field, not independent bits.
            flags |= RenderTargetSamplesToBgfxRtFlag(samples);
            if (format > bgfx::TextureFormat::UnknownDepth && flags != BGFX_TEXTURE_RT)
            {
                // Multisampled depth cannot be resolved to single-sample storage.
                flags |= BGFX_TEXTURE_MSAA_SAMPLE;
            }
        }
        if (srgb)
        {
            flags |= BGFX_TEXTURE_SRGB;
        }

        // Match Create3D's depth padding and Create2D's additional allocation flag.
        const uint16_t textureDepth = is3D ? (numLayers > 0 ? numLayers : 1) : 0;
        const uint16_t textureLayers = (isCube || is3D) ? 1 : (numLayers > 0 ? numLayers : 1);
        auto createFlags = (!isCube && !is3D) || (is3D && textureDepth == 1 && renderTarget)
                               ? flags | BGFX_TEXTURE_BLIT_DST
                               : flags;
        const uint16_t physicalDepth = is3D ? std::max(MINIMUM_3D_TEXTURE_LAYER_COUNT, textureDepth) : 0;
        if ((createFlags & BGFX_TEXTURE_MSAA_SAMPLE) != 0 && textureLayers == 1 &&
            !bgfx::isTextureValid(physicalDepth, isCube, textureLayers, format, createFlags) &&
            bgfx::isTextureValid(physicalDepth, isCube, textureLayers, format, createFlags & ~BGFX_TEXTURE_MSAA_SAMPLE))
        {
            // GLES 3.0 has no multisampled textures; bgfx resolves MSAA depth into single-sample storage there.
            // Arrays are excluded because bgfx GL has no multisampled renderbuffer path for them.
            flags &= ~BGFX_TEXTURE_MSAA_SAMPLE;
            createFlags &= ~BGFX_TEXTURE_MSAA_SAMPLE;
        }
        if (!bgfx::isTextureValid(physicalDepth, isCube, textureLayers, format, createFlags))
        {
            // Some backends support 24-bit depth only with packed stencil storage.
            if (renderTarget && format == bgfx::TextureFormat::D24 &&
                bgfx::isTextureValid(physicalDepth, isCube, textureLayers, bgfx::TextureFormat::D24S8, createFlags))
            {
                format = bgfx::TextureFormat::D24S8;
            }
            else
            {
                throw Napi::Error::New(info.Env(), "Unsupported texture format " + std::to_string(format) +
                    " for requested flags (renderTarget=" + (renderTarget ? "true" : "false") +
                    ", cube=" + (isCube ? "true" : "false") + ", srgb=" + (srgb ? "true" : "false") + ", samples=" + std::to_string(samples) +
                    ", createFlags=" + std::to_string(createFlags) + ")");
            }
        }

        if (isCube)
        {
            if (widthValue.DoubleValue() != heightValue.DoubleValue())
            {
                throw Napi::RangeError::New(info.Env(), "Cube texture width and height must be equal");
            }
            texture->CreateCube(width, hasMips, 1, format, flags);
        }
        else if (is3D)
        {
            texture->Create3D(width, height, textureDepth, hasMips, format, flags);
        }
        else
        {
            texture->Create2D(width, height, hasMips, textureLayers, format, flags);
        }

        // WebGL creates render-target and cube textures with CLAMP_TO_EDGE, and raw InternalTexture binds
        // (post-process inputs) never reapply a wrap mode.
        if (renderTarget || isCube)
        {
            constexpr uint32_t addressMask = BGFX_SAMPLER_U_MASK | BGFX_SAMPLER_V_MASK | BGFX_SAMPLER_W_MASK;
            constexpr uint32_t clampAll = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP | BGFX_SAMPLER_W_CLAMP;
            texture->SamplerFlags((texture->SamplerFlags() & ~addressMask) | clampAll);
        }
    }

    void NativeEngine::LoadTexture(const Napi::CallbackInfo& info)
    {
#ifndef BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES
        throw Napi::Error::New(info.Env(), "Image loading is disabled in this build (BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES=OFF).");
#else
        const auto texture = info[0].As<Napi::Pointer<Graphics::Texture>>().Get();
        const auto data = info[1].As<Napi::TypedArray>();
        const auto generateMips = info[2].As<Napi::Boolean>().Value();
        const auto invertY = info[3].As<Napi::Boolean>().Value();
        const auto srgb = info[4].As<Napi::Boolean>().Value();
        const auto onSuccess = info[5].As<Napi::Function>();
        const auto onError = info[6].As<Napi::Function>();

        const auto dataSpan = gsl::make_span(static_cast<uint8_t*>(data.ArrayBuffer().Data()) + data.ByteOffset(), data.ByteLength());
        struct JavaScriptState final
        {
            decltype(Napi::Persistent(data)) Data;
            Napi::FunctionReference OnSuccess;
            Napi::FunctionReference OnError;
        };
        auto jsState{std::make_unique<JavaScriptState>(JavaScriptState{
            Napi::Persistent(data),
            Napi::Persistent(onSuccess),
            Napi::Persistent(onError)})};

        arcana::make_task(arcana::threadpool_scheduler, *m_cancellationSource,
            [dataSpan, generateMips, invertY, srgb, texture, cancellationSource{m_cancellationSource}, asyncTaskScope{TrackAsyncTask()}]() {
                // Skip touching graphics resources if teardown has already begun.
                if (cancellationSource->cancelled())
                {
                    return;
                }
                arcana::trace_region loadRegion{"NativeEngine::LoadTexture"};
                uint8_t authoredMipCount{};
                bimg::ImageContainer* image{ParseImage(Graphics::DeviceContext::GetDefaultAllocator(), dataSpan, &authoredMipCount)};
                image = PrepareImage(Graphics::DeviceContext::GetDefaultAllocator(), image, invertY, srgb, generateMips, authoredMipCount);
                if (image == nullptr)
                {
                    throw std::runtime_error{"Failed to prepare image for texture (unsupported format or image conversion failure)."};
                }
                LoadTextureFromImage(texture, image, srgb);
            })
            .then(arcana::inline_scheduler, arcana::cancellation::none(), [runtimeScheduler{m_runtimeScheduler}, jsState{std::move(jsState)}, cancellationSource{m_cancellationSource}](arcana::expected<void, std::exception_ptr> result) mutable {
#ifdef BABYLON_NATIVE_NATIVEENGINE_NAPI_REMOVE_WRAP_TEST_HOOK
                bool gateContinuation{};
                {
                    auto& state = GetDisposeDrainTestState();
                    std::scoped_lock lock{state.Mutex};
                    gateContinuation = state.TextureCancellationSource == cancellationSource.get() && state.TextureContinuationArmed;
                }
                if (gateContinuation)
                {
                    UpdateDisposeDrainTestState([](DisposeDrainTestState& state) { state.TextureContinuationStarted = true; });
                    WaitForDisposeDrainTestState(30000, [](const DisposeDrainTestState& state) { return state.TextureContinuationReleased; });
                }
#endif
                runtimeScheduler.DispatchWithJavaScriptState(std::move(jsState), [cancellationSource{std::move(cancellationSource)}, result{std::move(result)}](JavaScriptState& jsState) mutable {
#ifdef BABYLON_NATIVE_NATIVEENGINE_NAPI_REMOVE_WRAP_TEST_HOOK
                    UpdateDisposeDrainTestState([](DisposeDrainTestState& state) { state.TextureContinuationDispatched = true; });
#endif
                    if (cancellationSource->cancelled())
                    {
                        return;
                    }
                    if (result.has_error())
                    {
                        jsState.OnError.Call({});
                    }
                    else
                    {
                        jsState.OnSuccess.Call({});
                    }
                });
            });
#endif
    }

    void NativeEngine::CopyTexture(NativeDataStream::Reader& data)
    {
        bgfx::Encoder* encoder = GetEncoder();

        const auto textureSource = data.ReadPointer<Graphics::Texture>();
        const auto textureDestination = data.ReadPointer<Graphics::Texture>();

        // Use the view reserved immediately after canvas rendering so the blit precedes consumers.
        // A reservation from before a mid-frame view reset is stale; the prior flush completed its
        // source, so the next available view preserves the required ordering.
        bgfx::ViewId blitView = textureSource->BlitViewId();
        if (blitView == UINT16_MAX || textureSource->BlitViewIdGeneration() != m_deviceContext.ViewIdGeneration())
        {
            blitView = m_deviceContext.PeekNextViewId();
        }
        bgfx::TextureInfo sourceInfo{}, destinationInfo{};
        bgfx::calcTextureSize(sourceInfo, textureSource->Width(), textureSource->Height(),
            std::max<uint16_t>(1, textureSource->Depth()), textureSource->IsCube(),
            textureSource->HasMips(), textureSource->NumLayers(), textureSource->Format());
        bgfx::calcTextureSize(destinationInfo, textureDestination->Width(), textureDestination->Height(),
            std::max<uint16_t>(1, textureDestination->Depth()), textureDestination->IsCube(),
            textureDestination->HasMips(), textureDestination->NumLayers(), textureDestination->Format());
        for (uint8_t mip = 0; mip < std::min(sourceInfo.numMips, destinationInfo.numMips); ++mip)
        {
            bgfx::TextureRegion dstRegion{};
            dstRegion.init(textureDestination->Handle());
            dstRegion.mip = mip;
            bgfx::TextureRegion srcRegion{};
            srcRegion.init(textureSource->Handle());
            srcRegion.mip = mip;
            encoder->blit(blitView, dstRegion, srcRegion);
        }
    }

    void NativeEngine::LoadRawTexture(const Napi::CallbackInfo& info)
    {
#ifndef BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES
        throw Napi::Error::New(info.Env(), "Image loading is disabled in this build (BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES=OFF).");
#else
        const auto texture{info[0].As<Napi::Pointer<Graphics::Texture>>().Get()};
        const auto data{info[1].As<Napi::TypedArray>()};
        const auto width{static_cast<uint16_t>(info[2].As<Napi::Number>().Uint32Value())};
        const auto height{static_cast<uint16_t>(info[3].As<Napi::Number>().Uint32Value())};
        const auto format{static_cast<bimg::TextureFormat::Enum>(info[4].As<Napi::Number>().Uint32Value())};
        const auto generateMips{info[5].As<Napi::Boolean>().Value()};
        const auto invertY{info[6].As<Napi::Boolean>().Value()};
        const bool srgb{OptionalBool(info, 7)};

        std::vector<uint8_t> widened;
        const auto upload{ResolveRawUpload({static_cast<const uint8_t*>(data.ArrayBuffer().Data()) + data.ByteOffset(), data.ByteLength()},
            bimg::imageGetSize(nullptr, width, height, 1, false, false, 1, format), static_cast<uint64_t>(width) * height, Cast(format), widened)};
        if (upload.empty())
        {
            throw Napi::Error::New(Env(), "The data size does not match width, height, and format");
        }
        const auto bytes{upload.data()};

        SubmitCommandsIfPending(info);

        bimg::ImageContainer* image{bimg::imageAlloc(&Graphics::DeviceContext::GetDefaultAllocator(), format, width, height, /*depth*/ 0, 1, false, false, bytes)};

        // Unlike the async load paths, this one runs on the JavaScript thread, so a std::exception
        // escaping here would not be routed to an onError callback. Surface it as a JS error.
        try
        {
            image = PrepareImage(Graphics::DeviceContext::GetDefaultAllocator(), image, invertY, srgb, generateMips);
        }
        catch (const std::exception& exception)
        {
            throw Napi::Error::New(Env(), exception.what());
        }

        if (texture->IsValid() && m_deviceContext.PeekNextViewId() != 0)
        {
            if (texture->Width() != image->m_width || texture->Height() != image->m_height)
            {
                bimg::imageFree(image);
                throw Napi::Error::New(Env(), "Cannot update texture from image of different size");
            }

            // bgfx uploads precede every draw in a frame. Stage repeated uploads and
            // copy them in view order so earlier cameras retain their light data.
            auto scope = m_deviceContext.AcquireFrameCompletionScope();
            auto* encoder = GetEncoder();
            Graphics::Texture staging{m_deviceContext};
            const auto mipCount = image->m_numMips;
            LoadTextureFromImage(&staging, image, srgb);
            const auto viewId = m_deviceContext.AcquireNewViewId();
            bgfx::resetView(viewId);
            for (uint8_t mip = 0; mip < mipCount; ++mip)
            {
                bgfx::TextureRegion destination{};
                destination.init(texture->Handle());
                destination.mip = mip;
                bgfx::TextureRegion source{};
                source.init(staging.Handle());
                source.mip = mip;
                encoder->blit(viewId, destination, source);
            }
        }
        else
        {
            LoadTextureFromImage(texture, image, srgb);
        }
#endif
    }

    void NativeEngine::UpdateTextureData(const Napi::CallbackInfo& info)
    {
        const auto texture{info[0].As<Napi::Pointer<Graphics::Texture>>().Get()};
        const auto data{info[1].As<Napi::TypedArray>()};
        const auto x{static_cast<uint16_t>(info[2].As<Napi::Number>().Uint32Value())};
        const auto y{static_cast<uint16_t>(info[3].As<Napi::Number>().Uint32Value())};
        const auto width{static_cast<uint16_t>(info[4].As<Napi::Number>().Uint32Value())};
        const auto height{static_cast<uint16_t>(info[5].As<Napi::Number>().Uint32Value())};
        const uint16_t layer{static_cast<uint16_t>(OptionalUint32(info, 6))};
        const uint8_t mip{static_cast<uint8_t>(OptionalUint32(info, 7))};
        const bool invertY{OptionalBool(info, 8)};

        if (texture == nullptr || !texture->IsValid())
        {
            throw Napi::Error::New(info.Env(), "updateTextureData called on an invalid texture");
        }

        // Validate the (JS-controlled) mip level against the texture's actual mip chain before it is used
        // as a shift distance. A mip >= 32 would make the shifts below undefined behaviour, and any mip
        // past the end of the chain would be forwarded to bgfx, which asserts on it. This also implicitly
        // rejects mip > 0 on a texture created without mips, where numMips is 1. bgfx is always linked
        // (bimg is not, in builds without image loading), so query the chain length through bgfx.
        bgfx::TextureInfo mipChainInfo;
        bgfx::calcTextureSize(mipChainInfo, texture->Width(), texture->Height(), 1, texture->IsCube(), texture->HasMips(), 1, texture->Format());
        if (mip >= mipChainInfo.numMips)
        {
            throw Napi::Error::New(info.Env(), "updateTextureData mip level " + std::to_string(mip) +
                " is out of range for a texture with " + std::to_string(mipChainInfo.numMips) + " mip level(s)");
        }

        // Validate the update rectangle against the mip-level extents before handing it to bgfx, so an
        // out-of-range origin/size can't drive an out-of-bounds read of the source buffer below. Mip
        // extents floor at 1, matching how bgfx sizes the tail of the chain for non-square textures.
        const uint32_t mipWidth{std::max(1u, static_cast<uint32_t>(texture->Width()) >> mip)};
        const uint32_t mipHeight{std::max(1u, static_cast<uint32_t>(texture->Height()) >> mip)};
        const uint16_t numLayers{texture->NumLayers() > 0 ? texture->NumLayers() : static_cast<uint16_t>(1)};
        // A cube texture is addressed by 6 faces per array layer (bgfx side index 0-5). The JS side passes the
        // face in the same "layer" argument used for 2D-array slices, so the valid range is 6*numLayers.
        const uint16_t maxLayers{texture->IsCube() ? static_cast<uint16_t>(CUBE_FACE_COUNT * numLayers) : numLayers};
        if (width == 0 || height == 0 ||
            static_cast<uint32_t>(x) + width > mipWidth ||
            static_cast<uint32_t>(y) + height > mipHeight ||
            layer >= maxLayers)
        {
            throw Napi::Error::New(info.Env(), "updateTextureData region (x=" + std::to_string(x) + ", y=" + std::to_string(y) +
                ", " + std::to_string(width) + "x" + std::to_string(height) + ", layer " + std::to_string(layer) +
                ") is out of bounds for mip " + std::to_string(mip) + " (" + std::to_string(mipWidth) + "x" +
                std::to_string(mipHeight) + ", " + std::to_string(maxLayers) + " layer(s))");
        }

        // Size of the source rectangle in the texture's own format. bgfx is always linked (bimg is not, in
        // builds without image loading), so size the upload with bgfx::calcTextureSize rather than bimg.
        bgfx::TextureInfo textureInfo;
        bgfx::calcTextureSize(textureInfo, width, height, 1, false, false, 1, texture->Format());
        const uint32_t requiredSize{textureInfo.storageSize};
        std::vector<uint8_t> widened;
        const auto upload{ResolveRawUpload({static_cast<const uint8_t*>(data.ArrayBuffer().Data()) + data.ByteOffset(), data.ByteLength()},
            requiredSize, static_cast<uint64_t>(width) * height, texture->Format(), widened)};
        if (requiredSize == 0 || upload.empty())
        {
            throw Napi::Error::New(info.Env(), "updateTextureData data size does not match width, height, and texture format");
        }

        // Compressed blocks cannot be row-reversed without decoding and require block-aligned regions.
        // bgfx places every compressed format before Unknown.
        if (texture->Format() < bgfx::TextureFormat::Unknown)
        {
            throw Napi::Error::New(info.Env(), "updateTextureData does not support block-compressed texture formats");
        }

        // Cube uploads honor invertY directly; only 2D uploads compensate for the backend origin.
        const bool flip{texture->IsCube()
                ? invertY
                : (bgfx::getCaps()->originBottomLeft ? invertY : !invertY)};
        const auto uploadLevel = [texture, flip, layer](uint8_t level, uint16_t levelX, uint16_t levelY, uint16_t levelWidth, uint16_t levelHeight, const uint8_t* bytes, uint32_t size) {
            const uint32_t levelMipHeight{std::max(1u, static_cast<uint32_t>(texture->Height()) >> level)};
            const uint16_t targetY{flip ? static_cast<uint16_t>(levelMipHeight - levelY - levelHeight) : levelY};
            const bgfx::Memory* mem{bgfx::alloc(size)};
            if (flip)
            {
                const uint32_t rowBytes{size / levelHeight};
                for (uint16_t row = 0; row < levelHeight; ++row)
                {
                    std::memcpy(mem->data + static_cast<size_t>(row) * rowBytes, bytes + static_cast<size_t>(levelHeight - 1 - row) * rowBytes, rowBytes);
                }
            }
            else
            {
                std::memcpy(mem->data, bytes, size);
            }
            if (texture->IsCube())
            {
                // bgfx addresses a cube texture by (array layer, side 0-5), but the JS side packs both into the
                // single "layer" argument it also uses for 2D-array slices (6 consecutive faces per array layer,
                // which is what the bounds check above allows). Decompose it, otherwise a cube-array face index
                // above 5 would be forwarded as an out-of-range side and every update would land on array layer 0.
                texture->UpdateCube(static_cast<uint16_t>(layer / CUBE_FACE_COUNT), static_cast<uint8_t>(layer % CUBE_FACE_COUNT), level, levelX, targetY, levelWidth, levelHeight, mem);
            }
            else
            {
                texture->Update2D(layer, level, levelX, targetY, levelWidth, levelHeight, mem);
            }
        };
        uploadLevel(mip, x, y, width, height, upload.data(), requiredSize);

        // Optional WebGL generateMipmap for this face/layer: rebuild the rest of the chain from the full
        // level that was just uploaded. bgfx cannot generate mips for textures that are not render targets.
        const bool generateMips{OptionalBool(info, 9)};
        if (!generateMips || mipChainInfo.numMips <= mip + 1)
        {
            return;
        }
        if (x != 0 || y != 0 || width != mipWidth || height != mipHeight)
        {
            throw Napi::Error::New(info.Env(), "updateTextureData can only generate mips from a full mip level");
        }
        GenerateBoxFilteredMips(info.Env(), static_cast<bimg::TextureFormat::Enum>(texture->Format()), width, height, upload.data(), mip, mipChainInfo.numMips,
            [&uploadLevel](uint8_t level, uint16_t levelWidth, uint16_t levelHeight, const uint8_t* bytes, uint32_t size) {
                uploadLevel(level, 0, 0, levelWidth, levelHeight, bytes, size);
            });
    }

    void NativeEngine::LoadRawTexture2DArray(const Napi::CallbackInfo& info)
    {
#ifndef BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES
        throw Napi::Error::New(info.Env(), "Image loading is disabled in this build (BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES=OFF).");
#else
        const auto texture{info[0].As<Napi::Pointer<Graphics::Texture>>().Get()};
        const bool hasData{!info[1].IsNull() && !info[1].IsUndefined()};
        const gsl::span<const uint8_t> data{hasData ? GetArrayBufferViewData(info[1], "loadRawTexture2DArray") : gsl::span<const uint8_t>{}};
        const auto rawWidth{info[2].As<Napi::Number>().Uint32Value()};
        const auto rawHeight{info[3].As<Napi::Number>().Uint32Value()};
        const auto rawDepth{info[4].As<Napi::Number>().Uint32Value()};
        const auto format{static_cast<bimg::TextureFormat::Enum>(info[5].As<Napi::Number>().Uint32Value())};
        const auto generateMips = info[6].As<Napi::Boolean>().Value();
        const auto invertY = info[7].As<Napi::Boolean>().Value();

        if (invertY)
        {
            throw Napi::Error::New(Env(), "Texture 2D array currently do not support invert Y.");
        }

        // Validate before narrowing so out-of-range JS values cannot wrap into uint16_t.
        const auto maxTextureSize = MaxTextureSize();
        const auto maxTextureLayers = bgfx::getCaps()->limits.maxTextureLayers;
        if (rawWidth == 0 || rawHeight == 0 || rawDepth == 0 ||
            rawWidth > maxTextureSize ||
            rawHeight > maxTextureSize ||
            rawDepth > maxTextureLayers)
        {
            throw Napi::Error::New(Env(), "Invalid width, height, or depth for the 2D texture array.");
        }

        const auto width{static_cast<uint16_t>(rawWidth)};
        const auto height{static_cast<uint16_t>(rawHeight)};
        const auto depth{static_cast<uint16_t>(rawDepth)};

        // bgfx collapses one-layer arrays to 2D textures, which cannot bind to array samplers.
        // Allocate two physical layers while exposing and uploading only the requested layer.
        const uint16_t allocLayers{depth > 1 ? depth : MINIMUM_3D_TEXTURE_LAYER_COUNT};

        const bool flipRows = !bgfx::getCaps()->originBottomLeft;
        const bool decodeBlocks = flipRows && bimg::isCompressed(format);
        const auto uploadFormat = decodeBlocks
            ? (bimg::isFloat(format) ? bimg::TextureFormat::RGBA32F : bimg::TextureFormat::RGBA8)
            : format;
        uint64_t flags{BGFX_TEXTURE_NONE | BGFX_SAMPLER_NONE};
        texture->Create2D(width, height, generateMips, allocLayers, Cast(uploadFormat), flags);

        bgfx::TextureInfo mipChainInfo;
        bgfx::calcTextureSize(mipChainInfo, width, height, 1, false, generateMips, 1, Cast(uploadFormat));

        if (hasData)
        {
            // Keep size validation in 64-bit before bgfx narrows individual uploads.
            const uint64_t expectedSize{bimg::imageGetSize(nullptr, width, height, 1, false, false, depth, format)};
            std::vector<uint8_t> widened;
            const auto resolved{ResolveRawUpload(data,
                expectedSize, static_cast<uint64_t>(width) * height * depth, Cast(format), widened)};
            if (expectedSize == 0 || resolved.empty())
            {
                throw Napi::Error::New(Env(), "The data size does not match width, height, depth and format");
            }

            const uint8_t* dataPtr = resolved.data();
            size_t dataSize = resolved.size();

            size_t textureSize = dataSize / static_cast<size_t>(depth);

            // bgfx::Memory uses a 32-bit size.
            const auto uploadSize = bimg::imageGetSize(nullptr, width, height, 1, false, false, 1, uploadFormat);
            if (textureSize > UINT32_MAX || uploadSize > UINT32_MAX)
            {
                throw Napi::Error::New(Env(), "The 2D texture array layer size is too large.");
            }

            for (uint16_t i = 0; i < depth; i++)
            {
                const uint8_t* begin = dataPtr + (textureSize * static_cast<size_t>(i));
                using ImagePtr = std::unique_ptr<bimg::ImageContainer, decltype(&bimg::imageFree)>;
                ImagePtr decoded{nullptr, bimg::imageFree};
                gsl::span<const uint8_t> upload{begin, textureSize};
                if (decodeBlocks)
                {
                    // Compressed blocks are not pixel rows; decode before flipping, including partial edge blocks.
                    auto& allocator = Graphics::DeviceContext::GetDefaultAllocator();
                    ImagePtr source{bimg::imageAlloc(&allocator, format, width, height, 0, 1, false, false, begin), bimg::imageFree};
                    if (!source)
                    {
                        throw Napi::Error::New(Env(), "Failed to allocate the compressed array layer.");
                    }
                    source->m_width = width;
                    source->m_height = height;
                    decoded.reset(bimg::imageConvert(&allocator, uploadFormat, *source, false));
                    if (!decoded || decoded->m_size != uploadSize)
                    {
                        throw Napi::Error::New(Env(), "Failed to decode the compressed array layer.");
                    }
                    upload = {static_cast<const uint8_t*>(decoded->m_data), decoded->m_size};
                }
                const bgfx::Memory* dataCopy = bgfx::copy(upload.data(), static_cast<uint32_t>(upload.size()));
                if (flipRows)
                {
                    // Match rendered array layers without modifying the caller's data.
                    FlipImage({dataCopy->data, upload.size()}, height);
                }
                if (generateMips)
                {
                    // bgfx can only generate mips for render targets; build each layer's chain on the CPU.
                    // Filter the unflipped data and flip each level afterwards, like updateTextureData, so
                    // odd-height levels pair the same rows on every backend.
                    GenerateBoxFilteredMips(Env(), uploadFormat, width, height, upload.data(), 0, mipChainInfo.numMips,
                        [texture, i, flipRows](uint8_t level, uint16_t levelWidth, uint16_t levelHeight, const uint8_t* bytes, uint32_t size) {
                            const bgfx::Memory* levelCopy{bgfx::copy(bytes, size)};
                            if (flipRows)
                            {
                                FlipImage({levelCopy->data, size}, levelHeight);
                            }
                            texture->Update2D(i, level, 0, 0, levelWidth, levelHeight, levelCopy);
                        });
                }
                texture->Update2D(i, 0, 0, 0, width, height, dataCopy);
            }
        }
        else
        {
            for (uint8_t mip = 0; mip < mipChainInfo.numMips; ++mip)
            {
                const uint16_t mipWidth{static_cast<uint16_t>(std::max(1u, static_cast<uint32_t>(width) >> mip))};
                const uint16_t mipHeight{static_cast<uint16_t>(std::max(1u, static_cast<uint32_t>(height) >> mip))};
                bgfx::TextureInfo mipInfo;
                bgfx::calcTextureSize(mipInfo, mipWidth, mipHeight, 1, false, false, 1, Cast(uploadFormat));
                for (uint16_t layer = 0; layer < allocLayers; ++layer)
                {
                    const bgfx::Memory* zeroes{bgfx::alloc(mipInfo.storageSize)};
                    std::memset(zeroes->data, 0, zeroes->size);
                    texture->Update2D(layer, mip, 0, 0, mipWidth, mipHeight, zeroes);
                }
            }
        }
#endif
    }

    void NativeEngine::LoadRawTexture3D(const Napi::CallbackInfo& info)
    {
#ifndef BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES
        throw Napi::Error::New(info.Env(), "Image loading is disabled in this build (BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES=OFF).");
#else
        const auto texture{info[0].As<Napi::Pointer<Graphics::Texture>>().Get()};
        const bool hasData{!info[1].IsNull() && !info[1].IsUndefined()};
        const gsl::span<const uint8_t> data{hasData ? GetArrayBufferViewData(info[1], "loadRawTexture3D") : gsl::span<const uint8_t>{}};
        const auto rawWidth{info[2].As<Napi::Number>().Uint32Value()};
        const auto rawHeight{info[3].As<Napi::Number>().Uint32Value()};
        const auto rawDepth{info[4].As<Napi::Number>().Uint32Value()};
        const auto format{static_cast<bimg::TextureFormat::Enum>(info[5].As<Napi::Number>().Uint32Value())};
        const auto generateMips = info[6].As<Napi::Boolean>().Value();
        const auto invertY = info[7].As<Napi::Boolean>().Value();

        if (generateMips)
        {
            throw Napi::Error::New(Env(), "Texture 3D currently do not support mipmaps.");
        }

        if (invertY)
        {
            throw Napi::Error::New(Env(), "Texture 3D currently do not support invert Y.");
        }

        // Validate before narrowing so out-of-range JS values cannot wrap into uint16_t.
        const auto maxTextureSize = MaxTextureSize();
        if (rawWidth == 0 || rawHeight == 0 || rawDepth == 0 ||
            rawWidth > maxTextureSize ||
            rawHeight > maxTextureSize ||
            rawDepth > maxTextureSize)
        {
            throw Napi::Error::New(Env(), "Invalid width, height, or depth for the 3D texture.");
        }

        const auto width{static_cast<uint16_t>(rawWidth)};
        const auto height{static_cast<uint16_t>(rawHeight)};
        const auto depth{static_cast<uint16_t>(rawDepth)};

        uint64_t flags{BGFX_TEXTURE_NONE | BGFX_SAMPLER_NONE};
        texture->Create3D(width, height, depth, false, Cast(format), flags);

        if (hasData)
        {
            // A 3D texture is one volume; keep size validation in 64-bit.
            const uint64_t expectedSize{bimg::imageGetSize(nullptr, width, height, depth, false, false, 1, format)};
            std::vector<uint8_t> widened;
            const auto resolved{ResolveRawUpload(data,
                expectedSize, static_cast<uint64_t>(width) * height * depth, Cast(format), widened)};
            if (expectedSize == 0 || resolved.empty())
            {
                throw Napi::Error::New(Env(), "The data size does not match width, height, depth and format");
            }

            const uint8_t* dataPtr = resolved.data();
            const size_t dataSize = resolved.size();

            // bgfx::Memory uses a 32-bit size.
            if (dataSize > UINT32_MAX)
            {
                throw Napi::Error::New(Env(), "The 3D texture volume size is too large.");
            }

            const bgfx::Memory* dataCopy = bgfx::copy(dataPtr, static_cast<uint32_t>(dataSize));
            if (!bgfx::getCaps()->originBottomLeft)
            {
                // Match render-to-volume storage and the shader compiler's 3D sampler Y flip.
                // Flip each XY slice independently without modifying the caller's typed array.
                const size_t sliceSize = dataSize / depth;
                for (uint16_t slice = 0; slice < depth; ++slice)
                {
                    FlipImage({dataCopy->data + sliceSize * slice, sliceSize}, height);
                }
            }
            texture->Update3D(0, 0, 0, 0, width, height, depth, dataCopy);
        }
        else
        {
            bgfx::TextureInfo volumeInfo;
            bgfx::calcTextureSize(volumeInfo, width, height, depth, false, false, 1, Cast(format));
            const bgfx::Memory* zeroes{bgfx::alloc(volumeInfo.storageSize)};
            std::memset(zeroes->data, 0, zeroes->size);
            texture->Update3D(0, 0, 0, 0, width, height, depth, zeroes);
        }
#endif
    }

    void NativeEngine::LoadCubeTexture(const Napi::CallbackInfo& info)
    {
#ifndef BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES
        throw Napi::Error::New(info.Env(), "Image loading is disabled in this build (BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES=OFF).");
#else
        const auto texture = info[0].As<Napi::Pointer<Graphics::Texture>>().Get();
        const auto data{info[1].As<Napi::Array>()};
        const auto generateMips{info[2].As<Napi::Boolean>().Value()};
        const auto invertY{info[3].As<Napi::Boolean>().Value()};
        const auto srgb{info[4].As<Napi::Boolean>().Value()};
        const auto onSuccess{info[5].As<Napi::Function>()};
        const auto onError{info[6].As<Napi::Function>()};

        // A single buffer means a self-contained cubemap container (.dds / .ktx /
        // .ktx2) that already holds all six faces and their mip chain; hand it to
        // bimg directly instead of expecting six pre-split face images.
        if (data.Length() == 1)
        {
            const auto typedArray{data[0u].As<Napi::TypedArray>()};
            const auto dataSpan{gsl::make_span(static_cast<uint8_t*>(typedArray.ArrayBuffer().Data()) + typedArray.ByteOffset(), typedArray.ByteLength())};
            auto dataRef{Napi::Persistent(typedArray)};
            struct JavaScriptState final
            {
                decltype(dataRef) Data;
                Napi::FunctionReference OnSuccess;
                Napi::FunctionReference OnError;
            };
            auto jsState{std::make_unique<JavaScriptState>(JavaScriptState{
                std::move(dataRef),
                Napi::Persistent(onSuccess),
                Napi::Persistent(onError)})};
            arcana::make_task(arcana::threadpool_scheduler, *m_cancellationSource, [dataSpan]() {
                return ParseCubeImage(Graphics::DeviceContext::GetDefaultAllocator(), dataSpan);
            }).then(arcana::inline_scheduler, *m_cancellationSource, [texture, srgb, cancellationSource{m_cancellationSource}](bimg::ImageContainer* image) {
                  // Compute the spherical harmonics from the decoded top mip before the upload
                  // hands the container's memory to bgfx.
                  auto sphericalPolynomial = ComputeCubeSphericalPolynomial(Graphics::DeviceContext::GetDefaultAllocator(), image);
                  LoadCubeTextureFromContainer(texture, image, srgb);
                  return sphericalPolynomial;
              }).then(arcana::inline_scheduler, arcana::cancellation::none(), [runtimeScheduler{m_runtimeScheduler}, jsState{std::move(jsState)}, cancellationSource{m_cancellationSource}](arcana::expected<std::array<float, SPHERICAL_POLYNOMIAL_VALUE_COUNT>, std::exception_ptr> result) mutable {
                runtimeScheduler.DispatchWithJavaScriptState(std::move(jsState), [cancellationSource{std::move(cancellationSource)}, result{std::move(result)}](JavaScriptState& jsState) mutable {
                    if (cancellationSource->cancelled())
                    {
                        return;
                    }
                    if (result.has_error())
                    {
                        jsState.OnError.Call({});
                    }
                    else
                    {
                        const auto& sphericalPolynomial{result.value()};
                        auto array{Napi::Float32Array::New(jsState.OnSuccess.Env(), sphericalPolynomial.size())};
                        float* dst{array.Data()};
                        for (size_t i = 0; i < sphericalPolynomial.size(); ++i)
                        {
                            dst[i] = sphericalPolynomial[i];
                        }
                        jsState.OnSuccess.Call({array});
                    }
                });
            });
            return;
        }

        std::array<Napi::Reference<Napi::TypedArray>, CUBE_FACE_COUNT> dataRefs;
        std::array<arcana::task<bimg::ImageContainer*, std::exception_ptr>, CUBE_FACE_COUNT> tasks;
        for (uint32_t face = 0; face < data.Length(); face++)
        {
            const auto typedArray{data[face].As<Napi::TypedArray>()};
            const auto dataSpan{gsl::make_span(static_cast<uint8_t*>(typedArray.ArrayBuffer().Data()) + typedArray.ByteOffset(), typedArray.ByteLength())};
            dataRefs[face] = Napi::Persistent(typedArray);
            tasks[face] = arcana::make_task(arcana::threadpool_scheduler, *m_cancellationSource, [dataSpan, invertY, generateMips, srgb]() {
                uint8_t authoredMipCount{};
                bimg::ImageContainer* image{ParseImage(Graphics::DeviceContext::GetDefaultAllocator(), dataSpan, &authoredMipCount)};
                image = PrepareImage(Graphics::DeviceContext::GetDefaultAllocator(), image, invertY, srgb, generateMips, authoredMipCount);
                return image;
            });
        }

        struct JavaScriptState final
        {
            decltype(dataRefs) Data;
            Napi::FunctionReference OnSuccess;
            Napi::FunctionReference OnError;
        };
        auto jsState{std::make_unique<JavaScriptState>(JavaScriptState{
            std::move(dataRefs),
            Napi::Persistent(onSuccess),
            Napi::Persistent(onError)})};
        arcana::when_all(gsl::make_span(tasks))
            .then(arcana::inline_scheduler, *m_cancellationSource, [texture, srgb, cancellationSource{m_cancellationSource}, asyncTaskScope{TrackAsyncTask()}](std::vector<bimg::ImageContainer*> images) {
                LoadCubeTextureFromImages(texture, images, srgb);
            })
            .then(arcana::inline_scheduler, arcana::cancellation::none(), [runtimeScheduler{m_runtimeScheduler}, jsState{std::move(jsState)}, cancellationSource{m_cancellationSource}](arcana::expected<void, std::exception_ptr> result) mutable {
                runtimeScheduler.DispatchWithJavaScriptState(std::move(jsState), [cancellationSource{std::move(cancellationSource)}, result{std::move(result)}](JavaScriptState& jsState) mutable {
                    if (cancellationSource->cancelled())
                    {
                        return;
                    }
                    if (result.has_error())
                    {
                        jsState.OnError.Call({});
                    }
                    else
                    {
                        jsState.OnSuccess.Call({});
                    }
                });
            });
#endif
    }

    void NativeEngine::LoadCubeTextureWithMips(const Napi::CallbackInfo& info)
    {
#ifndef BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES
        throw Napi::Error::New(info.Env(), "Image loading is disabled in this build (BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES=OFF).");
#else
        const auto texture = info[0].As<Napi::Pointer<Graphics::Texture>>().Get();
        const auto data{info[1].As<Napi::Array>()};
        const auto invertY{info[2].As<Napi::Boolean>().Value()};
        const auto srgb{info[3].As<Napi::Boolean>().Value()};
        const auto onSuccess{info[4].As<Napi::Function>()};
        const auto onError{info[5].As<Napi::Function>()};

        const auto numMips{static_cast<size_t>(data.Length())};
        std::vector<Napi::Reference<Napi::TypedArray>> dataRefs(CUBE_FACE_COUNT * numMips);
        std::vector<arcana::task<bimg::ImageContainer*, std::exception_ptr>> tasks(CUBE_FACE_COUNT * numMips);
        for (uint32_t mip = 0; mip < numMips; mip++)
        {
            const auto faceData = data[mip].As<Napi::Array>();
            for (uint32_t face = 0; face < CUBE_FACE_COUNT; face++)
            {
                const auto typedArray = faceData[face].As<Napi::TypedArray>();
                const auto dataSpan = gsl::make_span(static_cast<uint8_t*>(typedArray.ArrayBuffer().Data()) + typedArray.ByteOffset(), typedArray.ByteLength());
                dataRefs[(face * numMips) + mip] = Napi::Persistent(typedArray);
                tasks[(face * numMips) + mip] = arcana::make_task(arcana::threadpool_scheduler, *m_cancellationSource, [dataSpan, invertY, srgb]() {
                    uint8_t authoredMipCount{};
                    bimg::ImageContainer* image{ParseImage(Graphics::DeviceContext::GetDefaultAllocator(), dataSpan, &authoredMipCount)};
                    image = PrepareImage(Graphics::DeviceContext::GetDefaultAllocator(), image, invertY, srgb, false, authoredMipCount);
                    return image;
                });
            }
        }

        struct JavaScriptState final
        {
            decltype(dataRefs) Data;
            Napi::FunctionReference OnSuccess;
            Napi::FunctionReference OnError;
        };
        auto jsState{std::make_unique<JavaScriptState>(JavaScriptState{
            std::move(dataRefs),
            Napi::Persistent(onSuccess),
            Napi::Persistent(onError)})};
        arcana::when_all(gsl::make_span(tasks))
            .then(arcana::inline_scheduler, *m_cancellationSource, [texture, srgb, cancellationSource{m_cancellationSource}, asyncTaskScope{TrackAsyncTask()}](std::vector<bimg::ImageContainer*> images) {
                LoadCubeTextureFromImages(texture, images, srgb);
            })
            .then(arcana::inline_scheduler, arcana::cancellation::none(), [runtimeScheduler{m_runtimeScheduler}, jsState{std::move(jsState)}, cancellationSource{m_cancellationSource}](arcana::expected<void, std::exception_ptr> result) mutable {
                runtimeScheduler.DispatchWithJavaScriptState(std::move(jsState), [cancellationSource{std::move(cancellationSource)}, result{std::move(result)}](JavaScriptState& jsState) mutable {
                    if (cancellationSource->cancelled())
                    {
                        return;
                    }
                    if (result.has_error())
                    {
                        jsState.OnError.Call({});
                    }
                    else
                    {
                        jsState.OnSuccess.Call({});
                    }
                });
            });
#endif
    }

    Napi::Value NativeEngine::GetTextureWidth(const Napi::CallbackInfo& info)
    {
        const Graphics::Texture* texture = info[0].As<Napi::Pointer<Graphics::Texture>>().Get();
        return Napi::Value::From(info.Env(), texture->Width());
    }

    Napi::Value NativeEngine::GetTextureHeight(const Napi::CallbackInfo& info)
    {
        const Graphics::Texture* texture = info[0].As<Napi::Pointer<Graphics::Texture>>().Get();
        return Napi::Value::From(info.Env(), texture->Height());
    }

    // Meaningful for 2D and 2D-array textures. The reported value can change across
    // ExternalTexture::Update, which rewrites the layer selection on already-created textures,
    // while wrapNativeTexture resolves is2DArray/depth once at wrap time — so re-wrap if the
    // layer selection changes, or the JS texture will describe a binding that no longer holds.
    Napi::Value NativeEngine::GetTextureLayerCount(const Napi::CallbackInfo& info)
    {
        const Graphics::Texture* texture = info[0].As<Napi::Pointer<Graphics::Texture>>().Get();
        // When the texture is bound as a single-slice view (ViewNumLayers > 0, e.g. an
        // ExternalTexture wrapped with a layerIndex), report the bound layer count rather
        // than the underlying array size so consumers see a 2D texture, not an array.
        const uint16_t viewNumLayers = texture->ViewNumLayers();
        const uint16_t layerCount = viewNumLayers > 0 ? viewNumLayers : texture->NumLayers();
        return Napi::Value::From(info.Env(), layerCount);
    }

    void NativeEngine::SetTextureSampling(NativeDataStream::Reader& data)
    {
        auto& texture = *data.ReadPointer<Graphics::Texture>();
        const auto value = data.ReadUint32();

        uint32_t flags = texture.SamplerFlags();

        flags &= ~(BGFX_SAMPLER_MIN_POINT | BGFX_SAMPLER_MAG_POINT | BGFX_SAMPLER_MIP_POINT);
        flags |= value & ~TextureSampling::SAMPLER_MIP_IGNORE;
        texture.SamplerMaxLod((value & TextureSampling::SAMPLER_MIP_IGNORE) != 0 ? 0 : UINT8_MAX);

        // Disable anisotropy if either min/mag are point.
        if ((flags & BGFX_SAMPLER_MIN_POINT) != 0 || (flags & BGFX_SAMPLER_MAG_POINT) != 0)
        {
            flags &= ~(BGFX_SAMPLER_MIN_ANISOTROPIC | BGFX_SAMPLER_MAG_ANISOTROPIC);
        }

        texture.SamplerFlags(flags);
    }

    void NativeEngine::SetTextureWrapMode(NativeDataStream::Reader& data)
    {
        auto& texture = *data.ReadPointer<Graphics::Texture>();
        auto addressModeU = data.ReadUint32();
        auto addressModeV = data.ReadUint32();
        auto addressModeW = data.ReadUint32();

        uint32_t addressMode = addressModeU +
                               (addressModeV << BGFX_SAMPLER_V_SHIFT) +
                               (addressModeW << BGFX_SAMPLER_W_SHIFT);

        uint32_t flags = texture.SamplerFlags();
        flags &= ~(BGFX_SAMPLER_U_MASK | BGFX_SAMPLER_V_MASK | BGFX_SAMPLER_W_MASK);
        flags |= addressMode;
        texture.SamplerFlags(flags);
    }

    void NativeEngine::SetTextureAnisotropicLevel(NativeDataStream::Reader& data)
    {
        auto& texture = *data.ReadPointer<Graphics::Texture>();
        const auto value = data.ReadUint32();

        uint32_t flags = texture.SamplerFlags();

        flags &= ~(BGFX_SAMPLER_MIN_ANISOTROPIC | BGFX_SAMPLER_MAG_ANISOTROPIC);

        // Enable anisotropy only if neither min/mag are point.
        // Note that bgfx currently only supports no anisotropy or max anisotropy.
        if ((flags & BGFX_SAMPLER_MIN_POINT) == 0 && (flags & BGFX_SAMPLER_MAG_POINT) == 0 && value > 1)
        {
            flags |= BGFX_SAMPLER_MIN_ANISOTROPIC | BGFX_SAMPLER_MAG_ANISOTROPIC;
        }

        texture.SamplerFlags(flags);
    }

    // A zero comparison function disables depth comparison.
    void NativeEngine::SetTextureComparisonFunction(const Napi::CallbackInfo& info)
    {
        auto& texture = *info[0].As<Napi::Pointer<Graphics::Texture>>().Get();
        const uint32_t comparisonFunction = ReadUnsignedInteger(info[1], "Texture comparison function", UINT32_MAX);

        uint32_t flags = texture.SamplerFlags();
        flags &= ~BGFX_SAMPLER_COMPARE_MASK;

        switch (static_cast<TextureComparisonFunction>(comparisonFunction))
        {
            case TextureComparisonFunction::Disabled:
                break;
            case TextureComparisonFunction::Never:
                flags |= BGFX_SAMPLER_COMPARE_NEVER;
                break;
            case TextureComparisonFunction::Less:
                flags |= BGFX_SAMPLER_COMPARE_LESS;
                break;
            case TextureComparisonFunction::Equal:
                flags |= BGFX_SAMPLER_COMPARE_EQUAL;
                break;
            case TextureComparisonFunction::LessOrEqual:
                flags |= BGFX_SAMPLER_COMPARE_LEQUAL;
                break;
            case TextureComparisonFunction::Greater:
                flags |= BGFX_SAMPLER_COMPARE_GREATER;
                break;
            case TextureComparisonFunction::NotEqual:
                flags |= BGFX_SAMPLER_COMPARE_NOTEQUAL;
                break;
            case TextureComparisonFunction::GreaterOrEqual:
                flags |= BGFX_SAMPLER_COMPARE_GEQUAL;
                break;
            case TextureComparisonFunction::Always:
                flags |= BGFX_SAMPLER_COMPARE_ALWAYS;
                break;
            default:
                throw Napi::RangeError::New(info.Env(), "Texture comparison function must be 0 or a GL comparison enum between 0x0200 and 0x0207");
        }

        texture.SamplerFlags(flags);
    }

    void NativeEngine::SetTexture(NativeDataStream::Reader& data)
    {
        const UniformInfo* uniformInfo = data.ReadPointer<UniformInfo>();
        const Graphics::Texture* texture = data.ReadPointer<Graphics::Texture>();

        if ((texture->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY) != 0)
        {
            m_boundTextures.erase(uniformInfo->Stage);
            m_boundExternalTextureStages.reset(uniformInfo->Stage);
            throw std::runtime_error{"Cannot sample a render-target-only texture"};
        }

        BoundTexture bound{};
        bound.Texture = texture->Handle();
        bound.Flags = texture->SamplerFlags();
        bound.FirstLayer = texture->ViewNumLayers() != 0 ? texture->ViewFirstLayer() : 0;
        bound.NumLayers = texture->ViewNumLayers() != 0 ? texture->ViewNumLayers() : UINT16_MAX;
        bound.MaxLod = texture->SamplerMaxLod();
        bound.PointSampleHeight = ComputePointSampleHeight(*texture, bound.Flags, bound.MaxLod);
        bound.ExternalBinding = texture->GetExternalBinding();
        m_boundTextures[uniformInfo->Stage] = bound;
        m_boundExternalTextureStages.set(uniformInfo->Stage, bound.ExternalBinding != nullptr);
    }

    void NativeEngine::UnsetTexture(NativeDataStream::Reader& data)
    {
        const UniformInfo* uniformInfo = data.ReadPointer<UniformInfo>();

        m_boundTextures.erase(uniformInfo->Stage);
        m_boundExternalTextureStages.reset(uniformInfo->Stage);
    }

    void NativeEngine::DiscardAllTextures(NativeDataStream::Reader&)
    {
        m_boundTextures.clear();
        m_boundExternalTextureStages.reset();
    }

    float NativeEngine::BoundTexture::GetPointSampleHeight() const
    {
        if (!ExternalBinding)
        {
            return PointSampleHeight;
        }
        const auto* current = ExternalBinding->Value;
        return current != nullptr ? ComputePointSampleHeight(*current, Flags, MaxLod) : 0.0f;
    }

    void NativeEngine::ValidateBoundTextures() const
    {
        if (m_boundExternalTextureStages.none() || m_currentProgram == nullptr)
        {
            return;
        }
        for (const auto& [stage, sampler] : m_currentProgram->SamplerUniforms())
        {
            const auto texture = m_boundTextures.find(stage);
            if (texture != m_boundTextures.end() && texture->second.ExternalBinding)
            {
                const auto* current = texture->second.ExternalBinding->Value;
                if (current != nullptr && (current->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY) != 0)
                {
                    throw std::runtime_error{"Cannot sample a render-target-only texture"};
                }
            }
        }
    }

    void NativeEngine::ApplyBoundTextures(bgfx::Encoder* encoder)
    {
        for (const auto& [stage, sampler] : m_currentProgram->SamplerUniforms())
        {
            const auto texture = m_boundTextures.find(stage);
            if (texture == m_boundTextures.end())
            {
                encoder->setTexture(stage, sampler, BGFX_INVALID_HANDLE);
                continue;
            }
            const auto& bound = texture->second;
            if (bound.ExternalBinding)
            {
                const auto* current = bound.ExternalBinding->Value;
                if (current == nullptr)
                {
                    encoder->setTexture(stage, sampler, BGFX_INVALID_HANDLE);
                    continue;
                }
                encoder->setTexture(stage, sampler, current->Handle(),
                    current->ViewNumLayers() != 0 ? current->ViewFirstLayer() : 0,
                    current->ViewNumLayers() != 0 ? current->ViewNumLayers() : UINT16_MAX,
                    0, UINT8_MAX, bound.Flags, 0, bound.MaxLod);
                continue;
            }
            encoder->setTexture(stage, sampler, bound.Texture, bound.FirstLayer, bound.NumLayers,
                0, UINT8_MAX, bound.Flags, 0, bound.MaxLod);
        }
    }

    void NativeEngine::DeleteTexture(NativeDataStream::Reader& data)
    {
        ReleaseTexture(data.ReadPointer<Graphics::Texture>());
    }

    void NativeEngine::DeleteTextureOld(const Napi::CallbackInfo& info)
    {
        ReleaseTexture(info[0].As<Napi::Pointer<Graphics::Texture>>().Get());
    }

    void NativeEngine::ReleaseTexture(Graphics::Texture* texture)
    {
        // Deleting a bound WebGL texture unbinds it.
        for (auto it = m_boundTextures.begin(); it != m_boundTextures.end();)
        {
            const auto& bound = it->second;
            const auto* current = bound.ExternalBinding ? bound.ExternalBinding->Value : nullptr;
            const auto handle = bound.ExternalBinding
                                    ? (current != nullptr ? current->Handle() : bgfx::TextureHandle{bgfx::kInvalidHandle})
                                    : bound.Texture;
            const bool sameExternal = bound.ExternalBinding && bound.ExternalBinding == texture->GetExternalBinding();
            const bool sameHandle = bgfx::isValid(handle) && handle.idx == texture->Handle().idx;
            if (sameExternal || sameHandle)
            {
                m_boundExternalTextureStages.reset(it->first);
                it = m_boundTextures.erase(it);
            }
            else
            {
                ++it;
            }
        }
        m_deviceContext.RemoveTexture(texture->Handle());
        texture->Dispose();
    }

    Napi::Value NativeEngine::ReadTexture(const Napi::CallbackInfo& info)
    {
        return ReadTextureImpl(info, false);
    }

    Napi::Value NativeEngine::ReadTexture2(const Napi::CallbackInfo& info)
    {
        return ReadTextureImpl(info, true);
    }

    Napi::Value NativeEngine::ReadTextureImpl(const Napi::CallbackInfo& info, bool preserveFloat)
    {
        const Napi::Env env{info.Env()};

        Graphics::Texture* texture{info[0].As<Napi::Pointer<Graphics::Texture>>().Get()};
        const double requestedMipLevel{info[1].As<Napi::Number>().DoubleValue()};
        const double requestedX{info[2].As<Napi::Number>().DoubleValue()};
        const double requestedY{info[3].As<Napi::Number>().DoubleValue()};
        const double requestedWidth{info[4].As<Napi::Number>().DoubleValue()};
        const double requestedHeight{info[5].As<Napi::Number>().DoubleValue()};
        auto buffer{info[6].As<Napi::ArrayBuffer>()};
        const double requestedBufferOffset{info[7].As<Napi::Number>().DoubleValue()};
        const double requestedBufferLength{info[8].As<Napi::Number>().DoubleValue()};
        // Optional cube-map face index (0-5). -1 (or absent) means a plain 2D read.
        const double requestedFaceIndex{(info.Length() > 9 && !info[9].IsUndefined()) ? info[9].As<Napi::Number>().DoubleValue() : NO_CUBE_FACE};

        const auto deferred{Napi::Promise::Deferred::New(env)};

        // Validate JS numbers before any integer conversion can wrap or truncate them.
        const auto isUnsignedInteger = [](double value, double maximum) {
            return value >= 0 && value <= maximum && std::floor(value) == value;
        };
        if (!isUnsignedInteger(requestedMipLevel, UINT8_MAX))
        {
            deferred.Reject(Napi::Error::New(env, "readTexture mip level must be a finite integer between 0 and 255.").Value());
            return deferred.Promise();
        }
        const std::pair<const char*, double> rectangleParameters[]{
            {"x", requestedX}, {"y", requestedY}, {"width", requestedWidth}, {"height", requestedHeight}};
        for (const auto& [name, value] : rectangleParameters)
        {
            if (!isUnsignedInteger(value, UINT16_MAX))
            {
                deferred.Reject(Napi::Error::New(env, std::string{"readTexture "} + name + " must be a finite integer between 0 and 65535.").Value());
                return deferred.Promise();
            }
        }
        if (!isUnsignedInteger(requestedBufferOffset, UINT32_MAX) || !isUnsignedInteger(requestedBufferLength, UINT32_MAX))
        {
            deferred.Reject(Napi::Error::New(env, "readTexture buffer offset and length must be finite uint32 integers.").Value());
            return deferred.Promise();
        }
        if (!(requestedFaceIndex >= -1 && requestedFaceIndex <= UINT16_MAX && std::floor(requestedFaceIndex) == requestedFaceIndex))
        {
            deferred.Reject(Napi::Error::New(env, "readTexture face/layer index must be -1 or a finite uint16 integer.").Value());
            return deferred.Promise();
        }
        if (!texture->IsValid())
        {
            deferred.Reject(Napi::Error::New(env, "readTexture requires an initialized texture.").Value());
            return deferred.Promise();
        }
        uint32_t bufferOffset{static_cast<uint32_t>(requestedBufferOffset)};
        uint32_t bufferLength{static_cast<uint32_t>(requestedBufferLength)};
        const int32_t faceIndex{static_cast<int32_t>(requestedFaceIndex)};
        const bool isCubeFace{faceIndex >= 0};
        const uint16_t srcZ{isCubeFace ? static_cast<uint16_t>(faceIndex) : static_cast<uint16_t>(0)};
        uint8_t mipLevel{static_cast<uint8_t>(requestedMipLevel)};
        const uint16_t x{static_cast<uint16_t>(requestedX)};
        const uint16_t y{static_cast<uint16_t>(requestedY)};
        const uint16_t width{static_cast<uint16_t>(requestedWidth)};
        const uint16_t height{static_cast<uint16_t>(requestedHeight)};

        const auto sourceTextureFormat{texture->Format()};
        const auto sourceBlitFormat{texture->BlitFormat()};
        // The face/layer/slice index is JS-controlled and is forwarded to encoder->blit as srcZ, so validate it
        // before it can drive an out-of-bounds read inside bgfx. Babylon.js passes this argument for both
        // cube maps (face 0-5, six consecutive faces per array layer) and 2D arrays (slice index, which can
        // legitimately exceed 5), and -1 for a plain 2D read -- so the bound is the texture's srcZ extent,
        // not a flat 0-5.
        const uint16_t numLayers{texture->NumLayers() > 0 ? texture->NumLayers() : static_cast<uint16_t>(1)};
        // The mip level is JS-controlled and is both used as a shift distance below and forwarded to
        // encoder->blit. Reject it before either happens: a mip >= 32 would make the shifts undefined
        // behaviour, and any mip past the end of the chain would trip a bgfx assert. A texture created
        // without mips has numMips == 1, so this also rejects mipLevel > 0 for that case.
        bgfx::TextureInfo mipChainInfo;
        bgfx::calcTextureSize(mipChainInfo, texture->Width(), texture->Height(), texture->Is3D() ? texture->Depth() : 1, texture->IsCube(), texture->HasMips(), 1, sourceTextureFormat);
        // Guard the shift independently of the mip-chain check so malformed JS input cannot
        // trigger undefined behavior while computing the extents used by validation.
        const uint32_t mipWidth{mipLevel < std::numeric_limits<uint32_t>::digits ? std::max(1u, static_cast<uint32_t>(texture->Width()) >> mipLevel) : 0};
        const uint32_t mipHeight{mipLevel < std::numeric_limits<uint32_t>::digits ? std::max(1u, static_cast<uint32_t>(texture->Height()) >> mipLevel) : 0};
        const uint32_t mipDepth{mipLevel < std::numeric_limits<uint32_t>::digits ? std::max(1u, static_cast<uint32_t>(texture->Depth()) >> mipLevel) : 0};
        const uint32_t maxSrcZ{texture->IsCube()
                                   ? static_cast<uint32_t>(CUBE_FACE_COUNT) * numLayers
                                   : (texture->Is3D() ? mipDepth : numLayers)};
        if (mipLevel >= mipChainInfo.numMips)
        {
            deferred.Reject(Napi::Error::New(env, "readTexture mip level is out of range for this texture.").Value());
            return deferred.Promise();
        }
        if (width == 0 || height == 0 ||
            static_cast<uint32_t>(x) + width > mipWidth ||
            static_cast<uint32_t>(y) + height > mipHeight)
        {
            deferred.Reject(Napi::Error::New(env, "readTexture rectangle is out of range for this mip level.").Value());
            return deferred.Promise();
        }
        if (isCubeFace && static_cast<uint32_t>(faceIndex) >= maxSrcZ)
        {
            deferred.Reject(Napi::Error::New(env, "readTexture face/layer index is out of range for this texture.").Value());
            return deferred.Promise();
        }

        // Check the full storage size before bgfx narrows it to uint32.
        const auto targetTextureFormat{preserveFloat && IsFloatTextureFormat(sourceTextureFormat) ? bgfx::TextureFormat::RGBA32F : bgfx::TextureFormat::RGBA8};
        const auto storageSize = [&](bgfx::TextureFormat::Enum format) {
            return bimg::imageGetSize(nullptr, width, height, 1, false, false, 1, static_cast<bimg::TextureFormat::Enum>(format));
        };
        if (storageSize(sourceTextureFormat) > UINT32_MAX || storageSize(targetTextureFormat) > UINT32_MAX)
        {
            deferred.Reject(Napi::Error::New(env, "readTexture storage size exceeds uint32.").Value());
            return deferred.Promise();
        }

        // Calculate storage sizes only after validating the requested mip and rectangle.
        bgfx::TextureInfo sourceTextureInfo{};
        bgfx::calcTextureSize(sourceTextureInfo, width, height, /*depth*/ 1, /*cubeMap*/ false, /*hasMips*/ false, /*numLayers*/ 1, sourceTextureFormat);

        // Always return four-channel pixel data to match the web.
        bgfx::TextureInfo targetTextureInfo{};
        bgfx::calcTextureSize(targetTextureInfo, width, height, /*depth*/ 1, /*cubeMap*/ false, /*hasMips*/ false, /*numLayers*/ 1, targetTextureFormat);

        // Create the output buffer if one wasn't passed in.
        if (buffer.IsNull())
        {
            bufferOffset = 0;
            bufferLength = targetTextureInfo.storageSize;
            buffer = Napi::ArrayBuffer::New(env, bufferLength);
        }

        // Make sure the buffer is big enough for the offset + length. Both
        // bufferOffset and bufferLength are JS-supplied uint32_t, so widen the
        // addition to 64-bit: computing it in 32-bit can wrap around (e.g. offset
        // 0xF0000000 + length 0x20000000), letting an out-of-range offset pass this
        // gate and overflow the ArrayBuffer backing store in the memcpy below.
        if (buffer.ByteLength() < static_cast<uint64_t>(bufferOffset) + bufferLength)
        {
            deferred.Reject(Napi::Error::New(env, "Provided buffer is too small for the specified offset and length.").Value());
        }
        // Make sure the buffer is big enough to fit the output data.
        else if (targetTextureInfo.storageSize > bufferLength)
        {
            deferred.Reject(Napi::Error::New(env, "Provided buffer is too small to contain the pixel data.").Value());
        }
        else
        {
            // Acquire a FrameCompletionScope for the duration of the read operation.
            // This ensures the encoder is available for the blit (if needed) and that
            // bgfx::read lands in the same frame as the blit.
            Graphics::FrameCompletionScope scope{m_deviceContext.AcquireFrameCompletionScope()};

            bgfx::TextureHandle sourceTextureHandle{texture->Handle()};
            auto tempTexture = std::make_shared<bool>(false);

            // WebGL readPixels coordinates start at the bottom, unlike D3D/Metal/Vulkan blit coordinates.
            // Cube faces are stored in GL row order on every backend, for uploads and rendering alike.
            const bool glRowOrder{bgfx::getCaps()->originBottomLeft || texture->IsCube()};
            const uint16_t blitY{glRowOrder ? y : static_cast<uint16_t>(mipHeight - y - height)};

            // If the image needs to be cropped, the texture lacks the READ_BACK flag, or we are reading a
            // specific cube-map face, blit to a temp 2D texture. bgfx::read addresses a whole mip of one
            // slice via TextureRegion::z, but a cropped sub-rect still needs the blit path. Cube-face
            // reads use srcZ = face index on the source region of that blit.
            if (isCubeFace || x != 0 || blitY != 0 || width != mipWidth || height != mipHeight || (texture->Flags() & BGFX_TEXTURE_READ_BACK) == 0)
            {
                // Metal requires identical source and destination pixel formats. External textures can
                // override their sampling format, so use the imported native texture's format here.
                const uint64_t blitTextureFlags{BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK | (texture->BlitFlags() & BGFX_TEXTURE_SRGB)};
                const bgfx::TextureHandle blitTextureHandle{bgfx::createTexture2D(width, height, /*hasMips*/ false, /*numLayers*/ 1, sourceBlitFormat, blitTextureFlags)};

                bgfx::Encoder* encoder = GetEncoder();
                bgfx::TextureRegion dstRegion{};
                dstRegion.init(blitTextureHandle, /*x*/ 0, /*y*/ 0, width, height);
                bgfx::TextureRegion srcRegion{};
                srcRegion.init(sourceTextureHandle, x, blitY, width, height);
                srcRegion.mip = mipLevel;
                srcRegion.z = srcZ;
                encoder->blit(static_cast<uint16_t>(bgfx::getCaps()->limits.maxViews - 1), dstRegion, srcRegion);

                sourceTextureHandle = blitTextureHandle;
                *tempTexture = true;
                mipLevel = 0;
            }

            // Allocate a buffer to store the source pixel data.
            std::vector<uint8_t> textureBuffer(sourceTextureInfo.storageSize);
            struct JavaScriptState final
            {
                Napi::Env Env;
                decltype(Napi::Persistent(buffer)) Buffer;
                Napi::Promise::Deferred Deferred;
            };
            auto jsState{std::make_unique<JavaScriptState>(JavaScriptState{
                Env(),
                Napi::Persistent(buffer),
                deferred})};

            // Read the source texture (async — completes after bgfx::frame).
            m_deviceContext.ReadTextureAsync(sourceTextureHandle, textureBuffer, mipLevel)
                .then(arcana::inline_scheduler, *m_cancellationSource, [textureBuffer{std::move(textureBuffer)}, sourceTextureInfo, targetTextureInfo, glRowOrder]() mutable {
                    if (targetTextureInfo.format != sourceTextureInfo.format)
                    {
#ifndef BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES
                        throw std::runtime_error{"Texture format conversion is disabled in this build (BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES=OFF)."};
#else
                        std::vector<uint8_t> convertedTextureBuffer(targetTextureInfo.storageSize);
                        if (!bimg::imageConvert(&Graphics::DeviceContext::GetDefaultAllocator(), convertedTextureBuffer.data(), bimg::TextureFormat::Enum(targetTextureInfo.format), textureBuffer.data(), bimg::TextureFormat::Enum(sourceTextureInfo.format), sourceTextureInfo.width, sourceTextureInfo.height, /*depth*/ 1))
                        {
                            throw std::runtime_error{"Texture conversion for readback failed."};
                        }
                        textureBuffer = convertedTextureBuffer;
#endif
                    }
                    assert(textureBuffer.size() == targetTextureInfo.storageSize);
                    // Return bottom-up rows, matching WebGL readPixels on every backend.
                    if (!glRowOrder)
                    {
                        FlipImage(textureBuffer, targetTextureInfo.height);
                    }
                    return textureBuffer;
                })
                .then(arcana::inline_scheduler, arcana::cancellation::none(), [runtimeScheduler{m_runtimeScheduler}, jsState{std::move(jsState)}, bufferOffset, tempTexture, sourceTextureHandle, cancellationSource{m_cancellationSource}](arcana::expected<std::vector<uint8_t>, std::exception_ptr> result) mutable {
                    runtimeScheduler.DispatchWithJavaScriptState(std::move(jsState), [bufferOffset, tempTexture, sourceTextureHandle, cancellationSource{std::move(cancellationSource)}, result{std::move(result)}](JavaScriptState& jsState) mutable {
                        try
                        {
                            if (*tempTexture && !cancellationSource->cancelled())
                            {
                                bgfx::destroy(sourceTextureHandle);
                                *tempTexture = false;
                            }
                            if (cancellationSource->cancelled())
                            {
                                throw std::runtime_error{"NativeEngine was disposed before texture readback completed."};
                            }
                            if (result.has_error())
                            {
                                std::rethrow_exception(result.error());
                            }

                            const auto& textureBuffer{result.value()};
                            assert(jsState.Buffer.Value().ByteLength() - bufferOffset >= textureBuffer.size());
                            uint8_t* buf{static_cast<uint8_t*>(jsState.Buffer.Value().Data())};
                            std::memcpy(buf + bufferOffset, textureBuffer.data(), textureBuffer.size());
                            jsState.Deferred.Resolve(jsState.Buffer.Value());
                        }
                        catch (...)
                        {
                            jsState.Deferred.Reject(Napi::Error::New(jsState.Env, std::current_exception()).Value());
                        }
                    });
                });
        }

        return deferred.Promise();
    }

    Napi::Value NativeEngine::CreateFrameBuffer(const Napi::CallbackInfo& info)
    {
        Graphics::Texture* texture = info[0].IsNull() ? nullptr : info[0].As<Napi::Pointer<Graphics::Texture>>().Get();
        const uint16_t width = static_cast<uint16_t>(info[1].As<Napi::Number>().Uint32Value());
        const uint16_t height = static_cast<uint16_t>(info[2].As<Napi::Number>().Uint32Value());
        const bool generateStencilBuffer = info[3].As<Napi::Boolean>();
        const bool generateDepth = info[4].As<Napi::Boolean>();
        const uint32_t samples = OptionalUint32(info, 5, 1);
        const double layer = info[6].IsUndefined() ? 0 : info[6].As<Napi::Number>().DoubleValue();
        const bool isCube = texture != nullptr && texture->IsCube();
        if (isCube && samples > 1)
        {
            throw Napi::Error::New(info.Env(), "Multisampled cube render targets are not supported");
        }
        const uint16_t maxLayer = texture == nullptr ? 0 : isCube        ? LAST_CUBE_FACE
                                                       : texture->Is3D() ? texture->Depth() - 1
                                                                         : texture->NumLayers() - 1;
        if (!std::isfinite(layer) || layer != std::floor(layer) || layer < 0 || layer > maxLayer)
        {
            throw Napi::RangeError::New(info.Env(), isCube
                                                        ? "Cube frame buffer face must be an integer between 0 and 5"
                                                        : "Frame buffer layer must be an integer within the texture");
        }
        const uint16_t mip = static_cast<uint16_t>(OptionalUint32(info, 7));
        // Explicitly authored mip levels must not trigger automatic generation.
        const bool autoGenerateMips = OptionalBool(info, 8, true);

        const bool requestDepthStencilTexture = texture != nullptr && !texture->IsValid();
        if (requestDepthStencilTexture && !generateDepth && !generateStencilBuffer)
        {
            throw Napi::Error::New(info.Env(), "An uninitialized texture requires a depth/stencil attachment");
        }
        Graphics::Texture* const colorTextures[]{texture};
        const gsl::span<Graphics::Texture* const> colorAttachments{colorTextures, texture != nullptr && !requestDepthStencilTexture ? 1u : 0u};

        return CreateFrameBufferImpl(info.Env(), colorAttachments, width, height, generateStencilBuffer, generateDepth, samples, static_cast<uint16_t>(layer), mip, {},
            nullptr, autoGenerateMips ? UINT8_MAX : 0, requestDepthStencilTexture ? texture : nullptr);
    }

    Napi::Value NativeEngine::CreateMultiFrameBuffer(const Napi::CallbackInfo& info)
    {
        const auto colorTexturesArray = info[0].As<Napi::Array>();
        const uint16_t width = static_cast<uint16_t>(info[1].As<Napi::Number>().Uint32Value());
        const uint16_t height = static_cast<uint16_t>(info[2].As<Napi::Number>().Uint32Value());
        const bool generateStencilBuffer = info[3].As<Napi::Boolean>();
        const bool generateDepth = info[4].As<Napi::Boolean>();
        const uint32_t samples = OptionalUint32(info, 5, 1);

        const uint32_t colorCount = colorTexturesArray.Length();
        // BGFX_CONFIG_MAX_FRAME_BUFFER_ATTACHMENTS is 8, so at most 8 color attachments fit alongside the depth attachment.
        std::array<Graphics::Texture*, MAXIMUM_COLOR_ATTACHMENTS> colorTextures{};
        if (colorCount > colorTextures.size())
        {
            throw Napi::Error::New(info.Env(), "Invalid number of color attachments for multi render target frame buffer");
        }

        for (uint32_t i = 0; i < colorCount; ++i)
        {
            colorTextures[i] = colorTexturesArray.Get(i).As<Napi::Pointer<Graphics::Texture>>().Get();
        }

        std::array<uint16_t, MAXIMUM_COLOR_ATTACHMENTS> perAttachmentLayers{};
        uint32_t layerCount = 0;
        if (info.Length() > 6 && info[6].IsArray())
        {
            const auto layersArray = info[6].As<Napi::Array>();
            const uint32_t rawLayerCount = layersArray.Length();
            layerCount = rawLayerCount < static_cast<uint32_t>(perAttachmentLayers.size()) ? rawLayerCount : static_cast<uint32_t>(perAttachmentLayers.size());
            for (uint32_t i = 0; i < layerCount; ++i)
            {
                perAttachmentLayers[i] = static_cast<uint16_t>(layersArray.Get(i).As<Napi::Number>().Uint32Value());
            }
        }

        // Clear and geometry passes may share an explicitly supplied depth texture.
        Graphics::Texture* explicitDepthTexture = nullptr;
        if (info.Length() > 7 && !info[7].IsUndefined() && !info[7].IsNull())
        {
            explicitDepthTexture = info[7].As<Napi::Pointer<Graphics::Texture>>().Get();
        }

        uint8_t autoGenerateMipMask = UINT8_MAX;
        if (info.Length() > 8 && !info[8].IsUndefined())
        {
            if (!info[8].IsArray())
            {
                throw Napi::TypeError::New(info.Env(), "Multi render target mip generation flags must be an array");
            }
            const auto mipFlags = info[8].As<Napi::Array>();
            if (mipFlags.Length() != colorCount)
            {
                throw Napi::RangeError::New(info.Env(), "Multi render target mip generation flags must match the color attachment count");
            }
            autoGenerateMipMask = 0;
            for (uint32_t i = 0; i < colorCount; ++i)
            {
                const auto flag = mipFlags.Get(i);
                if (!flag.IsBoolean())
                {
                    throw Napi::TypeError::New(info.Env(), "Multi render target mip generation flags must be booleans");
                }
                if (flag.As<Napi::Boolean>())
                {
                    autoGenerateMipMask |= static_cast<uint8_t>(1 << i);
                }
            }
        }

        return CreateFrameBufferImpl(info.Env(), gsl::span<Graphics::Texture* const>{colorTextures.data(), colorCount}, width, height, generateStencilBuffer, generateDepth, samples, 0, 0, gsl::span<const uint16_t>{perAttachmentLayers.data(), layerCount}, explicitDepthTexture, autoGenerateMipMask);
    }

    Napi::Value NativeEngine::CreateFrameBufferImpl(Napi::Env env, gsl::span<Graphics::Texture* const> colorTextures, uint16_t width, uint16_t height, bool generateStencilBuffer, bool generateDepth, uint32_t samples, uint16_t layer, uint16_t mip, gsl::span<const uint16_t> perAttachmentLayers, Graphics::Texture* explicitDepthTexture, uint8_t autoGenerateMipMask, Graphics::Texture* depthStencilTexture)
    {
        const bgfx::Caps* caps = bgfx::getCaps();
        if (samples > 1)
        {
            for (Graphics::Texture* texture : colorTextures)
            {
                if (texture != nullptr && texture->IsCube())
                {
                    throw Napi::Error::New(env, "Multisampled cube render targets are not supported");
                }
            }
            if (depthStencilTexture != nullptr && depthStencilTexture->IsCube())
            {
                throw Napi::Error::New(env, "Multisampled cube render targets are not supported");
            }
        }
        const uint32_t colorCount = static_cast<uint32_t>(colorTextures.size());
        // One slot per color attachment, plus a single depth/stencil attachment only when one is
        // generated. bgfx caps the total via maxFBAttachments; reject out-of-range counts up front
        // rather than relying on the validation assert.
        const uint32_t depthStencilCount = (generateStencilBuffer || generateDepth) ? 1u : 0u;
        if (colorCount + depthStencilCount > caps->limits.maxFBAttachments)
        {
            throw Napi::Error::New(env, "Invalid number of color attachments for frame buffer");
        }

        // BGFX_CONFIG_MAX_FRAME_BUFFER_ATTACHMENTS is 8, so 8 color + 1 depth fits in a fixed array.
        std::array<bgfx::Attachment, MAXIMUM_FRAME_BUFFER_ATTACHMENTS> attachments{};
        uint8_t numAttachments = 0;
        uint8_t depthOneVolumeAttachmentMask{};
        uint8_t signedIntegerColorAttachmentMask{};
        uint8_t unsignedIntegerColorAttachmentMask{};

        // An uninitialized texture requests a sampleable depth attachment.
        Graphics::Texture* depthStencilTextureRequest = depthStencilTexture;

        uint32_t colorIndex = 0;
        for (Graphics::Texture* texture : colorTextures)
        {
            const uint16_t attachmentLayer = (colorIndex < perAttachmentLayers.size()) ? perAttachmentLayers[colorIndex] : layer;
            const bool autoGenerateMips = 0 != (autoGenerateMipMask & (1 << colorIndex));
            ++colorIndex;

            if (texture == nullptr)
            {
                continue;
            }

            if (!bgfx::isValid(texture->Handle()))
            {
                // Do not attach an uninitialized depth request as color.
                depthStencilTextureRequest = texture;
                continue;
            }

            const auto layers = texture->IsCube() ? CUBE_FACE_COUNT : texture->Is3D() ? std::max(1, texture->Depth() >> mip)
                                                                                      : texture->NumLayers();
            if (attachmentLayer >= layers)
            {
                throw Napi::RangeError::New(env, "Frame buffer layer must be an integer within the texture");
            }
            if (texture->Is3D() && texture->Depth() == 1 && mip == 0)
            {
                depthOneVolumeAttachmentMask |= static_cast<uint8_t>(1 << numAttachments);
            }

            if (mip == 0 && autoGenerateMips && texture->HasMips() &&
                (texture->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY) != 0)
            {
                throw Napi::Error::New(env, "Cannot generate mipmaps for a render-target-only texture");
            }

            // Auto-generation requires format support and a base-mip attachment.
            // Never regenerate explicitly authored chains: resolving mip 0 would overwrite higher levels.
            const bool autoGenMips = (mip == 0) && autoGenerateMips &&
                                     (texture->Flags() & BGFX_TEXTURE_RT_WRITE_ONLY) == 0 &&
                                     (0 != (caps->formats[texture->Format()] & BGFX_CAPS_FORMAT_TEXTURE_MIP_AUTOGEN));
            attachments[numAttachments++].init(texture->Handle(), bgfx::Access::Write, attachmentLayer, 1, mip, autoGenMips ? BGFX_ATTACHMENT_AUTO_GEN_MIPS : BGFX_ATTACHMENT_NONE);

            const auto encoding = bx::EncodingType::Enum(bimg::getBlockInfo(bimg::TextureFormat::Enum(texture->Format())).encoding);
            if (encoding == bx::EncodingType::Int)
            {
                signedIntegerColorAttachmentMask |= static_cast<uint8_t>(1 << (numAttachments - 1));
            }
            else if (encoding == bx::EncodingType::Uint)
            {
                unsignedIntegerColorAttachmentMask |= static_cast<uint8_t>(1 << (numAttachments - 1));
            }
        }
        const uint8_t colorAttachmentMask{static_cast<uint8_t>((1u << numAttachments) - 1)};

        // Create and alias shared depth once; subsequent framebuffers borrow its handle.
        bool borrowedExplicitDepth = false;
        // Match the depth-array slice to the color attachment's cascade layer.
        const uint16_t depthAttachLayer = (perAttachmentLayers.size() > 0) ? perAttachmentLayers[0] : layer;
        if (explicitDepthTexture != nullptr)
        {
            if (bgfx::isValid(explicitDepthTexture->Handle()))
            {
                const uint16_t attachLayer =
                    (explicitDepthTexture->NumLayers() > 1) ? depthAttachLayer : static_cast<uint16_t>(0);
                attachments[numAttachments++].init(explicitDepthTexture->Handle(), bgfx::Access::Write, attachLayer, 1, 0, BGFX_ATTACHMENT_NONE);
                borrowedExplicitDepth = true;
            }
            else
            {
                depthStencilTextureRequest = explicitDepthTexture;
            }
        }

        const bool requestDepthStencilTexture = (depthStencilTextureRequest != nullptr);

        bgfx::TextureHandle depthStencilTextureHandle = BGFX_INVALID_HANDLE;
        int8_t depthStencilAttachmentIndex = -1;
        bgfx::TextureFormat::Enum depthStencilTextureFormat = bgfx::TextureFormat::Unknown;
        uint64_t depthStencilTextureFlags = 0;
        uint16_t depthStencilNumLayers = 1;
        std::shared_ptr<Graphics::GeneratedDepthStencil> generatedDepthStencil{};
        bool createdDepthStencil = false;
        if ((generateStencilBuffer || generateDepth) && !borrowedExplicitDepth)
        {
            if (generateStencilBuffer && !generateDepth)
            {
                JsConsoleLogger::LogWarn(env, "Stencil without depth is not supported, assuming depth and stencil");
            }

            // Standalone depth is readable; ordinary depth attachments remain write-only.
            // RT and MSAA levels share an exclusive flag field and must not be ORed together.
            const uint64_t depthRtFlag = RenderTargetSamplesToBgfxRtFlag(samples);
            auto flags = requestDepthStencilTexture ? depthRtFlag : (BGFX_TEXTURE_RT_WRITE_ONLY | depthRtFlag);

            // Readable MSAA depth must be sampled per-sample, not resolved.
            if (requestDepthStencilTexture)
            {
                const uint64_t msaaBits = (flags & BGFX_TEXTURE_RT_MSAA_MASK) >> BGFX_TEXTURE_RT_MSAA_SHIFT;
                if (msaaBits > 1)
                {
                    flags |= BGFX_TEXTURE_MSAA_SAMPLE;
                }

                // Match the depth-array size to the color array for cascaded shadows.
                for (Graphics::Texture* colorTexture : colorTextures)
                {
                    if (colorTexture != nullptr && bgfx::isValid(colorTexture->Handle()) && colorTexture->NumLayers() > depthStencilNumLayers)
                    {
                        depthStencilNumLayers = colorTexture->NumLayers();
                    }
                }
            }

            // Prefer a supported depth RT format. Android retains D24S8 for Mali compatibility:
            // https://forum.babylonjs.com/t/post-processing-graphics-glitch/49523
            bgfx::TextureFormat::Enum depthStencilFormat{bgfx::TextureFormat::D24S8};
            const auto selectDepthStencilFormat = [&]() {
                depthStencilFormat = bgfx::TextureFormat::D24S8;
#ifndef ANDROID
                if (!generateStencilBuffer)
                {
                    if (bgfx::isTextureValid(0, false, depthStencilNumLayers, bgfx::TextureFormat::D32F, flags))
                    {
                        depthStencilFormat = bgfx::TextureFormat::D32F;
                    }
                    else if (bgfx::isTextureValid(0, false, depthStencilNumLayers, bgfx::TextureFormat::D24, flags))
                    {
                        depthStencilFormat = bgfx::TextureFormat::D24;
                    }
                }
#endif
                return bgfx::isTextureValid(0, false, depthStencilNumLayers, depthStencilFormat, flags);
            };
            bool depthStencilFormatValid = selectDepthStencilFormat();
            if (!depthStencilFormatValid && (flags & BGFX_TEXTURE_MSAA_SAMPLE) != 0 && depthStencilNumLayers == 1)
            {
                // GLES 3.0 has no multisampled textures; bgfx resolves MSAA depth into single-sample storage there.
                // bgfx GL has no multisampled renderbuffer path for arrays, so layered targets keep failing.
                flags &= ~BGFX_TEXTURE_MSAA_SAMPLE;
                depthStencilFormatValid = selectDepthStencilFormat();
            }
            if (!depthStencilFormatValid)
            {
                throw Napi::Error::New(env, "No supported depth/stencil texture format for frame buffer");
            }

            // Like WebGL, the framebuffers for the faces or layers of one render target share a single depth/stencil.
            Graphics::Texture* const layeredColorTexture = !requestDepthStencilTexture && colorTextures.size() == 1 && perAttachmentLayers.empty() &&
                                                                   colorTextures[0] != nullptr && bgfx::isValid(colorTextures[0]->Handle()) &&
                                                                   (colorTextures[0]->IsCube() || colorTextures[0]->Is3D() || colorTextures[0]->NumLayers() > 1)
                ? colorTextures[0]
                : nullptr;
            if (layeredColorTexture != nullptr)
            {
                generatedDepthStencil = layeredColorTexture->FindLayerDepthStencil(width, height, depthStencilFormat, flags, depthStencilNumLayers);
            }

            if (generatedDepthStencil)
            {
                depthStencilTextureHandle = generatedDepthStencil->Handle();
            }
            else
            {
                depthStencilTextureHandle = bgfx::createTexture2D(width, height, false, depthStencilNumLayers, depthStencilFormat, flags);
                createdDepthStencil = true;
                if (layeredColorTexture != nullptr)
                {
                    generatedDepthStencil = std::make_shared<Graphics::GeneratedDepthStencil>(m_deviceContext, depthStencilTextureHandle, width, height, depthStencilFormat, flags, depthStencilNumLayers);
                    layeredColorTexture->AddLayerDepthStencil(generatedDepthStencil);
                }
            }
            depthStencilTextureFormat = depthStencilFormat;
            depthStencilTextureFlags = flags;

            // Depth mip generation is unsupported and can crash D3D11 resolves.
            depthStencilAttachmentIndex = numAttachments;
            const uint16_t attachLayer = (depthStencilNumLayers > 1) ? depthAttachLayer : static_cast<uint16_t>(0);
            attachments[numAttachments++].init(depthStencilTextureHandle, bgfx::Access::Write, attachLayer, 1, 0, BGFX_ATTACHMENT_NONE);
        }

        // Validate first: bgfx::createFrameBuffer asserts on invalid attachments in debug builds
        // instead of returning an invalid handle.
        bx::Error fbErr;
        bgfx::isFrameBufferValid(numAttachments, attachments.data(), &fbErr);
        bgfx::FrameBufferHandle frameBufferHandle = BGFX_INVALID_HANDLE;
        if (fbErr.isOk())
        {
            frameBufferHandle = bgfx::createFrameBuffer(numAttachments, attachments.data());
        }

        if (!bgfx::isValid(frameBufferHandle))
        {
            if (createdDepthStencil && !generatedDepthStencil)
            {
                bgfx::destroy(depthStencilTextureHandle);
            }

            // Report bgfx's specific framebuffer validation failure.
            const bx::StringView reason = fbErr.getMessage();
            char message[FRAME_BUFFER_VALIDATION_MESSAGE_LENGTH];
            snprintf(message, sizeof(message), "Failed to create frame buffer: %.*s",
                static_cast<int>(reason.getLength()), reason.getPtr());
            throw Napi::Error::New(env, message);
        }

        // Stencil-only requests also allocate depth; report it so clears and Z-writes remain enabled.
        const bool hasDepthAttachment = generateDepth || generateStencilBuffer || borrowedExplicitDepth;

        // Shared depth is texture-owned; standalone aliases borrow framebuffer-owned depth.
        bool frameBufferOwnsDepth = depthStencilAttachmentIndex >= 0;
        if (depthStencilTextureRequest != nullptr && depthStencilAttachmentIndex >= 0)
        {
            const bool textureOwnsDepth = depthStencilTexture == nullptr;
            depthStencilTextureRequest->Attach(bgfx::getTexture(frameBufferHandle, static_cast<uint8_t>(depthStencilAttachmentIndex)),
                textureOwnsDepth, width, height, false, depthStencilNumLayers, depthStencilTextureFormat, depthStencilTextureFlags);
            if (textureOwnsDepth)
            {
                frameBufferOwnsDepth = false;
            }
        }
        if (frameBufferOwnsDepth && !generatedDepthStencil)
        {
            generatedDepthStencil = std::make_shared<Graphics::GeneratedDepthStencil>(m_deviceContext, depthStencilTextureHandle, width, height, depthStencilTextureFormat, depthStencilTextureFlags, depthStencilNumLayers);
        }

        const bool isMultisampled = RenderTargetSamplesToBgfxRtFlag(samples) != BGFX_TEXTURE_RT;
        Graphics::FrameBuffer* frameBuffer = new Graphics::FrameBuffer(m_deviceContext, frameBufferHandle, width, height, false, hasDepthAttachment, generateStencilBuffer, -1, isMultisampled, depthOneVolumeAttachmentMask);
        frameBuffer->SetGeneratedDepthStencil(std::move(generatedDepthStencil));
        frameBuffer->SetColorAttachmentMasks(colorAttachmentMask, signedIntegerColorAttachmentMask, unsignedIntegerColorAttachmentMask);

        // Like ANGLE on D3D, render cube faces upside down on top-left-origin backends so their rows land
        // in GL order. Cube directions are sampled unflipped, so this keeps rendered faces consistent with
        // uploaded faces and with WebGL without any Babylon.js compensation. 2D targets keep top-left rows,
        // which the shader compiler's sampler coordinate flip already accounts for.
        if (!caps->originBottomLeft)
        {
            bool cubeTarget{false};
            for (Graphics::Texture* texture : colorTextures)
            {
                cubeTarget = cubeTarget || (texture != nullptr && bgfx::isValid(texture->Handle()) && texture->IsCube());
            }
            cubeTarget = cubeTarget || (explicitDepthTexture != nullptr && explicitDepthTexture->IsCube());
            frameBuffer->SetGLRowOrder(cubeTarget);
        }

        return Napi::Pointer<Graphics::FrameBuffer>::Create(env, frameBuffer, Napi::NapiPointerDeleter(frameBuffer));
    }

    // shareFrameBufferDepthStencil(frameBuffer, texture): boolean
    // Moves the depth/stencil a framebuffer generated into texture, so other framebuffers can attach it with its
    // current contents (like sharing a WebGL depth renderbuffer). The framebuffer keeps rendering to it, and the
    // texture now owns it. A generated depth buffer is write-only, so the texture can be attached but not sampled.
    // The framebuffers of all faces or layers of a cube or array render target attach one generated depth/stencil,
    // so sharing it from any of them shares the depth of the whole render target.
    // Returns false and leaves texture untouched when the framebuffer has no generated depth/stencil of its own.
    Napi::Value NativeEngine::ShareFrameBufferDepthStencil(const Napi::CallbackInfo& info)
    {
        Graphics::FrameBuffer* frameBuffer = info[0].As<Napi::Pointer<Graphics::FrameBuffer>>().Get();
        Graphics::Texture* texture = info[1].As<Napi::Pointer<Graphics::Texture>>().Get();

        const auto depthStencil{frameBuffer->ReleaseDepthStencil()};
        if (!bgfx::isValid(depthStencil.Handle))
        {
            return Napi::Boolean::New(info.Env(), false);
        }

        texture->Attach(depthStencil.Handle, true, frameBuffer->Width(), frameBuffer->Height(), false, depthStencil.NumLayers, depthStencil.Format, depthStencil.Flags);
        return Napi::Boolean::New(info.Env(), true);
    }

    // TODO: This doesn't get called when an Engine instance is disposed.
    void NativeEngine::DeleteFrameBuffer(NativeDataStream::Reader& data)
    {
        data.ReadPointer<Graphics::FrameBuffer>()->Dispose();
    }

    void NativeEngine::BindFrameBuffer(NativeDataStream::Reader& data)
    {
        Graphics::FrameBuffer* frameBuffer = data.ReadPointer<Graphics::FrameBuffer>();
        if (m_boundFrameBuffer != nullptr)
        {
            m_boundFrameBuffer->Unbind();
        }
        m_boundFrameBuffer = frameBuffer;
        BindWithScissor(*m_boundFrameBuffer);
        m_boundFrameBufferNeedsRebinding.Set(false);
    }

    void NativeEngine::UnbindFrameBuffer(NativeDataStream::Reader& data)
    {
        const Graphics::FrameBuffer* frameBuffer = data.ReadPointer<Graphics::FrameBuffer>();

        assert(m_boundFrameBuffer == frameBuffer);
        UNUSED(frameBuffer);

        m_boundFrameBuffer->Unbind();
        m_boundFrameBuffer = nullptr;
        m_boundFrameBufferNeedsRebinding.Set(false);
    }

    void NativeEngine::GenerateMipMaps(NativeDataStream::Reader& data)
    {
        data.ReadPointer<Graphics::Texture>()->GenerateMipMaps();
        if (m_boundFrameBuffer != nullptr)
        {
            // Subsequent draws must use a later view than the explicit generation pass.
            m_boundFrameBuffer->Bind();
        }
    }

    VertexBuffer::InstanceDataLayout NativeEngine::GetInstanceDataLayout() const
    {
        if (m_currentProgram == nullptr || m_boundVertexArray == nullptr)
        {
            return {};
        }

        return VertexBuffer::CreateInstanceDataLayout(
            m_boundVertexArray->GetInstances(),
            m_currentProgram->BuiltInInstanceDataSlots(),
            bgfx::getCaps()->limits.maxInstanceData);
    }

    // Note: For legacy reasons JS might call this function for instance drawing.
    // In that case the instanceCount will be calculated inside the SetVertexBuffers method.
    void NativeEngine::DrawIndexed(NativeDataStream::Reader& data)
    {
        DrawIndexedImpl(data, false);
    }

    void NativeEngine::DrawIndexedInstanced(NativeDataStream::Reader& data)
    {
        DrawIndexedImpl(data, true);
    }

    void NativeEngine::DrawIndexedImpl(NativeDataStream::Reader& data, bool instanced)
    {
        const uint32_t fillMode = data.ReadUint32();
        const uint32_t indexStart = data.ReadUint32();
        const uint32_t indexCount = data.ReadUint32();
        const uint32_t instanceCount = instanced ? data.ReadUint32() : 0;

        ValidateBoundTextures();
        bgfx::Encoder* encoder = GetEncoder();
        // A pending back buffer reset clears the encoder, so run it before binding geometry.
        GetBoundFrameBuffer();
        const auto instanceDataLayout = GetInstanceDataLayout();
        bool shouldDraw = true;
        if (m_boundVertexArray != nullptr)
        {
            MatchStorageVertexStrides(encoder, *m_boundVertexArray);
            const bgfx::DynamicVertexBufferHandle repacked = instanced
                ? RepackStorageInstances(m_boundVertexArray, instanceDataLayout, instanceCount)
                : bgfx::DynamicVertexBufferHandle{bgfx::kInvalidHandle};
            if (RequiresPrimitiveExpansion(fillMode))
            {
                shouldDraw = m_boundVertexArray->SetExpandedIndexBuffer(
                    encoder, static_cast<PrimitiveModeExpansion::Mode>(fillMode), indexStart, indexCount);
            }
            else
            {
                m_boundVertexArray->SetIndexBuffer(encoder, indexStart, indexCount);
            }
            m_boundVertexArray->SetVertexBuffers(encoder, m_instanceDataBufferPool, 0, std::numeric_limits<uint32_t>::max(), instanceCount, instanceDataLayout);
            if (bgfx::isValid(repacked))
            {
                encoder->setInstanceDataBuffer(repacked, 0, instanceCount);
            }
        }
        else if (RequiresPrimitiveExpansion(fillMode))
        {
            throw std::runtime_error{"Primitive expansion requires a bound vertex array"};
        }
        if (!shouldDraw)
        {
            // Drop the bindings made for the skipped draw, as Submit would, so they cannot leak into the next draw.
            encoder->discard(BGFX_DISCARD_ALL);
            return;
        }

        DrawInternal(encoder, fillMode, instanceDataLayout);
    }

    // Note: For legacy reasons JS might call this function for instance drawing.
    // In that case the instanceCount will be calculated inside the SetVertexBuffers method.
    void NativeEngine::Draw(NativeDataStream::Reader& data)
    {
        DrawImpl(data, false);
    }

    void NativeEngine::DrawInstanced(NativeDataStream::Reader& data)
    {
        DrawImpl(data, true);
    }

    void NativeEngine::DrawImpl(NativeDataStream::Reader& data, bool instanced)
    {
        const uint32_t fillMode = data.ReadUint32();
        const uint32_t verticesStart = data.ReadUint32();
        const uint32_t verticesCount = data.ReadUint32();
        const uint32_t instanceCount = instanced ? data.ReadUint32() : 0;

        ValidateBoundTextures();
        bgfx::Encoder* encoder = GetEncoder();
        // A pending back buffer reset clears the encoder, so run it before binding geometry.
        GetBoundFrameBuffer();
        const auto instanceDataLayout = GetInstanceDataLayout();
        bool shouldDraw = true;
        if (m_boundVertexArray != nullptr)
        {
            MatchStorageVertexStrides(encoder, *m_boundVertexArray);
            // GPU-written instance sources are repacked by a compute dispatch before draw bindings.
            const bgfx::DynamicVertexBufferHandle repacked = instanced
                ? RepackStorageInstances(m_boundVertexArray, instanceDataLayout, instanceCount)
                : bgfx::DynamicVertexBufferHandle{bgfx::kInvalidHandle};
            m_boundVertexArray->SetVertexBuffers(encoder, m_instanceDataBufferPool, verticesStart, verticesCount, instanceCount, instanceDataLayout);
            if (RequiresPrimitiveExpansion(fillMode))
            {
                shouldDraw = m_boundVertexArray->SetExpandedUnindexedBuffer(
                    encoder, static_cast<PrimitiveModeExpansion::Mode>(fillMode), verticesCount);
            }
            if (bgfx::isValid(repacked))
            {
                encoder->setInstanceDataBuffer(repacked, 0, instanceCount);
            }
        }
        else if (RequiresPrimitiveExpansion(fillMode))
        {
            throw std::runtime_error{"Primitive expansion requires a bound vertex array"};
        }
        if (!shouldDraw)
        {
            // Drop the bindings made for the skipped draw, as Submit would, so they cannot leak into the next draw.
            encoder->discard(BGFX_DISCARD_ALL);
            return;
        }

        DrawInternal(encoder, fillMode, instanceDataLayout);
    }

    void NativeEngine::Clear(NativeDataStream::Reader& data)
    {
        ClearImpl(data, false);
    }

    void NativeEngine::Clear2(NativeDataStream::Reader& data)
    {
        ClearImpl(data, true);
    }

    void NativeEngine::ClearImpl(NativeDataStream::Reader& data, bool hasAttachmentMask)
    {
        uint16_t flags{0};

        const bool shouldClearColor{static_cast<bool>(data.ReadUint32())};
        const float r{data.ReadFloat32()};
        const float g{data.ReadFloat32()};
        const float b{data.ReadFloat32()};
        const float a{data.ReadFloat32()};
        const bool shouldClearDepth{static_cast<bool>(data.ReadUint32())};
        const float depth{data.ReadFloat32()};
        const bool shouldClearStencil{static_cast<bool>(data.ReadUint32())};
        const uint8_t stencil{static_cast<uint8_t>(data.ReadUint32())};
        const uint32_t attachmentMaskArg{hasAttachmentMask ? data.ReadUint32() : UINT8_MAX};
        const uint8_t colorAttachmentMask{static_cast<uint8_t>(attachmentMaskArg & UINT8_MAX)};
        const auto operation = (attachmentMaskArg & CLEAR_ATTACHMENTS_OPERATION) != 0
                                   ? Graphics::ClearOperation::ClearAttachments
                                   : Graphics::ClearOperation::Clear;

        bgfx::Encoder* encoder = GetEncoder();

        // Preserve out-of-range OIT clear colors without RGBA8 quantization.
        if (shouldClearColor)
        {
            flags |= BGFX_CLEAR_COLOR;
        }

        if (shouldClearDepth && (!m_boundFrameBuffer || m_boundFrameBuffer->HasDepth()))
        {
            flags |= BGFX_CLEAR_DEPTH;
        }

        if (shouldClearStencil && (!m_boundFrameBuffer || m_boundFrameBuffer->HasStencil()))
        {
            flags |= BGFX_CLEAR_STENCIL;
        }

        GetBoundFrameBuffer().Clear(*encoder, flags, r, g, b, a, depth, stencil, colorAttachmentMask, false, operation);
    }

    Napi::Value NativeEngine::GetRenderWidth(const Napi::CallbackInfo& info)
    {
        return Napi::Value::From(info.Env(), std::floor(m_deviceContext.GetWidth() / m_deviceContext.GetHardwareScalingLevel()));
    }

    Napi::Value NativeEngine::GetRenderHeight(const Napi::CallbackInfo& info)
    {
        return Napi::Value::From(info.Env(), std::floor(m_deviceContext.GetHeight() / m_deviceContext.GetHardwareScalingLevel()));
    }

    Napi::Value NativeEngine::GetHardwareScalingLevel(const Napi::CallbackInfo& info)
    {
        return Napi::Value::From(info.Env(), m_deviceContext.GetHardwareScalingLevel());
    }

    void NativeEngine::SetHardwareScalingLevel(const Napi::CallbackInfo& info)
    {
        const auto level = info[0].As<Napi::Number>().FloatValue();
        m_deviceContext.SetHardwareScalingLevel(level);
    }

    Napi::Value NativeEngine::CreateImageBitmap(const Napi::CallbackInfo& info)
    {
#ifndef BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES
        throw Napi::Error::New(info.Env(), "Image loading is disabled in this build (BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES=OFF).");
#else
        const Napi::Env env{info.Env()};
        bimg::ImageContainer* image{nullptr};
        bool allocatedImage{false};

        if (info[0].IsArrayBuffer())
        {
            const auto data{info[0].As<Napi::ArrayBuffer>()};

            if (!data.ByteLength())
            {
                throw Napi::Error::New(env, "CreateImageBitmap array buffer is empty.");
            }

            image = ParseImage(Graphics::DeviceContext::GetDefaultAllocator(), gsl::make_span(static_cast<uint8_t*>(data.Data()), data.ByteLength()));
            allocatedImage = true;
        }
        else if (info[0].IsObject())
        {
            auto imageObject = info[0].As<Napi::Object>();
            if (imageObject.Has("_imageContainer"))
            {
                const auto napiImageContainer = imageObject.Get("_imageContainer");
                if (!napiImageContainer.IsNull())
                {
                    const auto napiPointer = napiImageContainer.As<Napi::Pointer<bimg::ImageContainer>>();
                    image = napiPointer.Get();
                }
            }
        }

        if (image == nullptr)
        {
            throw Napi::Error::New(env, "CreateImageBitmap parameter is not an array buffer or Image object.");
        }

        Napi::Object imageBitmap{Napi::Object::New(env)};
        Napi::Uint8Array buffer{Napi::Uint8Array::New(env, image->m_size)};
        std::memcpy(buffer.Data(), image->m_data, image->m_size);

        imageBitmap.Set("data", buffer);
        imageBitmap.Set("width", Napi::Value::From(env, image->m_width));
        imageBitmap.Set("height", Napi::Value::From(env, image->m_height));
        imageBitmap.Set("depth", Napi::Value::From(env, bimg::imageGetNumSlices(*image)));
        imageBitmap.Set("numLayers", Napi::Value::From(env, image->m_numLayers));
        imageBitmap.Set("format", Napi::Value::From(env, static_cast<uint32_t>(image->m_format)));
        // Match ImageBitmap.close(): release the pixel data and report a zero size.
        imageBitmap.Set("close", Napi::Function::New(env, [](const Napi::CallbackInfo& info) {
            if (!info.This().IsObject())
            {
                throw Napi::TypeError::New(info.Env(), "ImageBitmap.close: illegal invocation");
            }
            auto self{info.This().As<Napi::Object>()};
            self.Set("data", info.Env().Undefined());
            self.Set("width", Napi::Value::From(info.Env(), 0));
            self.Set("height", Napi::Value::From(info.Env(), 0)); }, "close"));

        if (allocatedImage)
        {
            bimg::imageFree(image);
        }

        return imageBitmap;
#endif
    }

    Napi::Value NativeEngine::ResizeImageBitmap(const Napi::CallbackInfo& info)
    {
#ifndef BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES
        throw Napi::Error::New(info.Env(), "Image loading is disabled in this build (BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES=OFF).");
#else
        const auto imageBitmap = info[0].As<Napi::Object>();
        const auto bufferWidth = info[1].As<Napi::Number>().Uint32Value();
        const auto bufferHeight = info[2].As<Napi::Number>().Uint32Value();

        const auto data = imageBitmap.Get("data").As<Napi::Uint8Array>();
        const auto width = imageBitmap.Get("width").As<Napi::Number>().Uint32Value();
        const auto height = imageBitmap.Get("height").As<Napi::Number>().Uint32Value();
        const auto format = static_cast<bimg::TextureFormat::Enum>(imageBitmap.Get("format").As<Napi::Number>().Uint32Value());

        const Napi::Env env{info.Env()};

        // bufferWidth/bufferHeight are the (JS-controlled) resize target extents.
        // They feed both the output allocation and stbir's output dimensions
        // (which are signed int), so bound them to the same 16-bit texture limit
        // bimg enforces for the source. This also keeps the allocation size below
        // the 32-bit overflow the naive width*height*4 multiply would otherwise
        // hit (and that stbir would then write past).
        if (bufferWidth == 0 || bufferWidth > UINT16_MAX || bufferHeight == 0 || bufferHeight > UINT16_MAX)
        {
            throw Napi::Error::New(env, "Invalid target image dimensions for ResizeImageBitmap.");
        }

        // width/height/format come straight from the (JS-controlled) imageBitmap
        // object and are later used as the source extents for the resize read.
        // bimg::imageAlloc rejects dimensions that don't fit in 16 bits (it would
        // otherwise truncate and under-allocate), so pass the full 32-bit values
        // and let it validate; a rejected allocation surfaces as the error below.
        // Also make sure the supplied pixel buffer is large enough for those
        // dimensions, since imageAlloc memcpy's the source into the new container
        // and an undersized buffer would read out of bounds of the JS array.
        const uint64_t sourceSize = bimg::imageGetSize(nullptr, width, height, 1, false, false, 1, format);
        if (sourceSize == 0 || data.ByteLength() < sourceSize)
        {
            throw Napi::Error::New(env, "Invalid source image dimensions for ResizeImageBitmap.");
        }

        bimg::ImageContainer* image = bimg::imageAlloc(&Graphics::DeviceContext::GetDefaultAllocator(), format, width, height, /*depth*/ 0, 1, false, false, data.Data());
        if (image == nullptr)
        {
            throw Napi::Error::New(env, "Unable to allocate image for ResizeImageBitmap.");
        }

        if (format != bimg::TextureFormat::RGBA8)
        {
            if (format == bimg::TextureFormat::R8)
            {
                image->m_format = bimg::TextureFormat::A8;
            }
            bimg::ImageContainer* rgba = bimg::imageConvert(&Graphics::DeviceContext::GetDefaultAllocator(), bimg::TextureFormat::RGBA8, *image, false);
            if (rgba == nullptr)
            {
                throw Napi::Error::New(env, "Unable to convert image to RGBA pixel format for ResizeImageBitmap.");
            }
            bimg::imageFree(image);
            image = rgba;
        }

        // Compute the output size in 64-bit and reject anything that doesn't fit
        // in size_t: on 32-bit builds size_t is 32-bit, so even within the 16-bit
        // dimension cap above bufferWidth*bufferHeight*4 can exceed it (~17GB) and
        // wrap to an undersized allocation that stbir_resize would then write past.
        const uint64_t outputByteCount = static_cast<uint64_t>(bufferWidth) * bufferHeight * RGBA_COMPONENT_COUNT;
        if constexpr (std::numeric_limits<size_t>::max() < std::numeric_limits<uint64_t>::max())
        {
            if (outputByteCount > static_cast<uint64_t>(std::numeric_limits<size_t>::max()))
            {
                throw Napi::Error::New(env, "Requested output buffer is too large for ResizeImageBitmap.");
            }
        }

        auto outputData = Napi::Uint8Array::New(env, static_cast<size_t>(outputByteCount));
        if (width != bufferWidth || height != bufferHeight)
        {
            stbir_resize_uint8_linear(static_cast<unsigned char*>(image->m_data), width, height, 0,
                outputData.Data(), bufferWidth, bufferHeight, 0, STBIR_RGBA);
        }
        else
        {
            std::memcpy(outputData.Data(), image->m_data, image->m_size);
        }
        bimg::imageFree(image);
        return Napi::Value::From(env, outputData);
#endif
    }

    void NativeEngine::SetRenderResetCallback(const Napi::CallbackInfo& info)
    {
        const auto callback{info[0].As<Napi::Function>()};
        auto callbackPtr{std::make_shared<Napi::FunctionReference>(Napi::Persistent(callback))};

        m_deviceContext.SetRenderResetCallback([this, renderResetCallback = std::move(callbackPtr)]() {
            m_runtime.Dispatch([renderResetCallback = std::move(renderResetCallback)](auto) {
                renderResetCallback->Call({});
            });
        });
    }

    void NativeEngine::SetStencil(NativeDataStream::Reader& data)
    {
        SetStencilImpl(data, false);
    }

    void NativeEngine::SetStencil2(NativeDataStream::Reader& data)
    {
        SetStencilImpl(data, true);
    }

    void NativeEngine::SetStencilImpl(NativeDataStream::Reader& data, bool hasComparisonMask)
    {
        const uint32_t writeMask{data.ReadUint32()};
        const uint32_t stencilOpFail{data.ReadUint32()};
        const uint32_t depthOpFail{data.ReadUint32()};
        const uint32_t depthOpPass{data.ReadUint32()};
        const uint32_t func{data.ReadUint32()};
        const uint32_t ref{data.ReadUint32()};
        const uint32_t funcMask{hasComparisonMask ? data.ReadUint32() : UINT8_MAX};

        m_stencilState = BGFX_STENCIL_FUNC_RMASK(funcMask & STENCIL_MASK);
        m_stencilState |= stencilOpFail;
        m_stencilState |= depthOpFail;
        // bgfx write mask is always 0xFF, to not change stencil value when writemask is 0
        // its value is kept unchanged.
        // https://github.com/bkaradzic/bgfx/blob/2c21f68998595fa388e25cb6527e82254d0e9bff/src/renderer_d3d11.cpp#L2874
        if (writeMask == 0)
        {
            m_stencilState |= BGFX_STENCIL_OP_PASS_Z_KEEP;
        }
        else
        {
            m_stencilState |= depthOpPass;
        }
        m_stencilState |= func;
        m_stencilState |= BGFX_STENCIL_FUNC_REF(ref);
    }

    void NativeEngine::SetViewPort(NativeDataStream::Reader& data)
    {
        const float x{data.ReadFloat32()};
        const float y{data.ReadFloat32()};
        const float width{data.ReadFloat32()};
        const float height{data.ReadFloat32()};
        // bgfx view rectangles use a top-left origin on every renderer.
        const float yOrigin = 1.f - y - height;

        GetBoundFrameBuffer().SetViewPort(x, yOrigin, width, height);
    }

    void NativeEngine::SetScissor(NativeDataStream::Reader& data)
    {
        const float x{data.ReadFloat32()};
        const float y{data.ReadFloat32()};
        const float width{data.ReadFloat32()};
        const float height{data.ReadFloat32()};

        m_scissor = {x, y, width, height};
        if (m_boundFrameBuffer != nullptr)
        {
            m_boundFrameBuffer->InheritScissor(x, y, width, height);
        }
    }

    void NativeEngine::BindWithScissor(Graphics::FrameBuffer& frameBuffer)
    {
        frameBuffer.Bind();
        frameBuffer.InheritScissor(m_scissor.X, m_scissor.Y, m_scissor.Width, m_scissor.Height);
    }

    void NativeEngine::SetCommandDataStream(const Napi::CallbackInfo& info)
    {
        // TODO: This should be moved to the constructor once multi-update is available.
        if (info.Length() < 1 || !info[0].IsObject())
        {
            throw Napi::TypeError::New(info.Env(), "setCommandDataStream requires a command stream object");
        }

        Napi::Object jsCommandStream = info[0].As<Napi::Object>();
        Napi::Value nativeCommandStreamValue = jsCommandStream.Get("_nativeDataStream");
        if (!nativeCommandStreamValue.IsObject())
        {
            throw Napi::TypeError::New(info.Env(), "setCommandDataStream requires a native data stream");
        }

        Napi::Object nativeCommandStream = nativeCommandStreamValue.As<Napi::Object>();
        NativeDataStream* commandStream = Napi::ObjectWrap<NativeDataStream>::Unwrap(nativeCommandStream);
        if (!commandStream)
        {
            throw Napi::TypeError::New(info.Env(), "setCommandDataStream requires a valid native data stream");
        }

        m_commandStream = commandStream;
        m_jsCommandStream = Napi::Persistent(jsCommandStream);
        m_nativeCommandStream = Napi::Persistent(nativeCommandStream);
    }

    void NativeEngine::SubmitCommandsIfPending(const Napi::CallbackInfo& info)
    {
        if (!m_commandStream)
        {
            return;
        }

        // Babylon.js exposes its staged word count as _position. Missing or non-numeric state
        // falls back to the legacy flush, while native-buffered words always require decoding.
        const auto position = m_jsCommandStream.Value().Get("_position");
        if (m_commandStream->HasBufferedData() || !position.IsNumber() || position.As<Napi::Number>().DoubleValue() != 0)
        {
            SubmitCommands(info);
        }
    }

    void NativeEngine::SubmitCommands(const Napi::CallbackInfo& info)
    {
        // Flush the JavaScript staging buffer first so an empty submission can
        // remain a no-op instead of waiting for the next frame.
        NativeDataStream::Reader reader = m_commandStream->GetReader();
        if (!reader.CanRead())
        {
            return;
        }

        // Keep the frame open through the next JS dispatch, including when command decoding throws.
        // shared_ptr keeps the capture copyable for JsRuntime's std::function type erasure.
        m_runtime.Dispatch([scope = std::make_shared<Graphics::FrameCompletionScope>(
            m_deviceContext.AcquireFrameCompletionScope())](auto) {});

        try
        {
            while (reader.CanRead())
            {
                std::invoke(reader.ReadPointer<CommandFunctionPointerT>(), this, reader);
            }
        }
        catch (const std::exception& exception)
        {
            throw Napi::Error::New(info.Env(), exception);
        }
    }
    void NativeEngine::PopulateFrameStats(const Napi::CallbackInfo& info)
    {
        const auto stats{bgfx::getStats()};
        const double toGpuNs = 1000000000.0 / double(stats->gpuTimerFreq);
        const double gpuTimeNs = (stats->gpuTimeEnd - stats->gpuTimeBegin) * toGpuNs;
        Napi::Object jsStatsObject = info[0].As<Napi::Object>();
        jsStatsObject.Set("gpuTimeNs", gpuTimeNs);
    }

    void NativeEngine::BeginFrame(const Napi::CallbackInfo&)
    {
        // Frames are managed by DeviceContext.
    }

    void NativeEngine::EndFrame(const Napi::CallbackInfo&)
    {
        // Frames are managed by DeviceContext.
    }

    // Emulates a WebGL2 transform feedback draw (rasterizer discarded, POINTS, interleaved
    // capture into one buffer). Stream layout: output VertexBuffer*, first vertex, vertex count.
    // The current program must be a transform feedback program; the bound vertex array supplies
    // its inputs, all from one vertex buffer. Both buffers move to GPU storage on first use, after
    // which later renders read the captured data from there.
    void NativeEngine::DrawTransformFeedback(NativeDataStream::Reader& data)
    {
        VertexBuffer* output = data.ReadPointer<VertexBuffer>();
        const uint32_t first = data.ReadUint32();
        const uint32_t count = data.ReadUint32();

        if (m_currentProgram == nullptr || !m_currentProgram->IsTransformFeedback())
        {
            throw std::runtime_error{"Transform feedback draw requires a transform feedback program"};
        }
        if (count == 0)
        {
            return;
        }

        ValidateBoundTextures();
        std::vector<VertexBuffer*> inputs;
        std::vector<uint32_t> inputStrides;
        const uint32_t inputCount = m_currentProgram->TransformFeedbackInputCount();
        std::vector<float> inputLayout(std::max<size_t>(inputCount, 1) * TRANSFORM_FEEDBACK_LAYOUT_COMPONENT_COUNT, 0.0f);
        if (m_boundVertexArray != nullptr)
        {
            for (const auto& [index, record] : m_boundVertexArray->GetTransformFeedbackInputs())
            {
                if (index >= inputCount)
                {
                    continue;
                }
                if (record.Buffer == output)
                {
                    throw std::runtime_error{"Transform feedback cannot capture into a buffer it reads from"};
                }
                auto found = std::find(inputs.begin(), inputs.end(), record.Buffer);
                if (found == inputs.end())
                {
                    if (inputs.size() == Graphics::TRANSFORM_FEEDBACK_MAX_INPUT_BUFFERS)
                    {
                        throw std::runtime_error{"Transform feedback inputs come from too many vertex buffers"};
                    }
                    found = inputs.insert(inputs.end(), record.Buffer);
                    inputStrides.push_back(record.ByteStride);
                }
                const uint32_t buffer = static_cast<uint32_t>(found - inputs.begin());
                const size_t layoutOffset = index * TRANSFORM_FEEDBACK_LAYOUT_COMPONENT_COUNT;
                inputLayout[layoutOffset] = static_cast<float>(record.ByteOffset);
                inputLayout[layoutOffset + 1] = static_cast<float>(record.ByteStride);
                inputLayout[layoutOffset + 2] = static_cast<float>(record.NumElements);
                inputLayout[layoutOffset + 3] = static_cast<float>(
                    buffer * TRANSFORM_FEEDBACK_BUFFER_ENCODING_SCALE +
                    static_cast<uint32_t>(record.Type) * TRANSFORM_FEEDBACK_TYPE_ENCODING_SCALE +
                    (record.Normalized ? 1 : 0));
            }
        }

        StorageBuffer& outputStorage = output->PromoteToGpuStorage();

        bgfx::Encoder* encoder = GetEncoder();
        ApplyBoundTextures(encoder);
        for (const auto& [handle, value] : m_currentProgram->Uniforms())
        {
            encoder->setUniform({handle}, value.Data.data(), value.ElementLength);
        }
        for (const auto& [stage, uniform] : m_currentProgram->SamplerStateUniforms())
        {
            const auto texture = m_boundTextures.find(stage);
            const float values[4]{
                texture == m_boundTextures.end() ? 0.0f : texture->second.GetPointSampleHeight(),
                0.0f, 0.0f, 0.0f};
            encoder->setUniform(uniform, values);
        }
        const float params[4]{static_cast<float>(count), static_cast<float>(first), 0.0f, 0.0f};
        encoder->setUniform(m_currentProgram->TransformFeedbackParams()->Handle, params);
        if (const UniformInfo* layout = m_currentProgram->TransformFeedbackInputLayout())
        {
            encoder->setUniform(layout->Handle, inputLayout.data(), static_cast<uint16_t>(std::max<uint32_t>(inputCount, 1)));
        }

        // Buffers share bgfx binding slots with textures, so bind them after restoring textures. Every
        // declared input buffer needs a binding (Vulkan descriptors), so unused ones repeat a bound
        // buffer, or the output when there are no inputs.
        for (uint32_t buffer = 0; buffer < Graphics::TRANSFORM_FEEDBACK_MAX_INPUT_BUFFERS; ++buffer)
        {
            const auto stage = static_cast<uint8_t>(buffer == 0 ? Graphics::TRANSFORM_FEEDBACK_INPUT_BINDING : Graphics::TRANSFORM_FEEDBACK_EXTRA_INPUT_BINDING + buffer - 1);
            if (inputs.empty())
            {
                outputStorage.SetCompute(encoder, stage, bgfx::Access::Read);
            }
            else
            {
                const size_t input = buffer < inputs.size() ? buffer : 0;
                inputs[input]->SetComputeRead(encoder, stage, inputStrides[input]);
            }
        }
        outputStorage.SetCompute(encoder, static_cast<uint8_t>(Graphics::TRANSFORM_FEEDBACK_OUTPUT_BINDING), bgfx::Access::Write);

        const uint32_t groups = (count + Graphics::TRANSFORM_FEEDBACK_WORKGROUP_SIZE - 1) / Graphics::TRANSFORM_FEEDBACK_WORKGROUP_SIZE;
        GetBoundFrameBuffer().Compute(*encoder, m_currentProgram->Handle(), groups, 1, 1);
    }

    bgfx::DynamicVertexBufferHandle NativeEngine::RepackStorageInstances(VertexArray* vertexArray,
        const VertexBuffer::InstanceDataLayout& instanceDataLayout, uint32_t instanceCount)
    {
        if (vertexArray == nullptr || instanceCount == 0 || !vertexArray->HasStorageInstances())
        {
            return BGFX_INVALID_HANDLE;
        }

        if (m_instanceRepacker == nullptr)
        {
            m_instanceRepacker = std::make_unique<InstanceRepacker>(m_deviceContext);
        }

        return m_instanceRepacker->Repack(GetBoundFrameBuffer(), vertexArray, vertexArray->GetInstances(), instanceDataLayout, instanceCount);
    }

    void NativeEngine::MatchStorageVertexStrides(bgfx::Encoder* encoder, VertexArray& vertexArray)
    {
        vertexArray.ForEachVertexBuffer([&](VertexBuffer& vertexBuffer) {
            StorageBuffer* storage = vertexBuffer.GpuStorage();
            const uint32_t stride = vertexBuffer.ByteStride();
            // Raw views address whole words, so only word-aligned strides can back storage.
            if (storage == nullptr || stride == 0 || stride == storage->ByteStride() || stride % sizeof(uint32_t) != 0 || stride > UINT16_MAX)
            {
                return;
            }

            if (m_storageBufferCopier == nullptr)
            {
                m_storageBufferCopier = std::make_unique<StorageBufferCopier>(m_deviceContext);
            }

            // Transform feedback may have written the contents on the GPU only, so copy there.
            auto restrided = m_storageBufferCopier->CopyWithStride(*encoder, GetBoundFrameBuffer(), *storage, stride);
            vertexBuffer.ReplaceGpuStorage(std::move(restrided));
        });
    }

    void NativeEngine::DrawInternal(bgfx::Encoder* encoder, uint32_t fillMode, const VertexBuffer::InstanceDataLayout& instanceDataLayout)
    {
        uint64_t fillModeState{0}; // indexed triangle list

        switch (static_cast<PrimitiveModeExpansion::Mode>(fillMode))
        {
            case PrimitiveModeExpansion::Mode::TriangleFill:
                fillModeState = 0;
                break;
            case PrimitiveModeExpansion::Mode::WireFrameFill:
            case PrimitiveModeExpansion::Mode::LineList:
                fillModeState = BGFX_STATE_PT_LINES;
                break;
            case PrimitiveModeExpansion::Mode::PointFill:
            case PrimitiveModeExpansion::Mode::PointList:
                fillModeState = BGFX_STATE_PT_POINTS;
                break;
            case PrimitiveModeExpansion::Mode::LineLoop:
                fillModeState = BGFX_STATE_PT_LINES;
                break;
            case PrimitiveModeExpansion::Mode::LineStrip:
                fillModeState = BGFX_STATE_PT_LINESTRIP;
                break;
            case PrimitiveModeExpansion::Mode::TriangleStrip:
                fillModeState = BGFX_STATE_PT_TRISTRIP;
                break;
            case PrimitiveModeExpansion::Mode::TriangleFan:
                fillModeState = 0;
                break;
        }

        for (const auto& it : m_currentProgram->Uniforms())
        {
            const UniformValue& value = it.second;
            encoder->setUniform({it.first}, value.Data.data(), value.ElementLength);
        }
        for (const auto& [stage, uniform] : m_currentProgram->SamplerStateUniforms())
        {
            const auto texture = m_boundTextures.find(stage);
            const float values[4]{
                texture == m_boundTextures.end() ? 0.0f : texture->second.GetPointSampleHeight(),
                0.0f, 0.0f, 0.0f};
            encoder->setUniform(uniform, values);
        }

        // Resolve the injected render target transform (see RENDER_TARGET_TRANSFORM_UNIFORM_NAME).
        // The height must be the bound framebuffer's, not the bgfx view rect's: FrameBuffer::SetBgfxViewPortAndScissor
        // narrows the view rect to the viewport whenever one is set, while gl_FragCoord is relative to the whole target.
        const Graphics::FrameBuffer& transformFrameBuffer = GetBoundFrameBuffer();
        const bool glRowOrder = transformFrameBuffer.GLRowOrder();
        if (const UniformInfo* renderTargetTransform = m_currentProgram->RenderTargetTransformUniform())
        {
            const float transform[4]{
                glRowOrder ? 0.0f : static_cast<float>(transformFrameBuffer.Height()),
                glRowOrder ? 1.0f : -1.0f,
                glRowOrder ? -1.0f : 1.0f,
                0.0f};
            encoder->setUniform(renderTargetTransform->Handle, transform, 1);
        }

        // Generic divisor-driven attributes are per-vertex inputs in the base shader. Recompile a
        // variant that routes each one to the exact i_data slot used by the instance buffer.
        // Built-ins keep the compiler-assigned base slots carried by Program.
        bgfx::ProgramHandle programHandle = m_currentProgram->Handle();
        if (m_boundVertexArray != nullptr)
        {
            const auto& instances = m_boundVertexArray->GetInstances();
            if (!instances.empty())
            {
                // bgfx delivers instance slot k at TEXCOORD(31 - k); the highest-location instance
                // attribute is packed at byte offset 0 (i_data0 == TEXCOORD31 ==
                // INSTANCE_DATA_FIRST_LOCATION), matching SetInstanceDataBuffer's reverse packing.
                std::map<std::string, uint32_t> genericInstancedAttributes;
                const auto& attributeLocations = m_currentProgram->VertexAttributeLocations();
                for (const auto& instance : instances)
                {
                    const uint32_t location = instance.first;
                    if (m_currentProgram->BuiltInInstanceDataSlots().count(location) != 0)
                    {
                        continue;
                    }

                    const uint32_t targetLocation =
                        Babylon::Graphics::INSTANCE_DATA_FIRST_LOCATION - instanceDataLayout.Slots.at(location);
                    for (const auto& [name, attributeLocation] : attributeLocations)
                    {
                        if (attributeLocation == location)
                        {
                            genericInstancedAttributes.emplace(name, targetLocation);
                            break;
                        }
                    }
                }

                if (!genericInstancedAttributes.empty())
                {
                    programHandle = m_currentProgram->GetOrCreateInstancedVariant(genericInstancedAttributes, m_shaderProvider);
                }
            }
        }

        auto& boundFrameBuffer = GetBoundFrameBuffer();
        // D3D11 also uses this flag to select its line coverage algorithm on single-sample targets.
        // Like WebGL, alpha-to-coverage has no effect without a multisample buffer.
        const uint64_t multisampleMask = boundFrameBuffer.IsMultisampled() ? UINT64_MAX : ~(BGFX_STATE_MSAA | BGFX_STATE_BLEND_ALPHA_TO_COVERAGE);
        // The vertex Y flip for GL-row-order targets mirrors the winding; bgfx culls relative to the
        // front face, so swapping it keeps both culling and gl_FrontFacing as WebGL defines them.
        const uint64_t engineState = glRowOrder ? (m_engineState ^ BGFX_STATE_FRONT_CCW) : m_engineState;
        const uint64_t depthState = boundFrameBuffer.HasDepth() ? engineState : engineState & ~BGFX_STATE_WRITE_Z;
        encoder->setState((depthState | fillModeState) & multisampleMask);

        boundFrameBuffer.SetStencil(*encoder, m_stencilState);

        ApplyBoundTextures(encoder);
        boundFrameBuffer.Submit(*encoder, programHandle, BGFX_DISCARD_ALL);
    }

    Graphics::FrameBuffer& NativeEngine::GetBoundFrameBuffer()
    {
        if (m_boundFrameBuffer == nullptr)
        {
            m_boundFrameBuffer = &m_defaultFrameBuffer;
            BindWithScissor(m_defaultFrameBuffer);
        }
        else if (m_boundFrameBufferNeedsRebinding.Get())
        {
            m_boundFrameBuffer->Unbind();
            m_boundFrameBuffer->Bind();
        }

        m_boundFrameBufferNeedsRebinding.Set(false);

        if (m_boundFrameBuffer == &m_defaultFrameBuffer && m_defaultFrameBufferNeedsReset.Get())
        {
            ResetDefaultFrameBuffer();
        }

        return *m_boundFrameBuffer;
    }

    void NativeEngine::ResetDefaultFrameBuffer()
    {
        // Like a WebGL drawing buffer without preserveDrawingBuffer, the first use of the back buffer
        // in a frame sees depth 1 and stencil 0 rather than whatever the previous frame left (or the
        // zero-initialized surface when only render targets were ever cleared). Colour is preserved so
        // content that is not redrawn every frame stays on screen. Not GetEncoder(): a view flush there
        // would replace the encoder the caller already holds.
        bgfx::Encoder* encoder = m_deviceContext.GetActiveEncoder();
        if (encoder == nullptr)
        {
            return;
        }

        m_defaultFrameBufferNeedsReset.Set(false);

        const uint16_t flags = static_cast<uint16_t>((m_defaultFrameBuffer.HasDepth() ? BGFX_CLEAR_DEPTH : 0) | (m_defaultFrameBuffer.HasStencil() ? BGFX_CLEAR_STENCIL : 0));
        if (flags == 0)
        {
            return;
        }

        m_defaultFrameBuffer.Clear(*encoder, flags, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0, UINT8_MAX, true);
    }

    void NativeEngine::ScheduleRequestAnimationFrameCallbacks()
    {
        if (m_requestAnimationFrameCallbacksScheduled)
        {
            return;
        }

        m_requestAnimationFrameCallbacksScheduled = true;

        // Keep the frame open from the main-thread frame start through RAF callbacks and the next
        // JS dispatch, protecting any follow-up bgfx work from concurrent bgfx::frame().
        arcana::make_task(m_deviceContext.FrameStartScheduler(), *m_cancellationSource, [this, cancellationSource{m_cancellationSource}]() {
            return arcana::make_task(
                m_runtimeScheduler, *m_cancellationSource, [this, frameScope{std::make_shared<Graphics::FrameCompletionScope>(m_deviceContext.AcquireFrameCompletionScope())}, cancellationSource{m_cancellationSource}]() {
                    m_requestAnimationFrameCallbacksScheduled = false;

                    arcana::trace_region scheduleRegion{"NativeEngine::ScheduleRequestAnimationFrameCallbacks invoke JS callbacks"};
                    auto callbacks{std::move(m_requestAnimationFrameCallbacks)};
                    for (auto& callback : callbacks)
                    {
                        callback.Value().Call({});
                    }

                    // Release the last scope reference on the next dispatch cycle.
                    m_runtime.Dispatch([prevent_frame = frameScope](auto) {});
                })
                .then(arcana::inline_scheduler, *m_cancellationSource, [this, cancellationSource{m_cancellationSource}](const arcana::expected<void, std::exception_ptr>& result) {
                    if (!cancellationSource->cancelled() && result.has_error())
                    {
                        Napi::Error::New(Env(), result.error()).ThrowAsJavaScriptException();
                    }
                });
        });
    }

    bgfx::Encoder* NativeEngine::GetEncoder()
    {
        // Check the view budget at this common recording boundary.
        m_deviceContext.CheckViewBudget();

        bgfx::Encoder* encoder = m_deviceContext.GetActiveEncoder();
        assert(encoder != nullptr);
        return encoder;
    }

#ifdef BABYLON_NATIVE_NATIVEENGINE_TEST_HOOKS
    void NativeEngine::DisposeDrainTestSchedule(const Napi::CallbackInfo&)
    {
        // Bounds the gate so a failed test can't leave the task, and the drain waiting on it, stuck.
        static constexpr uint32_t MAX_GATE_MILLISECONDS{30000};

        UpdateDisposeDrainTestState([this](DisposeDrainTestState& state) {
            state.Engine = this;
            state.TaskStarted = false;
            state.TaskReleased = false;
            state.TaskFinished = false;
            state.DisposeStarted = false;
            state.DisposeReturned = false;
            state.TaskFinishedBeforeDisposeReturned = false;
        });
        arcana::make_task(arcana::threadpool_scheduler, *m_cancellationSource,
            [asyncTaskScope{TrackAsyncTask()}]() {
                UpdateDisposeDrainTestState([](DisposeDrainTestState& state) { state.TaskStarted = true; });
                WaitForDisposeDrainTestState(MAX_GATE_MILLISECONDS, [](const DisposeDrainTestState& state) { return state.TaskReleased; });
                UpdateDisposeDrainTestState([](DisposeDrainTestState& state) {
                    state.TaskFinished = true;
                    state.TaskFinishedBeforeDisposeReturned = !state.DisposeReturned;
                });
            });
    }

#ifdef BABYLON_NATIVE_NATIVEENGINE_NAPI_REMOVE_WRAP_TEST_HOOK
    void NativeEngine::TextureContinuationTestArm(const Napi::CallbackInfo&)
    {
        UpdateDisposeDrainTestState([this](DisposeDrainTestState& state) {
            state.Engine = this;
            state.TextureCancellationSource = m_cancellationSource.get();
            state.TextureContinuationArmed = true;
            state.TextureContinuationStarted = false;
            state.TextureContinuationReleased = false;
            state.TextureContinuationDispatched = false;
        });
    }
#endif
#endif
}

#ifdef BABYLON_NATIVE_NATIVEENGINE_TEST_HOOKS
namespace Babylon::Plugins
{
    bool NativeEngineDisposeDrainTestWaitForTaskStarted(uint32_t timeoutMilliseconds)
    {
        return ::Babylon::WaitForDisposeDrainTestState(timeoutMilliseconds, [](const auto& state) { return state.TaskStarted; });
    }

    bool NativeEngineDisposeDrainTestWaitForDisposeStarted(uint32_t timeoutMilliseconds)
    {
        return ::Babylon::WaitForDisposeDrainTestState(timeoutMilliseconds, [](const auto& state) { return state.DisposeStarted; });
    }

    bool NativeEngineDisposeDrainTestWaitForDisposeReturned(uint32_t timeoutMilliseconds)
    {
        return ::Babylon::WaitForDisposeDrainTestState(timeoutMilliseconds, [](const auto& state) { return state.DisposeReturned; });
    }

    void NativeEngineDisposeDrainTestReleaseTask()
    {
        ::Babylon::UpdateDisposeDrainTestState([](auto& state) { state.TaskReleased = true; });
    }

    bool NativeEngineDisposeDrainTestTaskFinished()
    {
        return ::Babylon::WaitForDisposeDrainTestState(0, [](const auto& state) { return state.TaskFinished; });
    }

    bool NativeEngineDisposeDrainTestTaskFinishedBeforeDisposeReturned()
    {
        return ::Babylon::WaitForDisposeDrainTestState(0, [](const auto& state) { return state.TaskFinishedBeforeDisposeReturned; });
    }

#ifdef BABYLON_NATIVE_NATIVEENGINE_NAPI_REMOVE_WRAP_TEST_HOOK
    bool NativeEngineTextureContinuationTestWaitForStarted(uint32_t timeoutMilliseconds)
    {
        return ::Babylon::WaitForDisposeDrainTestState(timeoutMilliseconds, [](const auto& state) { return state.TextureContinuationStarted; });
    }

    bool NativeEngineTextureContinuationTestWaitForDispatched(uint32_t timeoutMilliseconds)
    {
        return ::Babylon::WaitForDisposeDrainTestState(timeoutMilliseconds, [](const auto& state) { return state.TextureContinuationDispatched; });
    }

    void NativeEngineTextureContinuationTestRelease()
    {
        ::Babylon::UpdateDisposeDrainTestState([](auto& state) {
            state.TextureCancellationSource = nullptr;
            state.TextureContinuationArmed = false;
            state.TextureContinuationReleased = true;
        });
    }

    napi_status NativeEngineTextureContinuationTestDestroy(Napi::Env env, Napi::Object engine)
    {
        void* nativeEngine{};
        const auto status{napi_remove_wrap(env, engine, &nativeEngine)};
        if (status == napi_ok)
        {
            delete static_cast<::Babylon::NativeEngine*>(nativeEngine);
        }
        return status;
    }
#endif
}
#endif
