#include <Babylon/Plugins/NativeOptimizations.h>
#include <Babylon/JsRuntime.h>
#include <bx/sort.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

namespace
{
    // Babylon.js stores matrices in a plain Array when useHighPrecisionMatrix is set.
    std::array<float, 16> ReadMatrix(const Napi::Object& transform)
    {
        const auto value{transform.Get("_m")};
        std::array<float, 16> m{};
        if (value.IsArray())
        {
            const auto elements{value.As<Napi::Array>()};
            for (uint32_t i = 0; i < m.size(); ++i)
            {
                m[i] = elements.Get(i).As<Napi::Number>().FloatValue();
            }
        }
        else
        {
            const auto elements{value.As<Napi::Float32Array>()};
            for (uint32_t i = 0; i < m.size(); ++i)
            {
                m[i] = elements[i];
            }
        }
        return m;
    }

    // A strided loop reads elements [first + i * stride, first + i * stride + components) for i < count.
    // Reading the other arguments can run script that detaches or shrinks the buffer, so the range is
    // checked against the array's length after the array is wrapped.
    constexpr bool RangeFits(size_t elementLength, uint64_t first, uint64_t count, uint64_t stride, uint64_t components) noexcept
    {
        return count == 0 || (first <= elementLength && (count - 1) * stride + components <= elementLength - first);
    }

    [[noreturn]] void ThrowRangeError(const Napi::Env& env, const char* name)
    {
        throw Napi::RangeError::New(env, std::string{name} + ": the requested range is outside the array");
    }

    void MatrixScaleAdd(const float inputMatrix[16], float scale, float outputMatrix[16])
    {
        for (size_t i = 0; i < 16; ++i)
        {
            outputMatrix[i] += inputMatrix[i] * scale;
        }
    }

    void MatrixTransformNormal(const float matrix[16], float &x, float &y, float &z)
    {
        float rx = x * matrix[0] + y * matrix[4] + z * matrix[8];
        float ry = x * matrix[1] + y * matrix[5] + z * matrix[9];
        float rz = x * matrix[2] + y * matrix[6] + z * matrix[10];

        x = rx;
        y = ry;
        z = rz;
    }

    void MatrixTransformCoordinates(const float matrix[16], float& x, float& y, float& z)
    {
        float rx = x * matrix[0] + y * matrix[4] + z * matrix[8] + matrix[12];
        float ry = x * matrix[1] + y * matrix[5] + z * matrix[9] + matrix[13];
        float rz = x * matrix[2] + y * matrix[6] + z * matrix[10] + matrix[14];
        float rw = 1.0f / (x * matrix[3] + y * matrix[7] + z * matrix[11] + matrix[15]);

        x = rx * rw;
        y = ry * rw;
        z = rz * rw;
    }

    void TransformVector3Coordinates(const Napi::CallbackInfo& info)
    {
        // Reading the matrix can run script, so wrap the typed array afterwards.
        const auto m{ReadMatrix(info[1].As<Napi::Object>())};
        auto coordinates{info[0].As<Napi::Float32Array>()};
        // offset and length are optional in Babylon.js, defaulting to the whole array.
        const auto offset{info[2].IsUndefined() ? 0 : info[2].As<Napi::Number>().Uint32Value()};
        const auto length{info[3].IsUndefined() ? coordinates.ElementLength() : size_t{info[3].As<Napi::Number>().Uint32Value()}};
        const auto coordinateCount{(uint64_t{length} + 3 - 1) / 3};
        if (!RangeFits(coordinates.ElementLength(), offset, coordinateCount, 3, 3))
        {
            ThrowRangeError(info.Env(), "transformVector3Coordinates");
        }

        auto* coordinateData{coordinates.Data()};
        for (size_t coordinate = 0, index = offset; coordinate < coordinateCount; coordinate++, index += 3)
        {
            const auto x{coordinateData[index]}, y{coordinateData[index + 1]}, z{coordinateData[index + 2]};
            const auto rx{x * m[0U] + y * m[4U] + z * m[8U] + m[12U]};
            const auto ry{x * m[1U] + y * m[5U] + z * m[9U] + m[13U]};
            const auto rz{x * m[2U] + y * m[6U] + z * m[10U] + m[14U]};
            const auto rw{1 / (x * m[3U] + y * m[7U] + z * m[11U] + m[15U])};

            coordinateData[index + 0] = rx * rw;
            coordinateData[index + 1] = ry * rw;
            coordinateData[index + 2] = rz * rw;
        }
    }

