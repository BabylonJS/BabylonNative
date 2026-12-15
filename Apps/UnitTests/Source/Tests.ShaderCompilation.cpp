#include <gtest/gtest.h>
#include <gsl/span>

#include <Babylon/AppRuntime.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Polyfills/Console.h>
#include <Babylon/Polyfills/Window.h>
#include <Babylon/Plugins/NativeEngine.h>
#ifdef HAS_SHADER_COMPILER
#include <Babylon/Plugins/ShaderCompiler.h>
#endif
#include <Babylon/ScriptLoader.h>

#include <chrono>
#include <cstring>
#include <cstdlib>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(BABYLON_NATIVE_GRAPHICS_API_D3D11)
#include <d3d11shader.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#endif

#if defined(BABYLON_NATIVE_GRAPHICS_API_VULKAN)
#include <Babylon/Plugins/ShaderCompiler.h>
#include <spirv_cross.hpp>
#endif

using namespace std::chrono_literals;

extern Babylon::Graphics::Configuration g_deviceConfig;

#if defined(BABYLON_NATIVE_GRAPHICS_API_D3D11) || defined(BABYLON_NATIVE_GRAPHICS_API_VULKAN)
#include <Babylon/Graphics/BgfxShaderInfo.h>
#include <string_view>

namespace
{
    gsl::span<const uint8_t> ReadFixtureShaderCode(const std::vector<uint8_t>& bytes)
    {
        // bgfx v13: 20-byte header, uint16 uniform count, uniform table, then uint32 code length.
        // The only uniform these fixtures may carry is the injected render target transform.
        constexpr size_t countOffset = 20;
        if (bytes.size() < countOffset + 2 || bytes[3] != 13)
        {
            throw std::runtime_error{"Expected a bgfx v13 shader"};
        }
        uint16_t uniformCount{};
        std::memcpy(&uniformCount, bytes.data() + countOffset, sizeof(uniformCount));
        size_t offset = countOffset + sizeof(uniformCount);
        for (uint16_t uniform = 0; uniform < uniformCount; ++uniform)
        {
            if (offset >= bytes.size())
            {
                throw std::runtime_error{"Invalid shader uniform table"};
            }
            const size_t nameSize = bytes[offset];
            if (offset + 1 + nameSize > bytes.size() ||
                std::string_view{reinterpret_cast<const char*>(bytes.data() + offset + 1), nameSize} != Babylon::Graphics::RENDER_TARGET_TRANSFORM_UNIFORM_NAME)
            {
                throw std::runtime_error{"Expected only the render target transform uniform"};
            }
            // name, type, count, register index, register count, texture component/dimension/format.
            offset += 1 + nameSize + 1 + 1 + 2 + 2 + 1 + 1 + 2;
        }
        const size_t codeOffset = offset + sizeof(uint32_t);
        if (bytes.size() < codeOffset)
        {
            throw std::runtime_error{"Invalid shader byte length"};
        }
        uint32_t codeSize{};
        std::memcpy(&codeSize, bytes.data() + offset, sizeof(codeSize));
        if (codeSize > bytes.size() - codeOffset)
        {
            throw std::runtime_error{"Invalid shader byte length"};
        }
        return {bytes.data() + codeOffset, codeSize};
    }
}
#endif

#if defined(HAS_SHADER_COMPILER) && (defined(BABYLON_NATIVE_GRAPHICS_API_D3D11) || defined(BABYLON_NATIVE_GRAPHICS_API_D3D12))
TEST(ShaderCompilation, SamplersReportStageAndDimension)
{
    // bgfx keys D3D sampler dimensions by regIndex and binds multisampled depth as
    // multisampled unless the sampler at that stage reports a non-multisampled dimension.
    Babylon::Plugins::ShaderCompiler compiler;
    const auto shader = compiler.Compile(
        "in vec3 position; void main() { gl_Position = vec4(position, 1.0); }",
        R"(
            precision highp float;
            uniform sampler2D first;
            uniform samplerCube cube;
            uniform sampler2D depth;
            out vec4 color;
            void main() {
                color = texture(first, vec2(0.5)) + texture(cube, vec3(1.0)) + texture(depth, vec2(0.5));
            }
        )");

    struct Sampler
    {
        uint16_t RegIndex;
        uint8_t TexDimension;
    };
    std::map<std::string, Sampler> samplers;
    const auto& bytes = shader.FragmentBytes;
    ASSERT_GE(bytes.size(), 22u);
    EXPECT_EQ(bytes[3], 13);
    size_t offset = 20;
    const auto read = [&](auto& value) {
        ASSERT_LE(offset + sizeof(value), bytes.size());
        std::memcpy(&value, bytes.data() + offset, sizeof(value));
        offset += sizeof(value);
    };
    uint16_t count{};
    read(count);
    for (uint16_t i = 0; i < count; ++i)
    {
        uint8_t nameSize{};
        read(nameSize);
        ASSERT_LE(offset + nameSize, bytes.size());
        const std::string name{reinterpret_cast<const char*>(bytes.data() + offset), nameSize};
        offset += nameSize;
        uint8_t type{}, num{}, texComponent{}, texDimension{};
        uint16_t regIndex{}, regCount{}, texFormat{};
        read(type);
        read(num);
        read(regIndex);
        read(regCount);
        read(texComponent);
        read(texDimension);
        read(texFormat);
        if ((type & 0x20) != 0) // BGFX_UNIFORM_SAMPLERBIT
        {
            samplers[name] = {regIndex, texDimension};
        }
    }

    ASSERT_EQ(samplers.size(), 3u);
    for (const auto& [name, sampler] : samplers)
    {
        SCOPED_TRACE(name);
        ASSERT_TRUE(shader.UniformStages.contains(name));
        EXPECT_EQ(sampler.RegIndex, shader.UniformStages.at(name));
    }
    EXPECT_NE(shader.UniformStages.at("depth"), 0);
    EXPECT_EQ(samplers.at("first").TexDimension, 0x02);
    EXPECT_EQ(samplers.at("cube").TexDimension, 0x04);
    EXPECT_EQ(samplers.at("depth").TexDimension, 0x02);
}
#endif

