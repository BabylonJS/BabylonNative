#include <gtest/gtest.h>

#include <Babylon/AppRuntime.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Polyfills/Console.h>
#include <Babylon/Polyfills/Window.h>
#include <Babylon/Plugins/NativeEngine.h>
#include <Babylon/ScriptLoader.h>

#include <bgfx/bgfx.h>
#include <gsl/util>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <future>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

extern Babylon::Graphics::Configuration g_deviceConfig;

namespace
{
    using namespace std::chrono_literals;

    struct ResourceStats
    {
        uint16_t DynamicIndexBuffers{};
        uint16_t DynamicVertexBuffers{};
        uint16_t FrameBuffers{};
        uint16_t IndexBuffers{};
        uint16_t OcclusionQueries{};
        uint16_t Programs{};
        uint16_t Shaders{};
        uint16_t Textures{};
        uint16_t Uniforms{};
        uint16_t VertexBuffers{};
        uint16_t VertexLayouts{};
        int64_t TextureMemoryUsed{};
        int64_t RenderTargetMemoryUsed{};
    };

    ResourceStats ReadResourceStats()
    {
        const auto* stats = bgfx::getStats();
        return {
            stats->numDynamicIndexBuffers,
            stats->numDynamicVertexBuffers,
            stats->numFrameBuffers,
            stats->numIndexBuffers,
            stats->numOcclusionQueries,
            stats->numPrograms,
            stats->numShaders,
            stats->numTextures,
            stats->numUniforms,
            stats->numVertexBuffers,
            stats->numVertexLayouts,
            stats->textureMemoryUsed,
            stats->rtMemoryUsed,
        };
    }

    std::ostream& operator<<(std::ostream& stream, const ResourceStats& stats)
    {
        return stream << "{dynamicIndexBuffers=" << stats.DynamicIndexBuffers
                      << ", dynamicVertexBuffers=" << stats.DynamicVertexBuffers
                      << ", frameBuffers=" << stats.FrameBuffers
                      << ", indexBuffers=" << stats.IndexBuffers
                      << ", occlusionQueries=" << stats.OcclusionQueries
                      << ", programs=" << stats.Programs
                      << ", shaders=" << stats.Shaders
                      << ", textures=" << stats.Textures
                      << ", uniforms=" << stats.Uniforms
                      << ", vertexBuffers=" << stats.VertexBuffers
                      << ", vertexLayouts=" << stats.VertexLayouts
                      << ", textureMemoryUsed=" << stats.TextureMemoryUsed
                      << ", renderTargetMemoryUsed=" << stats.RenderTargetMemoryUsed
                      << "}";
    }

    void ExpectResourceStatsEqual(const ResourceStats& actual, const ResourceStats& expected)
    {
        EXPECT_EQ(actual.DynamicIndexBuffers, expected.DynamicIndexBuffers);
        EXPECT_EQ(actual.DynamicVertexBuffers, expected.DynamicVertexBuffers);
        EXPECT_EQ(actual.FrameBuffers, expected.FrameBuffers);
        EXPECT_EQ(actual.IndexBuffers, expected.IndexBuffers);
        EXPECT_EQ(actual.OcclusionQueries, expected.OcclusionQueries);
        EXPECT_EQ(actual.Programs, expected.Programs);
        EXPECT_EQ(actual.Shaders, expected.Shaders);
        EXPECT_EQ(actual.Textures, expected.Textures);
        EXPECT_EQ(actual.Uniforms, expected.Uniforms);
        EXPECT_EQ(actual.VertexBuffers, expected.VertexBuffers);
        EXPECT_EQ(actual.VertexLayouts, expected.VertexLayouts);
        EXPECT_EQ(actual.TextureMemoryUsed, expected.TextureMemoryUsed);
        EXPECT_EQ(actual.RenderTargetMemoryUsed, expected.RenderTargetMemoryUsed);
    }

    void AdvanceFrames(Babylon::Graphics::Device& device, size_t count)
    {
        for (size_t frame = 0; frame < count; ++frame)
        {
            device.FinishRenderingCurrentFrame();
            device.StartRenderingCurrentFrame();
        }
    }
}