    void TransformVector3Normals(const Napi::CallbackInfo& info)
    {
        // Reading the matrix can run script, so wrap the typed array afterwards.
        const auto m{ReadMatrix(info[1].As<Napi::Object>())};
        auto normals{info[0].As<Napi::Float32Array>()};
        // offset and length are optional in Babylon.js, defaulting to the whole array.
        const auto offset{info[2].IsUndefined() ? 0 : info[2].As<Napi::Number>().Uint32Value()};
        const auto length{info[3].IsUndefined() ? normals.ElementLength() : size_t{info[3].As<Napi::Number>().Uint32Value()}};
        const auto normalCount{(uint64_t{length} + 3 - 1) / 3};
        if (!RangeFits(normals.ElementLength(), offset, normalCount, 3, 3))
        {
            ThrowRangeError(info.Env(), "transformVector3Normals");
        }

        auto* normalData{normals.Data()};
        for (size_t normal = 0, index = offset; normal < normalCount; normal++, index += 3)
        {
            const auto x{normalData[index]}, y{normalData[index + 1]}, z{normalData[index + 2]};

            normalData[index + 0] = x * m[0U] + y * m[4U] + z * m[8U];
            normalData[index + 1] = x * m[1U] + y * m[5U] + z * m[9U];
            normalData[index + 2] = x * m[2U] + y * m[6U] + z * m[10U];
        }
    }

    void TransformVector4Normals(const Napi::CallbackInfo& info)
    {
        // Reading the matrix can run script, so wrap the typed array afterwards.
        const auto m{ReadMatrix(info[1].As<Napi::Object>())};
        auto normals{info[0].As<Napi::Float32Array>()};
        // offset and length are optional in Babylon.js, defaulting to the whole array.
        const auto offset{info[2].IsUndefined() ? 0 : info[2].As<Napi::Number>().Uint32Value()};
        const auto length{info[3].IsUndefined() ? normals.ElementLength() : size_t{info[3].As<Napi::Number>().Uint32Value()}};
        const auto normalCount{(uint64_t{length} + 4 - 1) / 4};
        if (!RangeFits(normals.ElementLength(), offset, normalCount, 4, 3))
        {
            ThrowRangeError(info.Env(), "transformVector4Normals");
        }

        auto* normalData{normals.Data()};
        for (size_t normal = 0, index = offset; normal < normalCount; normal++, index += 4)
        {
            const auto x{normalData[index]}, y{normalData[index + 1]}, z{normalData[index + 2]};

            normalData[index + 0] = x * m[0U] + y * m[4U] + z * m[8U];
            normalData[index + 1] = x * m[1U] + y * m[5U] + z * m[9U];
            normalData[index + 2] = x * m[2U] + y * m[6U] + z * m[10U];
        }
    }

    template<typename IndexT>
    void FlipIndicesT(Napi::TypedArrayOf<IndexT> indices, uint32_t offset, uint32_t length)
    {
        for (size_t index = offset; index < offset + length; index += 3)
        {
            const auto tmp{indices[index + 1]};
            indices[index + 1] = indices[index + 2];
            indices[index + 2] = tmp;
        }
    }

    void FlipFaces(const Napi::CallbackInfo& info)
    {
        auto indices{info[0].As<Napi::TypedArray>()};
        const auto offset{info[1].IsUndefined() ? 0 : info[1].As<Napi::Number>().Uint32Value()};
        const auto length{info[2].IsUndefined() ? static_cast<uint32_t>(indices.ElementLength()) : info[2].As<Napi::Number>().Uint32Value()};

        if (indices.TypedArrayType() == napi_typedarray_type::napi_int32_array)
        {
            FlipIndicesT<int32_t>(indices.As<Napi::Int32Array>(), offset, length);
        }
        else if (indices.TypedArrayType() == napi_typedarray_type::napi_uint32_array)
        {
            FlipIndicesT<uint32_t>(indices.As<Napi::Uint32Array>(), offset, length);
        }
        else if (indices.TypedArrayType() == napi_typedarray_type::napi_uint16_array)
        {
            FlipIndicesT<uint16_t>(indices.As<Napi::Uint16Array>(), offset, length);
        }
        else
        {
            throw Napi::Error::New(info.Env(), "Indices TypedArray element type was unexpected.");
        }
    }

