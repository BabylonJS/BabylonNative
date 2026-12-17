#include "ShaderCacheImpl.h"

#include <Babylon/Plugins/ShaderCacheFingerprint.h>

#include <algorithm>
#include <array>
#include <limits>

namespace
{
    constexpr uint32_t MAX_SERIALIZED_BYTE_COUNT{256u * 1024u * 1024u};
    constexpr uint32_t MAX_SERIALIZED_STRING_SIZE{1024u * 1024u};
    constexpr uint32_t MAX_SERIALIZED_COLLECTION_SIZE{1024u * 1024u};

    template<typename T>
    bool LoadValue(std::istream& stream, T& value)
    {
        stream.read(reinterpret_cast<char*>(&value), sizeof(T));
        return static_cast<bool>(stream);
    }

    bool LoadData(std::istream& stream, char* data, size_t size)
    {
        if (size == 0)
        {
            return true;
        }

        if (size > static_cast<size_t>(std::numeric_limits<std::streamsize>::max()))
        {
            return false;
        }

        stream.read(data, static_cast<std::streamsize>(size));
        return static_cast<bool>(stream);
    }

    void SaveString(std::ostream& stream, const std::string& string)
    {
        uint32_t stringSize{static_cast<uint32_t>(string.size())};
        stream.write(reinterpret_cast<const char*>(&stringSize), sizeof(uint32_t));
        stream.write(reinterpret_cast<const char*>(string.data()), string.size());
    }

    bool LoadString(std::istream& stream, std::string& string)
    {
        uint32_t stringSize{};
        if (!LoadValue(stream, stringSize) || stringSize > MAX_SERIALIZED_STRING_SIZE)
        {
            return false;
        }

        string.resize(stringSize);
        return LoadData(stream, string.data(), string.size());
    }

    void SaveBytes(std::ostream& stream, const std::vector<uint8_t>& bytes)
    {
        uint32_t byteCount{static_cast<uint32_t>(bytes.size())};
        stream.write(reinterpret_cast<const char*>(&byteCount), sizeof(uint32_t));
        stream.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    }

    bool LoadBytes(std::istream& stream, std::vector<uint8_t>& bytes)
    {
        uint32_t byteCount{};
        if (!LoadValue(stream, byteCount) || byteCount > MAX_SERIALIZED_BYTE_COUNT)
        {
            return false;
        }

        bytes.resize(byteCount);
        return LoadData(stream, reinterpret_cast<char*>(bytes.data()), bytes.size());
    }

    std::string NormalizeLineEndings(std::string_view source)
    {
        std::string result;

        for (char ch : source)
        {
            if (ch != '\r')
            {
                result.push_back(ch);
            }
        }

        return result;
    }
}

namespace Babylon::Plugins::ShaderCache
{
    // 3: sampler uniforms are stored under their original GLSL name rather than the
    //    SPIRV-Cross-renamed identifier, which changes both the bgfx uniform table in
    //    Vertex/FragmentBytes and the keys of UniformStages.
    // 4: store the compiler-assigned built-in instance-data slots.
    // 5: shader binary packaging bumped to bgfx BGFX_SHADER_BIN_VERSION 12 (raw
    //    SRV/UAV masks + tex meta); stale v4 cache entries would be rejected by bgfx.
    // 6: FlipFragCoordY rewrites gl_FragCoord and injects bnFragCoordTargetSize;
    //    version-5 entries for those shaders skip compilation and omit the uniform.
    // 7: shader binaries are bgfx BGFX_SHADER_BIN_VERSION 13 and, on D3D, record each
    //    sampler's register index and its paired texture's dimension.
    // 8: preserve application uniform aliases and inject nearest-sampler state.
    // 9: bnFragCoordTargetSize became bnRenderTargetTransform, which vertex shaders also read
    //    to render cube faces in GL row order, and dFdy now scales by it.
    // 10: persist ComputeBytes, append a separately keyed section of transform feedback
    //     compute shaders, and key instanced variants by their routed attributes.
    // 11: Metal renames uniforms named after MSL keywords before compilation.
    // 12: Vulkan vertex inputs use dense locations matching bgfx's attribute-table binding.
    // 13: D3D/Vulkan instanced variants keep the base program's per-vertex generic locations.
    // 14: vertex-only varyings (written by the VS, never read by the FS) are demoted to private
    //     globals on D3D/Metal; version-13 D3D12 entries fail PSO creation from the signature mismatch.
    // 15: Vulkan and OpenGL ES output drops RelaxedPrecision, and OpenGL ES defaults to highp, so
    //     version-14 entries would keep the old fp16 precision.
    // 16: Metal vertex shaders mark the position output invariant.
    // 17: include a build-derived shader compiler fingerprint in the file header.
    static const uint32_t CACHE_VERSION = 17;

    void ShaderCacheImpl::Clear()
    {
        m_cache.clear();
        m_computeCache.clear();
    }

