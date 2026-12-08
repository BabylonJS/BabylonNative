#include <gtest/gtest.h>
#include <gsl/util>

#include <Babylon/AppRuntime.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Graphics/DeviceContext.h>
#include <Babylon/Graphics/Texture.h>
#include <Babylon/Polyfills/Canvas.h>
#include <bimg/decode.h>
#include <bx/allocator.h>
#include <bx/error.h>
#include "../../../Polyfills/Canvas/Source/Canvas.h"
#include "../../../Polyfills/Canvas/Source/Context.h"
#include "../../../Polyfills/Canvas/Source/Colors.h"
#include "../../../Polyfills/Canvas/Source/Gradient.h"
#include "../../../Polyfills/Canvas/Source/Image.h"
#include "../../../Polyfills/Canvas/Source/NativeInstanceRegistry.h"
#include "../../../Polyfills/Canvas/Source/Path2D.h"
#include "../../../Polyfills/Canvas/Source/nanovg/nanovg.h"
#include "../../../Polyfills/Canvas/Source/nanovg/nanovg_filterstack.h"
#include <napi/pointer.h>
#include "App.h"
#include "DeviceImplTestAccess.h"

#include <array>
#include <atomic>
#include <chrono>
#include <fstream>
#include <future>
#include <iterator>
#include <limits>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

extern Babylon::Graphics::Configuration g_deviceConfig;

namespace Babylon::Polyfills::Internal
{
    void gradientSpan(uint32_t* dst, NVGcolor color0, NVGcolor color1, float offset0, float offset1);
    NVGcolor lerpColor(NVGcolor color0, NVGcolor color1, float offset0, float offset1, float position);
}

namespace
{
    std::pair<Napi::Object, Napi::Object> CreateFilledCanvas(Napi::Env env)
    {
        const auto constructor = Babylon::JsRuntime::NativeObject::GetFromJavaScript(env).Get("Canvas").As<Napi::Function>();
        auto canvas = constructor.New({});
        canvas.Set("width", Napi::Number::New(env, 16));
        canvas.Set("height", Napi::Number::New(env, 16));
        auto context = canvas.Get("getContext").As<Napi::Function>()
                           .Call(canvas, {Napi::String::New(env, "2d")}).As<Napi::Object>();
        context.Get("fillRect").As<Napi::Function>().Call(context, {
            Napi::Number::New(env, 0), Napi::Number::New(env, 0),
            Napi::Number::New(env, 16), Napi::Number::New(env, 16)});
        return {canvas, context};
    }

    template<typename CallbackT>
    void RunCanvasTest(CallbackT callback, bool cycleFrames = true)
    {
        Babylon::Graphics::Device device{g_deviceConfig};
        device.StartRenderingCurrentFrame();
        std::optional<Babylon::Polyfills::Canvas> canvas;
        Babylon::AppRuntime runtime{};
        std::promise<std::string> completed;
        auto future = completed.get_future();
        runtime.Dispatch([&](Napi::Env env) {
            std::string error;
            try
            {
                device.AddToJavaScript(env);
                canvas.emplace(Babylon::Polyfills::Canvas::Initialize(env));
                callback(env);
            }
            catch (const std::exception& ex)
            {
                error = ex.what();
            }
            completed.set_value(std::move(error));
        });

        if (!cycleFrames)
        {
            // Like a host that waits for JavaScript before it finishes the frame.
            if (future.wait_for(std::chrono::seconds{30}) != std::future_status::ready)
            {
                std::cerr << "Timed out waiting for JavaScript without finishing a frame" << std::endl;
                std::quick_exit(1);
            }
        }
        while (future.wait_for(std::chrono::milliseconds{16}) != std::future_status::ready)
        {
            device.FinishRenderingCurrentFrame();
            device.StartRenderingCurrentFrame();
        }
        EXPECT_EQ(future.get(), "");
        canvas.reset();
        device.FinishRenderingCurrentFrame();
    }
}

TEST(CanvasReadback, HostOwnerMayOutliveRuntime)
{
    Babylon::Graphics::Device device{g_deviceConfig};
    std::optional<Babylon::Polyfills::Canvas> canvas;
    {
        Babylon::AppRuntime runtime{};
        std::promise<void> initialized;
        runtime.Dispatch([&](Napi::Env env) {
            device.AddToJavaScript(env);
            canvas.emplace(Babylon::Polyfills::Canvas::Initialize(env));
            initialized.set_value();
        });
        initialized.get_future().get();
    }
    canvas.reset();
}

TEST(CanvasReadback, FlushOwnsFrameScopeWithActiveEncoder)
{
    RunCanvasTest([](Napi::Env env) {
        auto [canvas, context] = CreateFilledCanvas(env);
        const auto dispose = gsl::finally([&] {
            context.Get("dispose").As<Napi::Function>().Call(context, {});
            canvas.Get("dispose").As<Napi::Function>().Call(canvas, {});
        });

        auto& graphics = Babylon::Graphics::DeviceContext::GetFromJavaScript(env);
        auto& impl = Babylon::Graphics::DeviceImpl::GetFromJavaScript(env);
        ASSERT_NE(graphics.GetActiveEncoder(), nullptr);

        // FinishRenderingCurrentFrame closes the frame gate before it ends the published encoder,
        // so a flush that relied on the encoder alone could record into an encoder being ended.
        Babylon::Graphics::DeviceImplTestAccess::SetFrameBlocked(impl, true);
        std::atomic<bool> reopened{false};
        std::thread opener{[&] {
            std::this_thread::sleep_for(std::chrono::milliseconds{100});
            reopened = true;
            Babylon::Graphics::DeviceImplTestAccess::SetFrameBlocked(impl, false);
        }};
        const auto join = gsl::finally([&] { opener.join(); });

        context.Get("flush").As<Napi::Function>().Call(context, {});

        EXPECT_TRUE(reopened) << "flush did not wait for its own frame completion scope";
        EXPECT_TRUE(Babylon::Polyfills::Internal::NativeCanvas::Unwrap(canvas)->HasFrameBuffer());
        EXPECT_NO_THROW(canvas.Get("getCanvasTexture").As<Napi::Function>().Call(canvas, {}));
    }, false);
}