#if defined(HAS_SHADER_COMPILER) && defined(BABYLON_NATIVE_GRAPHICS_API_D3D11)
TEST(ShaderCompilation, InterfaceBlocksHaveMatchingD3D11Semantics)
{
#if !defined(HAS_SHADER_INTERFACE_BLOCKS)
    GTEST_SKIP() << "Interface blocks require BABYLON_NATIVE_DISABLE_WEBMIN";
#else
    Babylon::Plugins::ShaderCompiler compiler;
    const auto shader = compiler.Compile(R"(
        #extension GL_EXT_shader_io_blocks : require
        precision highp float;
        in vec3 position;
        out Payload { vec3 tint; } vertexData;
        void main() {
            gl_Position = vec4(position, 1.0);
            vertexData.tint = position;
        }
    )", R"(
        #extension GL_EXT_shader_io_blocks : require
        precision highp float;
        in Payload { vec3 tint; } fragmentData;
        out vec4 color;
        void main() { color = vec4(fragmentData.tint, 1.0); }
    )");
    const auto readSignature = [](const std::vector<uint8_t>& bytes, bool vertex) {
        const auto code = ReadFixtureShaderCode(bytes);
        Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
        if (FAILED(D3DReflect(code.data(), code.size(), IID_PPV_ARGS(&reflection))))
        {
            throw std::runtime_error{"Could not reflect DXBC shader"};
        }
        D3D11_SHADER_DESC description{};
        if (FAILED(reflection->GetDesc(&description)))
        {
            throw std::runtime_error{"Could not read DXBC shader description"};
        }
        std::map<unsigned, unsigned> signature;
        const auto count = vertex ? description.OutputParameters : description.InputParameters;
        for (UINT i = 0; i < count; ++i)
        {
            D3D11_SIGNATURE_PARAMETER_DESC parameter{};
            const auto result = vertex ? reflection->GetOutputParameterDesc(i, &parameter) : reflection->GetInputParameterDesc(i, &parameter);
            if (FAILED(result))
            {
                throw std::runtime_error{"Could not read DXBC signature parameter"};
            }
            if (std::strcmp(parameter.SemanticName, "TEXCOORD") == 0)
            {
                EXPECT_TRUE(signature.emplace(parameter.SemanticIndex, parameter.Mask).second);
            }
        }
        return signature;
    };
    const auto outputs = readSignature(shader.VertexBytes, true);
    const auto inputs = readSignature(shader.FragmentBytes, false);
    ASSERT_EQ(outputs.size(), 1u);
    ASSERT_EQ(inputs.size(), 1u);
    EXPECT_EQ(outputs, inputs);
#endif
}

TEST(ShaderCompilation, VertexOnlyVaryingsAreNotStageOutputs)
{
    // DXIL links stage signatures by register, so a varying the fragment shader never reads
    // ahead of SV_Position makes D3D12 PSO creation fail. The shared traverser demotes such
    // varyings to private globals for every backend; D3D11 reflection observes that here.
    Babylon::Plugins::ShaderCompiler compiler;
    const auto shader = compiler.Compile(R"(
        precision highp float;
        in vec3 position;
        out vec2 vUV;
        void main() {
            vUV = position.xy * 0.5 + 0.5;
            gl_Position = vec4(position + vec3(vUV, 0.0), 1.0);
        }
    )", R"(
        precision highp float;
        out vec4 color;
        void main() { color = vec4(gl_FragCoord.xy, 0.0, 1.0); }
    )");
    const auto code = ReadFixtureShaderCode(shader.VertexBytes);
    Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
    ASSERT_TRUE(SUCCEEDED(D3DReflect(code.data(), code.size(), IID_PPV_ARGS(&reflection))));
    D3D11_SHADER_DESC description{};
    ASSERT_TRUE(SUCCEEDED(reflection->GetDesc(&description)));
    std::vector<std::string> outputs;
    for (UINT i = 0; i < description.OutputParameters; ++i)
    {
        D3D11_SIGNATURE_PARAMETER_DESC parameter{};
        ASSERT_TRUE(SUCCEEDED(reflection->GetOutputParameterDesc(i, &parameter)));
        outputs.emplace_back(parameter.SemanticName);
    }
    EXPECT_EQ(outputs, std::vector<std::string>{"SV_Position"});
}
#endif

#ifdef HAS_SHADER_COMPILER
TEST(ShaderCompilation, NativeCompilerAcceptsExistingVec4UniformArray)
{
    Babylon::Plugins::ShaderCompiler compiler{};
    auto shader = compiler.Compile(
        R"(
            in vec2 position;
            void main() { gl_Position = vec4(position, 0.0, 1.0); }
        )",
        R"(
            precision highp float;
            uniform vec4 values[2];
            layout(location = 0) out vec4 fragColor;
            vec4 readValue() { return values[0]; }
            void main() { fragColor = readValue(); }
        )");

    EXPECT_FALSE(shader.VertexBytes.empty());
    EXPECT_FALSE(shader.FragmentBytes.empty());
}

TEST(ShaderCompilation, UniformNamesDoNotCollideWithIntrinsicsOrBgfx)
{
    Babylon::Plugins::ShaderCompiler compiler{};
    const auto shader = compiler.Compile(R"(#version 310 es
        in vec2 position;
        uniform mat4 u_view;
        void main() { gl_Position = u_view * vec4(position, 0.0, 1.0); }
    )", R"(#version 310 es
        precision highp float;
        #define SIZE_NAME textureSize
        uniform vec2 SIZE_NAME;
        uniform mat4 u_view;
        uniform float bnUserUniform_textureSize;
        uniform highp sampler2D inputSampler;
        out vec4 color;
        void main() {
            color = vec4(SIZE_NAME / vec2(textureSize(inputSampler, 0)),
                u_view[0][0] + bnUserUniform_textureSize, 1.0);
        }
    )");
    ASSERT_EQ(shader.UniformNames.size(), 2u);
    EXPECT_EQ(shader.UniformNames.at("bnUserUniform_textureSize1"), "textureSize");
    EXPECT_EQ(shader.UniformNames.at("bnUserUniform_u_view"), "u_view");
    EXPECT_FALSE(shader.FragmentBytes.empty());
}

TEST(ShaderCompilation, UniformNamedAfterTargetKeywordDoesNotCollide)
{
    // "kernel" is reserved in MSL and SPIRV-Cross would emit it as "kernel0", colliding with the
    // vertex uniform of that name, so it must be renamed before compilation.
    Babylon::Plugins::ShaderCompiler compiler{};
    const auto shader = compiler.Compile(R"(
        in vec2 position;
        uniform float kernel0;
        void main() { gl_Position = vec4(position * kernel0, 0.0, 1.0); }
    )", R"(
        precision highp float;
        uniform float kernel[9];
        out vec4 color;
        void main() { color = vec4(kernel[0] + kernel[8]); }
    )");

#ifdef __APPLE__
    ASSERT_EQ(shader.UniformNames.size(), 1u);
    EXPECT_NE(shader.UniformNames.begin()->first, "kernel0");
    EXPECT_EQ(shader.UniformNames.begin()->second, "kernel");
#else
    EXPECT_TRUE(shader.UniformNames.empty());
#endif
    EXPECT_FALSE(shader.FragmentBytes.empty());
}