    struct Bounds
    {
        float minX, minY, minZ;
        float maxX, maxY, maxZ;
    };

    // Reading the vectors can run script (accessors, proxies), so callers read
    // the bounds before wrapping any typed array and write them back after.
    Bounds ReadBounds(const Napi::Object& minVector, const Napi::Object& maxVector)
    {
        return {
            minVector.Get("_x").As<Napi::Number>().FloatValue(),
            minVector.Get("_y").As<Napi::Number>().FloatValue(),
            minVector.Get("_z").As<Napi::Number>().FloatValue(),
            maxVector.Get("_x").As<Napi::Number>().FloatValue(),
            maxVector.Get("_y").As<Napi::Number>().FloatValue(),
            maxVector.Get("_z").As<Napi::Number>().FloatValue(),
        };
    }

    void WriteBounds(const Bounds& bounds, Napi::Object& minVector, Napi::Object& maxVector)
    {
        minVector.Set("_x", bounds.minX);
        minVector.Set("_y", bounds.minY);
        minVector.Set("_z", bounds.minZ);
        maxVector.Set("_x", bounds.maxX);
        maxVector.Set("_y", bounds.maxY);
        maxVector.Set("_z", bounds.maxZ);
    }

    template<typename IndexT>
    Bounds ExtractMinAndMaxIndexedT(const Napi::Env& env, const Napi::Float32Array positions, const Napi::TypedArrayOf<IndexT> indices, size_t indexStart, size_t indexEnd, size_t vertexCount, Bounds bounds)
    {
        auto minX{bounds.minX};
        auto minY{bounds.minY};
        auto minZ{bounds.minZ};
        auto maxX{bounds.maxX};
        auto maxY{bounds.maxY};
        auto maxZ{bounds.maxZ};

        for (size_t index = indexStart; index < indexEnd; index++)
        {
            const auto vertex{indices[index]};
            if constexpr (std::is_signed_v<IndexT>)
            {
                if (vertex < 0)
                {
                    throw Napi::RangeError::New(env, "extractMinAndMaxIndexed: the requested range is outside the array");
                }
            }
            if (static_cast<size_t>(vertex) >= vertexCount)
            {
                throw Napi::RangeError::New(env, "extractMinAndMaxIndexed: the requested range is outside the array");
            }
            const auto offset{static_cast<size_t>(vertex) * 3};
            const auto x{positions[offset]};
            const auto y{positions[offset + 1]};
            const auto z{positions[offset + 2]};

            minX = std::min(minX, x);
            minY = std::min(minY, y);
            minZ = std::min(minZ, z);
            maxX = std::max(maxX, x);
            maxY = std::max(maxY, y);
            maxZ = std::max(maxZ, z);
        }

        return {minX, minY, minZ, maxX, maxY, maxZ};
    }

    void ExtractMinAndMaxIndexed(const Napi::CallbackInfo& info)
    {
        const auto indexStart{info[2].As<Napi::Number>().Uint32Value()};
        const auto indexCount{info[3].As<Napi::Number>().Uint32Value()};
        auto minVector{info[4].As<Napi::Object>()};
        auto maxVector{info[5].As<Napi::Object>()};
        auto bounds{ReadBounds(minVector, maxVector)};

        const auto positions{info[0].As<Napi::Float32Array>()};
        const auto indices{info[1].As<Napi::TypedArray>()};
        const auto indexEnd{size_t{indexStart} + indexCount};
        const auto vertexCount{positions.ElementLength() / 3};
        if (!RangeFits(indices.ElementLength(), indexStart, indexCount, 1, 1))
        {
            ThrowRangeError(info.Env(), "extractMinAndMaxIndexed");
        }

        if (indices.TypedArrayType() == napi_typedarray_type::napi_int32_array)
        {
            bounds = ExtractMinAndMaxIndexedT<int32_t>(info.Env(), positions, indices.As<Napi::Int32Array>(), indexStart, indexEnd, vertexCount, bounds);
        }
        else if (indices.TypedArrayType() == napi_typedarray_type::napi_uint32_array)
        {
            bounds = ExtractMinAndMaxIndexedT<uint32_t>(info.Env(), positions, indices.As<Napi::Uint32Array>(), indexStart, indexEnd, vertexCount, bounds);
        }
        else if (indices.TypedArrayType() == napi_typedarray_type::napi_uint16_array)
        {
            bounds = ExtractMinAndMaxIndexedT<uint16_t>(info.Env(), positions, indices.As<Napi::Uint16Array>(), indexStart, indexEnd, vertexCount, bounds);
        }
        else
        {
            throw std::runtime_error{"Indices TypedArray element type was unexpected."};
        }

        WriteBounds(bounds, minVector, maxVector);
    }

