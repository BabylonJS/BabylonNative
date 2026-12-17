#include "TestUtils.h"
#include <Babylon/Plugins/TestUtils.h>

#include <bgfx/bgfx.h>
#ifdef BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES
#include <bimg/decode.h>
#include <bimg/encode.h>
#endif
#include <bx/file.h>

#include <Babylon/JsRuntime.h>
#include <Babylon/Graphics/DeviceContext.h>
#include <Babylon/Graphics/Platform.h>

#include <functional>
#include <gsl/span>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#define STRINGIZEX(x) #x
#define STRINGIZE(x) STRINGIZEX(x)

namespace Babylon::Plugins::Internal
{
    namespace
    {
        Napi::Value TicksToNanoseconds(Napi::Env env, int64_t ticks, int64_t frequency)
        {
            if (frequency <= 0 || ticks < 0)
            {
                return env.Null();
            }
            return Napi::Number::New(env, static_cast<double>(ticks) * 1000000000.0 / static_cast<double>(frequency));
        }

        void SetInt64String(Napi::Object& object, const char* name, int64_t value)
        {
            object.Set(name, Napi::String::New(object.Env(), std::to_string(value)));
        }

        struct BgfxStatsSnapshot
        {
            int64_t cpuTimeFrame{};
            int64_t cpuTimeBegin{};
            int64_t cpuTimeEnd{};
            int64_t cpuTimerFreq{};
            int64_t gpuTimeBegin{};
            int64_t gpuTimeEnd{};
            int64_t gpuTimerFreq{};
            int64_t waitRender{};
            int64_t waitSubmit{};
            int64_t textureMemoryUsed{};
            int64_t renderTargetMemoryUsed{};
            int64_t gpuMemoryMax{};
            int64_t gpuMemoryUsed{};
            uint32_t submittedFrameNum{};
            uint32_t gpuFrameNum{};
            uint32_t numDraw{};
            uint32_t numCompute{};
            uint32_t numBlit{};
            uint16_t numDynamicIndexBuffers{};
            uint16_t numDynamicVertexBuffers{};
            uint16_t numFrameBuffers{};
            uint16_t numIndexBuffers{};
            uint16_t numOcclusionQueries{};
            uint16_t numPrograms{};
            uint16_t numShaders{};
            uint16_t numVertexBuffers{};
            uint16_t numTextures{};
            uint16_t numUniforms{};
            uint16_t numVertexLayouts{};
            int32_t transientVertexBufferUsed{};
            int32_t transientIndexBufferUsed{};
            uint16_t width{};
            uint16_t height{};
        };

        struct BgfxCapsSnapshot
        {
            std::string renderer;
            uint16_t vendorId{};
            uint16_t deviceId{};
            std::vector<std::pair<uint16_t, uint16_t>> gpus;
        };

        BgfxStatsSnapshot CopyBgfxStats(uint32_t submittedFrameNum)
        {
            BgfxStatsSnapshot snapshot;
            const auto* stats = bgfx::getStats();
            if (stats == nullptr)
            {
                throw std::runtime_error{"bgfx statistics are unavailable before graphics initialization."};
            }

            snapshot.submittedFrameNum = submittedFrameNum;
            snapshot.cpuTimeFrame = stats->cpuTimeFrame;
            snapshot.cpuTimeBegin = stats->cpuTimeBegin;
            snapshot.cpuTimeEnd = stats->cpuTimeEnd;
            snapshot.cpuTimerFreq = stats->cpuTimerFreq;
            snapshot.gpuTimeBegin = stats->gpuTimeBegin;
            snapshot.gpuTimeEnd = stats->gpuTimeEnd;
            snapshot.gpuTimerFreq = stats->gpuTimerFreq;
            snapshot.waitRender = stats->waitRender;
            snapshot.waitSubmit = stats->waitSubmit;
            snapshot.textureMemoryUsed = stats->textureMemoryUsed;
            snapshot.renderTargetMemoryUsed = stats->rtMemoryUsed;
            snapshot.gpuMemoryMax = stats->gpuMemoryMax;
            snapshot.gpuMemoryUsed = stats->gpuMemoryUsed;
            snapshot.gpuFrameNum = stats->gpuFrameNum;
            snapshot.numDraw = stats->numDraw;
            snapshot.numCompute = stats->numCompute;
            snapshot.numBlit = stats->numBlit;
            snapshot.numDynamicIndexBuffers = stats->numDynamicIndexBuffers;
            snapshot.numDynamicVertexBuffers = stats->numDynamicVertexBuffers;
            snapshot.numFrameBuffers = stats->numFrameBuffers;
            snapshot.numIndexBuffers = stats->numIndexBuffers;
            snapshot.numOcclusionQueries = stats->numOcclusionQueries;
            snapshot.numPrograms = stats->numPrograms;
            snapshot.numShaders = stats->numShaders;
            snapshot.numVertexBuffers = stats->numVertexBuffers;
            snapshot.numTextures = stats->numTextures;
            snapshot.numUniforms = stats->numUniforms;
            snapshot.numVertexLayouts = stats->numVertexLayouts;
            snapshot.transientVertexBufferUsed = stats->transientVbUsed;
            snapshot.transientIndexBufferUsed = stats->transientIbUsed;
            snapshot.width = stats->width;
            snapshot.height = stats->height;
            return snapshot;
        }

