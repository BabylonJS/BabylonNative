#include <gtest/gtest.h>

#include <Babylon/Plugins/ShaderCache.h>
#include <Babylon/Plugins/ShaderCacheFingerprint.h>
#include <Babylon/Plugins/ShaderCacheInternal.h>

#include <gsl/util>

#include <sstream>
#include <string>
#include <vector>

namespace
{
    constexpr size_t CACHE_FINGERPRINT_OFFSET{sizeof(uint32_t)};

    void AddTestShader()
    {
        Babylon::Graphics::BgfxShaderInfo shader{};
        shader.VertexBytes = {1, 2, 3};
        shader.FragmentBytes = {4, 5};
        Babylon::Plugins::ShaderCache::AddShader("vertex", "fragment", std::move(shader));
    }
}

TEST(ShaderCache, TransformFeedbackEntriesRoundTripSeparatelyFromGraphics)
{
    Babylon::Plugins::ShaderCache::Enable();
    Babylon::Plugins::ShaderCache::Clear();
    const auto disableCache = gsl::finally([] {
        Babylon::Plugins::ShaderCache::Clear();
        Babylon::Plugins::ShaderCache::Disable();
    });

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
    Babylon::Plugins::ShaderCache::Enable();
    Babylon::Plugins::ShaderCache::Clear();
    const auto disableCache = gsl::finally([] {
        Babylon::Plugins::ShaderCache::Clear();
        Babylon::Plugins::ShaderCache::Disable();
    });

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
    Babylon::Plugins::ShaderCache::Enable();
    Babylon::Plugins::ShaderCache::Clear();
    const auto disableCache = gsl::finally([] {
        Babylon::Plugins::ShaderCache::Clear();
        Babylon::Plugins::ShaderCache::Disable();
    });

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