    void ExtractMinAndMax(const Napi::CallbackInfo& info)
    {
        const auto start{info[1].As<Napi::Number>().Uint32Value()};
        const auto count{info[2].As<Napi::Number>().Uint32Value()};
        const auto stride{info[3].As<Napi::Number>().Uint32Value()};
        auto minVector{info[4].As<Napi::Object>()};
        auto maxVector{info[5].As<Napi::Object>()};
        auto bounds{ReadBounds(minVector, maxVector)};

        const auto positions{info[0].As<Napi::Float32Array>()};
        const auto first{uint64_t{start} * stride};
        const auto end{size_t{start} + count};
        if (!RangeFits(positions.ElementLength(), first, count, stride, 3))
        {
            ThrowRangeError(info.Env(), "extractMinAndMax");
        }

        auto minX{bounds.minX};
        auto minY{bounds.minY};
        auto minZ{bounds.minZ};
        auto maxX{bounds.maxX};
        auto maxY{bounds.maxY};
        auto maxZ{bounds.maxZ};
        for (size_t index = start, offset = static_cast<size_t>(first); index < end; index++, offset += stride)
        {
            const auto x{positions[offset]};
            const auto y{positions[offset + 1]};
            const auto z{positions[offset + 2]};

            minX = std::min(minX, x);
            minY = std::min(minY, y);
            minZ = std::min(minZ, z);
            maxX = std::max(maxX, x);
            maxY = std::max(maxY, y);
            maxZ = std::max(maxZ, z);
        }

        WriteBounds({minX, minY, minZ, maxX, maxY, maxZ}, minVector, maxVector);
    }

    // Ported from `applySkeleton` function in abstractMesh.ts
    void ApplySkeleton(const Napi::CallbackInfo& info)
    {
        auto data = info[0].As<Napi::Float32Array>();
        const auto kind = info[1].As<Napi::String>().Utf8Value();
        const auto skeletonMatrices = info[2].As<Napi::Float32Array>();
        const auto matricesIndicesData = info[3].As<Napi::Float32Array>();
        const auto matricesWeightsData = info[4].As<Napi::Float32Array>();

        std::optional<Napi::Float32Array> matricesIndicesExtraData;
        if (!info[5].IsNull())
        {
            matricesIndicesExtraData = info[5].As<Napi::Float32Array>();
        };

        std::optional<Napi::Float32Array> matricesWeightsExtraData;
        if (!info[6].IsNull())
        {
            matricesWeightsExtraData = info[6].As<Napi::Float32Array>();
        }

        auto matrixTransform = kind == "normal" ? MatrixTransformNormal : MatrixTransformCoordinates;

        for (size_t index = 0, matWeightIdx = 0; index < data.ElementLength(); index += 3, matWeightIdx += 4)
        {
            float finalMatrix[16]{};

            for (size_t inf = 0; inf < 4; ++inf) {
                float weight = matricesWeightsData[matWeightIdx + inf];
                if (weight > 0.0f) {
                    MatrixScaleAdd(&skeletonMatrices[static_cast<size_t>(matricesIndicesData[matWeightIdx + inf] * 16.0f)], weight, finalMatrix);
                }
            }
            if (matricesIndicesExtraData.has_value() && matricesWeightsExtraData.has_value()) {
                const auto& indices = matricesIndicesExtraData.value();
                const auto& weights = matricesWeightsExtraData.value();
                for (size_t inf = 0; inf < 4; ++inf) {
                    float weight = weights[matWeightIdx + inf];
                    if (weight > 0.0f) {
                        MatrixScaleAdd(&skeletonMatrices[static_cast<size_t>(indices[matWeightIdx + inf] * 16.0f)], weight, finalMatrix);
                    }
                }
            }

            matrixTransform(finalMatrix, data[index], data[index + 1], data[index + 2]);
        }
    }