        BgfxCapsSnapshot CopyBgfxCaps()
        {
            BgfxCapsSnapshot snapshot;
            const auto* caps = bgfx::getCaps();
            if (caps == nullptr)
            {
                throw std::runtime_error{"bgfx capabilities are unavailable before graphics initialization."};
            }

            snapshot.renderer = bgfx::getRendererName(caps->rendererType);
            snapshot.vendorId = caps->vendorId;
            snapshot.deviceId = caps->deviceId;
            snapshot.gpus.reserve(caps->numGPUs);
            for (uint32_t index = 0; index < caps->numGPUs; ++index)
            {
                snapshot.gpus.emplace_back(caps->gpu[index].vendorId, caps->gpu[index].deviceId);
            }
            return snapshot;
        }

        std::string FormatBxError(const bx::Error& error)
        {
            const auto message = error.getMessage();
            std::ostringstream stream;
            stream << message.getCPtr() << " (code 0x" << std::hex << error.get().code << ')';
            return stream.str();
        }
    }

    struct TestUtils::BgfxStatsCache
    {
        std::mutex Mutex;
        std::optional<BgfxStatsSnapshot> Snapshot;
        std::optional<BgfxCapsSnapshot> Caps;
        std::optional<std::string> Error;
        bool SamplingStarted{};
    };

    TestUtils::TestUtils(const Napi::CallbackInfo& info, JsRuntime& runtime, Graphics::WindowT window)
        : ParentT{info}
        , m_runtime{runtime}
        , m_deviceContext{Graphics::DeviceContext::GetFromJavaScript(info.Env())}
        , m_window{window}
        , m_bgfxStatsCache{std::make_shared<BgfxStatsCache>()}
        , m_statsCancellationSource{std::make_shared<arcana::cancellation_source>()}
    {
    }

    TestUtils::~TestUtils()
    {
        m_statsCancellationSource->cancel();
    }

    void TestUtils::ScheduleBgfxStatsSnapshot()
    {
        auto* deviceContextPtr = &m_deviceContext;
        auto cache = m_bgfxStatsCache;
        auto cancellationSource = m_statsCancellationSource;
        arcana::make_task(
            m_deviceContext.AfterRenderScheduler(),
            *m_statsCancellationSource,
            [deviceContextPtr, cache = std::move(cache), cancellationSource = std::move(cancellationSource)] {
                CaptureBgfxStatsSnapshot(*deviceContextPtr, cache, cancellationSource);
            });
    }