    uint32_t ShaderCacheImpl::Save(std::ostream& stream)
    {
        uint32_t cacheVersion{CACHE_VERSION};
        stream.write(reinterpret_cast<const char*>(&cacheVersion), sizeof(uint32_t));
        stream.write(ShaderCompilerFingerprint.data(), ShaderCompilerFingerprint.size());
        SaveEntries(stream, m_cache);
        SaveEntries(stream, m_computeCache);
        return static_cast<uint32_t>(m_cache.size() + m_computeCache.size());
    }

    uint32_t ShaderCacheImpl::Load(std::istream& stream)
    {
        try
        {
            uint32_t cacheVersion{};
            if (!LoadValue(stream, cacheVersion) || cacheVersion != CACHE_VERSION)
            {
                return 0;
            }

            std::array<char, ShaderCompilerFingerprint.size()> compilerFingerprint{};
            if (!LoadData(stream, compilerFingerprint.data(), compilerFingerprint.size()) ||
                !std::equal(compilerFingerprint.begin(), compilerFingerprint.end(), ShaderCompilerFingerprint.begin()))
            {
                return 0;
            }

            ShaderMap cache;
            ShaderMap computeCache;
            uint32_t programCount{};
            uint32_t computeCount{};
            if (!LoadEntries(stream, cache, programCount) ||
                !LoadEntries(stream, computeCache, computeCount))
            {
                return 0;
            }

            m_cache = std::move(cache);
            m_computeCache = std::move(computeCache);
            return programCount + computeCount;
        }
        catch (...)
        {
            return 0;
        }
    }

    void ShaderCacheImpl::SaveEntries(std::ostream& stream, const ShaderMap& entries)
    {
        uint32_t cacheSize{static_cast<uint32_t>(entries.size())};
        stream.write(reinterpret_cast<const char*>(&cacheSize), sizeof(uint32_t));
        for (auto& entry : entries)
        {
            stream.write(reinterpret_cast<const char*>(&entry.first), sizeof(ShaderHash));
            const auto& info = entry.second;
            SaveBytes(stream, info->VertexBytes);
            SaveBytes(stream, info->FragmentBytes);
            SaveBytes(stream, info->ComputeBytes);

            uint32_t vertexAttributeLocationCount{static_cast<uint32_t>(info->VertexAttributeLocations.size())};
            stream.write(reinterpret_cast<const char*>(&vertexAttributeLocationCount), sizeof(uint32_t));
            for (auto& attributeLocation : info->VertexAttributeLocations)
            {
                SaveString(stream, attributeLocation.first);
                stream.write(reinterpret_cast<const char*>(&attributeLocation.second), sizeof(uint32_t));
            }

            uint32_t builtInInstanceDataSlotCount{static_cast<uint32_t>(info->BuiltInInstanceDataSlots.size())};
            stream.write(reinterpret_cast<const char*>(&builtInInstanceDataSlotCount), sizeof(uint32_t));
            for (const auto& [name, slot] : info->BuiltInInstanceDataSlots)
            {
                SaveString(stream, name);
                stream.write(reinterpret_cast<const char*>(&slot), sizeof(uint32_t));
            }

            uint32_t stageCount{static_cast<uint32_t>(info->UniformStages.size())};
            stream.write(reinterpret_cast<const char*>(&stageCount), sizeof(uint32_t));
            for (auto& uniformStages : info->UniformStages)
            {
                SaveString(stream, uniformStages.first);
                stream.write(reinterpret_cast<const char*>(&uniformStages.second), sizeof(uint8_t));
            }
            const auto nameCount = static_cast<uint32_t>(info->UniformNames.size());
            stream.write(reinterpret_cast<const char*>(&nameCount), sizeof(nameCount));
            for (const auto& [compiledName, originalName] : info->UniformNames)
            {
                SaveString(stream, compiledName);
                SaveString(stream, originalName);
            }
        }
    }