TEST(ShaderCompilation, UniformNamesDoNotCollideWithRenderTargetTransform)
{
    Babylon::Plugins::ShaderCompiler compiler{};
    const auto shader = compiler.Compile(R"(#version 310 es
        in vec2 position;
        uniform vec4 bnRenderTargetTransform;
        void main() { gl_Position = vec4(position, 0.0, 1.0) * bnRenderTargetTransform; }
    )", R"(#version 310 es
        precision highp float;
        uniform vec4 bnRenderTargetTransform;
        out vec4 color;
        void main() { color = vec4(gl_FragCoord.y) * bnRenderTargetTransform; }
    )");
    ASSERT_EQ(shader.UniformNames.size(), 1u);
    EXPECT_EQ(shader.UniformNames.at("bnUserUniform_bnRenderTargetTransform"), "bnRenderTargetTransform");
    EXPECT_FALSE(shader.VertexBytes.empty());
    EXPECT_FALSE(shader.FragmentBytes.empty());
}

#if defined(BABYLON_NATIVE_GRAPHICS_API_D3D11)
TEST(ShaderCompilation, UnsupportedSamplerArrayReportsError)
{
    Babylon::Plugins::ShaderCompiler compiler{};
    EXPECT_THROW(compiler.Compile(R"(
        precision highp float;
        in vec3 position;
        void main() { gl_Position = vec4(position, 1.0); }
    )", R"(
        precision highp float;
        uniform sampler2D sources[2];
        out vec4 color;
        void main() { color = texture(sources[0], vec2(0.5)) + texture(sources[1], vec2(0.5)); }
    )"), std::runtime_error);
}
#endif

TEST(ShaderCompilation, UnsignedShaderArgumentsAcceptIntegerConstants)
{
    Babylon::Plugins::ShaderCompiler compiler{};
    EXPECT_NO_THROW(compiler.Compile(R"(
        in vec2 position;
        void main() { gl_Position = vec4(position, 0.0, 1.0); }
    )", R"(
        precision highp float;
        precision highp int;
        #define NUM_SAMPLES 4
        out vec4 color;
        float sampleValue(uint index, uint count) { return float(index) / float(count); }
        void main() {
            float sum = 0.0;
            for (uint index = 0u; index < NUM_SAMPLES; ++index) {
                sum += sampleValue(index, NUM_SAMPLES);
            }
            color = vec4(sum);
        }
    )"));
}

TEST(ShaderCompilation, SamplerCoordinatesAcceptConditionalExpressions)
{
    Babylon::Plugins::ShaderCompiler compiler{};
    auto shader = compiler.Compile(
        R"(
            in vec2 position;
            void main() { gl_Position = vec4(position, 0.0, 1.0); }
        )",
        R"(
            precision highp float;
            uniform highp sampler3D volume;
            uniform highp sampler2DShadow shadow;
            uniform highp sampler2DArrayShadow shadowArray;
            uniform vec4 coordinate;
            layout(location = 0) out vec4 fragColor;
            void main()
            {
                vec3 alternate = coordinate.zyx;
                fragColor = texture(volume, coordinate.x > 0.0 ? coordinate.xyz : alternate);
                fragColor += textureLod(volume, coordinate.x > 0.0 ? alternate : coordinate.xyz, 0.0);
                fragColor += textureGrad(volume, coordinate.x > 0.0 ? coordinate.xyz : alternate, vec3(0.01), vec3(0.02));
                fragColor += texelFetch(volume, coordinate.x > 0.0 ? ivec3(coordinate.xyz) : ivec3(0), coordinate.x > 0.0 ? 0 : 1);
                fragColor += vec4(texture(shadow, coordinate.x > 0.0 ? alternate : coordinate.xyz));
                fragColor += vec4(texture(shadowArray, coordinate.x > 0.0 ? coordinate : coordinate.wzyx));
            }
        )");
    EXPECT_FALSE(shader.VertexBytes.empty());
    EXPECT_FALSE(shader.FragmentBytes.empty());
}

TEST(ShaderCompilation, UniformsAsLoopAndSwitchChildrenCompile)
{
    // Each statement makes a uniform the direct test or terminal of a loop, or the condition of a
    // switch, so the uniform's replacement must be written into the loop or switch node itself.
    const char* const statements[] = {
        "while (keepGoing) { color.r += 0.5; if (color.r > 1.0) break; }",
        "do { color.r += 0.5; if (color.r > 1.0) break; } while (keepGoing);",
        "for (int i = 0; keepGoing; ++i) { color.r += 0.5; if (i > 1) break; }",
        "for (int i = 0; i < 2; mode) { color.r += 0.5; ++i; }",
        "switch (mode) { case 1: color.r = 1.0; break; default: color.g = 1.0; break; }",
        "switch (count) { case 1u: color.r = 1.0; break; default: color.g = 1.0; break; }",
    };

    Babylon::Plugins::ShaderCompiler compiler{};
    for (const char* statement : statements)
    {
        SCOPED_TRACE(statement);
        const std::string fragment = std::string{R"(
            precision highp float;
            precision highp int;
            uniform bool keepGoing;
            uniform int mode;
            uniform uint count;
            out vec4 color;
            void main() {
                color = vec4(0.0);
                )"} + statement + R"(
            }
        )";
        try
        {
            const auto shader = compiler.Compile(R"(
                in vec2 position;
                void main() { gl_Position = vec4(position, 0.0, 1.0); }
            )", fragment);
            EXPECT_FALSE(shader.FragmentBytes.empty());
        }
        catch (const std::exception& error)
        {
            ADD_FAILURE() << error.what();
        }
    }
}
#endif

TEST(ShaderCompilation, CompileComprehensiveGLSL)
{
    struct CompletionState
    {
        std::promise<void> ScriptIsDone;
        std::promise<void> LoaderIsDrained;
        std::promise<std::string> SceneIsReady;
        bool SceneReported{};
    };

    struct CleanupWatchdog
    {
        explicit CleanupWatchdog(std::chrono::steady_clock::duration timeout)
        {
            auto completed = Completed.get_future();
            Worker = std::thread{[completed = std::move(completed), timeout]() mutable {
                if (completed.wait_for(timeout) == std::future_status::timeout)
                {
                    ADD_FAILURE() << "Timed out while disposing the comprehensive GLSL test";
                    std::cout.flush();
                    std::cerr.flush();
                    std::quick_exit(EXIT_FAILURE);
                }
            }};
        }

        ~CleanupWatchdog()
        {
            Completed.set_value();
            Worker.join();
        }

        CleanupWatchdog(const CleanupWatchdog&) = delete;
        CleanupWatchdog& operator=(const CleanupWatchdog&) = delete;

        std::promise<void> Completed;
        std::thread Worker;
    };

    Babylon::Graphics::Device device{g_deviceConfig};

    device.StartRenderingCurrentFrame();

    Babylon::AppRuntime::Options options{};

    options.UnhandledExceptionHandler = [](const Napi::Error& error) {
        std::cerr << "[Uncaught Error] " << error.Message() << std::endl
                  << Napi::GetErrorString(error) << std::endl;
        std::quick_exit(1);
    };

    Babylon::AppRuntime runtime{options};

    auto completion = std::make_shared<CompletionState>();

    runtime.Dispatch([&device, completion](Napi::Env env) {
        device.AddToJavaScript(env);

        Babylon::Polyfills::Console::Initialize(env, [](const char* message, auto) {
            std::cout << message << std::endl;
        });
        Babylon::Polyfills::Window::Initialize(env);
        Babylon::Plugins::NativeEngine::Initialize(env);

        env.Global().Set("setSceneDisposer",
            Napi::Function::New(
                env, [](const Napi::CallbackInfo& info) {
                    if (info.Length() != 1 || !info[0].IsFunction())
                    {
                        throw Napi::TypeError::New(info.Env(), "setSceneDisposer expects exactly one function.");
                    }
                    info.Env().Global().Set("disposeComprehensiveGLSL", info[0]);
                },
                "setSceneDisposer"));

        // Called with no argument once the scene is ready, or with the errors if the shader fails to compile.
        env.Global().Set("setSceneReady",
            Napi::Function::New(
                env, [completion](const Napi::CallbackInfo& info) {
                    if (!std::exchange(completion->SceneReported, true))
                    {
                        const bool hasError = info.Length() > 0 && !info[0].IsUndefined() && !info[0].IsNull();
                        completion->SceneIsReady.set_value(hasError ? info[0].ToString().Utf8Value() : std::string{});
                    }
                },
                "setSceneReady"));
    });

    Babylon::ScriptLoader loader{runtime};
    loader.LoadScript("app:///Assets/babylon.es5.js");
    loader.LoadScript("app:///Assets/tests.shaderCompilation.comprehensiveGLSL.js");
    loader.Dispatch([completion](Napi::Env) {
        completion->ScriptIsDone.set_value();
    });

    // ScriptLoader continuations borrow runtime, so do not time out this wait. The final dispatch
    // is ordered after both loads; a following runtime turn ensures its callback wrapper completed.
    completion->ScriptIsDone.get_future().get();
    runtime.Dispatch([completion](Napi::Env) {
        completion->LoaderIsDrained.set_value();
    });
    completion->LoaderIsDrained.get_future().get();

    auto sceneIsReadyFuture = completion->SceneIsReady.get_future();
    struct DisposalState
    {
        std::promise<std::string> Finished;
    };

    auto disposeScene = [&device, &runtime]() {
        auto disposal = std::make_shared<DisposalState>();
        auto finishedFuture = disposal->Finished.get_future();
        CleanupWatchdog watchdog{30s};
        runtime.Dispatch([disposal](Napi::Env env) {
            try
            {
                auto global = env.Global();
                auto disposer = global.Get("disposeComprehensiveGLSL");
                if (!disposer.IsFunction())
                {
                    disposal->Finished.set_value("disposeComprehensiveGLSL was not set to a function");
                    return;
                }
                disposer.As<Napi::Function>().Call(global, {});
                disposal->Finished.set_value({});
            }
            catch (const Napi::Error& error)
            {
                disposal->Finished.set_value(Napi::GetErrorString(error));
            }
            catch (const std::exception& error)
            {
                disposal->Finished.set_value(error.what());
            }
            catch (...)
            {
                disposal->Finished.set_value("Unknown cleanup error");
            }
        });

        while (finishedFuture.wait_for(0s) != std::future_status::ready)
        {
            // Scene rendering has stopped; pump host frames immediately so earlier runtime work
            // and synchronous engine disposal can both drain before the callback completes. The
            // watchdog remains active if either frame call blocks on an in-flight shader compile.
            device.StartRenderingCurrentFrame();
            device.FinishRenderingCurrentFrame();
            finishedFuture.wait_for(1ms);
        }
        return finishedFuture.get();
    };

    const auto deadline = std::chrono::steady_clock::now() + 30s;
    while (sceneIsReadyFuture.wait_for(16ms) != std::future_status::ready && std::chrono::steady_clock::now() < deadline)
    {
        device.FinishRenderingCurrentFrame();
        device.StartRenderingCurrentFrame();
    }

    device.FinishRenderingCurrentFrame();

    const auto sceneIsReadyStatus = sceneIsReadyFuture.wait_for(0s);
    const auto disposalError = disposeScene();

    ASSERT_EQ(sceneIsReadyStatus, std::future_status::ready)
        << "Timed out while compiling the comprehensive GLSL shaders"
        << (disposalError.empty() ? "" : "\nCleanup error: " + disposalError);
    EXPECT_TRUE(disposalError.empty()) << "Failed to dispose the comprehensive GLSL test: " << disposalError;
    const std::string compilationError = sceneIsReadyFuture.get();
    EXPECT_TRUE(compilationError.empty()) << compilationError;
}

TEST(ShaderCompilation, ExistingVec4UniformArrayIsNotReshaped)
{
    Babylon::Graphics::Device device{g_deviceConfig};

    device.StartRenderingCurrentFrame();

    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [](const Napi::Error& error) {
        std::cerr << "[Uncaught Error] " << Napi::GetErrorString(error) << std::endl;
        std::quick_exit(1);
    };

    Babylon::AppRuntime runtime{options};
    runtime.Dispatch([&device](Napi::Env env) {
        device.AddToJavaScript(env);

        Babylon::Polyfills::Console::Initialize(env, [](const char* message, auto) {
            std::cout << message << std::endl;
        });
        Babylon::Polyfills::Window::Initialize(env);
        Babylon::Plugins::NativeEngine::Initialize(env);
    });

    Babylon::ScriptLoader loader{runtime};
    loader.LoadScript("app:///Assets/babylon.es5.js");
    loader.Eval(R"(
        const engine = new BABYLON.NativeEngine();
        engine.getCaps().parallelShaderCompile = null;
        const effect = engine.createEffect({
            vertexSource: `
                attribute vec2 position;
                void main() { gl_Position = vec4(position, 0.0, 1.0); }
            `,
            fragmentSource: `
                precision highp float;
                uniform vec4 values[2];
                vec4 readValue() { return values[0]; }
                void main() { gl_FragColor = readValue(); }
            `
        }, ["position"], ["values"], []);
        if (!effect.isReady()) { throw new Error("Vec4 uniform array effect should compile synchronously"); }
        effect.dispose();
        engine.dispose();
    )", "existing_vec4_uniform_array_test.js");

    std::promise<void> done{};
    loader.Dispatch([&done](Napi::Env) {
        done.set_value();
    });
    done.get_future().get();

    device.FinishRenderingCurrentFrame();
}

TEST(ShaderCompilation, ReturnedUniformIsShapeConverted)
{
    Babylon::Graphics::Device device{g_deviceConfig};

    device.StartRenderingCurrentFrame();

    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [](const Napi::Error& error) {
        std::cerr << "[Uncaught Error] " << Napi::GetErrorString(error) << std::endl;
        std::quick_exit(1);
    };

    Babylon::AppRuntime runtime{options};
    runtime.Dispatch([&device](Napi::Env env) {
        device.AddToJavaScript(env);

        Babylon::Polyfills::Console::Initialize(env, [](const char* message, auto) {
            std::cout << message << std::endl;
        });
        Babylon::Polyfills::Window::Initialize(env);
        Babylon::Plugins::NativeEngine::Initialize(env);
    });

    Babylon::ScriptLoader loader{runtime};
    loader.LoadScript("app:///Assets/babylon.es5.js");
    loader.Eval(R"(
        const engine = new BABYLON.NativeEngine();
        engine.getCaps().parallelShaderCompile = null;
        const effect = engine.createEffect({
            vertexSource: `
                attribute vec2 position;
                void main() { gl_Position = vec4(position, 0.0, 1.0); }
            `,
            fragmentSource: `
                precision highp float;
                uniform vec3 tint;
                vec3 readTint() { return tint; }
                void main() { gl_FragColor = vec4(readTint(), 1.0); }
            `
        }, ["position"], ["tint"], []);
        if (!effect.isReady()) { throw new Error("Vec3 return effect should compile synchronously"); }
        effect.dispose();
        engine.dispose();
    )", "returned_uniform_shape_conversion_test.js");

    std::promise<void> done{};
    loader.Dispatch([&done](Napi::Env) {
        done.set_value();
    });
    done.get_future().get();

    device.FinishRenderingCurrentFrame();
}

TEST(ShaderCompilation, DisjointStageSamplersCompile)
{
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();

    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [](const Napi::Error& error) {
        std::cerr << "[Uncaught Error] " << Napi::GetErrorString(error) << std::endl;
        std::quick_exit(1);
    };

    Babylon::AppRuntime runtime{options};
    runtime.Dispatch([&device](Napi::Env env) {
        device.AddToJavaScript(env);
        Babylon::Polyfills::Console::Initialize(env, [](const char* message, auto) {
            std::cout << message << std::endl;
        });
        Babylon::Polyfills::Window::Initialize(env);
        Babylon::Plugins::NativeEngine::Initialize(env);
    });

    Babylon::ScriptLoader loader{runtime};
    loader.LoadScript("app:///Assets/babylon.es5.js");
    loader.Eval(R"(
        const engine = new BABYLON.NativeEngine();
        engine.getCaps().parallelShaderCompile = null;
        const effect = engine.createEffect({
            vertexSource: `
                attribute vec2 position;
                uniform sampler2D vsOnly;
                void main() {
                    gl_Position = vec4(position, 0.0, 1.0) + texture2D(vsOnly, position) * 0.0;
                }
            `,
            fragmentSource: `
                precision highp float;
                uniform sampler2D fsOnly;
                void main() { gl_FragColor = texture2D(fsOnly, vec2(0.5)); }
            `
        }, ["position"], ["vsOnly", "fsOnly"], []);
        if (!effect.isReady()) { throw new Error("Disjoint stage sampler effect should compile"); }
        effect.dispose();
        engine.dispose();
    )", "disjoint_stage_samplers_test.js");

    std::promise<void> done{};
    loader.Dispatch([&done](Napi::Env) {
        done.set_value();
    });
    done.get_future().get();
    device.FinishRenderingCurrentFrame();
}

TEST(ShaderCompilation, PartiallySharedStageSamplersCompile)
{
    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();

    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [](const Napi::Error& error) {
        std::cerr << "[Uncaught Error] " << Napi::GetErrorString(error) << std::endl;
        std::quick_exit(1);
    };

    Babylon::AppRuntime runtime{options};
    runtime.Dispatch([&device](Napi::Env env) {
        device.AddToJavaScript(env);
        Babylon::Polyfills::Console::Initialize(env, [](const char* message, auto) {
            std::cout << message << std::endl;
        });
        Babylon::Polyfills::Window::Initialize(env);
        Babylon::Plugins::NativeEngine::Initialize(env);
    });

    Babylon::ScriptLoader loader{runtime};
    loader.LoadScript("app:///Assets/babylon.es5.js");
    loader.Eval(R"(
        const engine = new BABYLON.NativeEngine();
        engine.getCaps().parallelShaderCompile = null;
        const effect = engine.createEffect({
            vertexSource: `
                attribute vec2 position;
                uniform sampler2D sharedTex;
                uniform sampler2D vsOnly;
                void main() {
                    gl_Position = vec4(position, 0.0, 1.0)
                        + texture2D(sharedTex, position) * 0.0
                        + texture2D(vsOnly, position) * 0.0;
                }
            `,
            fragmentSource: `
                precision highp float;
                uniform sampler2D sharedTex;
                uniform sampler2D fsOnly;
                void main() {
                    gl_FragColor = texture2D(sharedTex, vec2(0.5)) + texture2D(fsOnly, vec2(0.5)) * 0.0;
                }
            `
        }, ["position"], ["sharedTex", "vsOnly", "fsOnly"], []);
        if (!effect.isReady()) { throw new Error("Partially shared stage sampler effect should compile"); }
        effect.dispose();
        engine.dispose();
    )", "partially_shared_stage_samplers_test.js");

    std::promise<void> done{};
    loader.Dispatch([&done](Napi::Env) {
        done.set_value();
    });
    done.get_future().get();
    device.FinishRenderingCurrentFrame();
}

#if defined(BABYLON_NATIVE_GRAPHICS_API_VULKAN)
namespace
{
    spirv_cross::Compiler ReadVulkanShader(const std::vector<uint8_t>& bytes)
    {
        const auto code = ReadFixtureShaderCode(bytes);
        if (code.size() % sizeof(uint32_t) != 0)
        {
            throw std::runtime_error{"Invalid SPIR-V byte length"};
        }
        std::vector<uint32_t> words(code.size() / sizeof(uint32_t));
        std::memcpy(words.data(), code.data(), code.size());
        return spirv_cross::Compiler{std::move(words)};
    }

    struct SamplerCompilationResult
    {
        bool IsReady;
        std::string Error;
    };

    SamplerCompilationResult CompileVulkanSamplers(int samplerCount)
    {
        Babylon::Graphics::Device device{g_deviceConfig};
        device.StartRenderingCurrentFrame();

        Babylon::AppRuntime::Options options{};
        options.UnhandledExceptionHandler = [](const Napi::Error& error) {
            std::cerr << "[Uncaught Error] " << Napi::GetErrorString(error) << std::endl;
            std::quick_exit(1);
        };

        Babylon::AppRuntime runtime{options};
        runtime.Dispatch([&device](Napi::Env env) {
            device.AddToJavaScript(env);
            Babylon::Polyfills::Console::Initialize(env, [](const char* message, auto) {
                std::cout << message << std::endl;
            });
            Babylon::Polyfills::Window::Initialize(env);
            Babylon::Plugins::NativeEngine::Initialize(env);
        });

        std::string decls;
        std::string sum;
        for (int i = 0; i < samplerCount; ++i)
        {
            decls += "uniform sampler2D t" + std::to_string(i) + ";\n";
            if (i > 0)
            {
                sum += " + ";
            }
            sum += "texture(t" + std::to_string(i) + ", vec2(0.5))";
        }

        // Effect keeps only the stack on JavaScriptCore. Use the synchronous
        // program API to preserve the native compiler's error message.
        std::string script = R"(
            const engine = new BABYLON.NativeEngine();
            engine.getCaps().parallelShaderCompile = null;
            const pipeline = engine.createPipelineContext();
            let ready = false;
            let message = "";
            try {
                engine.createShaderProgram(pipeline,
                    `#version 300 es
                        precision highp float;
                        in vec2 position;
                        void main() { gl_Position = vec4(position, 0.0, 1.0); }
                    `,
                    `#version 300 es
                        precision highp float;
                        out vec4 color;
)" + decls + R"(
                        void main() { color = )" + sum + R"(; }
                    `, "");
                ready = pipeline.isReady;
            } catch (e) {
                message = String(e && e.message ? e.message : e);
            }
            engine._deletePipelineContext(pipeline);
            pipeline.dispose();
            engine.dispose();
            globalThis.__samplerReady = ready;
            globalThis.__samplerError = message;
        )";

        Babylon::ScriptLoader loader{runtime};
        loader.LoadScript("app:///Assets/babylon.es5.js");
        loader.Eval(script, "vulkan_sampler_boundary_test.js");

        std::promise<SamplerCompilationResult> done{};
        loader.Dispatch([&done](Napi::Env env) {
            done.set_value({
                env.Global().Get("__samplerReady").ToBoolean().Value(),
                env.Global().Get("__samplerError").ToString(),
            });
        });
        auto result = done.get_future().get();
        device.FinishRenderingCurrentFrame();
        return result;
    }
}