    void TestUtils::CaptureBgfxStatsSnapshot(
        Graphics::DeviceContext& deviceContext,
        std::shared_ptr<BgfxStatsCache> cache,
        std::shared_ptr<arcana::cancellation_source> cancellationSource)
    {
        try
        {
            auto snapshot = CopyBgfxStats(deviceContext.GetLastSubmittedFrameNumber());
            std::optional<BgfxCapsSnapshot> caps;
            bool copyCaps{};
            {
                std::lock_guard lock{cache->Mutex};
                copyCaps = !cache->Caps;
            }
            if (copyCaps)
            {
                caps = CopyBgfxCaps();
            }
            {
                std::lock_guard lock{cache->Mutex};
                cache->Snapshot = std::move(snapshot);
                if (caps && !cache->Caps)
                {
                    cache->Caps = std::move(caps);
                }
            }
            ScheduleBgfxStatsSnapshotLoop(deviceContext, cache, cancellationSource);
        }
        catch (const std::exception& exception)
        {
            std::lock_guard lock{cache->Mutex};
            cache->Error = std::string{"Unable to update the bgfx statistics snapshot: "} + exception.what();
        }
        catch (...)
        {
            std::lock_guard lock{cache->Mutex};
            cache->Error = "Unknown error while updating the bgfx statistics snapshot.";
        }
    }

    void TestUtils::ScheduleBgfxStatsSnapshotLoop(
        Graphics::DeviceContext& deviceContext,
        std::shared_ptr<BgfxStatsCache> cache,
        std::shared_ptr<arcana::cancellation_source> cancellationSource)
    {
        auto* deviceContextPtr = &deviceContext;
        arcana::make_task(deviceContext.BeforeRenderScheduler(), *cancellationSource, [] {})
            .then(deviceContext.AfterRenderScheduler(), *cancellationSource, [deviceContextPtr, cache, cancellationSource] {
                CaptureBgfxStatsSnapshot(*deviceContextPtr, cache, cancellationSource);
            });
    }

    Napi::Value TestUtils::GetGraphicsApiName(const Napi::CallbackInfo& info)
    {
        return Napi::Value::From(info.Env(), STRINGIZE(GRAPHICS_API));
    }

    Napi::Value TestUtils::GetJavaScriptEngineName(const Napi::CallbackInfo& info)
    {
        return Napi::Value::From(info.Env(), STRINGIZE(NAPI_JAVASCRIPT_ENGINE));
    }

    Napi::Value TestUtils::GetPlatformName(const Napi::CallbackInfo& info)
    {
        return Napi::Value::From(info.Env(), STRINGIZE(BABYLON_NATIVE_PLATFORM));
    }

