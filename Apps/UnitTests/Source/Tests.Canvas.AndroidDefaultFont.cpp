#include <gtest/gtest.h>

#include <Babylon/AppRuntime.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Polyfills/Canvas.h>
#include "../../../Polyfills/Canvas/Source/Canvas.h"
#include "../../../Polyfills/Canvas/Source/Context.h"
#include "../../../Polyfills/Canvas/Source/nanovg/nanovg.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <future>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{
    struct CapturedTextDraw
    {
        int vertexCount{};
        float minY{std::numeric_limits<float>::infinity()};
        float maxY{-std::numeric_limits<float>::infinity()};

        void Reset()
        {
            vertexCount = 0;
            minY = std::numeric_limits<float>::infinity();
            maxY = -std::numeric_limits<float>::infinity();
        }

        float VerticalSpan() const
        {
            return vertexCount > 0 ? (maxY - minY) : 0.f;
        }
    };

    class ScopedTriangleObserver
    {
    public:
        ScopedTriangleObserver(NVGcontext* context, CapturedTextDraw& capture)
            : m_params{nvgInternalParams(context)}
            , m_original{m_params->renderTriangles}
        {
            s_activeCapture = &capture;
            s_originalCallback = m_original;
            m_params->renderTriangles = &OnRenderTriangles;
        }

        ~ScopedTriangleObserver()
        {
            m_params->renderTriangles = m_original;
            s_activeCapture = nullptr;
            s_originalCallback = nullptr;
        }

        ScopedTriangleObserver(const ScopedTriangleObserver&) = delete;
        ScopedTriangleObserver& operator=(const ScopedTriangleObserver&) = delete;

    private:
        static void OnRenderTriangles(void* uptr, NVGpaint* paint, NVGcompositeOperationState compositeOperation, NVGscissor* scissor, const NVGvertex* verts, int nverts, nanovg_filterstack& filterStack)
        {
            if (s_activeCapture != nullptr)
            {
                s_activeCapture->vertexCount += nverts;
                for (int i = 0; i < nverts; ++i)
                {
                    s_activeCapture->minY = std::min(s_activeCapture->minY, verts[i].y);
                    s_activeCapture->maxY = std::max(s_activeCapture->maxY, verts[i].y);
                }
            }
            if (s_originalCallback != nullptr)
            {
                s_originalCallback(uptr, paint, compositeOperation, scissor, verts, nverts, filterStack);
            }
        }

        NVGparams* m_params;
        void (*m_original)(void*, NVGpaint*, NVGcompositeOperationState, NVGscissor*, const NVGvertex*, int, nanovg_filterstack&);
        static inline CapturedTextDraw* s_activeCapture{nullptr};
        static inline void (*s_originalCallback)(void*, NVGpaint*, NVGcompositeOperationState, NVGscissor*, const NVGvertex*, int, nanovg_filterstack&){nullptr};
    };

    struct ScopedFontRegistryReset
    {
        ScopedFontRegistryReset()
        {
            Babylon::Polyfills::Internal::NativeCanvas::fontsInfos.clear();
        }
        ~ScopedFontRegistryReset()
        {
            Babylon::Polyfills::Internal::NativeCanvas::fontsInfos.clear();
        }
    };

    template<typename CallbackT>
    void RunAndroidCanvasTest(CallbackT callback)
    {
        // Keep the entire Device + AppRuntime lifecycle on a dedicated worker thread so a stalled
        // runtime cannot block the test thread on AppRuntime::~AppRuntime() join.
        auto completed = std::make_shared<std::promise<std::string>>();
        auto future = completed->get_future();

        std::thread worker{[completed, callback = std::move(callback)]() mutable {
            std::string error;
            try
            {
                ScopedFontRegistryReset resetFonts{};
                // No window or EGL context -> DeviceImpl_Android selects bgfx::RendererType::Noop.
                Babylon::Graphics::Configuration config{};
                Babylon::Graphics::Device device{config};
                device.StartRenderingCurrentFrame();

                std::optional<Babylon::Polyfills::Canvas> canvasPolyfill;
                {
                    Babylon::AppRuntime runtime{};
                    std::promise<std::string> dispatched;
                    auto dispatchedFuture = dispatched.get_future();

                    runtime.Dispatch([&](Napi::Env env) {
                        std::string dispatchError;
                        try
                        {
                            device.AddToJavaScript(env);
                            canvasPolyfill.emplace(Babylon::Polyfills::Canvas::Initialize(env));
                            callback(env);
                        }
                        catch (const std::exception& ex)
                        {
                            dispatchError = ex.what();
                        }
                        dispatched.set_value(std::move(dispatchError));
                    });

                    error = dispatchedFuture.get();
                }

                canvasPolyfill.reset();
                device.FinishRenderingCurrentFrame();
            }
            catch (const std::exception& ex)
            {
                error = ex.what();
            }
            completed->set_value(std::move(error));
        }};

        if (future.wait_for(std::chrono::seconds{30}) != std::future_status::ready)
        {
            worker.detach();
            FAIL() << "Timed out waiting for Android Canvas test to complete.";
        }

        worker.join();
        EXPECT_EQ(future.get(), "");
    }

    Napi::Object CreateCanvasContext(Napi::Env env)
    {
        auto ctor = Babylon::JsRuntime::NativeObject::GetFromJavaScript(env).Get("Canvas").As<Napi::Function>();
        auto canvas = ctor.New({});
        canvas.Set("width", Napi::Number::New(env, 256));
        canvas.Set("height", Napi::Number::New(env, 128));
        return canvas.Get("getContext").As<Napi::Function>().Call(canvas, {Napi::String::New(env, "2d")}).As<Napi::Object>();
    }

    float MeasureTextWidth(Napi::Env env, Napi::Object ctx, const char* text)
    {
        auto metrics = ctx.Get("measureText").As<Napi::Function>().Call(ctx, {Napi::String::New(env, text)}).As<Napi::Object>();
        return metrics.Get("width").As<Napi::Number>().FloatValue();
    }

    void FillText(Napi::Env env, Napi::Object ctx, const char* text, float x, float y)
    {
        ctx.Get("fillText").As<Napi::Function>().Call(ctx, {Napi::String::New(env, text), Napi::Number::New(env, x), Napi::Number::New(env, y)});
    }

    void StrokeText(Napi::Env env, Napi::Object ctx, const char* text, float x, float y)
    {
        ctx.Get("strokeText").As<Napi::Function>().Call(ctx, {Napi::String::New(env, text), Napi::Number::New(env, x), Napi::Number::New(env, y)});
    }
}