TEST(ShaderCompilation, VulkanAcceptsSixteenSamplers)
{
    const auto result = CompileVulkanSamplers(16);
    EXPECT_TRUE(result.IsReady) << result.Error;
    EXPECT_TRUE(result.Error.empty()) << result.Error;
}

TEST(ShaderCompilation, VulkanRejectsMoreThanSixteenSamplers)
{
    const auto result = CompileVulkanSamplers(17);
    // Assert outside the script's catch path so unexpected success cannot pass.
    EXPECT_FALSE(result.IsReady);
    EXPECT_NE(result.Error.find("Vulkan shader uses more than 16 distinct sampler textures"), std::string::npos) << result.Error;
}

TEST(ShaderCompilation, VulkanAssignsMatchingVaryingLocations)
{
    Babylon::Plugins::ShaderCompiler compiler;
    for (unsigned explicitStages = 0; explicitStages < 4; ++explicitStages)
    {
        SCOPED_TRACE(explicitStages);
        const std::string vertexLocation = (explicitStages & 1) ? "layout(location = 3) " : "";
        const std::string fragmentLocation = (explicitStages & 2) ? "layout(location = 3) " : "";
        const auto info = compiler.Compile(
            "#version 310 es\nprecision highp float;\nin vec3 position;\n" +
                vertexLocation + R"(out vec3 colorValue;
                out vec2 extraValue;
                void main() {
                    gl_Position = vec4(position, 1.0);
                    colorValue = position;
                    extraValue = position.xy;
                })",
            "#version 310 es\nprecision highp float;\nin vec2 extraValue;\n" +
                fragmentLocation + R"(in vec3 colorValue;
                layout(location = 0) out vec4 color;
                void main() { color = vec4(colorValue.xy + extraValue, colorValue.z, 1.0); })");
        auto vertex = ReadVulkanShader(info.VertexBytes);
        auto fragment = ReadVulkanShader(info.FragmentBytes);
        const auto outputs = vertex.get_shader_resources().stage_outputs;
        const auto inputs = fragment.get_shader_resources().stage_inputs;
        ASSERT_EQ(outputs.size(), 2u);
        ASSERT_EQ(inputs.size(), 2u);
        EXPECT_NE(vertex.get_decoration(outputs[0].id, spv::DecorationLocation),
            vertex.get_decoration(outputs[1].id, spv::DecorationLocation));
        for (const auto& output : outputs)
        {
            ASSERT_TRUE(vertex.has_decoration(output.id, spv::DecorationLocation)) << output.name;
            bool matched{};
            for (const auto& input : inputs)
            {
                if (input.name == output.name)
                {
                    ASSERT_TRUE(fragment.has_decoration(input.id, spv::DecorationLocation)) << input.name;
                    EXPECT_EQ(vertex.get_decoration(output.id, spv::DecorationLocation),
                        fragment.get_decoration(input.id, spv::DecorationLocation));
                    if (explicitStages != 0 && output.name == "colorValue")
                    {
                        EXPECT_EQ(vertex.get_decoration(output.id, spv::DecorationLocation), 3u);
                    }
                    matched = true;
                }
            }
            EXPECT_TRUE(matched) << output.name;
        }
    }
}