    Napi::Value TestUtils::GetBgfxStats(const Napi::CallbackInfo& info)
    {
        std::optional<BgfxStatsSnapshot> cachedStats;
        std::optional<BgfxCapsSnapshot> cachedCaps;
        std::optional<std::string> cachedError;
        bool startSampling{};
        {
            std::lock_guard lock{m_bgfxStatsCache->Mutex};
            cachedStats = m_bgfxStatsCache->Snapshot;
            cachedCaps = m_bgfxStatsCache->Caps;
            cachedError = m_bgfxStatsCache->Error;
            if (!m_bgfxStatsCache->SamplingStarted)
            {
                m_bgfxStatsCache->SamplingStarted = true;
                startSampling = true;
            }
        }
        if (startSampling)
        {
            ScheduleBgfxStatsSnapshot();
        }
        if (cachedError)
        {
            throw Napi::Error::New(info.Env(), *cachedError);
        }
        if (!cachedStats || !cachedCaps)
        {
            auto result = Napi::Object::New(info.Env());
            result.Set("ready", Napi::Boolean::New(info.Env(), false));
            return result;
        }
        const auto& stats = *cachedStats;
        const auto& caps = *cachedCaps;

        auto result = Napi::Object::New(info.Env());
        result.Set("ready", Napi::Boolean::New(info.Env(), true));
        SetInt64String(result, "cpuTimeFrame", stats.cpuTimeFrame);
        SetInt64String(result, "cpuTimeBegin", stats.cpuTimeBegin);
        SetInt64String(result, "cpuTimeEnd", stats.cpuTimeEnd);
        SetInt64String(result, "cpuTimerFreq", stats.cpuTimerFreq);
        SetInt64String(result, "gpuTimeBegin", stats.gpuTimeBegin);
        SetInt64String(result, "gpuTimeEnd", stats.gpuTimeEnd);
        SetInt64String(result, "gpuTimerFreq", stats.gpuTimerFreq);
        SetInt64String(result, "waitRender", stats.waitRender);
        SetInt64String(result, "waitSubmit", stats.waitSubmit);
        result.Set("cpuTimeFrameNs", TicksToNanoseconds(info.Env(), stats.cpuTimeFrame, stats.cpuTimerFreq));
        result.Set("cpuSubmitTimeNs", TicksToNanoseconds(info.Env(), stats.cpuTimeEnd - stats.cpuTimeBegin, stats.cpuTimerFreq));
        result.Set("gpuTimeNs", TicksToNanoseconds(info.Env(), stats.gpuTimeEnd - stats.gpuTimeBegin, stats.gpuTimerFreq));
        result.Set("waitRenderNs", TicksToNanoseconds(info.Env(), stats.waitRender, stats.cpuTimerFreq));
        result.Set("waitSubmitNs", TicksToNanoseconds(info.Env(), stats.waitSubmit, stats.cpuTimerFreq));

        result.Set("submittedFrameNum", Napi::Number::New(info.Env(), stats.submittedFrameNum));
        result.Set("gpuFrameNum", Napi::Number::New(info.Env(), stats.gpuFrameNum));
        result.Set("numDraw", Napi::Number::New(info.Env(), stats.numDraw));
        result.Set("numCompute", Napi::Number::New(info.Env(), stats.numCompute));
        result.Set("numBlit", Napi::Number::New(info.Env(), stats.numBlit));
        result.Set("numDynamicIndexBuffers", Napi::Number::New(info.Env(), stats.numDynamicIndexBuffers));
        result.Set("numDynamicVertexBuffers", Napi::Number::New(info.Env(), stats.numDynamicVertexBuffers));
        result.Set("numFrameBuffers", Napi::Number::New(info.Env(), stats.numFrameBuffers));
        result.Set("numIndexBuffers", Napi::Number::New(info.Env(), stats.numIndexBuffers));
        result.Set("numOcclusionQueries", Napi::Number::New(info.Env(), stats.numOcclusionQueries));
        result.Set("numPrograms", Napi::Number::New(info.Env(), stats.numPrograms));
        result.Set("numShaders", Napi::Number::New(info.Env(), stats.numShaders));
        result.Set("numVertexBuffers", Napi::Number::New(info.Env(), stats.numVertexBuffers));
        result.Set("numTextures", Napi::Number::New(info.Env(), stats.numTextures));
        result.Set("numUniforms", Napi::Number::New(info.Env(), stats.numUniforms));
        result.Set("numVertexLayouts", Napi::Number::New(info.Env(), stats.numVertexLayouts));
        SetInt64String(result, "textureMemoryUsed", stats.textureMemoryUsed);
        SetInt64String(result, "renderTargetMemoryUsed", stats.renderTargetMemoryUsed);
        result.Set("transientVertexBufferUsed", Napi::Number::New(info.Env(), stats.transientVertexBufferUsed));
        result.Set("transientIndexBufferUsed", Napi::Number::New(info.Env(), stats.transientIndexBufferUsed));
        SetInt64String(result, "gpuMemoryMax", stats.gpuMemoryMax);
        SetInt64String(result, "gpuMemoryUsed", stats.gpuMemoryUsed);
        result.Set("width", Napi::Number::New(info.Env(), stats.width));
        result.Set("height", Napi::Number::New(info.Env(), stats.height));

        result.Set("renderer", Napi::String::New(info.Env(), caps.renderer));
        result.Set("vendorId", Napi::Number::New(info.Env(), caps.vendorId));
        result.Set("deviceId", Napi::Number::New(info.Env(), caps.deviceId));
        auto gpus = Napi::Array::New(info.Env(), caps.gpus.size());
        for (uint32_t index = 0; index < caps.gpus.size(); ++index)
        {
            auto gpu = Napi::Object::New(info.Env());
            gpu.Set("vendorId", Napi::Number::New(info.Env(), caps.gpus[index].first));
            gpu.Set("deviceId", Napi::Number::New(info.Env(), caps.gpus[index].second));
            gpus[index] = gpu;
        }
        result.Set("gpus", gpus);
        return result;
    }