// The host does not finish a frame while JavaScript runs, so exhausting views must fail rather than
// wait for the host to service a mid-frame flush.
TEST(CanvasReadback, FlushReportsViewExhaustionWithoutWaitingForHost)
{
    RunCanvasTest([](Napi::Env env) {
        auto [canvas, context] = CreateFilledCanvas(env);
        const auto dispose = gsl::finally([&] {
            context.Get("dispose").As<Napi::Function>().Call(context, {});
            canvas.Get("dispose").As<Napi::Function>().Call(canvas, {});
        });

        auto& graphics = Babylon::Graphics::DeviceContext::GetFromJavaScript(env);
        // Leave only the view reserved for readback blits.
        while (graphics.PeekNextViewId() < bgfx::getCaps()->limits.maxViews - 1)
        {
            graphics.AcquireNewViewId();
        }

        const auto expectTooManyViews = [&] {
            try
            {
                context.Get("flush").As<Napi::Function>().Call(context, {});
                ADD_FAILURE() << "flush did not report view exhaustion";
            }
            catch (const std::exception& ex)
            {
                EXPECT_NE(std::string_view{ex.what()}.find("Too many views"), std::string_view::npos) << ex.what();
            }
        };
        expectTooManyViews();
        {
            auto callerScope = graphics.AcquireFrameCompletionScope();
            expectTooManyViews();
        }
    }, false);
}

TEST(CanvasReadback, NativeBrandsRequireTheOriginalReceiver)
{
    RunCanvasTest([](Napi::Env env) {
        using namespace Babylon::Polyfills::Internal;
        const auto native = Babylon::JsRuntime::NativeObject::GetFromJavaScript(env);
        const auto canvas = native.Get("Canvas").As<Napi::Function>().New({});
        const auto image = native.Get("Image").As<Napi::Function>().New({});
        const auto path = native.Get("Path2D").As<Napi::Function>().New({});
        const auto context = canvas.Get("getContext").As<Napi::Function>()
                                 .Call(canvas, {Napi::String::New(env, "2d")}).As<Napi::Object>();
        const auto gradient = context.Get("createLinearGradient").As<Napi::Function>()
                                  .Call(context, {Napi::Number::New(env, 0), Napi::Number::New(env, 0),
                                                     Napi::Number::New(env, 8), Napi::Number::New(env, 8)}).As<Napi::Object>();
        const auto check = [&](const Napi::Object& object, auto unwrap) {
            ASSERT_NE(unwrap(env, object), nullptr);
            auto copied = Napi::Object::New(env);
            copied.Set("__nativeInstance", object.Get("__nativeInstance"));
            EXPECT_EQ(unwrap(env, copied), nullptr);
            const auto objectConstructor = env.Global().Get("Object").As<Napi::Object>();
            const auto inherited = objectConstructor.Get("create").As<Napi::Function>().Call(objectConstructor, {object});
            EXPECT_EQ(unwrap(env, inherited), nullptr);
            EXPECT_NE(unwrap(env, object), nullptr);
        };
        check(canvas, NativeCanvas::TryUnwrap);
        check(image, NativeCanvasImage::TryUnwrap);
        check(path, NativeCanvasPath2D::TryUnwrap);
        check(gradient, CanvasGradient::TryUnwrap);
        EXPECT_EQ(NativeCanvas::TryUnwrap(env, image), nullptr);
        EXPECT_EQ(NativeCanvasImage::TryUnwrap(env, canvas), nullptr);

        // Re-register one native address with a different wrapper, simulating address reuse.
        int token{};
        using Registry = NativeInstanceRegistry<int>;
        const auto remove = gsl::finally([&] { Registry::Remove(&token); });
        const auto registerToken = Napi::Function::New(env, [&](const Napi::CallbackInfo& info) { Registry::Add(info, &token); });
        const auto oldWrapper = Napi::Object::New(env);
        const auto newWrapper = Napi::Object::New(env);
        registerToken.Call(oldWrapper, {});
        EXPECT_EQ(Registry::TryUnwrap(env, oldWrapper), &token);
        Registry::Remove(&token);
        registerToken.Call(newWrapper, {});
        EXPECT_EQ(Registry::TryUnwrap(env, oldWrapper), nullptr);
        EXPECT_EQ(Registry::TryUnwrap(env, newWrapper), &token);
    });
}

TEST(CanvasReadback, ImageCallbacksAreJavaScriptOwned)
{
    RunCanvasTest([](Napi::Env env) {
        const auto constructor = Babylon::JsRuntime::NativeObject::GetFromJavaScript(env).Get("Image").As<Napi::Function>();
        auto image = constructor.New({});
        const auto object = env.Global().Get("Object").As<Napi::Object>();
        const auto descriptor = object.Get("getOwnPropertyDescriptor").As<Napi::Function>();
        const auto callback = Napi::Function::New(env, [](const Napi::CallbackInfo&) {});
        for (const auto* event : {"onload", "onerror"})
        {
            EXPECT_TRUE(image.Get(event).IsNull());
            image.Set(event, callback);
            const auto property = descriptor.Call(object, {image, Napi::String::New(env, event)}).As<Napi::Object>();
            EXPECT_EQ(property.Get("value"), callback);
            image.Set(event, env.Null());
            EXPECT_TRUE(image.Get(event).IsNull());
        }
    });
}