TEST(JavaScript, RepeatedSceneLoadUnloadReleasesGraphicsResources)
{
#if defined(SKIP_RENDER_TESTS) || defined(USE_NOOP_METAL_DEVICE) || !defined(HAS_NATIVE_IMAGE_LOADING)
    GTEST_SKIP();
#else
    constexpr size_t WARM_UP_CYCLES{2};
    constexpr size_t MEASURED_CYCLES{10};
    constexpr size_t RESOURCE_RETIREMENT_FRAMES{6};

    Babylon::Graphics::Device device{g_deviceConfig};
    device.StartRenderingCurrentFrame();
    AdvanceFrames(device, RESOURCE_RETIREMENT_FRAMES);
    const auto initialStats = ReadResourceStats();
    const auto finishCurrentFrame = gsl::finally([&device] {
        device.FinishRenderingCurrentFrame();
    });

    ResourceStats activeStats{};

    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [](const Napi::Error& error) {
        std::cerr << "[Uncaught Error] " << Napi::GetErrorString(error) << std::endl;
        std::quick_exit(1);
    };

    {
        Babylon::AppRuntime runtime{options};
        runtime.Dispatch([&](Napi::Env env) {
            env.Global().Set("globalThis", env.Global());
            device.AddToJavaScript(env);
            Babylon::Polyfills::Console::Initialize(env, [](const char* message, auto) {
                std::cout << message << std::endl;
            });
            Babylon::Polyfills::Window::Initialize(env);
            Babylon::Plugins::NativeEngine::Initialize(env);
            env.Global().Set("captureActiveResourceStats", Napi::Function::New(env, [&](const Napi::CallbackInfo&) {
                activeStats = ReadResourceStats();
            }));
        });

        Babylon::ScriptLoader loader{runtime};
        loader.LoadScript("app:///Assets/babylon.es5.js");
        loader.LoadScript("app:///Assets/tests.javaScript.repeatedSceneLoadUnload.js");

        ResourceStats baseline{};
        for (size_t cycle = 0; cycle < WARM_UP_CYCLES + MEASURED_CYCLES; ++cycle)
        {
            auto cycleDone = std::make_shared<std::promise<void>>();
            loader.Dispatch([cycle, cycleDone](Napi::Env env) {
                try
                {
                    auto promise = env.Global()
                                       .Get("runRepeatedSceneLoadUnloadCycle")
                                       .As<Napi::Function>()
                                       .Call({Napi::Number::New(env, static_cast<double>(cycle))})
                                       .As<Napi::Promise>();
                    auto onFulfilled = Napi::Function::New(env, [cycleDone](const Napi::CallbackInfo&) {
                        cycleDone->set_value();
                    });
                    auto onRejected = Napi::Function::New(env, [cycleDone](const Napi::CallbackInfo& info) {
                        cycleDone->set_exception(std::make_exception_ptr(
                            std::runtime_error{Napi::GetErrorString(info[0].As<Napi::Error>())}));
                    });
                    promise.Get("then").As<Napi::Function>().Call(promise, {onFulfilled, onRejected});
                }
                catch (...)
                {
                    cycleDone->set_exception(std::current_exception());
                }
            });

            auto future = cycleDone->get_future();
            const auto deadline = std::chrono::steady_clock::now() + 30s;
            while (future.wait_for(1ms) != std::future_status::ready &&
                   std::chrono::steady_clock::now() < deadline)
            {
                AdvanceFrames(device, 1);
            }
            ASSERT_EQ(future.wait_for(0ms), std::future_status::ready) << "Scene cycle " << cycle << " timed out";
            ASSERT_NO_THROW(future.get()) << "Scene cycle " << cycle << " rejected";

            AdvanceFrames(device, RESOURCE_RETIREMENT_FRAMES);
            const auto disposedStats = ReadResourceStats();
            std::cout << "[repeated scene cycle " << cycle << "] active=" << activeStats
                      << " disposed=" << disposedStats << std::endl;

            if (cycle + 1 == WARM_UP_CYCLES)
            {
                baseline = disposedStats;
            }
            else if (cycle >= WARM_UP_CYCLES)
            {
                SCOPED_TRACE("scene cycle " + std::to_string(cycle));
                EXPECT_GT(activeStats.Textures, baseline.Textures);
                EXPECT_GT(activeStats.VertexBuffers, baseline.VertexBuffers);
                EXPECT_GT(activeStats.IndexBuffers, baseline.IndexBuffers);
                ExpectResourceStatsEqual(disposedStats, baseline);
            }
        }

        auto engineDisposed = std::make_shared<std::promise<void>>();
        loader.Dispatch([engineDisposed](Napi::Env env) {
            try
            {
                env.Global().Get("disposeRepeatedSceneLoadUnloadEngine").As<Napi::Function>().Call({});
                engineDisposed->set_value();
            }
            catch (...)
            {
                engineDisposed->set_exception(std::current_exception());
            }
        });
        auto engineDisposedFuture = engineDisposed->get_future();
        ASSERT_EQ(engineDisposedFuture.wait_for(30s), std::future_status::ready) << "Engine disposal timed out";
        ASSERT_NO_THROW(engineDisposedFuture.get());
        AdvanceFrames(device, RESOURCE_RETIREMENT_FRAMES);
        const auto finalStats = ReadResourceStats();
        std::cout << "[repeated scene engine disposal] initial=" << initialStats
                  << " final=" << finalStats << std::endl;
        ExpectResourceStatsEqual(finalStats, initialStats);
    }

#endif
}