    void TestUtils::WriteTextFile(const Napi::CallbackInfo& info)
    {
        if (info.Length() < 2 || !info[0].IsString() || !info[1].IsString())
        {
            throw Napi::TypeError::New(info.Env(), "writeTextFile requires filename and contents strings.");
        }

        const auto filename = info[0].As<Napi::String>().Utf8Value();
        const auto contents = info[1].As<Napi::String>().Utf8Value();
        if (filename.empty() || filename.find('\0') != std::string::npos)
        {
            throw Napi::RangeError::New(info.Env(), "writeTextFile requires a non-empty filename without NUL characters.");
        }
        if (contents.size() > static_cast<size_t>(std::numeric_limits<int32_t>::max()))
        {
            throw Napi::RangeError::New(info.Env(), "writeTextFile contents exceed the supported size.");
        }

        bx::FilePath filepath(filename.c_str());
        const bx::FilePath directory{filepath.getPath()};
        bx::Error directoryError;
        if (directory.getCPtr()[0] != '\0' && !bx::makeAll(directory, &directoryError))
        {
            throw Napi::Error::New(
                info.Env(),
                "Unable to create text report directory: " + std::string{directory.getCPtr()} + ": " + FormatBxError(directoryError));
        }
        bx::FileWriter writer;
        bx::Error error;
        if (!writer.open(filepath, false, &error))
        {
            throw Napi::Error::New(info.Env(), "Unable to open text report for writing: " + filename + ": " + FormatBxError(error));
        }
        bx::write(&writer, contents.data(), static_cast<int32_t>(contents.size()), &error);
        if (error.isOk())
        {
            bx::flush(&writer, &error);
        }
        writer.close();
        if (!error.isOk())
        {
            throw Napi::Error::New(info.Env(), "Unable to write text report: " + filename + ": " + FormatBxError(error));
        }
    }

    void TestUtils::SetMSAASamples(const Napi::CallbackInfo& info)
    {
        if (info.Length() == 0 || !info[0].IsNumber())
        {
            throw Napi::TypeError::New(info.Env(), "MSAA samples must be a number.");
        }
        const auto samples = info[0].As<Napi::Number>().DoubleValue();
        if (samples != 0 && samples != 1 && samples != 2 && samples != 4 && samples != 8 && samples != 16)
        {
            throw Napi::RangeError::New(info.Env(), "MSAA samples must be 0, 1, 2, 4, 8, or 16.");
        }
        m_deviceContext.UpdateMSAA(static_cast<uint8_t>(samples));
    }

    void TestUtils::WritePNG(const Napi::CallbackInfo& info)
    {
#ifndef BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES
        throw Napi::Error::New(info.Env(), "Image loading is disabled in this build (BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES=OFF).");
#else
        const auto buffer = info[0].As<Napi::Uint8Array>();
        const auto width = info[1].As<Napi::Number>().Uint32Value();
        const auto height = info[2].As<Napi::Number>().Uint32Value();
        const auto filename = info[3].As<Napi::String>().Utf8Value();

        if (buffer.ByteLength() < width * height * 4)
        {
            throw Napi::Error::New(info.Env(), "Buffer byte length is invalid for width and height");
        }

        bx::MemoryBlock mb(&Graphics::DeviceContext::GetDefaultAllocator());
        bx::FileWriter writer;
        bx::FilePath filepath(filename.c_str());
        bx::FilePath filedir(filepath.getPath());
        bx::makeAll(filedir);
        bx::Error err;
        if (writer.open(filepath, false, &err))
        {
            bimg::imageWritePng(&writer, width, height, width * 4, buffer.Data(), bimg::TextureFormat::RGBA8, false);
            writer.close();
        }
#endif
    }

    Napi::Value TestUtils::DecodeImage(const Napi::CallbackInfo& info)
    {
#ifndef BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES
        throw Napi::Error::New(info.Env(), "Image loading is disabled in this build (BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES=OFF).");
#else
        Image* image = new Image;
        const auto buffer = info[0].As<Napi::ArrayBuffer>();

        image->m_Image = bimg::imageParse(&Graphics::DeviceContext::GetDefaultAllocator(), buffer.Data(), static_cast<uint32_t>(buffer.ByteLength()));

        auto finalizer = [](Napi::Env, Image* image) { delete image; };
        return Napi::External<Image>::New(info.Env(), image, std::move(finalizer));
#endif
    }