TEST(CanvasGradients, InterpolatesStraightColorAndAlpha)
{
    using namespace Babylon::Polyfills::Internal;
    const auto red = nvgRGBAf(1, 0, 0, 1);
    const auto transparentBlue = nvgRGBAf(0, 0, 1, 0);
    std::array<uint32_t, 256> ramp{};
    gradientSpan(ramp.data(), red, transparentBlue, 0, 1);
    EXPECT_EQ(ramp[0], 0xff0000ffu);
    EXPECT_EQ(ramp[128], 0x80800080u);
    const auto midpoint = lerpColor(red, transparentBlue, 0, 1, 0.5f);
    EXPECT_FLOAT_EQ(midpoint.r, 0.5f);
    EXPECT_FLOAT_EQ(midpoint.g, 0.0f);
    EXPECT_FLOAT_EQ(midpoint.b, 0.5f);
    EXPECT_FLOAT_EQ(midpoint.a, 0.5f);

    gradientSpan(ramp.data(), nvgRGBAf(1, 0, 0, 0), transparentBlue, 0, 1);
    EXPECT_EQ(ramp[128], 0x00800080u);
    gradientSpan(ramp.data(), nvgRGBAf(0, 1, 0, 1), nvgRGBAf(0, 0, 1, 1), 0, 1);
    EXPECT_EQ(ramp[128], 0xff808000u);
    const auto previous = ramp;
    gradientSpan(ramp.data(), red, transparentBlue, 0.5f, 0.5f);
    EXPECT_EQ(ramp, previous);
}

TEST(CanvasReadback, TranslucentGradientsOverOpaqueBackdrop)
{
#ifdef USE_NOOP_METAL_DEVICE
    GTEST_SKIP() << "GPU readback requires a rendering device";
#endif
    RunCanvasTest([](Napi::Env env) {
        const auto constructor = Babylon::JsRuntime::NativeObject::GetFromJavaScript(env).Get("Canvas").As<Napi::Function>();
        for (const bool radial : {false, true})
        {
            auto canvas = constructor.New({});
            canvas.Set("width", 64);
            canvas.Set("height", 64);
            auto context = canvas.Get("getContext").As<Napi::Function>().Call(canvas, {Napi::String::New(env, "2d")}).As<Napi::Object>();
            auto fillRect = context.Get("fillRect").As<Napi::Function>();
            const std::vector<Napi::Value> rectangle{
                Napi::Number::New(env, 0), Napi::Number::New(env, 0),
                Napi::Number::New(env, 64), Napi::Number::New(env, 64)};
            context.Set("fillStyle", "white");
            fillRect.Call(context, rectangle);
            Napi::Object gradient;
            if (radial)
            {
                gradient = context.Get("createRadialGradient").As<Napi::Function>().Call(context, {
                    Napi::Number::New(env, 32), Napi::Number::New(env, 32), Napi::Number::New(env, 0),
                    Napi::Number::New(env, 32), Napi::Number::New(env, 32), Napi::Number::New(env, 32)}).As<Napi::Object>();
            }
            else
            {
                gradient = context.Get("createLinearGradient").As<Napi::Function>().Call(context, {
                    Napi::Number::New(env, 0), Napi::Number::New(env, 0),
                    Napi::Number::New(env, 64), Napi::Number::New(env, 0)}).As<Napi::Object>();
            }
            auto addColorStop = gradient.Get("addColorStop").As<Napi::Function>();
            addColorStop.Call(gradient, {Napi::Number::New(env, 0), Napi::String::New(env, "red")});
            addColorStop.Call(gradient, {Napi::Number::New(env, 1), Napi::String::New(env, "rgba(0,0,255,0)")});
            context.Set("fillStyle", gradient);
            fillRect.Call(context, rectangle);
            auto image = context.Get("getImageData").As<Napi::Function>().Call(context, {
                Napi::Number::New(env, radial ? 48 : 32), Napi::Number::New(env, 32),
                Napi::Number::New(env, 1), Napi::Number::New(env, 1)}).As<Napi::Object>();
            auto pixels = image.Get("data").As<Napi::Uint8Array>();
            ASSERT_EQ(pixels.ElementLength(), 4u);
            const std::array<uint8_t, 3> expected = radial
                ? std::array<uint8_t, 3>{191, 132, 195}
                : std::array<uint8_t, 3>{191, 129, 193};
            for (size_t channel = 0; channel < expected.size(); ++channel)
            {
                EXPECT_NEAR(pixels[channel], expected[channel], 3) << "radial=" << radial << ", channel=" << channel;
            }
            EXPECT_EQ(pixels[size_t{3}], 255);
        }
    });
}

TEST(CanvasReadback, GaussianBlurPadsUniformUploads)
{
    RunCanvasTest([](Napi::Env env) {
        const auto constructor = Babylon::JsRuntime::NativeObject::GetFromJavaScript(env).Get("Canvas").As<Napi::Function>();
        auto canvas = constructor.New({});
        canvas.Get("getContext").As<Napi::Function>().Call(canvas, {Napi::String::New(env, "2d")});
        auto* nativeCanvas = Babylon::Polyfills::Internal::NativeCanvas::Unwrap(canvas);
        nativeCanvas->UpdateRenderTarget();
        auto* frameBuffer = &nativeCanvas->GetFrameBuffer();
        nanovg_filterstack filters;
        filters.ParseString("blur(1px)");
        size_t uploads{};
        filters.Render(BGFX_INVALID_HANDLE,
            [&](bgfx::UniformHandle handle, const void* data, uint16_t count) {
                if (handle.idx != nanovg_filterstack::m_uniforms.u_weights.idx)
                {
                    return;
                }
                ++uploads;
                ASSERT_EQ(count, 5u);
                const auto* weights = static_cast<const float*>(data);
                float sum{};
                for (size_t i = 0; i < 13; ++i)
                {
                    sum += weights[i];
                    EXPECT_FLOAT_EQ(weights[i], weights[12 - i]);
                }
                EXPECT_NEAR(sum, 1.0f, 1e-6f);
                for (size_t i = 13; i < count * 4u; ++i)
                {
                    EXPECT_FLOAT_EQ(weights[i], 0.0f);
                }
            },
            [](bgfx::ProgramHandle, Babylon::Graphics::FrameBuffer*) {},
            [](bgfx::ProgramHandle, Babylon::Graphics::FrameBuffer*, Babylon::Graphics::FrameBuffer*) {},
            [](bgfx::ProgramHandle, Babylon::Graphics::FrameBuffer*, Babylon::Graphics::FrameBuffer*) {},
            frameBuffer,
            [frameBuffer] { return frameBuffer; },
            [](Babylon::Graphics::FrameBuffer*) {});
        EXPECT_EQ(uploads, 2u);
    });
}