    bool ShaderCacheImpl::LoadEntries(std::istream& stream, ShaderMap& entries, uint32_t& entryCount)
    {
        uint32_t cacheSize{};
        if (!LoadValue(stream, cacheSize) || cacheSize > MAX_SERIALIZED_COLLECTION_SIZE)
        {
            return false;
        }

        for (unsigned int i = 0; i < cacheSize; i++)
        {
            ShaderHash hash{};
            if (!LoadValue(stream, hash))
            {
                return false;
            }

            std::shared_ptr<Graphics::BgfxShaderInfo> info = std::make_shared<Graphics::BgfxShaderInfo>();
            if (!LoadBytes(stream, info->VertexBytes) ||
                !LoadBytes(stream, info->FragmentBytes) ||
                !LoadBytes(stream, info->ComputeBytes))
            {
                return false;
            }

            uint32_t vertexAttributeLocationCount{};
            if (!LoadValue(stream, vertexAttributeLocationCount) ||
                vertexAttributeLocationCount > MAX_SERIALIZED_COLLECTION_SIZE)
            {
                return false;
            }

            for (unsigned int vertexAttributeLocation = 0; vertexAttributeLocation < vertexAttributeLocationCount; vertexAttributeLocation++)
            {
                std::string locationName;
                uint32_t locationIndex{};
                if (!LoadString(stream, locationName) || !LoadValue(stream, locationIndex))
                {
                    return false;
                }

                info->VertexAttributeLocations[locationName] = locationIndex;
            }

            uint32_t builtInInstanceDataSlotCount{};
            if (!LoadValue(stream, builtInInstanceDataSlotCount) ||
                builtInInstanceDataSlotCount > MAX_SERIALIZED_COLLECTION_SIZE)
            {
                return false;
            }

            for (unsigned int index = 0; index < builtInInstanceDataSlotCount; ++index)
            {
                std::string name;
                uint32_t slot{};
                if (!LoadString(stream, name) || !LoadValue(stream, slot))
                {
                    return false;
                }

                info->BuiltInInstanceDataSlots[name] = slot;
            }

            uint32_t stageCount{};
            if (!LoadValue(stream, stageCount) || stageCount > MAX_SERIALIZED_COLLECTION_SIZE)
            {
                return false;
            }

            for (unsigned int stage = 0; stage < stageCount; stage++)
            {
                std::string stageName;
                uint8_t stageIndex{};
                if (!LoadString(stream, stageName) || !LoadValue(stream, stageIndex))
                {
                    return false;
                }

                info->UniformStages[stageName] = stageIndex;
            }

            uint32_t nameCount{};
            if (!LoadValue(stream, nameCount) || nameCount > MAX_SERIALIZED_COLLECTION_SIZE)
            {
                return false;
            }

            for (uint32_t index = 0; index < nameCount; ++index)
            {
                std::string compiledName;
                std::string originalName;
                if (!LoadString(stream, compiledName) || !LoadString(stream, originalName))
                {
                    return false;
                }

                info->UniformNames.emplace(std::move(compiledName), std::move(originalName));
            }

            if (!entries.emplace(hash, std::move(info)).second)
            {
                return false;
            }
        }

        entryCount = cacheSize;
        return true;
    }

    std::shared_ptr<Graphics::BgfxShaderInfo> ShaderCacheImpl::AddShader(std::string_view vertexSource, std::string_view fragmentSource, Graphics::BgfxShaderInfo shaderInfo, const std::map<std::string, uint32_t>& instancedAttributes)
    {
        return m_cache.try_emplace(Hash(vertexSource, fragmentSource, instancedAttributes), std::make_shared<Graphics::BgfxShaderInfo>(std::move(shaderInfo))).first->second;
    }

    std::shared_ptr<Graphics::BgfxShaderInfo> ShaderCacheImpl::GetShader(std::string_view vertexSource, std::string_view fragmentSource, const std::map<std::string, uint32_t>& instancedAttributes)
    {
        const auto iter = m_cache.find(Hash(vertexSource, fragmentSource, instancedAttributes));
        return (iter == m_cache.end() ? nullptr : iter->second);
    }

    std::shared_ptr<Graphics::BgfxShaderInfo> ShaderCacheImpl::AddTransformFeedbackShader(std::string_view vertexSource, const std::vector<std::string>& varyings, Graphics::BgfxShaderInfo shaderInfo)
    {
        return m_computeCache.try_emplace(Hash(vertexSource, varyings), std::make_shared<Graphics::BgfxShaderInfo>(std::move(shaderInfo))).first->second;
    }

    std::shared_ptr<Graphics::BgfxShaderInfo> ShaderCacheImpl::GetTransformFeedbackShader(std::string_view vertexSource, const std::vector<std::string>& varyings)
    {
        const auto iter = m_computeCache.find(Hash(vertexSource, varyings));
        return (iter == m_computeCache.end() ? nullptr : iter->second);
    }

    ShaderCacheImpl::ShaderHash ShaderCacheImpl::Hash(std::string_view vertexSource, std::string_view fragmentSource, const std::map<std::string, uint32_t>& instancedAttributes)
    {
        std::string normalizeVertexSource = NormalizeLineEndings(vertexSource);
        // Instanced variants share the base sources; the routed attributes select the variant.
        // The NUL separator cannot occur in GLSL source, so variant keys never alias base keys.
        if (!instancedAttributes.empty())
        {
            normalizeVertexSource.push_back('\0');
            normalizeVertexSource += "instanced:";
            for (const auto& [name, location] : instancedAttributes)
            {
                normalizeVertexSource += name + "=" + std::to_string(location) + ";";
            }
        }
        std::string normalizeFragmentSource = NormalizeLineEndings(fragmentSource);
        return {XXH3_64bits(normalizeVertexSource.data(), normalizeVertexSource.size()),
            XXH3_64bits(normalizeFragmentSource.data(), normalizeFragmentSource.size())};
    }

    ShaderCacheImpl::ShaderHash ShaderCacheImpl::Hash(std::string_view vertexSource, const std::vector<std::string>& varyings)
    {
        // The NUL-separated varyings suffix keeps programs capturing different varyings distinct.
        std::string key = NormalizeLineEndings(vertexSource);
        key.push_back('\0');
        key += "transform-feedback:";
        for (const auto& varying : varyings)
        {
            key += varying + ",";
        }
        const auto hash = XXH3_128bits(key.data(), key.size());
        return {hash.low64, hash.high64};
    }
}
