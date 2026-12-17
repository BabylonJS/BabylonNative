#include <gtest/gtest.h>

#include <Babylon/AppRuntime.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Polyfills/Console.h>
#include <Babylon/Polyfills/Window.h>
#include <Babylon/Plugins/NativeEngine.h>
#include <Babylon/ScriptLoader.h>

#include "ProcessMemory.h"

#include <bgfx/bgfx.h>
#include <gsl/util>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

extern Babylon::Graphics::Configuration g_deviceConfig;

namespace
{
    using namespace std::chrono_literals;
    using Babylon::Tests::ProcessMemoryStats;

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

    struct JavaScriptHeapStats
    {
        std::string Provider{};
        std::map<std::string, uint64_t> Values{};
    };

    struct MemorySnapshot
    {
        std::string Phase{};
        ProcessMemoryStats Process{};
        JavaScriptHeapStats JavaScriptHeap{};
        std::optional<ResourceStats> Bgfx{};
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

    bool IsHeapMetric(const std::string& name)
    {
        std::string lowercase{name};
        std::transform(lowercase.begin(), lowercase.end(), lowercase.begin(), [](unsigned char character) {
            return static_cast<char>(std::tolower(character));
        });
        return lowercase.find("heap") != std::string::npos ||
               lowercase.find("allocat") != std::string::npos ||
               lowercase.find("external") != std::string::npos;
    }

    JavaScriptHeapStats ReadJavaScriptHeapStats(Napi::Env env)
    {
        try
        {
            const auto global = env.Global();
            if (global.Has("HermesInternal"))
            {
                const auto hermesInternal = global.Get("HermesInternal");
                if (hermesInternal.IsObject())
                {
                    const auto hermesObject = hermesInternal.As<Napi::Object>();
                    const auto getInstrumentedStats = hermesObject.Get("getInstrumentedStats");
                    if (getInstrumentedStats.IsFunction())
                    {
                        const auto stats = getInstrumentedStats.As<Napi::Function>()
                                               .Call(hermesObject, {})
                                               .As<Napi::Object>();
                        JavaScriptHeapStats result{"HermesInternal.getInstrumentedStats"};
                        const auto names = stats.GetPropertyNames();
                        for (uint32_t index = 0; index < names.Length(); ++index)
                        {
                            const auto name = names.Get(index).As<Napi::String>().Utf8Value();
                            const auto value = stats.Get(name);
                            if (value.IsNumber() && IsHeapMetric(name))
                            {
                                const auto number = value.As<Napi::Number>().DoubleValue();
                                if (number >= 0)
                                {
                                    result.Values.emplace(name, static_cast<uint64_t>(number));
                                }
                            }
                        }
                        return result;
                    }
                }
            }

            if (global.Has("performance"))
            {
                const auto performance = global.Get("performance");
                if (performance.IsObject())
                {
                    const auto memory = performance.As<Napi::Object>().Get("memory");
                    if (memory.IsObject())
                    {
                        JavaScriptHeapStats result{"performance.memory"};
                        const auto memoryObject = memory.As<Napi::Object>();
                        for (const auto* name : {"jsHeapSizeLimit", "totalJSHeapSize", "usedJSHeapSize"})
                        {
                            const auto value = memoryObject.Get(name);
                            if (value.IsNumber())
                            {
                                const auto number = value.As<Napi::Number>().DoubleValue();
                                if (number >= 0)
                                {
                                    result.Values.emplace(name, static_cast<uint64_t>(number));
                                }
                            }
                        }
                        if (!result.Values.empty())
                        {
                            return result;
                        }
                    }
                }
            }
        }
        catch (const Napi::Error&)
        {
        }

        return {"unavailable through this JavaScript engine"};
    }

    JavaScriptHeapStats ReadJavaScriptHeapStats(Babylon::ScriptLoader& loader)
    {
        auto result = std::make_shared<std::promise<JavaScriptHeapStats>>();
        auto future = result->get_future();
        try
        {
            loader.Dispatch([result](Napi::Env env) {
                result->set_value(ReadJavaScriptHeapStats(env));
            });
        }
        catch (...)
        {
            return {"unavailable because dispatch failed"};
        }

        if (future.wait_for(30s) != std::future_status::ready)
        {
            return {"unavailable because dispatch timed out"};
        }
        return future.get();
    }