TEST(CanvasReadback, BlurReleasesIntermediateBuffersOnFailure)
{
    RunCanvasTest([](Napi::Env env) {
        const auto constructor = Babylon::JsRuntime::NativeObject::GetFromJavaScript(env).Get("Canvas").As<Napi::Function>();
        auto canvas = constructor.New({});
        canvas.Get("getContext").As<Napi::Function>().Call(canvas, {Napi::String::New(env, "2d")});
        auto* nativeCanvas = Babylon::Polyfills::Internal::NativeCanvas::Unwrap(canvas);
        nativeCanvas->UpdateRenderTarget();
        auto* frameBuffer = &nativeCanvas->GetFrameBuffer();
        nanovg_filterstack filters;
        filters.ParseString("blur(1px)");
        size_t acquired{};
        size_t released{};
        EXPECT_THROW(filters.Render(BGFX_INVALID_HANDLE,
            [](bgfx::UniformHandle, const void*, uint16_t) {},
            [](bgfx::ProgramHandle, Babylon::Graphics::FrameBuffer*) {},
            [](bgfx::ProgramHandle, Babylon::Graphics::FrameBuffer*, Babylon::Graphics::FrameBuffer*) {
                throw std::runtime_error{"allocation failure"};
            },
            [](bgfx::ProgramHandle, Babylon::Graphics::FrameBuffer*, Babylon::Graphics::FrameBuffer*) {},
            frameBuffer,
            [&] {
                ++acquired;
                return frameBuffer;
            },
            [&](Babylon::Graphics::FrameBuffer*) { ++released; }),
            std::runtime_error);
        EXPECT_EQ(acquired, 2u);
        EXPECT_EQ(released, acquired);
    });
}

TEST(CanvasReadback, EmptyFillDoesNotDuplicateUniformUploads)
{
    RunCanvasTest([](Napi::Env env) {
        auto& graphics = Babylon::Graphics::DeviceContext::GetFromJavaScript(env);
        auto scope = graphics.AcquireFrameCompletionScope();
        Napi::Eval(env, R"JS(
            const canvas = new _native.Canvas();
            canvas.width = canvas.height = 16;
            const context = canvas.getContext("2d");
            try {
                context.beginPath();
                context.fill();
                context.getImageData(0, 0, 16, 16);
                context.beginPath();
                context.moveTo(1, 1);
                context.lineTo(8, 8);
                context.fill();
                context.getImageData(0, 0, 16, 16);
            } finally {
                context.dispose();
                canvas.dispose();
            }
        )JS", "canvas-empty-fill.js");
    });
}

TEST(CanvasReadback, FilterBordersDoNotReuseClearPaletteColors)
{
#if defined(USE_NOOP_METAL_DEVICE) || defined(SKIP_RENDER_TESTS)
    GTEST_SKIP();
#else
    RunCanvasTest([](Napi::Env env) {
        auto& graphics = Babylon::Graphics::DeviceContext::GetFromJavaScript(env);
        auto scope = graphics.AcquireFrameCompletionScope();
        graphics.AcquireClearPaletteIndex({0.2f, 0.4f, 0.8f, 1.f});
        Napi::Eval(env, R"JS(
            const source = new _native.Canvas();
            const destination = new _native.Canvas();
            source.width = destination.width = 16;
            source.height = destination.height = 16;
            const sourceContext = source.getContext("2d");
            const destinationContext = destination.getContext("2d");
            try {
                sourceContext.fillStyle = "#ffffff";
                sourceContext.fillRect(4, 4, 8, 8);
                destinationContext.filter = "blur(2px)";
                destinationContext.drawImage(source, 0, 0);
                const pixels = destinationContext.getImageData(0, 0, 16, 16).data;
                const offset = (8 * 16 + 3) * 4;
                if (pixels[offset] !== pixels[offset + 1] || pixels[offset + 1] !== pixels[offset + 2] ||
                    pixels[offset + 3] === 0 || pixels[offset + 3] === 255) {
                    throw new Error("Canvas filter border inherited a framebuffer clear color");
                }
            } finally {
                sourceContext.dispose();
                destinationContext.dispose();
                source.dispose();
                destination.dispose();
            }
        )JS", "canvas-filter-border-palette.js");
    });
#endif
}