    // Maps an IEEE-754 float to an unsigned key whose integer order matches the float order, so the
    // depth sorts can be a stable radix sort instead of a comparison sort. -0 maps to the key of +0 so
    // the two compare equal and keep their input order, as they do under operator<.
    static inline uint32_t FloatToSortableKey(float value)
    {
        uint32_t bits;
        std::memcpy(&bits, &value, sizeof(bits));
        bits = (bits == 0x80000000u) ? 0u : bits;
        return (bits & 0x80000000u) ? ~bits : (bits | 0x80000000u);
    }

    // Key/value buffers for the splat sorts. Reused across calls (no per-sort allocation once the splat
    // count is stable) and per thread, so runtimes on different threads do not share scratch storage.
    struct SplatSortScratch
    {
        std::vector<uint32_t> Keys, KeysTemp, Values, ValuesTemp;

        void Resize(size_t count)
        {
            Keys.resize(count);
            KeysTemp.resize(count);
            Values.resize(count);
            ValuesTemp.resize(count);
        }

        // Stable: equal keys keep their input order. On return Values[0, count) is sorted by key.
        void Sort(size_t count)
        {
            // bx::radixSort reads the first key unconditionally, so skip it for an empty buffer.
            if (count > 0)
            {
                bx::radixSort(Keys.data(), KeysTemp.data(), Values.data(), ValuesTemp.data(), static_cast<uint32_t>(count));
            }
        }
    };

    SplatSortScratch& GetSplatSortScratch()
    {
        thread_local SplatSortScratch scratch;
        return scratch;
    }

    void sortSplats(const Napi::CallbackInfo& info)
    {
        const auto modelView{ info[0].As<Napi::Object>() };
        const auto matrixStorage{ modelView.Get("_m") };
        if (!matrixStorage.IsArray() &&
            !(matrixStorage.IsTypedArray() && matrixStorage.As<Napi::TypedArray>().TypedArrayType() == napi_float32_array))
        {
            throw Napi::TypeError::New(info.Env(), "sortSplats requires modelView._m to be a Float32Array or Array.");
        }
        const auto m{ matrixStorage.As<Napi::Object>() };

        if (!(info[1].IsTypedArray() && info[1].As<Napi::TypedArray>().TypedArrayType() == napi_float32_array) ||
            !(info[2].IsTypedArray() && info[2].As<Napi::TypedArray>().TypedArrayType() == napi_float32_array))
        {
            throw Napi::TypeError::New(info.Env(), "sortSplats requires positions and indices to be Float32Arrays.");
        }

        // Read the matrix before wrapping positions and indices: Napi::TypedArrayOf caches the data pointer and
        // length, and m.Get() can run JS (an Array index accessor or a Proxy) that detaches or resizes a buffer.
        // Nothing below calls into JS.
        // High-precision Babylon matrices use ordinary number arrays.
        const auto m2{m.Get(2u)};
        const auto m6{m.Get(6u)};
        const auto m10{m.Get(10u)};
        if (!m2.IsNumber() || !m6.IsNumber() || !m10.IsNumber())
        {
            throw Napi::TypeError::New(info.Env(), "sortSplats requires modelView._m[2], [6], [10] to be numbers.");
        }
        const float vp[3] = {
            m2.As<Napi::Number>().FloatValue(),
            m6.As<Napi::Number>().FloatValue(),
            m10.As<Napi::Number>().FloatValue()
        };

        const float depthFactor = info[3].As<Napi::Boolean>() ? 1.f : -1.f;

        auto positions{info[1].As<Napi::Float32Array>()};
        auto indices{info[2].As<Napi::Float32Array>()};

        const auto indexCount = indices.ElementLength();
        // The index buffer may be padded (e.g. to a multiple of 16) past the
        // splat count, so only sort splats that have a position.
        const auto splatCount = std::min(indexCount, positions.ElementLength() / 4);
        if (splatCount > std::numeric_limits<uint32_t>::max())
        {
            throw Napi::RangeError::New(info.Env(), "sortSplats supports at most 2^32 - 1 splats.");
        }

        auto& scratch{GetSplatSortScratch()};
        scratch.Resize(splatCount);

        const float* positionData = positions.Data();
        for (size_t i = 0; i < splatCount; i++)
        {
            const float depth = 10000.f + (vp[0] * positionData[4 * i + 0] + vp[1] * positionData[4 * i + 1] + vp[2] * positionData[4 * i + 2]) * depthFactor;
            scratch.Keys[i] = FloatToSortableKey(depth);
            scratch.Values[i] = static_cast<uint32_t>(i);
        }

        // Stable: splats at equal depth keep their index order.
        scratch.Sort(splatCount);

        float* indexData = indices.Data();
        for (size_t i = 0; i < splatCount; i++)
        {
            indexData[i] = static_cast<float>(scratch.Values[i]);
        }

        // Point padding entries at the one-past-the-end sentinel, like the Babylon.js sort worker.
        for (size_t i = splatCount; i < indexCount; i++)
        {
            indexData[i] = float(splatCount);
        }
    }