    MemorySnapshot CaptureMemorySnapshot(
        std::string phase,
        JavaScriptHeapStats javaScriptHeap,
        std::optional<ResourceStats> bgfx)
    {
        return {
            std::move(phase),
            Babylon::Tests::ReadProcessMemoryStats(),
            std::move(javaScriptHeap),
            bgfx,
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

    std::ostream& operator<<(std::ostream& stream, const ProcessMemoryStats& stats)
    {
        stream << "{provider=\"" << stats.Provider << "\", residentBytes=";
        if (stats.ResidentBytes)
        {
            stream << *stats.ResidentBytes;
        }
        else
        {
            stream << "unavailable";
        }
        stream << ", privateBytes=";
        if (stats.PrivateBytes)
        {
            stream << *stats.PrivateBytes;
        }
        else
        {
            stream << "unavailable";
        }
        stream << ", physicalFootprintBytes=";
        if (stats.PhysicalFootprintBytes)
        {
            stream << *stats.PhysicalFootprintBytes;
        }
        else
        {
            stream << "unavailable";
        }
        return stream << "}";
    }

    std::ostream& operator<<(std::ostream& stream, const JavaScriptHeapStats& stats)
    {
        stream << "{provider=\"" << stats.Provider << "\"";
        for (const auto& [name, value] : stats.Values)
        {
            stream << ", " << name << "=" << value;
        }
        return stream << "}";
    }

    void LogMemorySnapshot(const MemorySnapshot& snapshot)
    {
        std::cout << "[memory snapshot] phase=" << snapshot.Phase
                  << " process=" << snapshot.Process
                  << " javascriptHeap=" << snapshot.JavaScriptHeap
                  << " bgfx=";
        if (snapshot.Bgfx)
        {
            std::cout << *snapshot.Bgfx;
        }
        else
        {
            std::cout << "unavailable";
        }
        std::cout << std::endl;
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

    LogMemorySnapshot(CaptureMemorySnapshot(
        "test-startup",
        {"runtime not active"},
        std::nullopt));

    auto device = std::make_unique<Babylon::Graphics::Device>(g_deviceConfig);
    device->StartRenderingCurrentFrame();
    AdvanceFrames(*device, RESOURCE_RETIREMENT_FRAMES);
    const auto initialStats = ReadResourceStats();
    bool currentFrameOpen{true};
    const auto finishCurrentFrame = gsl::finally([&] {
        if (device && currentFrameOpen)
        {
            device->FinishRenderingCurrentFrame();
        }
    });

    ResourceStats activeStats{};
    std::optional<MemorySnapshot> sceneLoadedSnapshot{};

    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [](const Napi::Error& error) {
        std::cerr << "[Uncaught Error] " << Napi::GetErrorString(error) << std::endl;
        std::quick_exit(1);
    };

    {
        Babylon::AppRuntime runtime{options};
        runtime.Dispatch([&](Napi::Env env) {
            env.Global().Set("globalThis", env.Global());
            device->AddToJavaScript(env);
            Babylon::Polyfills::Console::Initialize(env, [](const char* message, auto) {
                std::cout << message << std::endl;
            });
            Babylon::Polyfills::Window::Initialize(env);
            Babylon::Plugins::NativeEngine::Initialize(env);
            env.Global().Set("captureActiveResourceStats", Napi::Function::New(env, [&](const Napi::CallbackInfo& info) {
                activeStats = ReadResourceStats();
                const auto cycle = info[0].As<Napi::Number>().Uint32Value();
                if (cycle == WARM_UP_CYCLES)
                {
                    sceneLoadedSnapshot = CaptureMemorySnapshot(
                        "scene-loaded",
                        ReadJavaScriptHeapStats(info.Env()),
                        activeStats);
                }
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
                AdvanceFrames(*device, 1);
            }
            ASSERT_EQ(future.wait_for(0ms), std::future_status::ready) << "Scene cycle " << cycle << " timed out";
            ASSERT_NO_THROW(future.get()) << "Scene cycle " << cycle << " rejected";

            AdvanceFrames(*device, RESOURCE_RETIREMENT_FRAMES);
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

            if (cycle == WARM_UP_CYCLES)
            {
                ASSERT_TRUE(sceneLoadedSnapshot.has_value());
                LogMemorySnapshot(*sceneLoadedSnapshot);
                LogMemorySnapshot(CaptureMemorySnapshot(
                    "scene-disposed",
                    ReadJavaScriptHeapStats(loader),
                    disposedStats));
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
        AdvanceFrames(*device, RESOURCE_RETIREMENT_FRAMES);
        const auto engineDisposedStats = ReadResourceStats();
        ExpectResourceStatsEqual(engineDisposedStats, initialStats);
    }

    AdvanceFrames(*device, RESOURCE_RETIREMENT_FRAMES);
    const auto runtimeShutdownStats = ReadResourceStats();
    LogMemorySnapshot(CaptureMemorySnapshot(
        "runtime-shutdown",
        {"runtime no longer active"},
        runtimeShutdownStats));
    ExpectResourceStatsEqual(runtimeShutdownStats, initialStats);

    device->FinishRenderingCurrentFrame();
    currentFrameOpen = false;
    device.reset();

    LogMemorySnapshot(CaptureMemorySnapshot(
        "shutdown",
        {"runtime not active"},
        std::nullopt));
#endif
}