#ifdef HAS_NATIVE_IMAGE_LOADING
TEST(CanvasImages, SvgUsesBimgParserAndRgbaPixels)
{
    bx::DefaultAllocator allocator;
    constexpr std::string_view svg{R"(<svg xmlns="http://www.w3.org/2000/svg" width="4" height="2"><rect width="2" height="2" fill="red"/></svg>)"};
    const std::unique_ptr<bimg::ImageContainer, decltype(&bimg::imageFree)> image{
        bimg::imageParse(&allocator, svg.data(), static_cast<uint32_t>(svg.size())), bimg::imageFree};
    ASSERT_NE(image, nullptr);
    EXPECT_EQ(image->m_parser, bimg::ImageParser::Svg);
    EXPECT_EQ(image->m_format, bimg::TextureFormat::RGBA8);
    EXPECT_EQ(image->m_width, 4);
    EXPECT_EQ(image->m_height, 2);
    ASSERT_EQ(image->m_size, 32);
    EXPECT_TRUE(image->m_hasAlpha);
    const auto* pixels = static_cast<const uint8_t*>(image->m_data);
    EXPECT_EQ(pixels[0], 255);
    EXPECT_EQ(pixels[1], 0);
    EXPECT_EQ(pixels[2], 0);
    EXPECT_EQ(pixels[3], 255);
    EXPECT_EQ(pixels[15], 0);
}

TEST(CanvasImages, SvgUsesBimgDimensionPolicy)
{
    bx::DefaultAllocator allocator;
    struct Fixture
    {
        const char* dimensions;
        uint32_t width;
        uint32_t height;
    };
    for (const auto& fixture : std::array<Fixture, 4>{{
             {"width=\"4.25\" height=\"2.25\"", 4, 2},
             {"width=\"4.5\" height=\"2.5\"", 5, 3},
             {"width=\"64.0005\" height=\"64.0007\"", 64, 64},
             {"width=\"8192\" height=\"2\"", 4096, 1},
         }})
    {
        const std::string svg = std::string{"<svg xmlns=\"http://www.w3.org/2000/svg\" "} + fixture.dimensions + "></svg>";
        const std::unique_ptr<bimg::ImageContainer, decltype(&bimg::imageFree)> image{
            bimg::imageParse(&allocator, svg.data(), static_cast<uint32_t>(svg.size())), bimg::imageFree};
        ASSERT_NE(image, nullptr) << fixture.dimensions;
        EXPECT_EQ(image->m_parser, bimg::ImageParser::Svg);
        EXPECT_EQ(image->m_width, fixture.width);
        EXPECT_EQ(image->m_height, fixture.height);
    }
}

TEST(CanvasImages, SvgRejectsInvalidDimensions)
{
    bx::DefaultAllocator allocator;
    bx::Error error;
    constexpr std::string_view svg{R"(<svg xmlns="http://www.w3.org/2000/svg" width="0" height="2"></svg>)"};
    const std::unique_ptr<bimg::ImageContainer, decltype(&bimg::imageFree)> image{
        bimg::imageParse(&allocator, svg.data(), static_cast<uint32_t>(svg.size()), bimg::TextureFormat::Count, &error), bimg::imageFree};
    EXPECT_EQ(image, nullptr);
    EXPECT_FALSE(error.isOk());
}

TEST(CanvasImages, LutParsersAreDisabledByDefault)
{
    bx::DefaultAllocator allocator;

    constexpr std::array<std::string_view, 2> imageLuts{{
        "LUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n",
        "0 1023\n0 0 0\n1023 0 0\n0 1023 0\n1023 1023 0\n0 0 1023\n1023 0 1023\n0 1023 1023\n1023 1023 1023\n",
    }};
    for (const auto lut : imageLuts)
    {
        bx::Error error;
        const std::unique_ptr<bimg::ImageContainer, decltype(&bimg::imageFree)> image{
            bimg::imageParse(&allocator, lut.data(), static_cast<uint32_t>(lut.size()), bimg::TextureFormat::Count, &error),
            bimg::imageFree};
        EXPECT_EQ(image, nullptr);
        EXPECT_FALSE(error.isOk());
    }

    constexpr std::array<std::string_view, 2> colorLuts{{
        "CSPLUTV100\n",
        "<ProcessList></ProcessList>",
    }};
    for (const auto lut : colorLuts)
    {
        bx::Error error;
        const std::unique_ptr<bimg::LutContainer, decltype(&bimg::lutFree)> colorLut{
            bimg::lutParse(&allocator, lut.data(), static_cast<uint32_t>(lut.size()), &error), bimg::lutFree};
        EXPECT_EQ(colorLut, nullptr);
        EXPECT_FALSE(error.isOk());
    }
}
#endif

TEST(CanvasReadback, DrawImageRejectsArityAndNoOpGeometryBeforeReadbackOrUpload)
{
    RunCanvasTest([](Napi::Env env) {
        const auto constructor = Babylon::JsRuntime::NativeObject::GetFromJavaScript(env).Get("Canvas").As<Napi::Function>();
        const auto createCanvas = [&] {
            auto canvas = constructor.New({});
            canvas.Set("width", 8);
            canvas.Set("height", 8);
            canvas.Get("getContext").As<Napi::Function>().Call(canvas, {Napi::String::New(env, "2d")});
            return canvas;
        };
        auto source = createCanvas();
        auto destination = createCanvas();
        auto* sourceCanvas = Babylon::Polyfills::Internal::NativeCanvas::Unwrap(source);
        auto* destinationCanvas = Babylon::Polyfills::Internal::NativeCanvas::Unwrap(destination);
        auto context = destination.Get("_context").As<Napi::Object>();
        auto drawImage = context.Get("drawImage").As<Napi::Function>();

        auto bitmap = Napi::Object::New(env);
        bitmap.Set("width", 8);
        bitmap.Set("height", 8);
        bitmap.Set("format", 74);
        bitmap.Set("data", Napi::Uint8Array::New(env, 8 * 8 * 4));

        auto* params = nvgInternalParams(destinationCanvas->GetBoundContext()->GetNVGContext());
        const auto restore = [createTexture = params->renderCreateTexture](NVGparams* value) {
            value->renderCreateTexture = createTexture;
        };
        std::unique_ptr<NVGparams, decltype(restore)> restoreTextureCallback{params, restore};
        // A no-op must never reach an upload, even when texture allocation would fail.
        params->renderCreateTexture = [](void*, int, int, int, int, const unsigned char*) -> int {
            ADD_FAILURE() << "drawImage attempted a texture upload for an invalid or no-op call";
            return 0;
        };

        EXPECT_THROW(drawImage.Call(context, {}), Napi::Error);
        const std::vector<std::vector<double>> noOpArguments{
            {std::numeric_limits<double>::quiet_NaN(), 0},
            {0, std::numeric_limits<double>::infinity()},
            {0, 0, 0, 4},
            {0, 0, 4, 0},
            {0, 0, 0, 4, 0, 0, 4, 4},
            {0, 0, 4, 0, 0, 0, 4, 4},
            {20, 0, 4, 4, 0, 0, 4, 4},
            {0, 20, 4, 4, 0, 0, 4, 4},
            {0, 0, 1e300, 4},
            {0, 0, 1e-300, 4},
        };
        for (const auto& image : std::array<Napi::Object, 2>{source, bitmap})
        {
            EXPECT_THROW(drawImage.Call(context, {image, Napi::Number::New(env, 0)}), Napi::Error);
            for (const auto& numbers : noOpArguments)
            {
                std::vector<Napi::Value> args{image};
                for (const double number : numbers)
                {
                    args.push_back(Napi::Number::New(env, number));
                }
                EXPECT_NO_THROW(drawImage.Call(context, args));
            }
        }
        EXPECT_FALSE(sourceCanvas->HasFrameBuffer()) << "no-op drawImage must not flush/read the source";
        EXPECT_FALSE(destinationCanvas->HasFrameBuffer());
    });
}

TEST(CanvasColors, HslRoundsCssComponentsBeforeGpuRasterization)
{
    RunCanvasTest([](Napi::Env env) {
        const std::array<std::array<unsigned char, 3>, 16> expected{{
            {122, 31, 31}, {122, 65, 31}, {122, 99, 31}, {111, 122, 31},
            {77, 122, 31}, {42, 122, 31}, {31, 122, 54}, {31, 122, 88},
            {31, 122, 122}, {31, 88, 122}, {31, 54, 122}, {42, 31, 122},
            {77, 31, 122}, {111, 31, 122}, {122, 31, 99}, {122, 31, 65},
        }};
        for (size_t i = 0; i < expected.size(); ++i)
        {
            const auto color = Babylon::Polyfills::Internal::StringToColor(env,
                "hsl(" + std::to_string(i * 22.5) + ",60%,30%)");
            EXPECT_FLOAT_EQ(color.r, expected[i][0] / 255.f);
            EXPECT_FLOAT_EQ(color.g, expected[i][1] / 255.f);
            EXPECT_FLOAT_EQ(color.b, expected[i][2] / 255.f);
            EXPECT_FLOAT_EQ(color.a, 1.f);
        }
        const auto wrapped = Babylon::Polyfills::Internal::StringToColor(env, "hsla(-90,60%,30%,0.5)");
        EXPECT_FLOAT_EQ(wrapped.r, 77.f / 255.f);
        EXPECT_FLOAT_EQ(wrapped.g, 31.f / 255.f);
        EXPECT_FLOAT_EQ(wrapped.b, 122.f / 255.f);
        EXPECT_FLOAT_EQ(wrapped.a, 128.f / 255.f);
    });
}

TEST(CanvasReadback, UntouchedCanvasReadbackCreatesRenderTarget)
{
    RunCanvasTest([](Napi::Env env) {
        const auto constructor = Babylon::JsRuntime::NativeObject::GetFromJavaScript(env).Get("Canvas").As<Napi::Function>();
        for (const bool readImageData : {true, false})
        {
            auto canvas = constructor.New({});
            const auto blankPng = canvas.Get("toDataURL").As<Napi::Function>().Call(canvas, {}).As<Napi::String>().Utf8Value();
            auto context = canvas.Get("getContext").As<Napi::Function>().Call(canvas, {Napi::String::New(env, "2d")}).As<Napi::Object>();
            auto* nativeCanvas = Babylon::Polyfills::Internal::NativeCanvas::Unwrap(canvas);
            ASSERT_FALSE(nativeCanvas->HasFrameBuffer());

            if (readImageData)
            {
                const auto image = context.Get("getImageData").As<Napi::Function>().Call(context, {
                    Napi::Number::New(env, 0), Napi::Number::New(env, 0),
                    Napi::Number::New(env, 1), Napi::Number::New(env, 1)}).As<Napi::Object>();
                EXPECT_EQ(image.Get("width").As<Napi::Number>().Uint32Value(), 1u);
                EXPECT_EQ(image.Get("height").As<Napi::Number>().Uint32Value(), 1u);
                const auto pixels = image.Get("data").As<Napi::Uint8Array>();
                ASSERT_EQ(pixels.ElementLength(), 4u);
                for (size_t index = 0; index < pixels.ElementLength(); ++index)
                {
                    EXPECT_EQ(pixels[index], 0u);
                }
            }
            else
            {
                const auto png = canvas.Get("toDataURL").As<Napi::Function>().Call(canvas, {}).As<Napi::String>().Utf8Value();
                EXPECT_EQ(png.find("data:image/png;base64,iVBORw0KGgo"), 0u);
                EXPECT_EQ(png, blankPng);
            }
            EXPECT_TRUE(nativeCanvas->HasFrameBuffer());
        }
    });
}

TEST(CanvasReadback, CanvasTexturePreservesLegacyPremultipliedSource)
{
    RunCanvasTest([](Napi::Env env) {
        const auto constructor = Babylon::JsRuntime::NativeObject::GetFromJavaScript(env).Get("Canvas").As<Napi::Function>();
        auto canvas = constructor.New({});
        canvas.Set("width", 4);
        canvas.Set("height", 4);
        auto context = canvas.Get("getContext").As<Napi::Function>().Call(canvas, {Napi::String::New(env, "2d")}).As<Napi::Object>();
        auto getTexture = canvas.Get("getCanvasTexture").As<Napi::Function>();
        auto* nativeCanvas = Babylon::Polyfills::Internal::NativeCanvas::Unwrap(canvas);
        const auto unflushed = getTexture.Call(canvas, {}).As<Napi::Pointer<Babylon::Graphics::Texture>>().Get()->Handle();
        EXPECT_TRUE(nativeCanvas->HasFrameBuffer());
        context.Get("flush").As<Napi::Function>().Call(context, {});
        const auto source = bgfx::getTexture(nativeCanvas->GetFrameBuffer().Handle());
        EXPECT_EQ(unflushed.idx, source.idx);
        for (const std::vector<Napi::Value>& arguments : std::vector<std::vector<Napi::Value>>{
                 {}, {env.Undefined()}, {Napi::Boolean::New(env, true)}})
        {
            auto* texture = getTexture.Call(canvas, arguments).As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
            EXPECT_EQ(texture->Handle().idx, source.idx);
        }
        auto* straight = getTexture.Call(canvas, {Napi::Boolean::New(env, false)}).As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
        EXPECT_NE(straight->Handle().idx, source.idx);
        EXPECT_EQ(straight->Width(), 4u);
        EXPECT_EQ(straight->Height(), 4u);
        EXPECT_EQ(bgfx::getTexture(nativeCanvas->GetFrameBuffer().Handle()).idx, source.idx);
    });
}

TEST(CanvasReadback, QueuedRepresentationsPreservePixelsAndMips)
{
#if defined(USE_NOOP_METAL_DEVICE) || defined(SKIP_RENDER_TESTS)
    GTEST_SKIP();
#else
    RunCanvasTest([](Napi::Env env) {
        auto canvas = Babylon::JsRuntime::NativeObject::GetFromJavaScript(env).Get("Canvas").As<Napi::Function>().New({});
        canvas.Set("width", 4);
        canvas.Set("height", 4);
        auto context = canvas.Get("getContext").As<Napi::Function>().Call(canvas, {Napi::String::New(env, "2d")}).As<Napi::Object>();
        context.Set("fillStyle", "rgba(200, 100, 50, 0.5)");
        context.Get("fillRect").As<Napi::Function>().Call(context, {
            Napi::Number::New(env, 0), Napi::Number::New(env, 0), Napi::Number::New(env, 4), Napi::Number::New(env, 4)});
        context.Get("flush").As<Napi::Function>().Call(context, {});
        auto& graphics = Babylon::Graphics::DeviceContext::GetFromJavaScript(env);
        auto pixels = std::make_shared<std::array<uint8_t, 16 * 4 * 4>>();
        auto completed = std::make_shared<std::promise<void>>();
        auto future = completed->get_future();
        {
            auto frameScope = graphics.AcquireFrameCompletionScope();
            const auto getTexture = canvas.Get("getCanvasTexture").As<Napi::Function>();
            std::array<Babylon::Graphics::Texture*, 3> textures{};
            for (size_t i = 0; i < textures.size(); ++i)
            {
                textures[i] = getTexture.Call(canvas, {Napi::Boolean::New(env, i == 2), Napi::Boolean::New(env, i != 0)})
                                  .As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
            }
            auto readback = std::make_shared<Babylon::Graphics::Texture>(graphics);
            readback->Create2D(16, 4, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
            for (uint16_t i = 0; i < 5; ++i)
            {
                const uint8_t mip = i < 3 ? 0 : 1;
                const uint16_t size = 4 >> mip;
                const uint16_t x = i < 3 ? i * 4 : 12 + (i - 3) * 2;
                bgfx::TextureRegion source{};
                source.init(textures[i < 3 ? i : i - 2]->Handle(), 0, 0, size, size);
                source.mip = mip;
                bgfx::TextureRegion destination{};
                destination.init(readback->Handle(), x, 0, size, size);
                graphics.GetActiveEncoder()->blit(graphics.AcquireNewViewId(), destination, source);
            }
            graphics.ReadTextureAsync(readback->Handle(), gsl::make_span(*pixels))
                .then(arcana::inline_scheduler, arcana::cancellation::none(),
                    [readback, pixels, completed](arcana::expected<void, std::exception_ptr> result) {
                        readback->Dispose();
                        if (result.has_error())
                        {
                            completed->set_exception(result.error());
                        }
                        else
                        {
                            completed->set_value();
                        }
                    });
        }
        ASSERT_EQ(future.wait_for(std::chrono::seconds{30}), std::future_status::ready);
        ASSERT_NO_THROW(future.get());
        for (size_t i = 0; i < 5; ++i)
        {
            SCOPED_TRACE(i);
            const size_t size = i < 3 ? 4 : 2;
            const size_t offsetX = i < 3 ? i * 4 : 12 + (i - 3) * 2;
            const bool premultiplied = i == 2 || i == 4;
            for (size_t y = 0; y < size; ++y)
            {
                for (size_t x = 0; x < size; ++x)
                {
                    const size_t offset = (y * 16 + offsetX + x) * 4;
                    EXPECT_NEAR((*pixels)[offset], premultiplied ? 100 : 200, 2);
                    EXPECT_NEAR((*pixels)[offset + 1], premultiplied ? 50 : 100, 2);
                    EXPECT_NEAR((*pixels)[offset + 2], premultiplied ? 25 : 50, 2);
                    EXPECT_NEAR((*pixels)[offset + 3], 128, 1);
                }
            }
        }
    });
#endif
}

TEST(CanvasReadback, CanvasTextureHonorsInvertY)
{
#if defined(USE_NOOP_METAL_DEVICE) || defined(SKIP_RENDER_TESTS)
    GTEST_SKIP();
#else
    RunCanvasTest([](Napi::Env env) {
        auto canvas = Babylon::JsRuntime::NativeObject::GetFromJavaScript(env).Get("Canvas").As<Napi::Function>().New({});
        canvas.Set("width", 4);
        canvas.Set("height", 4);
        auto context = canvas.Get("getContext").As<Napi::Function>().Call(canvas, {Napi::String::New(env, "2d")}).As<Napi::Object>();
        // Semi-transparent, so premultiplied and straight-alpha representations differ.
        context.Set("fillStyle", "rgba(255, 0, 0, 0.5)");
        context.Get("fillRect").As<Napi::Function>().Call(context, {
            Napi::Number::New(env, 0), Napi::Number::New(env, 0), Napi::Number::New(env, 4), Napi::Number::New(env, 1)});
        context.Get("flush").As<Napi::Function>().Call(context, {});
        auto* nativeCanvas = Babylon::Polyfills::Internal::NativeCanvas::Unwrap(canvas);
        const auto source = bgfx::getTexture(nativeCanvas->GetFrameBuffer().Handle());
        auto& graphics = Babylon::Graphics::DeviceContext::GetFromJavaScript(env);

        struct Representation
        {
            bool PremulAlpha;
            bool InvertY;
        };
        constexpr std::array<Representation, 4> representations{{{true, true}, {true, false}, {false, true}, {false, false}}};
        constexpr uint16_t readbackWidth = 4 * representations.size();
        auto pixels = std::make_shared<std::array<uint8_t, readbackWidth * 4 * 4>>();
        auto completed = std::make_shared<std::promise<void>>();
        auto future = completed->get_future();
        {
            // Every representation is requested and copied within one frame, so their queued
            // conversions are only correct if each has its own target.
            auto frameScope = graphics.AcquireFrameCompletionScope();
            const auto getTexture = canvas.Get("getCanvasTexture").As<Napi::Function>();
            std::array<Babylon::Graphics::Texture*, representations.size()> textures{};
            for (size_t i = 0; i < representations.size(); ++i)
            {
                textures[i] = getTexture.Call(canvas, {Napi::Boolean::New(env, representations[i].PremulAlpha), Napi::Boolean::New(env, false),
                                                          Napi::Boolean::New(env, representations[i].InvertY)})
                                  .As<Napi::Pointer<Babylon::Graphics::Texture>>().Get();
                if (i == 0)
                {
                    EXPECT_EQ(textures[i]->Handle().idx, source.idx);
                }
                else
                {
                    EXPECT_NE(textures[i]->Handle().idx, source.idx);
                }
            }
            auto readback = std::make_shared<Babylon::Graphics::Texture>(graphics);
            readback->Create2D(readbackWidth, 4, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
            for (uint16_t i = 0; i < textures.size(); ++i)
            {
                bgfx::TextureRegion sourceRegion{};
                sourceRegion.init(textures[i]->Handle(), 0, 0, 4, 4);
                bgfx::TextureRegion destination{};
                destination.init(readback->Handle(), i * 4, 0, 4, 4);
                graphics.GetActiveEncoder()->blit(graphics.AcquireNewViewId(), destination, sourceRegion);
            }
            graphics.ReadTextureAsync(readback->Handle(), gsl::make_span(*pixels))
                .then(arcana::inline_scheduler, arcana::cancellation::none(),
                    [readback, pixels, completed](arcana::expected<void, std::exception_ptr> result) {
                        readback->Dispose();
                        if (result.has_error())
                        {
                            completed->set_exception(result.error());
                        }
                        else
                        {
                            completed->set_value();
                        }
                    });
        }
        ASSERT_EQ(future.wait_for(std::chrono::seconds{30}), std::future_status::ready);
        ASSERT_NO_THROW(future.get());

        // The raw texture's filled row is the reference for invertY=true; invertY=false mirrors it.
        size_t uprightRow = 4;
        for (size_t y = 0; y < 4; ++y)
        {
            if ((*pixels)[(y * readbackWidth) * 4 + 3] > 64)
            {
                EXPECT_EQ(uprightRow, 4u) << "more than one filled row";
                uprightRow = y;
            }
        }
        ASSERT_LT(uprightRow, 4u);
        for (size_t i = 0; i < representations.size(); ++i)
        {
            SCOPED_TRACE(i);
            const size_t filledRow = representations[i].InvertY ? uprightRow : 3 - uprightRow;
            for (size_t y = 0; y < 4; ++y)
            {
                SCOPED_TRACE(y);
                for (size_t x = 0; x < 4; ++x)
                {
                    const size_t offset = (y * readbackWidth + i * 4 + x) * 4;
                    if (y == filledRow)
                    {
                        const int alpha = (*pixels)[(uprightRow * readbackWidth + x) * 4 + 3];
                        ASSERT_LT(alpha, 255);
                        // Straight alpha restores full red; premultiplied red equals the coverage alpha.
                        EXPECT_NEAR((*pixels)[offset + 3], alpha, 1);
                        EXPECT_NEAR((*pixels)[offset], representations[i].PremulAlpha ? alpha : 255, 2);
                    }
                    else
                    {
                        EXPECT_EQ((*pixels)[offset + 3], 0);
                    }
                }
            }
        }
    });
#endif
}

TEST(CanvasReadback, EncodesPngWithoutInputImageLoading)
{
    RunCanvasTest([](Napi::Env env) {
        const auto constructor = Babylon::JsRuntime::NativeObject::GetFromJavaScript(env).Get("Canvas").As<Napi::Function>();
        auto canvas = constructor.New({});
        canvas.Set("width", 2);
        canvas.Set("height", 2);
        auto toDataURL = canvas.Get("toDataURL").As<Napi::Function>();
        for (const char* mime : {"", "image/png", "IMAGE/PNG", "image/jpeg"})
        {
            const auto url = toDataURL.Call(canvas, {Napi::String::New(env, mime)}).As<Napi::String>().Utf8Value();
            EXPECT_EQ(url.find("data:image/png;base64,iVBORw0KGgo"), 0u);
            EXPECT_GT(url.size(), 32u);
        }
    });
}

TEST(CanvasReadback, DefaultFontUsesSpec10PxBeforeFontAssignment)
{
    const auto fontPath = GetExecutableDirectory() / "Assets" / "droidsans.ttf";
    std::ifstream file{fontPath, std::ios::binary};
    ASSERT_TRUE(file.is_open()) << "Failed to open packaged test font: " << fontPath.string();
    const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
    ASSERT_FALSE(bytes.empty());

    RunCanvasTest([&](Napi::Env env) {
        const auto resetFonts = gsl::finally([] {
            Babylon::Polyfills::Internal::NativeCanvas::fontsInfos.clear();
        });
        Babylon::Polyfills::Internal::NativeCanvas::fontsInfos.clear();

        auto canvasCtor = Babylon::JsRuntime::NativeObject::GetFromJavaScript(env).Get("Canvas").As<Napi::Function>();
        auto arrayBuffer = Napi::ArrayBuffer::New(env, bytes.size());
        std::copy(bytes.begin(), bytes.end(), static_cast<uint8_t*>(arrayBuffer.Data()));
        canvasCtor.Get("loadTTF").As<Napi::Function>().Call(canvasCtor, {Napi::String::New(env, "DroidSans"), arrayBuffer});

        auto canvas = canvasCtor.New({});
        canvas.Set("width", 128);
        canvas.Set("height", 64);
        auto ctx = canvas.Get("getContext").As<Napi::Function>().Call(canvas, {Napi::String::New(env, "2d")}).As<Napi::Object>();
        auto measureWidth = [&](const char* text) {
            return ctx.Get("measureText").As<Napi::Function>().Call(ctx, {Napi::String::New(env, text)}).As<Napi::Object>()
                .Get("width").As<Napi::Number>().FloatValue();
        };

        // Fresh context defaults to 10px even before ctx.font is assigned (not NanoVG's 16px default).
        EXPECT_EQ(ctx.Get("font").As<Napi::String>().Utf8Value(), "10px \"sans-serif\"");
        const float defaultWidth = measureWidth("Start Story");
        EXPECT_GT(defaultWidth, 0.f);

        ctx.Set("font", Napi::String::New(env, "20px DroidSans"));
        const float width20 = measureWidth("Start Story");
        EXPECT_GT(width20 / defaultWidth, 1.75f);
        EXPECT_LT(width20 / defaultWidth, 2.25f);
    });
}
