#include <gtest/gtest.h>

#include <Babylon/Plugins/ShaderCache.h>
#include <Babylon/Plugins/ShaderCacheFingerprint.h>
#include <Babylon/Plugins/ShaderCacheInternal.h>

#include <array>
#include <cstdint>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace
{
    constexpr size_t CACHE_FINGERPRINT_OFFSET{sizeof(uint32_t)};
    const size_t CACHE_HEADER_SIZE{CACHE_FINGERPRINT_OFFSET + Babylon::Plugins::ShaderCache::ShaderCompilerFingerprint.size()};

    template<typename T>
    void WriteValue(std::ostream& stream, const T& value)
    {
        stream.write(reinterpret_cast<const char*>(&value), sizeof(T));
    }

    void WriteString(std::ostream& stream, std::string_view value)
    {
        WriteValue(stream, static_cast<uint32_t>(value.size()));
        stream.write(value.data(), static_cast<std::streamsize>(value.size()));
    }

    void AddTestShader(std::string_view vertexSource = "vertex", std::string_view fragmentSource = "fragment")
    {
        Babylon::Graphics::BgfxShaderInfo shader{};
        shader.VertexBytes = {1, 2, 3};
        shader.FragmentBytes = {4, 5};
        Babylon::Plugins::ShaderCache::AddShader(vertexSource, fragmentSource, std::move(shader));
    }

    std::string SaveCache()
    {
        std::ostringstream stream{std::ios::binary};
        Babylon::Plugins::ShaderCache::Save(stream);
        return stream.str();
    }

    enum class DuplicateCollection
    {
        VertexAttributes,
        BuiltInSlots,
        UniformStages,
        UniformNames,
    };

    std::string MakeCacheWithDuplicateMetadata(DuplicateCollection duplicateCollection)
    {
        Babylon::Plugins::ShaderCache::Clear();
        const auto emptyCache = SaveCache();
        std::ostringstream stream{std::ios::binary};
        stream.write(emptyCache.data(), static_cast<std::streamsize>(CACHE_HEADER_SIZE));

        WriteValue(stream, uint32_t{1});
        WriteValue(stream, std::pair<uint64_t, uint64_t>{});
        WriteValue(stream, uint32_t{0});
        WriteValue(stream, uint32_t{0});
        WriteValue(stream, uint32_t{0});

        const auto writeDuplicateUint32Map = [&stream](bool duplicate) {
            WriteValue(stream, duplicate ? uint32_t{2} : uint32_t{0});
            if (duplicate)
            {
                WriteString(stream, "duplicate");
                WriteValue(stream, uint32_t{1});
                WriteString(stream, "duplicate");
                WriteValue(stream, uint32_t{2});
            }
        };
        writeDuplicateUint32Map(duplicateCollection == DuplicateCollection::VertexAttributes);
        writeDuplicateUint32Map(duplicateCollection == DuplicateCollection::BuiltInSlots);

        const bool duplicateStages = duplicateCollection == DuplicateCollection::UniformStages;
        WriteValue(stream, duplicateStages ? uint32_t{2} : uint32_t{0});
        if (duplicateStages)
        {
            WriteString(stream, "duplicate");
            WriteValue(stream, uint8_t{1});
            WriteString(stream, "duplicate");
            WriteValue(stream, uint8_t{2});
        }

        const bool duplicateNames = duplicateCollection == DuplicateCollection::UniformNames;
        WriteValue(stream, duplicateNames ? uint32_t{2} : uint32_t{0});
        if (duplicateNames)
        {
            WriteString(stream, "duplicate");
            WriteString(stream, "first");
            WriteString(stream, "duplicate");
            WriteString(stream, "second");
        }

        WriteValue(stream, uint32_t{0});
        return stream.str();
    }

    class ShaderCacheScope
    {
    public:
        ShaderCacheScope()
        {
            Babylon::Plugins::ShaderCache::Enable();
            Babylon::Plugins::ShaderCache::Clear();
        }

        ~ShaderCacheScope()
        {
            Babylon::Plugins::ShaderCache::Clear();
            Babylon::Plugins::ShaderCache::Disable();
        }
    };
}