TEST(CanvasAndroidDefaultFont, FillTextAndMeasureTextUseSystemFontAtDefault10Px)
{
    RunAndroidCanvasTest([](Napi::Env env) {
        auto ctx = CreateCanvasContext(env);
        auto* nativeContext = Babylon::Polyfills::Internal::Context::Unwrap(ctx);
        ASSERT_NE(nativeContext, nullptr);

        // Fresh 2D context defaults to 10px sans-serif per HTML Canvas spec with no application fonts registered.
        EXPECT_EQ(ctx.Get("font").As<Napi::String>().Utf8Value(), "10px \"sans-serif\"");

        CapturedTextDraw capture{};
        ScopedTriangleObserver observer{nativeContext->GetNVGContext(), capture};

        // 1. Default fillText/strokeText must select the Android system fallback face via Context::SetFontFaceId and emit glyphs.
        FillText(env, ctx, "Start Story", 0.f, 40.f);
        EXPECT_GT(capture.vertexCount, 0);
        const float defaultSpan = capture.VerticalSpan();
        EXPECT_GT(defaultSpan, 0.f);

        capture.Reset();
        StrokeText(env, ctx, "Start Story", 0.f, 80.f);
        EXPECT_GT(capture.vertexCount, 0);

        const float defaultWidth = MeasureTextWidth(env, ctx, "Start Story");
        EXPECT_GT(defaultWidth, 0.f);

        // Proportional system face (Roboto/DroidSans) must distinguish narrow vs wide glyphs
        // (unlike the uniform-advance synthetic fallback in MeasureText).
        const float narrowWidth = MeasureTextWidth(env, ctx, "iiii");
        const float wideWidth = MeasureTextWidth(env, ctx, "WWWW");
        EXPECT_GT(narrowWidth, 0.f);
        EXPECT_LT(narrowWidth, wideWidth);

        // 2. Setting 20px must roughly double both measured advance and rendered glyph height
        // (if NanoVG's 16px default had been left in place, the ratio would be ~1.25 instead of ~2.0).
        ctx.Set("font", Napi::String::New(env, "20px sans-serif"));
        capture.Reset();
        FillText(env, ctx, "Start Story", 0.f, 40.f);
        EXPECT_GT(capture.vertexCount, 0);
        const float width20 = MeasureTextWidth(env, ctx, "Start Story");
        const float span20 = capture.VerticalSpan();
        EXPECT_GT(width20 / defaultWidth, 1.75f);
        EXPECT_LT(width20 / defaultWidth, 2.25f);
        EXPECT_GT(span20 / defaultSpan, 1.6f);
        EXPECT_LT(span20 / defaultSpan, 2.4f);

        // 3. save() / restore() keeps NanoVG font size synced to m_state.font.Size().
        ctx.Set("font", Napi::String::New(env, "10px sans-serif"));
        ctx.Get("save").As<Napi::Function>().Call(ctx, {});
        ctx.Set("font", Napi::String::New(env, "30px sans-serif"));
        EXPECT_GT(MeasureTextWidth(env, ctx, "Start Story"), width20);
        ctx.Get("restore").As<Napi::Function>().Call(ctx, {});
        capture.Reset();
        FillText(env, ctx, "Start Story", 0.f, 40.f);
        EXPECT_NEAR(MeasureTextWidth(env, ctx, "Start Story"), defaultWidth, 0.05f);
        EXPECT_NEAR(capture.VerticalSpan(), defaultSpan, 0.5f);
    });
}