TEST(ShaderCompilation, VulkanReservesMatrixArrayLocations)
{
    Babylon::Plugins::ShaderCompiler compiler;
    const auto info = compiler.Compile(
        R"(#version 310 es
            precision highp float;
            in vec3 position;
            out mat2 matrixValue[2];
            out vec3 colorValue;
            out vec2 vertexOnly;
            void main() {
                gl_Position = vec4(position, 1.0);
                matrixValue[0] = mat2(1.0);
                matrixValue[1] = mat2(2.0);
                colorValue = position;
                vertexOnly = position.xy;
            })",
        R"(#version 310 es
            precision highp float;
            layout(location = 3) in vec3 colorValue;
            in mat2 matrixValue[2];
            out vec4 color;
            void main() { color = vec4(matrixValue[0] * matrixValue[1] * colorValue.xy, colorValue.z, 1.0); })");
    auto vertex = ReadVulkanShader(info.VertexBytes);
    auto fragment = ReadVulkanShader(info.FragmentBytes);
    for (const auto* stage : {&vertex, &fragment})
    {
        const auto resources = stage->get_shader_resources();
        const auto& varyings = stage == &vertex ? resources.stage_outputs : resources.stage_inputs;
        ASSERT_EQ(varyings.size(), stage == &vertex ? 3u : 2u);
        for (const auto& varying : varyings)
        {
            ASSERT_TRUE(stage->has_decoration(varying.id, spv::DecorationLocation));
            const auto location = stage->get_decoration(varying.id, spv::DecorationLocation);
            if (varying.name == "matrixValue")
            {
                EXPECT_EQ(location, 4u);
            }
            else if (varying.name == "colorValue")
            {
                EXPECT_EQ(location, 3u);
            }
            else
            {
                EXPECT_EQ(varying.name, "vertexOnly");
                EXPECT_EQ(location, 0u);
            }
        }
    }
    const auto outputs = fragment.get_shader_resources().stage_outputs;
    ASSERT_EQ(outputs.size(), 1u);
    EXPECT_TRUE(fragment.has_decoration(outputs[0].id, spv::DecorationLocation));
    EXPECT_EQ(fragment.get_decoration(outputs[0].id, spv::DecorationLocation), 0u);
    const auto inputs = vertex.get_shader_resources().stage_inputs;
    ASSERT_EQ(inputs.size(), 1u);
    EXPECT_EQ(vertex.get_decoration(inputs[0].id, spv::DecorationLocation), 0u);
}