TEST(ShaderCache, TransformFeedbackEntriesRoundTripSeparatelyFromGraphics)
{
    const ShaderCacheScope cacheScope;

    const std::string vertexSource = "void main() { gl_Position = vec4(0.0); }";
    const std::string fragmentSource = "void main() { gl_FragColor = vec4(1.0); }";
    const std::string feedbackSource = "#version 300 es\nout vec4 outPosition;\nvoid main() { outPosition = vec4(1.0); }\n";
    const std::vector<std::string> varyings{"outPosition"};

    Babylon::Graphics::BgfxShaderInfo graphics{};
    graphics.VertexBytes = {1, 2, 3};
    graphics.FragmentBytes = {4, 5};
    graphics.VertexAttributeLocations = {{"position", 0}};
    graphics.UniformStages = {{"diffuseSampler", 2}};

    Babylon::Graphics::BgfxShaderInfo compute{};
    compute.ComputeBytes = {9, 8, 7, 6};
    compute.UniformStages = {{"depthInput", 5}};
    compute.UniformNames = {{"_12_textureSize", "textureSize"}};

    Babylon::Plugins::ShaderCache::AddShader(vertexSource, fragmentSource, graphics);
    Babylon::Plugins::ShaderCache::AddTransformFeedbackShader(feedbackSource, varyings, compute);

    // Transform feedback and graphics entries use separate key spaces, and varyings are part of the key.
    EXPECT_EQ(Babylon::Plugins::ShaderCache::GetTransformFeedbackShader(vertexSource, varyings), nullptr);
    EXPECT_EQ(Babylon::Plugins::ShaderCache::GetTransformFeedbackShader(feedbackSource, {"other"}), nullptr);
    EXPECT_EQ(Babylon::Plugins::ShaderCache::GetShader(feedbackSource, ""), nullptr);

    std::stringstream stream{std::ios::in | std::ios::out | std::ios::binary};
    ASSERT_EQ(Babylon::Plugins::ShaderCache::Save(stream), 2u);
    Babylon::Plugins::ShaderCache::Clear();
    EXPECT_EQ(Babylon::Plugins::ShaderCache::GetTransformFeedbackShader(feedbackSource, varyings), nullptr);
    ASSERT_EQ(Babylon::Plugins::ShaderCache::Load(stream), 2u);

    std::string crlfFeedbackSource;
    for (const char ch : feedbackSource)
    {
        if (ch == '\n')
        {
            crlfFeedbackSource.push_back('\r');
        }
        crlfFeedbackSource.push_back(ch);
    }
    const auto loadedCompute = Babylon::Plugins::ShaderCache::GetTransformFeedbackShader(crlfFeedbackSource, varyings);
    ASSERT_NE(loadedCompute, nullptr);
    EXPECT_EQ(loadedCompute->ComputeBytes, compute.ComputeBytes);
    EXPECT_TRUE(loadedCompute->VertexBytes.empty());
    EXPECT_TRUE(loadedCompute->FragmentBytes.empty());
    EXPECT_EQ(loadedCompute->UniformStages, compute.UniformStages);
    EXPECT_EQ(loadedCompute->UniformNames, compute.UniformNames);

    const auto loadedGraphics = Babylon::Plugins::ShaderCache::GetShader(vertexSource, fragmentSource);
    ASSERT_NE(loadedGraphics, nullptr);
    EXPECT_EQ(loadedGraphics->VertexBytes, graphics.VertexBytes);
    EXPECT_EQ(loadedGraphics->FragmentBytes, graphics.FragmentBytes);
    EXPECT_TRUE(loadedGraphics->ComputeBytes.empty());
    EXPECT_EQ(loadedGraphics->VertexAttributeLocations, graphics.VertexAttributeLocations);
    EXPECT_EQ(loadedGraphics->UniformStages, graphics.UniformStages);

    std::stringstream resaved{std::ios::in | std::ios::out | std::ios::binary};
    EXPECT_EQ(Babylon::Plugins::ShaderCache::Save(resaved), 2u);
    EXPECT_EQ(resaved.str(), stream.str());
}

