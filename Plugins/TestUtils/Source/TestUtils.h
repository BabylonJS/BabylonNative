#pragma once

#include <napi/env.h>

#if _MSC_VER
#pragma warning(disable : 4324) // 'bx::DirectoryReader': structure was padded due to alignment specifier
#endif

#include <bx/allocator.h>
#ifdef BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES
#include <bimg/bimg.h>
#endif
#include <Babylon/JsRuntime.h>
#include <Babylon/Graphics/DeviceContext.h>
#include <Babylon/Graphics/Platform.h>
#include <memory>
#include <vector>

namespace Babylon::Plugins::Internal
{
    // Defined in TestUtils.cpp. Invokes the optional host callback set via
    // Babylon::Plugins::TestUtils::SetExitCallback(); no-op if unset.
    void InvokeExitCallback(int exitCode);

    class TestUtils final : public Napi::ObjectWrap<TestUtils>
    {
    public:
        static inline constexpr const char* JS_INSTANCE_NAME{"TestUtils"};

        using ParentT = Napi::ObjectWrap<TestUtils>;

        static void CreateInstance(Napi::Env env, Graphics::WindowT window)
        {
            Napi::Function func = ParentT::DefineClass(
                env,
                "TestUtilsClass",
                {
                    ParentT::InstanceMethod("exit", &TestUtils::Exit),
                    ParentT::InstanceMethod("updateSize", &TestUtils::UpdateSize),
                    ParentT::InstanceMethod("setMSAASamples", &TestUtils::SetMSAASamples),
                    ParentT::InstanceMethod("setTitle", &TestUtils::SetTitle),
                    ParentT::InstanceMethod("getGraphicsApiName", &TestUtils::GetGraphicsApiName),
                    ParentT::InstanceMethod("getJavaScriptEngineName", &TestUtils::GetJavaScriptEngineName),
                    ParentT::InstanceMethod("getPlatformName", &TestUtils::GetPlatformName),
                    ParentT::InstanceMethod("getBgfxStats", &TestUtils::GetBgfxStats),
                    ParentT::InstanceMethod("writeTextFile", &TestUtils::WriteTextFile),
                    ParentT::InstanceMethod("writePNG", &TestUtils::WritePNG),
                    ParentT::InstanceMethod("decodeImage", &TestUtils::DecodeImage),
                    ParentT::InstanceMethod("getImageData", &TestUtils::GetImageData),
                    ParentT::InstanceMethod("getOutputDirectory", &TestUtils::GetOutputDirectory),
                    ParentT::InstanceMethod("getFrameBufferData", &TestUtils::GetFrameBufferData),
                    ParentT::InstanceMethod("captureNextFrame", &TestUtils::CaptureNextFrame),
                },
                &window);

            env.Global().Set(JS_INSTANCE_NAME, func.New({}));
        }

        TestUtils(const Napi::CallbackInfo& info)
            : TestUtils(info, JsRuntime::GetFromJavaScript(info.Env()), *static_cast<Graphics::WindowT*>(info.Data()))
        {
        }

        explicit TestUtils(const Napi::CallbackInfo& info, JsRuntime& runtime, Graphics::WindowT window);

        ~TestUtils();

    private:
        struct BgfxStatsCache;

        static inline Napi::FunctionReference constructor{};

        void Exit(const Napi::CallbackInfo& info);
        void UpdateSize(const Napi::CallbackInfo& info);
        void SetMSAASamples(const Napi::CallbackInfo& info);
        void SetTitle(const Napi::CallbackInfo& info);
        Napi::Value GetOutputDirectory(const Napi::CallbackInfo& info);

        Napi::Value GetGraphicsApiName(const Napi::CallbackInfo& info);
        Napi::Value GetJavaScriptEngineName(const Napi::CallbackInfo& info);
        Napi::Value GetPlatformName(const Napi::CallbackInfo& info);
        Napi::Value GetBgfxStats(const Napi::CallbackInfo& info);
        void WriteTextFile(const Napi::CallbackInfo& info);
        void WritePNG(const Napi::CallbackInfo& info);
        Napi::Value DecodeImage(const Napi::CallbackInfo& info);
        Napi::Value GetImageData(const Napi::CallbackInfo& info);
        void GetFrameBufferData(const Napi::CallbackInfo& info);
        void CaptureNextFrame(const Napi::CallbackInfo& info);
        void ScheduleBgfxStatsSnapshot();
        static void CaptureBgfxStatsSnapshot(
            Graphics::DeviceContext& deviceContext,
            std::shared_ptr<BgfxStatsCache> cache,
            std::shared_ptr<arcana::cancellation_source> cancellationSource);
        static void ScheduleBgfxStatsSnapshotLoop(
            Graphics::DeviceContext& deviceContext,
            std::shared_ptr<BgfxStatsCache> cache,
            std::shared_ptr<arcana::cancellation_source> cancellationSource);

        JsRuntime& m_runtime;
        Graphics::DeviceContext& m_deviceContext;
        Graphics::WindowT m_window;
        std::shared_ptr<BgfxStatsCache> m_bgfxStatsCache;
        std::shared_ptr<arcana::cancellation_source> m_statsCancellationSource;

        struct Image
        {
            Image() = default;
            ~Image()
            {
#ifdef BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES
                if (m_Image)
                {
                    bimg::imageFree(m_Image);
                    m_Image = nullptr;
                }
#endif
            }
#ifdef BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES
            bimg::ImageContainer* m_Image{};
#endif
        };
    };
}