TEST(CanvasAndroidDefaultFont, MultipleContextsAndApplicationFontPrecedence)
{
    RunAndroidCanvasTest([](Napi::Env env) {
        // Two independent Canvas contexts must each register their own NanoVG face ID lazily.
        auto ctx1 = CreateCanvasContext(env);
        auto ctx2 = CreateCanvasContext(env);
        for (auto ctx : {ctx1, ctx2})
        {
            auto* nativeContext = Babylon::Polyfills::Internal::Context::Unwrap(ctx);
            ASSERT_NE(nativeContext, nullptr);
            CapturedTextDraw capture{};
            ScopedTriangleObserver observer{nativeContext->GetNVGContext(), capture};
            FillText(env, ctx, "Start Story", 0.f, 40.f);
            EXPECT_GT(capture.vertexCount, 0);
        }

        // If the Android monospace system font is present, registering it as an application font must take precedence.
        std::ifstream monoFile{"/system/fonts/DroidSansMono.ttf", std::ios::binary | std::ios::ate};
        const std::streamoff size = monoFile.tellg();
        if (size > 0)
        {
            std::vector<uint8_t> bytes(static_cast<size_t>(size));
            ASSERT_TRUE(monoFile.seekg(0).read(reinterpret_cast<char*>(bytes.data()), size));
            auto arrayBuffer = Napi::ArrayBuffer::New(env, bytes.size());
            std::copy(bytes.begin(), bytes.end(), static_cast<uint8_t*>(arrayBuffer.Data()));
            auto canvasCtor = Babylon::JsRuntime::NativeObject::GetFromJavaScript(env).Get("Canvas").As<Napi::Function>();
            canvasCtor.Get("loadTTF").As<Napi::Function>().Call(canvasCtor, {Napi::String::New(env, "TestMono"), arrayBuffer});

            // A fresh context without ctx.font assignment should use the registered app font at default 10px.
            auto ctx3 = CreateCanvasContext(env);
            const float defaultMonoWidth = MeasureTextWidth(env, ctx3, "iiii");
            EXPECT_NEAR(defaultMonoWidth, MeasureTextWidth(env, ctx3, "WWWW"), 0.05f);

            ctx3.Set("font", Napi::String::New(env, "20px TestMono"));
            const float monoNarrow20 = MeasureTextWidth(env, ctx3, "iiii");
            const float monoWide20 = MeasureTextWidth(env, ctx3, "WWWW");
            EXPECT_GT(monoNarrow20, 0.f);
            EXPECT_NEAR(monoNarrow20, monoWide20, 0.05f);
            EXPECT_GT(monoNarrow20 / defaultMonoWidth, 1.75f);
            EXPECT_LT(monoNarrow20 / defaultMonoWidth, 2.25f);
        }
    });
}