TEST(ShaderCompilation, VulkanLinksBlocksWithDifferentInstanceNames)
{
#if defined(GLSLANG_WEB)
    GTEST_SKIP() << "Interface blocks require BABYLON_NATIVE_DISABLE_WEBMIN";
#else
    Babylon::Plugins::ShaderCompiler compiler;
    for (const std::string fragmentLocation : {"", "layout(location = 4) "})
    {
        SCOPED_TRACE(fragmentLocation);
        const auto info = compiler.Compile(
            R"(#version 310 es
                #extension GL_EXT_shader_io_blocks : require
                precision highp float;
                in vec3 position;
                out Payload { mat2 transform; vec3 tint; } vertexData;
                out vec2 extraValue;
                void main() {
                    gl_Position = vec4(position, 1.0);
                    vertexData.transform = mat2(1.0);
                    vertexData.tint = position;
                    extraValue = position.xy;
                })",
            "#version 310 es\n#extension GL_EXT_shader_io_blocks : require\n"
            "precision highp float;\nin vec2 extraValue;\n" +
                fragmentLocation + R"(in Payload { mat2 transform; vec3 tint; } fragmentData;
                layout(location = 0) out vec4 color;
                void main() { color = vec4(fragmentData.transform * extraValue, fragmentData.tint.z, 1.0); })");
        auto vertex = ReadVulkanShader(info.VertexBytes);
        auto fragment = ReadVulkanShader(info.FragmentBytes);
        std::map<std::string, unsigned> vertexLocations;
        std::map<std::string, unsigned> fragmentLocations;
        for (const auto* stage : {&vertex, &fragment})
        {
            const auto resources = stage->get_shader_resources();
            const auto& varyings = stage == &vertex ? resources.stage_outputs : resources.stage_inputs;
            ASSERT_EQ(varyings.size(), 2u);
            auto& locations = stage == &vertex ? vertexLocations : fragmentLocations;
            for (const auto& varying : varyings)
            {
                ASSERT_TRUE(stage->has_decoration(varying.id, spv::DecorationLocation));
                locations[varying.name] = stage->get_decoration(varying.id, spv::DecorationLocation);
            }
        }
        ASSERT_EQ(vertexLocations.count("Payload"), 1u);
        ASSERT_EQ(vertexLocations.count("extraValue"), 1u);
        EXPECT_EQ(vertexLocations, fragmentLocations);
        const auto blockLocation = vertexLocations.at("Payload");
        const auto extraLocation = vertexLocations.at("extraValue");
        EXPECT_TRUE(extraLocation < blockLocation || extraLocation >= blockLocation + 3);
        if (!fragmentLocation.empty())
        {
            EXPECT_EQ(blockLocation, 4u);
        }
    }