TEST(ShaderCache, RejectsDifferentCompilerFingerprint)
{
    const ShaderCacheScope cacheScope;

    AddTestShader();
    std::ostringstream saved{std::ios::binary};
    ASSERT_EQ(Babylon::Plugins::ShaderCache::Save(saved), 1u);
    auto serialized = saved.str();
    ASSERT_GE(serialized.size(), CACHE_FINGERPRINT_OFFSET + Babylon::Plugins::ShaderCache::ShaderCompilerFingerprint.size());
    ASSERT_EQ(
        std::string_view{serialized}.substr(CACHE_FINGERPRINT_OFFSET, Babylon::Plugins::ShaderCache::ShaderCompilerFingerprint.size()),
        Babylon::Plugins::ShaderCache::ShaderCompilerFingerprint);

    serialized[CACHE_FINGERPRINT_OFFSET] ^= 1;
    Babylon::Plugins::ShaderCache::Clear();
    std::istringstream changedFingerprint{serialized, std::ios::binary};
    EXPECT_EQ(Babylon::Plugins::ShaderCache::Load(changedFingerprint), 0u);
    EXPECT_EQ(Babylon::Plugins::ShaderCache::GetShader("vertex", "fragment"), nullptr);
}

TEST(ShaderCache, RejectsTruncatedCache)
{
    const ShaderCacheScope cacheScope;

    AddTestShader();
    std::ostringstream saved{std::ios::binary};
    ASSERT_EQ(Babylon::Plugins::ShaderCache::Save(saved), 1u);
    auto serialized = saved.str();
    ASSERT_FALSE(serialized.empty());
    serialized.pop_back();

    Babylon::Plugins::ShaderCache::Clear();
    std::istringstream truncated{serialized, std::ios::binary};
    EXPECT_EQ(Babylon::Plugins::ShaderCache::Load(truncated), 0u);
    EXPECT_EQ(Babylon::Plugins::ShaderCache::GetShader("vertex", "fragment"), nullptr);
}

TEST(ShaderCache, RejectsTrailingData)
{
    const ShaderCacheScope cacheScope;

    AddTestShader();
    auto serialized = SaveCache();
    serialized.push_back('\0');

    Babylon::Plugins::ShaderCache::Clear();
    std::istringstream trailingData{serialized, std::ios::binary};
    EXPECT_EQ(Babylon::Plugins::ShaderCache::Load(trailingData), 0u);
    EXPECT_EQ(Babylon::Plugins::ShaderCache::GetShader("vertex", "fragment"), nullptr);
}

TEST(ShaderCache, RejectsDuplicateMetadataKeys)
{
    const ShaderCacheScope cacheScope;

    for (const auto duplicateCollection : std::array{
             DuplicateCollection::VertexAttributes,
             DuplicateCollection::BuiltInSlots,
             DuplicateCollection::UniformStages,
             DuplicateCollection::UniformNames})
    {
        const auto serialized = MakeCacheWithDuplicateMetadata(duplicateCollection);
        std::istringstream duplicateMetadata{serialized, std::ios::binary};
        EXPECT_EQ(Babylon::Plugins::ShaderCache::Load(duplicateMetadata), 0u);
    }
}

TEST(ShaderCache, MultipleLoadsMergeEntries)
{
    const ShaderCacheScope cacheScope;

    AddTestShader("first vertex", "first fragment");
    const auto firstCache = SaveCache();

    Babylon::Plugins::ShaderCache::Clear();
    AddTestShader("second vertex", "second fragment");
    const auto secondCache = SaveCache();

    Babylon::Plugins::ShaderCache::Clear();
    std::istringstream firstStream{firstCache, std::ios::binary};
    std::istringstream secondStream{secondCache, std::ios::binary};
    EXPECT_EQ(Babylon::Plugins::ShaderCache::Load(firstStream), 1u);
    EXPECT_EQ(Babylon::Plugins::ShaderCache::Load(secondStream), 1u);
    EXPECT_NE(Babylon::Plugins::ShaderCache::GetShader("first vertex", "first fragment"), nullptr);
    EXPECT_NE(Babylon::Plugins::ShaderCache::GetShader("second vertex", "second fragment"), nullptr);
}