    // Coefficients of view-space z for splats transformed by one world matrix.
    std::array<float, 4> SplatDepthCoefficients(const std::array<float, 16>& world, const std::array<float, 16>& view)
    {
        std::array<float, 4> coefficients{};
        for (uint32_t row = 0; row < 4; ++row)
        {
            for (uint32_t k = 0; k < 4; ++k)
            {
                coefficients[row] += world[row * 4 + k] * view[k * 4 + 2];
            }
        }
        return coefficients;
    }

    // sortSplatIndices(view, worldMatrices, positions, indices, vertexCount, intervals, partIndices, rightHanded): boolean
    // Mirrors the Babylon.js sort worker. Writes the active source splats (every splat below vertexCount, or the
    // [start, count] pairs of intervals) to indices sorted back to front, and points the remaining entries at the
    // empty slot at vertexCount. worldMatrices holds the mesh world matrix, or one world matrix per part when
    // partIndices is set. Returns false and leaves indices untouched when a part index has no world matrix.
    Napi::Value SortSplatIndices(const Napi::CallbackInfo& info)
    {
        const auto env{info.Env()};
        const auto isTypedArray = [](const Napi::Value& value, napi_typedarray_type type) {
            return value.IsTypedArray() && value.As<Napi::TypedArray>().TypedArrayType() == type;
        };

        if (!info[0].IsObject() || !info[1].IsArray() || !isTypedArray(info[2], napi_float32_array) ||
            !isTypedArray(info[3], napi_float32_array) || !info[4].IsNumber() || !info[7].IsBoolean())
        {
            throw Napi::TypeError::New(
                env, "sortSplatIndices requires (Matrix, Matrix[], Float32Array, Float32Array, number, Uint32Array | null, Uint8Array | null, boolean).");
        }
        const bool hasIntervals = isTypedArray(info[5], napi_uint32_array);
        const bool hasPartIndices = isTypedArray(info[6], napi_uint8_array);
        if ((!hasIntervals && !info[5].IsNull() && !info[5].IsUndefined()) || (!hasPartIndices && !info[6].IsNull() && !info[6].IsUndefined()))
        {
            throw Napi::TypeError::New(env, "sortSplatIndices requires intervals to be a Uint32Array or null and partIndices to be a Uint8Array or null.");
        }

        const auto worldMatrices{info[1].As<Napi::Array>()};
        const uint32_t partCount{worldMatrices.Length()};
        if (partCount == 0)
        {
            throw Napi::RangeError::New(env, "sortSplatIndices requires at least one world matrix.");
        }

        // Read every matrix before wrapping the typed arrays: Napi::TypedArrayOf caches the data pointer and
        // length, and reading a matrix can run JS (a getter, an Array index accessor or a Proxy) that detaches or
        // resizes a buffer. Nothing after this loop calls into JS.
        const auto view{ReadMatrix(info[0].As<Napi::Object>())};
        const float depthSign = info[7].As<Napi::Boolean>() ? -1.f : 1.f;
        std::vector<std::array<float, 4>> coefficients(partCount);
        for (uint32_t part = 0; part < partCount; ++part)
        {
            const auto world{worldMatrices.Get(part)};
            if (!world.IsObject())
            {
                throw Napi::TypeError::New(env, "sortSplatIndices requires worldMatrices to contain matrices.");
            }
            coefficients[part] = SplatDepthCoefficients(ReadMatrix(world.As<Napi::Object>()), view);
            for (float& coefficient : coefficients[part])
            {
                coefficient *= depthSign;
            }
        }

        const auto positions{info[2].As<Napi::Float32Array>()};
        auto indices{info[3].As<Napi::Float32Array>()};
        const uint32_t vertexCount{info[4].As<Napi::Number>().Uint32Value()};
        if (positions.ElementLength() / 4 < vertexCount)
        {
            throw Napi::RangeError::New(env, "sortSplatIndices requires 4 position floats per splat.");
        }

        std::optional<Napi::Uint8Array> partIndices;
        if (hasPartIndices && info[6].As<Napi::Uint8Array>().ElementLength() > 0)
        {
            partIndices = info[6].As<Napi::Uint8Array>();
        }

        const uint32_t defaultInterval[2]{0, vertexCount};
        const uint32_t* intervalData{defaultInterval};
        size_t intervalWords{2};
        if (hasIntervals)
        {
            const auto intervals{info[5].As<Napi::Uint32Array>()};
            intervalWords = intervals.ElementLength();
            if (intervalWords % 2 != 0)
            {
                throw Napi::RangeError::New(env, "sortSplatIndices requires intervals to hold [start, count] pairs.");
            }
            intervalData = intervals.Data();
        }

        size_t activeCount{0};
        for (size_t word = 0; word < intervalWords; word += 2)
        {
            if (intervalData[word] > vertexCount || intervalData[word + 1] > vertexCount - intervalData[word])
            {
                throw Napi::RangeError::New(env, "sortSplatIndices requires intervals within vertexCount.");
            }
            activeCount += intervalData[word + 1];
        }
        if (activeCount > indices.ElementLength())
        {
            throw Napi::RangeError::New(env, "sortSplatIndices requires indices to hold every active splat.");
        }

        auto& scratch{GetSplatSortScratch()};
        scratch.Resize(activeCount);

        size_t count{0};
        const float* position{positions.Data()};
        for (size_t word = 0; word < intervalWords; word += 2)
        {
            const uint32_t end{intervalData[word] + intervalData[word + 1]};
            for (uint32_t index = intervalData[word]; index < end; ++index)
            {
                uint32_t part{0};
                if (partIndices.has_value())
                {
                    const auto& parts{partIndices.value()};
                    part = parts[std::min<size_t>(index, parts.ElementLength() - 1)];
                    if (part >= partCount)
                    {
                        // Part indices and matrices disagree mid-rebuild: keep the last good order.
                        return Napi::Boolean::New(env, false);
                    }
                }
                const auto& c{coefficients[part]};
                const float* p{position + 4 * size_t{index}};
                // Negate the distance so the ascending sort puts the farthest splat first.
                scratch.Keys[count] = FloatToSortableKey(-(c[0] * p[0] + c[1] * p[1] + c[2] * p[2] + c[3]));
                scratch.Values[count] = index;
                ++count;
            }
        }

        // Stable: splats at equal depth keep their order in intervals, the same order std::stable_sort gives.
        scratch.Sort(activeCount);

        float* indexData{indices.Data()};
        for (size_t i = 0; i < activeCount; ++i)
        {
            indexData[i] = float(scratch.Values[i]);
        }
        std::fill(indexData + activeCount, indexData + indices.ElementLength(), float(vertexCount));

        return Napi::Boolean::New(env, true);
    }
}