#endif
}

TEST(ShaderCompilation, VulkanUsesVertexAndInstanceIndexBuiltins)
{
    Babylon::Plugins::ShaderCompiler compiler;
    const auto info = compiler.Compile(
        R"(#version 310 es
            precision highp float;
            void main() { gl_Position = vec4(float(gl_VertexID), float(gl_InstanceID), 0.0, 1.0); })",
        R"(#version 310 es
            precision highp float;
            layout(location = 0) out vec4 color;
            void main() { color = vec4(1.0); })");
    auto vertex = ReadVulkanShader(info.VertexBytes);
    bool vertexIndex{};
    bool instanceIndex{};
    for (const auto& input : vertex.get_shader_resources().builtin_inputs)
    {
        EXPECT_NE(input.builtin, spv::BuiltInVertexId);
        EXPECT_NE(input.builtin, spv::BuiltInInstanceId);
        vertexIndex |= input.builtin == spv::BuiltInVertexIndex;
        instanceIndex |= input.builtin == spv::BuiltInInstanceIndex;
    }
    EXPECT_TRUE(vertexIndex);
    EXPECT_TRUE(instanceIndex);
}

TEST(ShaderCompilation, VulkanVertexInputsUseDenseBgfxLocations)
{
    // bgfx's Vulkan backend binds attribute-table entry i at location i and instance-data slot k
    // at (vertex attribute count + k). Sparse locations leave inputs unbound (wrong colors,
    // device loss with instancing).
    Babylon::Plugins::ShaderCompiler compiler;
    const auto info = compiler.Compile(
        R"(#version 310 es
            precision highp float;
            in vec3 position;
            in vec2 uv;
            in vec4 color;
            in vec4 world0;
            in vec4 world1;
            in vec4 world2;
            in vec4 world3;
            out vec4 vColor;
            void main()
            {
                vColor = color + vec4(uv, 0.0, 0.0);
                gl_Position = mat4(world0, world1, world2, world3) * vec4(position, 1.0);
            })",
        R"(#version 310 es
            precision highp float;
            in vec4 vColor;
            layout(location = 0) out vec4 color;
            void main() { color = vColor; })");

    constexpr uint32_t vertexAttributeCount{3};
    constexpr uint32_t instanceSlotCount{4};

    auto vertex = ReadVulkanShader(info.VertexBytes);
    std::set<uint32_t> locations;
    for (const auto& input : vertex.get_shader_resources().stage_inputs)
    {
        locations.insert(vertex.get_decoration(input.id, spv::DecorationLocation));
    }
    std::set<uint32_t> expected;
    for (uint32_t location = 0; location < vertexAttributeCount + instanceSlotCount; ++location)
    {
        expected.insert(location);
    }
    EXPECT_EQ(locations, expected);

    // The attribute table follows the code blob and its trailing zero byte.
    const auto code = ReadFixtureShaderCode(info.VertexBytes);
    size_t offset = static_cast<size_t>(code.data() + code.size() - info.VertexBytes.data()) + 1;
    ASSERT_LT(offset, info.VertexBytes.size());
    ASSERT_EQ(info.VertexBytes[offset], vertexAttributeCount + instanceSlotCount);
    ++offset;
    for (uint32_t entry = 0; entry < vertexAttributeCount + instanceSlotCount; ++entry)
    {
        uint16_t id{};
        std::memcpy(&id, info.VertexBytes.data() + offset + entry * sizeof(id), sizeof(id));
        EXPECT_EQ(id == UINT16_MAX, entry >= vertexAttributeCount) << "entry " << entry;
    }

    // Reflection keeps the bgfx::Attrib / i_data locations NativeEngine binds buffers by.
    // bgfx::Attrib::Position == 0, bgfx::Attrib::Color0 == 4, bgfx::Attrib::TexCoord0 == 10.
    EXPECT_EQ(info.VertexAttributeLocations.at("position"), 0u);
    EXPECT_EQ(info.VertexAttributeLocations.at("color"), 4u);
    EXPECT_EQ(info.VertexAttributeLocations.at("uv"), Babylon::Graphics::TEXCOORD0_ATTRIBUTE_LOCATION);
    // Built-in world rows occupy instance slots 3..0 (i_data3..i_data0).
    EXPECT_EQ(info.VertexAttributeLocations.at("world0"), Babylon::Graphics::INSTANCE_DATA_FIRST_LOCATION - 3);
    EXPECT_EQ(info.VertexAttributeLocations.at("world1"), Babylon::Graphics::INSTANCE_DATA_FIRST_LOCATION - 2);
    EXPECT_EQ(info.VertexAttributeLocations.at("world2"), Babylon::Graphics::INSTANCE_DATA_FIRST_LOCATION - 1);
    EXPECT_EQ(info.VertexAttributeLocations.at("world3"), Babylon::Graphics::INSTANCE_DATA_FIRST_LOCATION);
}
#endif