    Napi::Value TestUtils::GetImageData(const Napi::CallbackInfo& info)
    {
#ifndef BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES
        throw Napi::Error::New(info.Env(), "Image loading is disabled in this build (BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES=OFF).");
#else
        const auto imageData = info[0].As<Napi::External<Image>>().Data();

        if (!imageData || !imageData->m_Image || !imageData->m_Image->m_size)
        {
            return info.Env().Undefined();
        }

        // Normalize reference PNGs to RGBA8 to match native screenshots.
        const bimg::ImageContainer* src = imageData->m_Image;
        const uint32_t width = src->m_width;
        const uint32_t height = src->m_height;
        const size_t rgbaSize = static_cast<size_t>(width) * height * 4;
        auto data = Napi::Uint8Array::New(info.Env(), rgbaSize);
        uint8_t* dst = data.Data();
        const uint8_t* ptr = static_cast<const uint8_t*>(src->m_data);

        if (src->m_format == bimg::TextureFormat::RGBA8)
        {
            if (src->m_size < rgbaSize)
            {
                throw Napi::Error::New(info.Env(), "Reference image RGBA8 buffer is smaller than width*height*4.");
            }
            memcpy(dst, ptr, rgbaSize);
        }
        else if (!bimg::imageConvert(&Graphics::DeviceContext::GetDefaultAllocator(), dst, bimg::TextureFormat::RGBA8, ptr, src->m_format, width, height, 1))
        {
            throw Napi::Error::New(info.Env(), "Failed to convert reference image to RGBA8.");
        }

        return Napi::Value::From(info.Env(), data);
#endif
    }

    void TestUtils::GetFrameBufferData(const Napi::CallbackInfo& info)
    {
        const auto callback{info[0].As<Napi::Function>()};

        auto callbackPtr{std::make_shared<Napi::FunctionReference>(Napi::Persistent(callback))};
        auto errorCallbackPtr = info[1].IsUndefined() ? nullptr : std::make_shared<Napi::FunctionReference>(Napi::Persistent(info[1].As<Napi::Function>()));
        m_deviceContext.RequestScreenShot([this, callbackPtr{std::move(callbackPtr)}, errorCallbackPtr{std::move(errorCallbackPtr)}](Graphics::BgfxCallback::ScreenShotResult result) mutable {
            m_runtime.Dispatch([callbackPtr{std::move(callbackPtr)}, errorCallbackPtr{std::move(errorCallbackPtr)}, result{std::move(result)}](Napi::Env env) mutable {
                if (result.has_error())
                {
                    const auto error = Napi::Error::New(env, result.error());
                    if (errorCallbackPtr)
                    {
                        errorCallbackPtr->Value().Call({error.Value()});
                        return;
                    }
                    throw error;
                }
                auto array = std::move(result.value());
                auto span = gsl::span<uint8_t>{array};
                auto arrayBuffer{Napi::ArrayBuffer::New(env, span.data(), span.size(), [array = std::move(array)](Napi::Env, void*) {})};
                auto typedArray{Napi::Uint8Array::New(env, span.size(), arrayBuffer, 0)};
                callbackPtr->Value().Call({typedArray});
            });
        });
    }

    void TestUtils::CaptureNextFrame(const Napi::CallbackInfo& /*info*/)
    {
        m_deviceContext.RequestCaptureNextFrame();
    }
}

namespace
{
    Babylon::Plugins::TestUtils::ExitCallback& ExitCallbackStorage()
    {
        static Babylon::Plugins::TestUtils::ExitCallback s_callback;
        return s_callback;
    }
}

namespace Babylon::Plugins::TestUtils
{
    void BABYLON_API Initialize(Napi::Env env, Graphics::WindowT window)
    {
        Internal::TestUtils::CreateInstance(env, window);
    }

    void BABYLON_API SetExitCallback(ExitCallback callback)
    {
        ExitCallbackStorage() = std::move(callback);
    }

    void BABYLON_API NotifyExit(int exitCode)
    {
        auto& cb = ExitCallbackStorage();
        if (cb)
        {
            cb(exitCode);
        }
    }
}

namespace Babylon::Plugins::Internal
{
    // Bridges per-platform TestUtils::Exit() to the host-registered callback.
    void InvokeExitCallback(int exitCode)
    {
        Babylon::Plugins::TestUtils::NotifyExit(exitCode);
    }
}
