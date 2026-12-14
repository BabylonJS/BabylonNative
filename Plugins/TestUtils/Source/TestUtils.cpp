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
#include <sstream>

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

        void SetInt64(Napi::Object& object, const char* name, int64_t value)
        {
            object.Set(name, Napi::Number::New(object.Env(), static_cast<double>(value)));
        }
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
        const auto* stats = bgfx::getStats();
        const auto* caps = bgfx::getCaps();
        if (stats == nullptr || caps == nullptr)
        {
            throw Napi::Error::New(info.Env(), "bgfx statistics are unavailable before graphics initialization.");
        }

        auto result = Napi::Object::New(info.Env());
        SetInt64(result, "cpuTimeFrame", stats->cpuTimeFrame);
        SetInt64(result, "cpuTimeBegin", stats->cpuTimeBegin);
        SetInt64(result, "cpuTimeEnd", stats->cpuTimeEnd);
        SetInt64(result, "cpuTimerFreq", stats->cpuTimerFreq);
        SetInt64(result, "gpuTimeBegin", stats->gpuTimeBegin);
        SetInt64(result, "gpuTimeEnd", stats->gpuTimeEnd);
        SetInt64(result, "gpuTimerFreq", stats->gpuTimerFreq);
        SetInt64(result, "waitRender", stats->waitRender);
        SetInt64(result, "waitSubmit", stats->waitSubmit);
        result.Set("cpuTimeFrameNs", TicksToNanoseconds(info.Env(), stats->cpuTimeFrame, stats->cpuTimerFreq));
        result.Set("cpuSubmitTimeNs", TicksToNanoseconds(info.Env(), stats->cpuTimeEnd - stats->cpuTimeBegin, stats->cpuTimerFreq));
        result.Set("gpuTimeNs", TicksToNanoseconds(info.Env(), stats->gpuTimeEnd - stats->gpuTimeBegin, stats->gpuTimerFreq));
        result.Set("waitRenderNs", TicksToNanoseconds(info.Env(), stats->waitRender, stats->cpuTimerFreq));
        result.Set("waitSubmitNs", TicksToNanoseconds(info.Env(), stats->waitSubmit, stats->cpuTimerFreq));

        result.Set("numDraw", Napi::Number::New(info.Env(), stats->numDraw));
        result.Set("numCompute", Napi::Number::New(info.Env(), stats->numCompute));
        result.Set("numBlit", Napi::Number::New(info.Env(), stats->numBlit));
        result.Set("numDynamicIndexBuffers", Napi::Number::New(info.Env(), stats->numDynamicIndexBuffers));
        result.Set("numDynamicVertexBuffers", Napi::Number::New(info.Env(), stats->numDynamicVertexBuffers));
        result.Set("numIndexBuffers", Napi::Number::New(info.Env(), stats->numIndexBuffers));
        result.Set("numVertexBuffers", Napi::Number::New(info.Env(), stats->numVertexBuffers));
        result.Set("numTextures", Napi::Number::New(info.Env(), stats->numTextures));
        SetInt64(result, "textureMemoryUsed", stats->textureMemoryUsed);
        SetInt64(result, "renderTargetMemoryUsed", stats->rtMemoryUsed);
        result.Set("transientVertexBufferUsed", Napi::Number::New(info.Env(), stats->transientVbUsed));
        result.Set("transientIndexBufferUsed", Napi::Number::New(info.Env(), stats->transientIbUsed));
        SetInt64(result, "gpuMemoryMax", stats->gpuMemoryMax);
        SetInt64(result, "gpuMemoryUsed", stats->gpuMemoryUsed);
        result.Set("width", Napi::Number::New(info.Env(), stats->width));
        result.Set("height", Napi::Number::New(info.Env(), stats->height));

        result.Set("renderer", Napi::String::New(info.Env(), bgfx::getRendererName(caps->rendererType)));
        result.Set("vendorId", Napi::Number::New(info.Env(), caps->vendorId));
        result.Set("deviceId", Napi::Number::New(info.Env(), caps->deviceId));
        auto gpus = Napi::Array::New(info.Env(), caps->numGPUs);
        for (uint32_t index = 0; index < caps->numGPUs; ++index)
        {
            auto gpu = Napi::Object::New(info.Env());
            gpu.Set("vendorId", Napi::Number::New(info.Env(), caps->gpu[index].vendorId));
            gpu.Set("deviceId", Napi::Number::New(info.Env(), caps->gpu[index].deviceId));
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
        bx::makeAll(bx::FilePath(filepath.getPath()));
        bx::FileWriter writer;
        bx::Error error;
        if (!writer.open(filepath, false, &error))
        {
            throw Napi::Error::New(info.Env(), "Unable to open text report for writing: " + filename);
        }
        bx::write(&writer, contents.data(), static_cast<int32_t>(contents.size()), &error);
        writer.close();
        if (!error.isOk())
        {
            throw Napi::Error::New(info.Env(), "Unable to write text report: " + filename);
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
        const auto callback{ info[0].As<Napi::Function>() };

        auto callbackPtr{ std::make_shared<Napi::FunctionReference>(Napi::Persistent(callback)) };
        auto errorCallbackPtr = info[1].IsUndefined() ? nullptr :
            std::make_shared<Napi::FunctionReference>(Napi::Persistent(info[1].As<Napi::Function>()));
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
                auto arrayBuffer{ Napi::ArrayBuffer::New(env, span.data(), span.size(), [array = std::move(array)](Napi::Env, void*) {}) };
                auto typedArray{ Napi::Uint8Array::New(env, span.size(), arrayBuffer, 0) };
                callbackPtr->Value().Call({ typedArray });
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