namespace Babylon::Plugins::NativeOptimizations
{
    void BABYLON_API Initialize(Napi::Env env)
    {
        auto nativeObject{JsRuntime::NativeObject::GetFromJavaScript(env)};
        nativeObject.Set("_ApplySkeleton", Napi::Function::New(env, ApplySkeleton, "_ApplySkeleton"));
        nativeObject.Set("_TransformVector3Coordinates", Napi::Function::New(env, TransformVector3Coordinates, "_TransformVector3Coordinates"));
        nativeObject.Set("_TransformVector3Normals", Napi::Function::New(env, TransformVector3Normals, "_TransformVector3Normals"));
        nativeObject.Set("_TransformVector4Normals", Napi::Function::New(env, TransformVector4Normals, "_TransformVector4Normals"));
        nativeObject.Set("_FlipFaces", Napi::Function::New(env, FlipFaces, "_FlipFaces"));
        nativeObject.Set("extractMinAndMaxIndexed", Napi::Function::New(env, ExtractMinAndMaxIndexed, "extractMinAndMaxIndexed"));
        nativeObject.Set("extractMinAndMax", Napi::Function::New(env, ExtractMinAndMax, "extractMinAndMax"));
        nativeObject.Set("sortSplats", Napi::Function::New(env, sortSplats, "sortSplats"));
        nativeObject.Set("sortSplatIndices", Napi::Function::New(env, SortSplatIndices, "sortSplatIndices"));
    }
}