#if defined(HAS_SHADER_COMPILER) && (defined(BABYLON_NATIVE_GRAPHICS_API_D3D11) || defined(BABYLON_NATIVE_GRAPHICS_API_D3D12) || defined(BABYLON_NATIVE_GRAPHICS_API_VULKAN))
TEST(ShaderCompilation, InstancedVariantKeepsPerVertexAttributeLocations)
{
    // NativeEngine binds vertex buffers by the base program's locations, then draws with a
    // variant whose generic divisor-1 attributes are routed to i_data slots. The remaining
    // per-vertex generic attributes must not shift, or they read another attribute's stream.
    constexpr std::string_view vertexSource{R"(#version 300 es
        precision highp float;
        in vec3 position;
        in vec4 color;
        in float age;
        in float life;
        in vec2 size;
        in float angle;
        in vec2 offset;
        out vec4 vColor;
        void main()
        {
            vec2 corner = (offset - 0.5) * size;
            float s = sin(angle);
            float c = cos(angle);
            corner = vec2(corner.x * c - corner.y * s, corner.x * s + corner.y * c);
            vColor = color * (age / life);
            gl_Position = vec4(position + vec3(corner, 0.0), 1.0);
        })"};
    constexpr std::string_view fragmentSource{R"(#version 300 es
        precision highp float;
        in vec4 vColor;
        out vec4 fragColor;
        void main() { fragColor = vColor; })"};

    Babylon::Plugins::ShaderCompiler compiler;
    const auto base = compiler.Compile(vertexSource, fragmentSource);

    const std::map<std::string, uint32_t> instanced{
        {"position", Babylon::Graphics::INSTANCE_DATA_FIRST_LOCATION},
        {"age", Babylon::Graphics::INSTANCE_DATA_FIRST_LOCATION - 1},
        {"life", Babylon::Graphics::INSTANCE_DATA_FIRST_LOCATION - 2},
        {"color", Babylon::Graphics::INSTANCE_DATA_FIRST_LOCATION - 3},
        {"size", Babylon::Graphics::INSTANCE_DATA_FIRST_LOCATION - 4},
        {"angle", Babylon::Graphics::INSTANCE_DATA_FIRST_LOCATION - 5},
    };
    const auto variant = compiler.Compile(vertexSource, fragmentSource, instanced);

    for (const auto& [name, location] : instanced)
    {
        EXPECT_EQ(variant.VertexAttributeLocations.at(name), location) << name;
    }
    ASSERT_EQ(base.VertexAttributeLocations.count("offset"), 1u);
    EXPECT_EQ(variant.VertexAttributeLocations.at("offset"), base.VertexAttributeLocations.at("offset"));
}
#endif