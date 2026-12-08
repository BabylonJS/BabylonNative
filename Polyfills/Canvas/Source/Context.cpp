#include <bx/math.h>
#include <arcana/threading/task.h>
#include <map>
#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <regex>
#include <stdexcept>

#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#endif

#include "nanovg/nanovg.h"
#include "nanovg/nanovg_babylon.h"

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif

#include "stb/stb_truetype.h"

#include "Canvas.h"
#include "CanvasConstants.h"
#include "Context.h"
#include "MeasureText.h"
#include "Image.h"
#include "ImageData.h"
#include "Path2D.h"
#include "Colors.h"
#include "LineCaps.h"
#include "Gradient.h"
#include "RoundRectUtils.h"
#ifdef __ANDROID__
#include "AndroidDefaultFont.h"
#endif

#ifdef BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES
#include <bimg/bimg.h>
#endif

namespace Babylon::Polyfills::Internal
{
    static constexpr auto JS_CONTEXT_CONSTRUCTOR_NAME = "Context";

    struct Context::ClipMask
    {
        NVGclipMask mask;
        int image{};
    };

    namespace
    {
        constexpr auto NONZERO_FILL_RULE = "nonzero";
        constexpr auto EVENODD_FILL_RULE = "evenodd";
        constexpr size_t PUT_IMAGE_DATA_REQUIRED_ARGUMENT_COUNT = 3;
        constexpr size_t PUT_IMAGE_DATA_DIRTY_RECT_ARGUMENT_COUNT = 7;
        constexpr size_t DRAW_IMAGE_POSITION_ARGUMENT_COUNT = 3;
        constexpr size_t DRAW_IMAGE_SIZE_ARGUMENT_COUNT = 5;
        constexpr size_t DRAW_IMAGE_CROP_ARGUMENT_COUNT = 9;
        constexpr size_t DRAW_IMAGE_COORDINATE_COUNT = DRAW_IMAGE_CROP_ARGUMENT_COUNT - 1;
        constexpr size_t DRAW_IMAGE_POSITION_COORDINATE_COUNT = DRAW_IMAGE_POSITION_ARGUMENT_COUNT - 1;
        constexpr size_t DRAW_IMAGE_SIZE_COORDINATE_COUNT = DRAW_IMAGE_SIZE_ARGUMENT_COUNT - 1;
        constexpr size_t ARC_COUNTERCLOCKWISE_ARGUMENT_COUNT = 6;
        constexpr size_t CREATE_IMAGE_DATA_DIMENSION_ARGUMENT_COUNT = 2;
        constexpr size_t GET_IMAGE_DATA_REQUIRED_ARGUMENT_COUNT = 4;
        constexpr size_t TRANSFORM_COMPONENT_COUNT = 6;
        constexpr uint32_t READBACK_RESERVED_VIEW_COUNT = 1;
        constexpr float FALLBACK_GLYPH_ADVANCE_EM = 0.55f;
        constexpr float FALLBACK_ASCENT_EM = 0.75f;
        constexpr float FALLBACK_DESCENT_EM = 0.25f;

        class ScopedPath
        {
        public:
            explicit ScopedPath(NVGcontext* context) : m_context{context}
            {
                nvgSavePath(m_context, m_path);
                nvgBeginPath(m_context);
            }
            ~ScopedPath()
            {
                nvgRestorePath(m_context, m_path);
            }
            ScopedPath(const ScopedPath&) = delete;
            ScopedPath& operator=(const ScopedPath&) = delete;

        private:
            NVGcontext* m_context;
            NVGsavedPath m_path;
        };

        // True only for a finite, non-negative integer that fits in a uint32_t. Used where a
        // dimension arrives from a duck-typed object and so has not been through WebIDL's
        // unsigned long conversion; Uint32Value() would silently wrap -1 into 4294967295.
        bool IsValidExtent(double value)
        {
            return std::isfinite(value) &&
                value >= 0.0 &&
                value <= static_cast<double>(std::numeric_limits<uint32_t>::max()) &&
                value == std::trunc(value);
        }

        void ValidateFillRule(Napi::Env env, const Napi::Value& value)
        {
            const auto fillRule = value.ToString().Utf8Value();
            if (fillRule != NONZERO_FILL_RULE && fillRule != EVENODD_FILL_RULE)
            {
                throw Napi::TypeError::New(env, "Context2D.fill: the fill rule must be \"nonzero\" or \"evenodd\".");
            }
        }
    }

    void Context::Initialize(Napi::Env env)
    {
        Napi::HandleScope scope{env};

        Napi::Function func = DefineClass(
            env,
            JS_CONTEXT_CONSTRUCTOR_NAME,
            {
                InstanceMethod("clearRect", &Context::ClearRect),
                InstanceMethod("save", &Context::Save),
                InstanceMethod("restore", &Context::Restore),
                InstanceMethod("fillRect", &Context::FillRect),
                InstanceMethod("scale", &Context::Scale),
                InstanceMethod("rotate", &Context::Rotate),
                InstanceMethod("translate", &Context::Translate),
                InstanceMethod("strokeRect", &Context::StrokeRect),
                InstanceMethod("rect", &Context::Rect),
                InstanceMethod("roundRect", &Context::RoundRect),
                InstanceMethod("clip", &Context::Clip),
                InstanceMethod("putImageData", &Context::PutImageData),
                InstanceMethod("arc", &Context::Arc),
                InstanceMethod("beginPath", &Context::BeginPath),
                InstanceMethod("closePath", &Context::ClosePath),
                InstanceMethod("moveTo", &Context::MoveTo),
                InstanceMethod("lineTo", &Context::LineTo),
                InstanceMethod("quadraticCurveTo", &Context::QuadraticCurveTo),
                InstanceMethod("measureText", &Context::MeasureText),
                InstanceMethod("stroke", &Context::Stroke),
                InstanceMethod("fill", &Context::Fill),
                InstanceMethod("drawImage", &Context::DrawImage),
                InstanceMethod("getImageData", &Context::GetImageData),
                InstanceMethod("createImageData", &Context::CreateImageData),
                InstanceMethod("setLineDash", &Context::SetLineDash),
                InstanceMethod("getLineDash", &Context::GetLineDash),
                InstanceMethod("fillText", &Context::FillText),
                InstanceMethod("strokeText", &Context::StrokeText),
                InstanceMethod("createLinearGradient", &Context::CreateLinearGradient),
                InstanceMethod("createRadialGradient", &Context::CreateRadialGradient),
                InstanceMethod("getTransform", &Context::GetTransform),
                InstanceMethod("setTransform", &Context::SetTransform),
                InstanceMethod("transform", &Context::Transform),
                InstanceMethod("dispose", &Context::Dispose),
                InstanceMethod("flush", &Context::Flush),
                InstanceAccessor("lineCap", &Context::GetLineCap, &Context::SetLineCap),
                InstanceAccessor("lineJoin", &Context::GetLineJoin, &Context::SetLineJoin),
                InstanceAccessor("miterLimit", &Context::GetMiterLimit, &Context::SetMiterLimit),
                InstanceAccessor("filter", &Context::GetFilter, &Context::SetFilter),
                InstanceAccessor("direction", &Context::GetDirection, &Context::SetDirection),
                InstanceAccessor("font", &Context::GetFont, &Context::SetFont),
                InstanceAccessor("letterSpacing", &Context::GetLetterSpacing, &Context::SetLetterSpacing),
                InstanceAccessor("strokeStyle", &Context::GetStrokeStyle, &Context::SetStrokeStyle),
                InstanceAccessor("fillStyle", &Context::GetFillStyle, &Context::SetFillStyle),
                InstanceAccessor("globalAlpha", &Context::GetGlobalAlpha, &Context::SetGlobalAlpha),
                InstanceAccessor("shadowColor", &Context::GetShadowColor, &Context::SetShadowColor),
                InstanceAccessor("shadowBlur", &Context::GetShadowBlur, &Context::SetShadowBlur),
                InstanceAccessor("shadowOffsetX", &Context::GetShadowOffsetX, &Context::SetShadowOffsetX),
                InstanceAccessor("shadowOffsetY", &Context::GetShadowOffsetY, &Context::SetShadowOffsetY),
                InstanceAccessor("lineWidth", &Context::GetLineWidth, &Context::SetLineWidth),
            });
        JsRuntime::NativeObject::GetFromJavaScript(env).Set(JS_CONTEXT_CONSTRUCTOR_NAME, func);
    }

    Napi::Value Context::CreateInstance(Napi::Env env, Napi::Value canvas)
    {
        auto func = JsRuntime::NativeObject::GetFromJavaScript(env).Get(JS_CONTEXT_CONSTRUCTOR_NAME).As<Napi::Function>();
        return func.New({canvas});
    }

    Context::Context(const Napi::CallbackInfo& info)
        : Napi::ObjectWrap<Context>{info}
        , m_canvas{NativeCanvas::Unwrap(info[0].As<Napi::Object>())}
        , m_nvg{std::make_shared<NVGcontext*>(nvgCreate(1))}
        , m_graphicsContext{m_canvas->GetGraphicsContext()}
        , m_cancellationSource{std::make_shared<arcana::cancellation_source>()}
        , m_runtimeScheduler{Babylon::JsRuntime::GetFromJavaScript(info.Env())}
        , Polyfills::Canvas::Impl::MonitoredResource{Polyfills::Canvas::Impl::GetFromJavaScript(info.Env())}
    {
        info.This().ToObject().Set("canvas", info[0]);
    }

    Context::~Context()
    {
        if (m_canvas != nullptr && m_canvas->GetBoundContext() == this)
        {
            m_canvas->SetBoundContext(nullptr);
        }
        m_canvas = nullptr;
        Dispose();
        m_cancellationSource->cancel();
    }

    void Context::DetachCanvas()
    {
        m_canvas = nullptr;
    }

    void Context::Dispose(const Napi::CallbackInfo&)
    {
        Dispose();
    }

    void Context::FlushGraphicResources()
    {
        Dispose();
    }

    void Context::Dispose()
    {
        if (m_nvg)
        {
            ReleaseImagesAfterFlush();
            for (auto& image : m_nvgImageIndices)
            {
                nvgDeleteImage(*m_nvg, image.second.index);
            }
            nvgDelete(*m_nvg);
            m_nvg = nullptr;
        }
    }

    void Context::BindStyle(const Napi::CallbackInfo& info, const Style& style, bool stroke)
    {
        if (std::holds_alternative<std::string>(style))
        {
            const auto& value = std::get<std::string>(style);
            const auto color = value.empty()
                ? (stroke
                    ? nvgRGBA(0, 0, 0, CanvasConstants::COLOR_CHANNEL_MAX)
                    : nvgRGBA(
                        CanvasConstants::COLOR_CHANNEL_MAX,
                        CanvasConstants::COLOR_CHANNEL_MAX,
                        CanvasConstants::COLOR_CHANNEL_MAX,
                        CanvasConstants::COLOR_CHANNEL_MAX))
                : StringToColor(info.Env(), value);
            if (stroke)
            {
                nvgStrokeColor(*m_nvg, color);
            }
            else
            {
                nvgFillColor(*m_nvg, color);
            }
            return;
        }

        if (std::holds_alternative<GradientStyle>(style))
        {
            CanvasGradient* gradient = CanvasGradient::TryUnwrap(info.Env(), std::get<GradientStyle>(style)->Value());
            if (gradient == nullptr)
            {
                throw Napi::TypeError::New(info.Env(), stroke
                    ? "strokeStyle must be a string or CanvasGradient."
                    : "fillStyle must be a string or CanvasGradient.");
            }
            if (stroke)
            {
                nvgStrokePaint(*m_nvg, gradient->Paint());
            }
            else
            {
                nvgFillPaint(*m_nvg, gradient->Paint());
            }
            return;
        }

        throw Napi::TypeError::New(info.Env(), stroke
            ? "strokeStyle must be a string or CanvasGradient."
            : "fillStyle must be a string or CanvasGradient.");
    }

    void Context::BindFillStyle(const Napi::CallbackInfo& info)
    {
        BindStyle(info, m_state.fillStyle, false);
    }

    void Context::BindStrokeStyle(const Napi::CallbackInfo& info)
    {
        BindStyle(info, m_state.strokeStyle, true);
    }

    void Context::SetFilterStack()
    {
        if (!m_state.filter.empty())
        {
            nanovg_filterstack filterStack;
            filterStack.ParseString(m_state.filter);
            nvgFilterStack(*m_nvg, filterStack);
        }
    }

    void Context::FillRect(const Napi::CallbackInfo& info)
    {
        auto left = info[0].As<Napi::Number>().FloatValue();
        auto top = info[1].As<Napi::Number>().FloatValue();
        auto width = info[2].As<Napi::Number>().FloatValue();
        auto height = info[3].As<Napi::Number>().FloatValue();

        ScopedPath temporaryPath{*m_nvg};

        nvgRect(*m_nvg, left, top, width, height);

        BindFillStyle(info);

        SetFilterStack();
        nvgFill(*m_nvg);
    }

    Napi::Value Context::GetStyle(const Style& style)
    {
        if (std::holds_alternative<std::string>(style))
        {
            return Napi::Value::From(Env(), std::get<std::string>(style));
        }
        return std::get<GradientStyle>(style)->Value();
    }

    void Context::SetStyle(const Napi::CallbackInfo& info, const Napi::Value& value, Style& style, bool stroke)
    {
        if (value.IsString())
        {
            auto string = value.As<Napi::String>().Utf8Value();
            const auto color = StringToColor(info.Env(), string);
            style = string;
            if (stroke)
            {
                nvgStrokeColor(*m_nvg, color);
            }
            else
            {
                nvgFillColor(*m_nvg, color);
            }
        }
        else if (CanvasGradient::IsInstance(info.Env(), value))
        {
            style = std::make_shared<Napi::ObjectReference>(Napi::Persistent(value.As<Napi::Object>()));
        }
    }

    Napi::Value Context::GetFillStyle(const Napi::CallbackInfo&)
    {
        return GetStyle(m_state.fillStyle);
    }

    void Context::SetFillStyle(const Napi::CallbackInfo& info, const Napi::Value& value)
    {
        SetStyle(info, value, m_state.fillStyle, false);
    }

    Napi::Value Context::GetStrokeStyle(const Napi::CallbackInfo&)
    {
        return GetStyle(m_state.strokeStyle);
    }

    void Context::SetStrokeStyle(const Napi::CallbackInfo& info, const Napi::Value& value)
    {
        SetStyle(info, value, m_state.strokeStyle, true);
    }

    Napi::Value Context::GetLineWidth(const Napi::CallbackInfo&)
    {
        return Napi::Value::From(Env(), m_state.lineWidth);
    }

    void Context::SetLineWidth(const Napi::CallbackInfo&, const Napi::Value& value)
    {
        m_state.lineWidth = value.As<Napi::Number>().FloatValue();
        nvgStrokeWidth(*m_nvg, m_state.lineWidth);
    }

    void Context::Fill(const Napi::CallbackInfo& info)
    {
        SetFilterStack();

        // TODO: handle fillRule: nonzero, evenodd
        // fill(path?, fillRule?) — distinguish Path2D from the string-converted enum overload.
        const NativeCanvasPath2D* path = nullptr;
        if (info.Length() >= 1 && !info[0].IsUndefined())
        {
            path = NativeCanvasPath2D::TryUnwrap(info.Env(), info[0]);
            if (path == nullptr)
            {
                ValidateFillRule(info.Env(), info[0]);
            }
        }
        if (path != nullptr && info.Length() >= 2 && !info[1].IsUndefined())
        {
            ValidateFillRule(info.Env(), info[1]);
        }

        std::optional<ScopedPath> temporaryPath;
        if (path != nullptr)
        {
            temporaryPath.emplace(*m_nvg);
            PlayPath2D(path);
        }

        // Bind the current fillStyle here rather than relying on the nvg state SetFillStyle
        // leaves behind: assigning a gradient only records the pointer (the paint has to be
        // rebuilt per draw), and nvgRestore can pop a color set after the last assignment.
        BindFillStyle(info);

        nvgFill(*m_nvg);
    }

    void Context::Save(const Napi::CallbackInfo&)
    {
        nvgSave(*m_nvg);
        // Track the wrapper-side drawing state alongside the nvg state stack so that
        // ctx.restore() correctly rewinds it — otherwise FillText/BindFillStyle would re-bind
        // a stale color from after a fillStyle change that nvg has since popped, and every
        // attribute getter would keep reporting its post-save() value.
        m_savedStates.push_back(m_state);
    }

    void Context::Restore(const Napi::CallbackInfo&)
    {
        nvgRestore(*m_nvg);
        if (!m_savedStates.empty())
        {
            m_state = std::move(m_savedStates.back());
            m_savedStates.pop_back();
        }
    }

    void Context::ClearRect(const Napi::CallbackInfo& info)
    {
        const float x = info[0].As<Napi::Number>().FloatValue();
        const float y = info[1].As<Napi::Number>().FloatValue();
        const float width = info[2].As<Napi::Number>().FloatValue();
        const float height = info[3].As<Napi::Number>().FloatValue();

        nvgSave(*m_nvg);
        // NanoVG's clip is shader coverage, so COPY would erase even outside the clip.
        nvgGlobalCompositeOperation(*m_nvg, NVG_DESTINATION_OUT);
        nvgGlobalAlpha(*m_nvg, 1.f);
        nanovg_filterstack clearFilters;
        nvgFilterStack(*m_nvg, clearFilters);

        ScopedPath temporaryPath{*m_nvg};

        nvgRect(*m_nvg, x, y, width, height);

        nvgClosePath(*m_nvg);

        nvgFillColor(*m_nvg, nvgRGBA(0, 0, 0, CanvasConstants::COLOR_CHANNEL_MAX));
        nvgFill(*m_nvg);
        nvgRestore(*m_nvg);
    }

    void Context::Translate(const Napi::CallbackInfo& info)
    {
        const auto x = info[0].As<Napi::Number>().FloatValue();
        const auto y = info[1].As<Napi::Number>().FloatValue();
        nvgTranslate(*m_nvg, x, y);
    }

    void Context::Rotate(const Napi::CallbackInfo& info)
    {
        const auto angle = info[0].As<Napi::Number>().FloatValue();
        nvgRotate(*m_nvg, angle);
    }

    void Context::Scale(const Napi::CallbackInfo& info)
    {
        const auto x = info[0].As<Napi::Number>().FloatValue();
        const auto y = info[1].As<Napi::Number>().FloatValue();
        nvgScale(*m_nvg, x, y);
    }

    void Context::BeginPath(const Napi::CallbackInfo&)
    {
        ResetPathState();
    }

    void Context::ResetPathState()
    {
        m_pathHasNonRect = false;
        m_pathRectangleCount = 0;
        nvgBeginPath(*m_nvg);
    }

    void Context::ClosePath(const Napi::CallbackInfo&)
    {
        nvgClosePath(*m_nvg);
    }

    void Context::Rect(const Napi::CallbackInfo& info)
    {
        const auto left = info[0].As<Napi::Number>().FloatValue();
        const auto top = info[1].As<Napi::Number>().FloatValue();
        const auto width = info[2].As<Napi::Number>().FloatValue();
        const auto height = info[3].As<Napi::Number>().FloatValue();

        nvgRect(*m_nvg, left, top, width, height);
        m_rectangleClipping = {left, top, width, height};
        ++m_pathRectangleCount;
    }

    void Context::RoundRect(const Napi::CallbackInfo& info)
    {
        const auto x = info[0].As<Napi::Number>().FloatValue();
        const auto y = info[1].As<Napi::Number>().FloatValue();
        const auto width = info[2].As<Napi::Number>().FloatValue();
        const auto height = info[3].As<Napi::Number>().FloatValue();
        const auto radii = ParseRoundRectRadii(info.Env(), info[4]);
        switch (radii.type)
        {
            case RoundRectRadiiType::Uniform:
                nvgRoundedRect(*m_nvg, x, y, width, height, radii.values[0]);
                break;
            case RoundRectRadiiType::Varying:
                nvgRoundedRectVarying(*m_nvg, x, y, width, height,
                    radii.values[0], radii.values[1], radii.values[2], radii.values[3]);
                break;
            case RoundRectRadiiType::Elliptic:
                nvgRoundedRectElliptic(*m_nvg, x, y, width, height,
                    radii.values[0], radii.values[1], radii.values[2], radii.values[3],
                    radii.values[4], radii.values[5], radii.values[6], radii.values[7]);
                break;
        }

        m_rectangleClipping = {x, y, width, height};

        m_pathHasNonRect = true;
    }

    void Context::Clip(const Napi::CallbackInfo& info)
    {
        const auto* path = info.Length() > 0 ? NativeCanvasPath2D::TryUnwrap(info.Env(), info[0]) : nullptr;
        const auto ruleIndex = path != nullptr ? 1u : 0u;
        const auto rule = info.Length() > ruleIndex && !info[ruleIndex].IsUndefined() ? info[ruleIndex].ToString().Utf8Value() : NONZERO_FILL_RULE;
        if (rule != NONZERO_FILL_RULE && rule != EVENODD_FILL_RULE)
        {
            throw Napi::TypeError::New(info.Env(), "Context2D.clip: expected nonzero or evenodd fill rule.");
        }
        std::optional<ScopedPath> temporaryPath;
        if (path != nullptr)
        {
            temporaryPath.emplace(*m_nvg);
            PlayPath2D(path);
        }
        if (path != nullptr || m_pathHasNonRect || m_pathRectangleCount != 1 ||
            m_rectangleClipping.width == 0 || m_rectangleClipping.height == 0)
        {
            auto clip = std::make_shared<ClipMask>();
            nvgRasterizeClip(*m_nvg, m_canvas->GetWidth(), m_canvas->GetHeight(), rule == EVENODD_FILL_RULE, clip->mask);
            auto& mask = clip->mask;
            if (m_state.clipMask)
            {
                const auto& parent = m_state.clipMask->mask;
                for (int y = 0; y < mask.height; ++y)
                {
                    for (int x = 0; x < mask.width; ++x)
                    {
                        const auto px = mask.x + x - parent.x, py = mask.y + y - parent.y;
                        const auto alpha = px >= 0 && py >= 0 && px < parent.width && py < parent.height
                            ? parent.rgba[(size_t(py) * parent.width + px) * CanvasConstants::RGBA_CHANNEL_COUNT + CanvasConstants::ALPHA_CHANNEL_INDEX] : 0;
                        auto& value = mask.rgba[(size_t(y) * mask.width + x) * CanvasConstants::RGBA_CHANNEL_COUNT + CanvasConstants::ALPHA_CHANNEL_INDEX];
                        value = static_cast<uint8_t>(
                            (value * alpha + CanvasConstants::COLOR_CHANNEL_HALF) /
                            CanvasConstants::COLOR_CHANNEL_MAX);
                    }
                }
            }
            clip->image = nvgCreateImageRGBA(*m_nvg, mask.width, mask.height, NVG_IMAGE_NEAREST, mask.rgba.data());
            if (clip->image == 0)
            {
                throw Napi::Error::New(info.Env(), "Cannot allocate Canvas clip texture.");
            }
            m_clipMasks.push_back(clip);
            m_state.clipMask = clip;
            nvgClipImage(*m_nvg, clip->image, mask.x, mask.y, mask.width, mask.height);
            return;
        }

        const auto w = m_rectangleClipping.width;
        const auto h = m_rectangleClipping.height;
        // Canvas rectangles can extend left/up; NanoVG scissors require positive extents.
        const auto left = m_rectangleClipping.left + std::min(w, 0.f);
        const auto top = m_rectangleClipping.top + std::min(h, 0.f);

        // Extend the clip one pixel toward the left/top because NanoVG AA gets cut a bit short.
        // A nested clip must not expand its parent's clipping region.
        nvgIntersectScissor(*m_nvg, left - 1, top - 1, std::abs(w) + 1, std::abs(h) + 1);
    }

    void Context::ReleaseClipMasksAfterFlush()
    {
        m_clipMasks.erase(std::remove_if(m_clipMasks.begin(), m_clipMasks.end(), [this](const auto& clip) {
            if (clip.use_count() != 1)
            {
                return false;
            }
            nvgDeleteImage(*m_nvg, clip->image);
            return true;
        }), m_clipMasks.end());
    }

    void Context::StrokeRect(const Napi::CallbackInfo& info)
    {
        const auto left = info[0].As<Napi::Number>().FloatValue();
        const auto top = info[1].As<Napi::Number>().FloatValue();
        const auto width = info[2].As<Napi::Number>().FloatValue();
        const auto height = info[3].As<Napi::Number>().FloatValue();

        ScopedPath temporaryPath{*m_nvg};
        nvgRect(*m_nvg, left, top, width, height);
        BindStrokeStyle(info);
        SetFilterStack();
        nvgStroke(*m_nvg);
    }

    void Context::PlayPath2D(const NativeCanvasPath2D* path)
    {
        nvgBeginPath(*m_nvg);
        for (const auto& command : *path)
        {
            const auto args = command.args;
            switch (command.type)
            {
                case Path2DCommandType::Close:
                    nvgClosePath(*m_nvg);
                    break;
                case Path2DCommandType::MoveTo:
                    nvgMoveTo(*m_nvg, args.moveTo.x, args.moveTo.y);
                    break;
                case Path2DCommandType::LineTo:
                    nvgLineTo(*m_nvg, args.lineTo.x, args.lineTo.y);
                    break;
                case Path2DCommandType::BezierTo:
                    nvgBezierTo(*m_nvg, args.bezierTo.cp1x, args.bezierTo.cp1y,
                        args.bezierTo.cp2x, args.bezierTo.cp2y,
                        args.bezierTo.x, args.bezierTo.y);
                    break;
                case Path2DCommandType::QuadTo:
                    nvgQuadTo(*m_nvg, args.quadTo.cpx, args.quadTo.cpy,
                        args.quadTo.x, args.quadTo.y);
                    break;
                case Path2DCommandType::Arc:
                    nvgArc(*m_nvg, args.arc.x, args.arc.y, args.arc.radius,
                        args.arc.startAngle, args.arc.endAngle,
                        args.arc.counterclockwise ? NVG_CCW : NVG_CW);
                    break;
                case Path2DCommandType::ArcTo:
                    nvgArcTo(*m_nvg, args.arcTo.x1, args.arcTo.y1,
                        args.arcTo.x2, args.arcTo.y2,
                        args.arcTo.radius);
                    break;
                case Path2DCommandType::Ellipse:
                    // TODO: handle clockwise for nvgElipse (args.ellipse.counterclockwise)
                    nvgEllipse(*m_nvg, args.ellipse.x, args.ellipse.y,
                        args.ellipse.radiusX, args.ellipse.radiusY);
                    break;
                case Path2DCommandType::Rect:
                    nvgRect(*m_nvg, args.rect.x, args.rect.y,
                        args.rect.width, args.rect.height);
                    break;
                case Path2DCommandType::RoundRect:
                    nvgRoundedRect(*m_nvg, args.roundRect.x, args.roundRect.y,
                        args.roundRect.width, args.roundRect.height,
                        args.roundRect.radii);
                    break;
                case Path2DCommandType::RoundRectVarying:
                    nvgRoundedRectVarying(*m_nvg, args.roundRectVarying.x, args.roundRectVarying.y,
                        args.roundRectVarying.width, args.roundRectVarying.height,
                        args.roundRectVarying.topLeft, args.roundRectVarying.topRight,
                        args.roundRectVarying.bottomRight, args.roundRectVarying.bottomLeft);
                    break;
                case Path2DCommandType::RoundRectElliptic:
                    nvgRoundedRectElliptic(*m_nvg, args.roundRectElliptic.x, args.roundRectElliptic.y,
                        args.roundRectElliptic.width, args.roundRectElliptic.height,
                        args.roundRectElliptic.topLeftX, args.roundRectElliptic.topLeftY,
                        args.roundRectElliptic.topRightX, args.roundRectElliptic.topRightY,
                        args.roundRectElliptic.bottomRightX, args.roundRectElliptic.bottomRightY,
                        args.roundRectElliptic.bottomLeftX, args.roundRectElliptic.bottomLeftY);
                    break;
                case Path2DCommandType::Transform:
                    nvgTransform(*m_nvg,
                        args.transform.a, args.transform.b, args.transform.c,
                        args.transform.d, args.transform.e, args.transform.f);
                    break;
                default:
                    break;
            }
        }
    }

    void Context::Stroke(const Napi::CallbackInfo& info)
    {
        // stroke(path?) — reject non-Path2D first arg.
        const NativeCanvasPath2D* path = nullptr;
        if (info.Length() >= 1 && !info[0].IsUndefined())
        {
            path = NativeCanvasPath2D::TryUnwrap(info.Env(), info[0]);
            if (path == nullptr)
            {
                throw Napi::TypeError::New(info.Env(), "Context2D.stroke: the first argument is not a Path2D.");
            }
        }

        std::optional<ScopedPath> temporaryPath;
        if (path != nullptr)
        {
            temporaryPath.emplace(*m_nvg);
            PlayPath2D(path);
        }

        BindStrokeStyle(info);
        SetFilterStack();
        nvgStroke(*m_nvg);
    }

    void Context::MoveTo(const Napi::CallbackInfo& info)
    {
        const auto x = info[0].As<Napi::Number>().FloatValue();
        const auto y = info[1].As<Napi::Number>().FloatValue();

        m_pathHasNonRect = true;
        nvgMoveTo(*m_nvg, x, y);
    }

    void Context::LineTo(const Napi::CallbackInfo& info)
    {
        const auto x = info[0].As<Napi::Number>().FloatValue();
        const auto y = info[1].As<Napi::Number>().FloatValue();

        m_pathHasNonRect = true;
        nvgLineTo(*m_nvg, x, y);
    }

    void Context::QuadraticCurveTo(const Napi::CallbackInfo& info)
    {
        const auto cx = info[0].As<Napi::Number>().FloatValue();
        const auto cy = info[1].As<Napi::Number>().FloatValue();
        const auto x = info[2].As<Napi::Number>().FloatValue();
        const auto y = info[3].As<Napi::Number>().FloatValue();

        m_pathHasNonRect = true;
        nvgBezierTo(*m_nvg, cx, cy, cx, cy, x, y);
    }

    Napi::Value Context::MeasureText(const Napi::CallbackInfo& info)
    {
        std::string text{info[0].As<Napi::String>()};

        // SetFont records the face but does not bind it; measure with the same face as FillText.
        const bool fontBound = SetFontFaceId();

        // No face available: synthesize Arial-ish metrics so callers still get a finite width.
        if (!fontBound && m_state.font.Size() > 0.f)
        {
            // Approximate Arial proportional metrics: average advance ~ 0.55 em.
            const float fontSize = m_state.font.Size();
            const float advance = fontSize * FALLBACK_GLYPH_ADVANCE_EM;
            const float width = advance * static_cast<float>(text.length());
            const float ascent = fontSize * FALLBACK_ASCENT_EM;
            const float descent = fontSize * FALLBACK_DESCENT_EM;

            auto obj{Napi::Object::New(info.Env())};
            obj.Set("width", Napi::Value::From(info.Env(), width));
            obj.Set("height", Napi::Value::From(info.Env(), ascent + descent));
            obj.Set("actualBoundingBoxLeft", Napi::Value::From(info.Env(), 0.f));
            obj.Set("actualBoundingBoxRight", Napi::Value::From(info.Env(), width));
            obj.Set("actualBoundingBoxAscent", Napi::Value::From(info.Env(), ascent));
            obj.Set("actualBoundingBoxDescent", Napi::Value::From(info.Env(), descent));
            obj.Set("fontBoundingBoxAscent", Napi::Value::From(info.Env(), ascent));
            obj.Set("fontBoundingBoxDescent", Napi::Value::From(info.Env(), descent));
            return obj.As<Napi::Value>();
        }

        return MeasureText::CreateInstance(info.Env(), this, text);
    }

    bool Context::SetFontFaceId()
    {
        EnsureFontsLoaded();
        if (m_fonts.empty())
        {
#ifdef __ANDROID__
            if (!m_defaultFontId.has_value())
            {
                m_defaultFontId = LoadAndroidDefaultFont(*m_nvg);
            }
            if (*m_defaultFontId >= CanvasConstants::MIN_NANOVG_RESOURCE_INDEX)
            {
                nvgFontSize(*m_nvg, m_state.font.Size());
                nvgFontFaceId(*m_nvg, *m_defaultFontId);
                return true;
            }
#endif
            return false;
        }
        nvgFontSize(*m_nvg, m_state.font.Size());
        if (m_state.currentFontId >= CanvasConstants::MIN_NANOVG_RESOURCE_INDEX)
        {
            nvgFontFaceId(*m_nvg, m_state.currentFontId);
        }
        else
        {
            nvgFontFaceId(*m_nvg, m_fonts.begin()->second);
        }
        return true;
    }

    void Context::DrawText(const Napi::CallbackInfo& info, bool stroke)
    {
        std::string text = info[0].As<Napi::String>().Utf8Value();
        const auto x = info[1].As<Napi::Number>().FloatValue();
        const auto y = info[2].As<Napi::Number>().FloatValue();

        // TODO: support ligatures, etc.
        if (m_state.direction == "rtl")
        {
            std::reverse(text.begin(), text.end());
        }

        if (!SetFontFaceId())
        {
            return;
        }

        if (stroke)
        {
            BindStrokeStyle(info);
            nvgStrokeText(*m_nvg, x, y, text.c_str(), nullptr);
        }
        else
        {
            BindFillStyle(info);
            SetFilterStack();
            nvgText(*m_nvg, x, y, text.c_str(), nullptr);
        }
    }

    void Context::FillText(const Napi::CallbackInfo& info)
    {
        DrawText(info, false);
    }

    void Context::EnsureFontsLoaded()
    {
        for (auto& font : NativeCanvas::fontsInfos)
        {
            if (m_fonts.end() == m_fonts.find(font.first))
            {
                // TODO: update nvgCreateFontMem safely when old font buffer invalidated
                m_fonts[font.first] = nvgCreateFontMem(*m_nvg, font.first.c_str(), font.second.data(), static_cast<int>(font.second.size()), 0);
            }
        }
    }

    void Context::Flush(const Napi::CallbackInfo& info)
    {
        try
        {
            FlushCore();
        }
        catch (const std::exception& ex)
        {
            throw Napi::Error::New(info.Env(), ex.what());
        }
    }

    void Context::FlushCore()
    {
        if (m_canvas == nullptr || m_nvg == nullptr || *m_nvg == nullptr)
        {
            return;
        }

        EnsureFontsLoaded();

        // Encoder presence does not protect its lifetime in timer or image-load callbacks.
        // Hold our own scope through all encoder work.
        auto scope = m_graphicsContext.AcquireFrameCompletionScope();

        // Canvas filtering can consume an unbounded number of views. Check the budget before
        // reading the encoder or allocating NanoVG vertex buffers.
        m_graphicsContext.CheckViewBudget();

        bgfx::Encoder* encoder = m_graphicsContext.GetActiveEncoder();
        if (encoder == nullptr)
        {
            return;
        }

        // Canvas shares the frame encoder, so discard residual rendering state.
        encoder->discard(BGFX_DISCARD_ALL);

        const bool needClear = m_canvas->UpdateRenderTarget();

        Graphics::FrameBuffer& frameBuffer = m_canvas->GetFrameBuffer();

        frameBuffer.Bind();
        if (needClear)
        {
            frameBuffer.Clear(*encoder, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH | BGFX_CLEAR_STENCIL, 0.f, 0.f, 0.f, 0.f, 1.f, 0);
        }
        frameBuffer.SetViewPort(0.f, 0.f, 1.f, 1.f);
        const auto width = m_canvas->GetWidth();
        const auto height = m_canvas->GetHeight();

        for (auto& buffer : m_canvas->m_frameBufferPool.GetPoolBuffers())
        {
            assert(buffer.isAvailable == true);
        }
        std::function<Babylon::Graphics::FrameBuffer*()> acquire = [this]() -> Babylon::Graphics::FrameBuffer* {
            Babylon::Graphics::FrameBuffer *frameBuffer = this->m_canvas->m_frameBufferPool.Acquire();
            frameBuffer->Bind();
            return frameBuffer;
        };
        std::function<void(Babylon::Graphics::FrameBuffer*)> release = [this, encoder](Babylon::Graphics::FrameBuffer* frameBuffer) -> void {
            frameBuffer->Clear(*encoder, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH | BGFX_CLEAR_STENCIL, 0.f, 0.f, 0.f, 0.f, 1.f, 0);
            this->m_canvas->m_frameBufferPool.Release(frameBuffer);
            frameBuffer->Unbind();
        };

        nvgSetViewport(*m_nvg, float(width), float(height));
        nvgSetFrameBufferAndEncoder(*m_nvg, frameBuffer, encoder, m_canvas->GetBufferPool());
        const auto samplerFlags = [this] {
            // Border colors share bgfx's palette with framebuffer clears.
            const auto transparent = m_graphicsContext.AcquireClearPaletteIndex({0.f, 0.f, 0.f, 0.f});
            return BGFX_SAMPLER_U_BORDER | BGFX_SAMPLER_V_BORDER | BGFX_SAMPLER_BORDER_COLOR(transparent);
        };
        nvgSetFrameBufferPool(*m_nvg, { acquire, release, samplerFlags });
        nvgEndFrame(*m_nvg);
        ReleaseImagesAfterFlush();
        ReleaseClipMasksAfterFlush();
        frameBuffer.Unbind();

        // Reserve the view id for the eventual canvas->texture blit NOW, while we are
        // sequenced immediately after this canvas' draws but before the scene/backbuffer
        // render is recorded. bgfx processes blits in numeric view-id order, so the copy
        // must land AFTER the canvas Flush (source ready) yet BEFORE the fullscreen ADT
        // layer samples the destination texture. Deferring to CopyTexture's
        // PeekNextViewId() would place the blit after the backbuffer view, so the layer
        // would sample the previous frame's content (a one-frame GUI latency).
        m_canvas->SetBlitViewId(m_graphicsContext.AcquireNewViewId(), m_graphicsContext.ViewIdGeneration());

        for (auto& buffer : m_canvas->m_frameBufferPool.GetPoolBuffers())
        {
            assert(buffer.isAvailable == true);
        }
    }

    std::vector<uint8_t> Context::CaptureRGBA()
    {
        const uint32_t width = m_canvas != nullptr ? m_canvas->GetWidth() : 0;
        const uint32_t height = m_canvas != nullptr ? m_canvas->GetHeight() : 0;
        std::vector<uint8_t> rgba(static_cast<size_t>(width) * height * CanvasConstants::RGBA_CHANNEL_COUNT, 0);
        if (m_canvas == nullptr || width == 0 || height == 0)
        {
            return rgba;
        }

        // Keep NanoVG submission and readback in a frame the render thread cannot close.
        auto scope = m_graphicsContext.AcquireFrameCompletionScope();

        FlushCore();
        if (!m_canvas->HasFrameBuffer())
        {
            return rgba;
        }

        bgfx::Encoder* encoder = m_graphicsContext.GetActiveEncoder();
        if (encoder == nullptr)
        {
            return rgba;
        }

        const bgfx::TextureHandle srcTexture = bgfx::getTexture(m_canvas->GetFrameBuffer().Handle());
        if (!bgfx::isValid(srcTexture))
        {
            return rgba;
        }

        const bgfx::TextureHandle blitTexture = bgfx::createTexture2D(
            static_cast<uint16_t>(width),
            static_cast<uint16_t>(height),
            /*hasMips*/ false,
            /*numLayers*/ 1,
            bgfx::TextureFormat::RGBA8,
            BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);

        if (!bgfx::isValid(blitTexture))
        {
            throw std::runtime_error{"Canvas.CaptureRGBA: failed to create readback texture."};
        }

        // maxViews-1 is reserved for readback blits (see DeviceImpl::CheckViewBudget).
        const bgfx::ViewId blitView = static_cast<bgfx::ViewId>(
            bgfx::getCaps()->limits.maxViews - READBACK_RESERVED_VIEW_COUNT);
        bgfx::TextureRegion dstRegion{};
        dstRegion.init(blitTexture, 0, 0, static_cast<uint16_t>(width), static_cast<uint16_t>(height));
        bgfx::TextureRegion srcRegion{};
        srcRegion.init(srcTexture, 0, 0, static_cast<uint16_t>(width), static_cast<uint16_t>(height));
        encoder->blit(blitView, dstRegion, srcRegion);

        struct ReadbackState
        {
            explicit ReadbackState(std::vector<uint8_t>&& pixels, bgfx::TextureHandle texture)
                : Pixels(std::move(pixels))
                , Texture(texture)
            {
            }

            ~ReadbackState()
            {
                if (bgfx::isValid(Texture))
                {
                    bgfx::destroy(Texture);
                }
            }

            std::vector<uint8_t> Pixels;
            bgfx::TextureHandle Texture;
            std::mutex Mutex;
            std::condition_variable Cv;
            bool Done{};
            std::exception_ptr Error;
        };

        auto readback = std::make_shared<ReadbackState>(std::move(rgba), blitTexture);
        m_graphicsContext.ReadTextureAsync(blitTexture, readback->Pixels)
            .then(arcana::inline_scheduler, arcana::cancellation::none(),
                [readback](const arcana::expected<void, std::exception_ptr>& result) {
                    {
                        std::lock_guard lock{readback->Mutex};
                        if (result.has_error())
                        {
                            readback->Error = result.error();
                        }
                        readback->Done = true;
                    }
                    readback->Cv.notify_one();
                });

        // Keep the scope alive while mid-frame flushes advance the asynchronous readback;
        // releasing it before the wait completes can deadlock with a parent frame scope.
        for (;;)
        {
            {
                std::lock_guard lock{readback->Mutex};
                if (readback->Done)
                {
                    break;
                }
            }
            if (!m_graphicsContext.ForceMidFrameFlush())
            {
                throw std::runtime_error{"Canvas.CaptureRGBA: the render thread cannot service GPU readback."};
            }
            {
                std::unique_lock lock{readback->Mutex};
                if (readback->Done)
                {
                    break;
                }
                // Let a render thread between Finish/Start service the flush request.
                readback->Cv.wait_for(lock, std::chrono::milliseconds{1}, [&] { return readback->Done; });
            }
        }

        if (readback->Error)
        {
            std::rethrow_exception(readback->Error);
        }
        rgba = std::move(readback->Pixels);

        if (bgfx::getCaps()->originBottomLeft && height > 1)
        {
            const size_t rowPitch = static_cast<size_t>(width) * CanvasConstants::RGBA_CHANNEL_COUNT;
            std::vector<uint8_t> row(rowPitch);
            for (uint32_t y = 0; y < height / 2; ++y)
            {
                uint8_t* front = rgba.data() + static_cast<size_t>(y) * rowPitch;
                uint8_t* back = rgba.data() + static_cast<size_t>(height - 1 - y) * rowPitch;
                std::memcpy(row.data(), front, rowPitch);
                std::memcpy(front, back, rowPitch);
                std::memcpy(back, row.data(), rowPitch);
            }
        }

        // NanoVG stores the RT as premultiplied (ONE / INV_SRC_ALPHA). Canvas APIs
        // (getImageData, toDataURL, drawImage source) expose straight alpha, so undo
        // premultiply before handing the buffer out. Without this, translucent RGB is
        // written into PNG as-is and drawImage(canvas) multiplies by alpha a second time.
        for (size_t i = 0; i + CanvasConstants::ALPHA_CHANNEL_INDEX < rgba.size(); i += CanvasConstants::RGBA_CHANNEL_COUNT)
        {
            const uint8_t a = rgba[i + CanvasConstants::ALPHA_CHANNEL_INDEX];
            if (a == 0)
            {
                rgba[i + CanvasConstants::RED_CHANNEL_INDEX] = 0;
                rgba[i + CanvasConstants::GREEN_CHANNEL_INDEX] = 0;
                rgba[i + CanvasConstants::BLUE_CHANNEL_INDEX] = 0;
            }
            else if (a < CanvasConstants::COLOR_CHANNEL_MAX)
            {
                for (size_t channel = CanvasConstants::RED_CHANNEL_INDEX; channel <= CanvasConstants::BLUE_CHANNEL_INDEX; ++channel)
                {
                    rgba[i + channel] = static_cast<uint8_t>(std::min(
                        CanvasConstants::COLOR_CHANNEL_MAX,
                        (static_cast<uint32_t>(rgba[i + channel]) * CanvasConstants::COLOR_CHANNEL_MAX + a / 2) / a));
                }
            }
        }

        return rgba;
    }

    void Context::PutImageData(const Napi::CallbackInfo& info)
    {
        Napi::Env env = info.Env();

        if (info.Length() < PUT_IMAGE_DATA_REQUIRED_ARGUMENT_COUNT || !info[0].IsObject())
        {
            throw Napi::TypeError::New(env, "Context2D.putImageData requires at least 3 arguments (imageData, dx, dy).");
        }

        // Read width/height/data as ordinary properties rather than unwrapping an ImageData:
        // napi_unwrap on an object that was never wrapped dereferences garbage, and callers
        // legitimately pass plain {data,width,height} objects.
        Napi::Object imageData = info[0].As<Napi::Object>();
        Napi::Value dataValue = imageData.Get("data");
        if (!dataValue.IsTypedArray())
        {
            throw Napi::TypeError::New(env, "Context2D.putImageData: the first argument is not an ImageData.");
        }

        const auto widthValue = imageData.Get("width");
        const auto heightValue = imageData.Get("height");
        if (!widthValue.IsNumber() || !heightValue.IsNumber())
        {
            throw Napi::TypeError::New(env, "Context2D.putImageData: the first argument is not an ImageData (missing numeric 'width'/'height').");
        }

        const auto srcWidthInt = widthValue.As<Napi::Number>().Int32Value();
        const auto srcHeightInt = heightValue.As<Napi::Number>().Int32Value();
        if (srcWidthInt <= 0 || srcHeightInt <= 0)
        {
            return;
        }

        const auto srcWidth = static_cast<uint32_t>(srcWidthInt);
        const auto srcHeight = static_cast<uint32_t>(srcHeightInt);

        const auto typedArray = dataValue.As<Napi::TypedArray>();
        const uint64_t requiredBytes = static_cast<uint64_t>(srcWidth) * srcHeight * CanvasConstants::RGBA_CHANNEL_COUNT;
        if (typedArray.ByteLength() < requiredBytes)
        {
            throw Napi::TypeError::New(env, "Context2D.putImageData: the ImageData buffer is smaller than width*height*4.");
        }
        const auto* srcPixels = static_cast<const uint8_t*>(typedArray.ArrayBuffer().Data()) + typedArray.ByteOffset();

        const auto dx = info[1].ToNumber().Int32Value();
        const auto dy = info[2].ToNumber().Int32Value();

        // The dirty rectangle is optional and, per spec, may be given with
        // negative extents, which flips it rather than drawing nothing.
        // Normalized in int64_t: the values arrive from JS as arbitrary int32s, and negating
        // INT32_MIN or adding two INT32_MINs together is signed overflow (undefined behavior).
        // Every input fits comfortably in int64_t, and the result is clipped to the source
        // bitmap below, so the values are back in int32 range before they are used.
        int64_t dirtyX{0};
        int64_t dirtyY{0};
        int64_t dirtyWidth{srcWidthInt};
        int64_t dirtyHeight{srcHeightInt};
        if (info.Length() >= PUT_IMAGE_DATA_DIRTY_RECT_ARGUMENT_COUNT)
        {
            dirtyX = info[3].ToNumber().Int32Value();
            dirtyY = info[4].ToNumber().Int32Value();
            dirtyWidth = info[5].ToNumber().Int32Value();
            dirtyHeight = info[6].ToNumber().Int32Value();

            if (dirtyWidth < 0)
            {
                dirtyX += dirtyWidth;
                dirtyWidth = -dirtyWidth;
            }
            if (dirtyHeight < 0)
            {
                dirtyY += dirtyHeight;
                dirtyHeight = -dirtyHeight;
            }
        }

        // Clip the dirty rectangle to the source bitmap.
        const int64_t x0 = std::max<int64_t>(0, dirtyX);
        const int64_t y0 = std::max<int64_t>(0, dirtyY);
        const int64_t x1 = std::min<int64_t>(srcWidthInt, dirtyX + dirtyWidth);
        const int64_t y1 = std::min<int64_t>(srcHeightInt, dirtyY + dirtyHeight);
        if (x1 <= x0 || y1 <= y0)
        {
            return;
        }

        const auto copyWidth = static_cast<uint32_t>(x1 - x0);
        const auto copyHeight = static_cast<uint32_t>(y1 - y0);

        // nvgImagePattern needs a tightly packed image, so extract the dirty
        // sub-rectangle into its own buffer.
        std::vector<uint8_t> patch(static_cast<size_t>(copyWidth) * copyHeight * CanvasConstants::RGBA_CHANNEL_COUNT);
        for (uint32_t row = 0; row < copyHeight; ++row)
        {
            std::memcpy(
                patch.data() + static_cast<size_t>(row) * copyWidth * CanvasConstants::RGBA_CHANNEL_COUNT,
                srcPixels + (static_cast<size_t>(y0 + row) * srcWidth + static_cast<size_t>(x0)) * CanvasConstants::RGBA_CHANNEL_COUNT,
                static_cast<size_t>(copyWidth) * CanvasConstants::RGBA_CHANNEL_COUNT);
        }

        // dx/dy are arbitrary int32s from JS, so offsetting them by the clipped origin is done in
        // int64_t and saturated back. Anything that saturates is far enough off-canvas that it
        // clips to nothing downstream regardless.
        const auto toInt32 = [](int64_t value) {
            return static_cast<int32_t>(std::clamp<int64_t>(value, std::numeric_limits<int32_t>::min(), std::numeric_limits<int32_t>::max()));
        };
        const int32_t destLeft = toInt32(static_cast<int64_t>(dx) + x0);
        const int32_t destTop = toInt32(static_cast<int64_t>(dy) + y0);

        const auto destX = static_cast<float>(destLeft);
        const auto destY = static_cast<float>(destTop);
        const auto destWidth = static_cast<float>(copyWidth);
        const auto destHeight = static_cast<float>(copyHeight);

        const int imageIndex = nvgCreateImageRGBA(*m_nvg, static_cast<int>(copyWidth), static_cast<int>(copyHeight), 0, patch.data());
        if (imageIndex == 0)
        {
            throw Napi::Error::New(env, "Context2D.putImageData: failed to create the source image.");
        }
        RetainImageUntilFlush(imageIndex);

        // putImageData bypasses the transform, the clip region, globalAlpha and
        // the composite operation, and replaces the destination pixels outright.
        // nvgReset() clears exactly that state, and NVG_COPY gives the required
        // replace (rather than blend) semantics.
        nvgSave(*m_nvg);
        nvgReset(*m_nvg);
        nvgGlobalCompositeOperation(*m_nvg, NVG_COPY);

        NVGpaint imagePaint = nvgImagePattern(*m_nvg, destX, destY, destWidth, destHeight, 0.f, imageIndex, 1.f);
        ScopedPath temporaryPath{*m_nvg};
        nvgRect(*m_nvg, destX, destY, destWidth, destHeight);
        nvgFillPaint(*m_nvg, imagePaint);
        nvgFill(*m_nvg);
        nvgRestore(*m_nvg);
    }

    void Context::Arc(const Napi::CallbackInfo& info)
    {
        const auto x = static_cast<float>(info[0].As<Napi::Number>().DoubleValue());
        const auto y = static_cast<float>(info[1].As<Napi::Number>().DoubleValue());
        const auto radius = static_cast<float>(info[2].As<Napi::Number>().DoubleValue());
        const auto startAngle = static_cast<float>(info[3].As<Napi::Number>().DoubleValue());
        const auto endAngle = static_cast<float>(info[4].As<Napi::Number>().DoubleValue());
        const NVGwinding winding = (info.Length() == ARC_COUNTERCLOCKWISE_ARGUMENT_COUNT && info[5].As<Napi::Boolean>()) ? NVGwinding::NVG_CCW : NVGwinding::NVG_CW;
        m_pathHasNonRect = true;
        nvgArc(*m_nvg, x, y, radius, startAngle, endAngle, winding);
    }

    void Context::ReadPixels(int64_t sx, int64_t sy, uint32_t w, uint32_t h, uint8_t* dst)
    {
        const size_t total = static_cast<size_t>(w) * h * CanvasConstants::RGBA_CHANNEL_COUNT;
        std::memset(dst, 0, total);
        const uint32_t width = m_canvas != nullptr ? m_canvas->GetWidth() : 0;
        const uint32_t height = m_canvas != nullptr ? m_canvas->GetHeight() : 0;
        const int64_t left = std::max<int64_t>(0, sx);
        const int64_t top = std::max<int64_t>(0, sy);
        const int64_t right = std::min<int64_t>(width, sx + w);
        const int64_t bottom = std::min<int64_t>(height, sy + h);
        if (right <= left || bottom <= top)
        {
            return;
        }

        const auto rgba = CaptureRGBA();
        const size_t rowBytes = static_cast<size_t>(right - left) * CanvasConstants::RGBA_CHANNEL_COUNT;
        for (int64_t y = top; y < bottom; ++y)
        {
            const size_t srcIndex = (static_cast<size_t>(y) * width + static_cast<size_t>(left)) * CanvasConstants::RGBA_CHANNEL_COUNT;
            const size_t destIndex = (static_cast<size_t>(y - sy) * w + static_cast<size_t>(left - sx)) * CanvasConstants::RGBA_CHANNEL_COUNT;
            std::memcpy(dst + destIndex, rgba.data() + srcIndex, rowBytes);
        }
    }

    void Context::DrawImage(const Napi::CallbackInfo& info)
    {
        if (info.Length() != DRAW_IMAGE_POSITION_ARGUMENT_COUNT &&
            info.Length() != DRAW_IMAGE_SIZE_ARGUMENT_COUNT &&
            info.Length() != DRAW_IMAGE_CROP_ARGUMENT_COUNT)
        {
            throw Napi::Error::New(info.Env(), "Invalid number of parameters for DrawImage");
        }

        Napi::Object imageObj = info[0].As<Napi::Object>();
        // Retain the source kind before coercion can change its prototype or properties.
        // Canvas takes precedence over the structural ImageBitmap shape.
        NativeCanvas* const srcCanvas = NativeCanvas::TryUnwrap(info.Env(), imageObj);
        const NativeCanvasImage* const canvasImage = srcCanvas == nullptr
            ? NativeCanvasImage::TryUnwrap(info.Env(), imageObj)
            : nullptr;
        const bool isImageBitmap = srcCanvas == nullptr && canvasImage == nullptr && imageObj.Has("data") && imageObj.Get("data").IsTypedArray();
        if (srcCanvas == nullptr && canvasImage == nullptr && !isImageBitmap)
        {
            throw Napi::TypeError::New(info.Env(), "drawImage: first argument must be a Canvas, Image, or ImageBitmap-like object.");
        }

        // Coercion can also resize the source. Do it once, before reading dimensions
        // or creating any graphics resources.
        std::array<double, DRAW_IMAGE_COORDINATE_COUNT> coordinates{};
        for (size_t index = 1; index < info.Length(); ++index)
        {
            coordinates[index - 1] = info[index].ToNumber().DoubleValue();
        }
        const std::span<const double> arguments{coordinates.data(), info.Length() - 1};

        if (srcCanvas != nullptr)
        {
            const uint32_t width = srcCanvas->GetWidth();
            const uint32_t height = srcCanvas->GetHeight();
            const auto rectangles = ParseDrawImageRectangles(arguments, width, height);
            if (!rectangles)
            {
                return;
            }

            // GPU readback of the source canvas (flush + RT blit + readTexture) so
            // NanoVG draws (fillRect/text/paths) are included.
            std::vector<uint8_t> rgba(static_cast<size_t>(width) * height * CanvasConstants::RGBA_CHANNEL_COUNT, 0);
            if (Context* const srcContext = srcCanvas->GetBoundContext(); srcContext != nullptr)
            {
                try
                {
                    rgba = srcContext->CaptureRGBA();
                }
                catch (const std::exception& ex)
                {
                    throw Napi::Error::New(info.Env(), ex.what());
                }
            }

            const int imageIndex = nvgCreateImageRGBA(*m_nvg, static_cast<int>(width), static_cast<int>(height), 0, rgba.data());
            if (imageIndex == 0)
            {
                throw Napi::Error::New(info.Env(), "drawImage: failed to create the source image.");
            }
            RetainImageUntilFlush(imageIndex);
            DrawImageCommon(imageIndex, *rectangles);
            return;
        }

        // createImageBitmap returns a plain pixel object, not a NativeCanvasImage wrapper.
        if (isImageBitmap)
        {
            const uint32_t width = imageObj.Get("width").As<Napi::Number>().Uint32Value();
            const uint32_t height = imageObj.Get("height").As<Napi::Number>().Uint32Value();
            const auto rectangles = ParseDrawImageRectangles(arguments, width, height);
            if (!rectangles)
            {
                return;
            }

#ifdef BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES
            const auto dataValue = imageObj.Get("data");
            if (!dataValue.IsTypedArray())
            {
                throw Napi::TypeError::New(info.Env(), "drawImage: ImageBitmap data must be a typed array.");
            }
            const auto data = dataValue.As<Napi::Uint8Array>();
            const auto format = static_cast<bimg::TextureFormat::Enum>(imageObj.Get("format").As<Napi::Number>().Uint32Value());
            // bimg cannot validate the caller-owned source and destination buffer lengths.
            if (format >= bimg::TextureFormat::Count)
            {
                throw Napi::Error::New(info.Env(), "drawImage: ImageBitmap has an out-of-range pixel format.");
            }

            const uint64_t pixelCount = static_cast<uint64_t>(width) * height;
            if (pixelCount > std::numeric_limits<size_t>::max() / CanvasConstants::RGBA_CHANNEL_COUNT)
            {
                throw Napi::Error::New(info.Env(), "drawImage: ImageBitmap dimensions are too large.");
            }

            // imageGetSize truncates extents to uint16_t.
            if (width > std::numeric_limits<uint16_t>::max() || height > std::numeric_limits<uint16_t>::max())
            {
                throw Napi::Error::New(info.Env(), "drawImage: ImageBitmap dimensions exceed the maximum supported size.");
            }

            // Block-compressed formats require whole blocks, so use bimg's size calculation.
            const uint64_t requiredBytes = bimg::imageGetSize(nullptr, static_cast<uint16_t>(width), static_cast<uint16_t>(height), 1, false, false, 1, format);
            if (requiredBytes == 0 || data.ByteLength() < requiredBytes)
            {
                throw Napi::Error::New(info.Env(), "drawImage: ImageBitmap data is smaller than width*height for its format.");
            }

            const uint8_t* srcBytes = data.Data();
            std::vector<uint8_t> rgba(static_cast<size_t>(pixelCount) * CanvasConstants::RGBA_CHANNEL_COUNT);
            if (format == bimg::TextureFormat::RGBA8)
            {
                std::memcpy(rgba.data(), srcBytes, rgba.size());
            }
            else if (!bimg::imageConvert(&Graphics::DeviceContext::GetDefaultAllocator(), rgba.data(), bimg::TextureFormat::RGBA8, srcBytes, format, width, height, 1))
            {
                throw Napi::Error::New(info.Env(), "drawImage: unsupported ImageBitmap pixel format.");
            }

            const int imageIndex = nvgCreateImageRGBA(*m_nvg, static_cast<int>(width), static_cast<int>(height), 0, rgba.data());
            if (imageIndex == 0)
            {
                throw Napi::Error::New(info.Env(), "drawImage: failed to create the source image.");
            }
            RetainImageUntilFlush(imageIndex);
            DrawImageCommon(imageIndex, *rectangles);
            return;
#else
            throw Napi::Error::New(info.Env(), "drawImage: image loading disabled in this build.");
#endif
        }

        const auto rectangles = ParseDrawImageRectangles(arguments, canvasImage->GetWidth(), canvasImage->GetHeight());
        if (!rectangles)
        {
            return;
        }

        int imageIndex{CanvasConstants::INVALID_NANOVG_IMAGE};
        const uint32_t generation = canvasImage->GetContentGeneration();
        const auto nvgImageIter = m_nvgImageIndices.find(canvasImage);
        // SetBuffer keeps this NativeCanvasImage* and only replaces its pixels. A same-size
        // reload would otherwise keep drawing the texture created from the old buffer.
        // Hold the old handle until this frame flushes so an earlier draw can still sample it.
        if (nvgImageIter == m_nvgImageIndices.end() || nvgImageIter->second.generation != generation)
        {
            if (nvgImageIter != m_nvgImageIndices.end())
            {
                RetainImageUntilFlush(nvgImageIter->second.index);
                m_nvgImageIndices.erase(nvgImageIter);
            }
            imageIndex = canvasImage->CreateNVGImageForContext(*m_nvg);
            m_nvgImageIndices.try_emplace(canvasImage, CachedNVGImage{imageIndex, generation});
        }
        else
        {
            imageIndex = nvgImageIter->second.index;
        }
        assert(imageIndex != CanvasConstants::INVALID_NANOVG_IMAGE);

        DrawImageCommon(imageIndex, *rectangles);
    }

    std::optional<Context::DrawImageRectangles> Context::ParseDrawImageRectangles(std::span<const double> arguments, uint32_t srcWidth, uint32_t srcHeight)
    {
        double sx{0.0};
        double sy{0.0};
        double sWidth{static_cast<double>(srcWidth)};
        double sHeight{static_cast<double>(srcHeight)};
        double dx{};
        double dy{};
        double dWidth{sWidth};
        double dHeight{sHeight};
        if (arguments.size() == DRAW_IMAGE_POSITION_COORDINATE_COUNT)
        {
            dx = arguments[0];
            dy = arguments[1];
        }
        else if (arguments.size() == DRAW_IMAGE_SIZE_COORDINATE_COUNT)
        {
            dx = arguments[0];
            dy = arguments[1];
            dWidth = arguments[2];
            dHeight = arguments[3];
        }
        else
        {
            sx = arguments[0];
            sy = arguments[1];
            sWidth = arguments[2];
            sHeight = arguments[3];
            dx = arguments[4];
            dy = arguments[5];
            dWidth = arguments[6];
            dHeight = arguments[7];
        }

        if (srcWidth == 0 || srcHeight == 0 ||
            !std::isfinite(sx) || !std::isfinite(sy) || !std::isfinite(sWidth) || !std::isfinite(sHeight) ||
            !std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dWidth) || !std::isfinite(dHeight))
        {
            return std::nullopt;
        }

        // Negative extents grow in the opposite direction without flipping the pixels.
        if (sWidth < 0.0)
        {
            sx += sWidth;
            sWidth = -sWidth;
        }
        if (sHeight < 0.0)
        {
            sy += sHeight;
            sHeight = -sHeight;
        }
        if (dWidth < 0.0)
        {
            dx += dWidth;
            dWidth = -dWidth;
        }
        if (dHeight < 0.0)
        {
            dy += dHeight;
            dHeight = -dHeight;
        }

        if (sWidth == 0.0 || sHeight == 0.0 || dWidth == 0.0 || dHeight == 0.0)
        {
            return std::nullopt;
        }

        const double sourceRight = sx + sWidth;
        const double sourceBottom = sy + sHeight;
        if (!std::isfinite(sourceRight) || !std::isfinite(sourceBottom))
        {
            return std::nullopt;
        }

        const double clippedSx = std::max(0.0, sx);
        const double clippedSy = std::max(0.0, sy);
        const double clippedSourceRight = std::min(static_cast<double>(srcWidth), sourceRight);
        const double clippedSourceBottom = std::min(static_cast<double>(srcHeight), sourceBottom);
        const double clippedSWidth = clippedSourceRight - clippedSx;
        const double clippedSHeight = clippedSourceBottom - clippedSy;
        if (clippedSWidth <= 0.0 || clippedSHeight <= 0.0)
        {
            return std::nullopt;
        }

        const double scaleX = dWidth / sWidth;
        const double scaleY = dHeight / sHeight;
        dx += (clippedSx - sx) * scaleX;
        dy += (clippedSy - sy) * scaleY;
        dWidth = clippedSWidth * scaleX;
        dHeight = clippedSHeight * scaleY;
        sx = clippedSx;
        sy = clippedSy;

        // Map the full source image into paint space, then fill only the clipped
        // destination rectangle. This crops through UVs without changing the current
        // transform, scissor/clip, or global alpha.
        const double patternX = dx - sx * scaleX;
        const double patternY = dy - sy * scaleY;
        const double patternWidth = static_cast<double>(srcWidth) * scaleX;
        const double patternHeight = static_cast<double>(srcHeight) * scaleY;
        const double floatLimit = std::numeric_limits<float>::max();
        const auto fitsFloat = [floatLimit](double value) {
            return std::isfinite(value) && value >= -floatLimit && value <= floatLimit;
        };
        if (!fitsFloat(dx) || !fitsFloat(dy) || !fitsFloat(dWidth) || !fitsFloat(dHeight) ||
            !fitsFloat(patternX) || !fitsFloat(patternY) || !fitsFloat(patternWidth) || !fitsFloat(patternHeight))
        {
            return std::nullopt;
        }

        const float drawX = static_cast<float>(dx);
        const float drawY = static_cast<float>(dy);
        const float drawWidth = static_cast<float>(dWidth);
        const float drawHeight = static_cast<float>(dHeight);
        const float paintWidth = static_cast<float>(patternWidth);
        const float paintHeight = static_cast<float>(patternHeight);
        if (drawWidth <= 0.f || drawHeight <= 0.f || paintWidth <= 0.f || paintHeight <= 0.f)
        {
            return std::nullopt;
        }

        return DrawImageRectangles{
            drawX, drawY, drawWidth, drawHeight,
            static_cast<float>(patternX), static_cast<float>(patternY), paintWidth, paintHeight};
    }

    void Context::DrawImageCommon(int imageIndex, const DrawImageRectangles& rectangles)
    {
        NVGpaint imagePaint = nvgImagePattern(
            *m_nvg,
            rectangles.PatternX,
            rectangles.PatternY,
            rectangles.PatternWidth,
            rectangles.PatternHeight,
            0.f,
            imageIndex,
            1.f);

        ScopedPath temporaryPath{*m_nvg};
        nvgRect(*m_nvg, rectangles.X, rectangles.Y, rectangles.Width, rectangles.Height);
        nvgFillPaint(*m_nvg, imagePaint);
        SetFilterStack();
        nvgFill(*m_nvg);
    }

    void Context::RetainImageUntilFlush(int imageIndex)
    {
        try
        {
            m_imagesPendingFlush.push_back(imageIndex);
        }
        catch (...)
        {
            nvgDeleteImage(*m_nvg, imageIndex);
            throw;
        }
    }

    void Context::ReleaseImagesAfterFlush()
    {
        for (const int imageIndex : m_imagesPendingFlush)
        {
            nvgDeleteImage(*m_nvg, imageIndex);
        }
        m_imagesPendingFlush.clear();
    }

    Napi::Value Context::CreateImageData(const Napi::CallbackInfo& info)
    {
        // Two overloads: (width, height) and (imagedata). Both produce a blank,
        // transparent-black buffer -- only the dimensions differ in how they are sourced.
        uint32_t width{}, height{};

        if (info.Length() >= CREATE_IMAGE_DATA_DIMENSION_ARGUMENT_COUNT && info[0].IsNumber() && info[1].IsNumber())
        {
            const auto wInt = info[0].As<Napi::Number>().Int32Value();
            const auto hInt = info[1].As<Napi::Number>().Int32Value();

            // The spec takes the magnitude of each extent, so a negative size is legal.
            // INT32_MIN has no positive counterpart and would negate into itself, so it is
            // rejected rather than wrapped into a huge unsigned extent.
            if (wInt == std::numeric_limits<int32_t>::min() || hInt == std::numeric_limits<int32_t>::min())
            {
                throw Napi::RangeError::New(info.Env(), "Context2D.createImageData: requested size is too large.");
            }

            width = static_cast<uint32_t>(wInt < 0 ? -wInt : wInt);
            height = static_cast<uint32_t>(hInt < 0 ? -hInt : hInt);
        }
        else if (info.Length() >= 1 && info[0].IsObject())
        {
            const auto source = info[0].As<Napi::Object>();
            const auto w = source.Get("width");
            const auto h = source.Get("height");
            if (!w.IsNumber() || !h.IsNumber())
            {
                throw Napi::TypeError::New(info.Env(), "Context2D.createImageData: argument is not an ImageData");
            }

            // This overload is duck-typed rather than restricted to a real ImageData, so the
            // dimensions have not been through WebIDL's unsigned long conversion. Uint32Value()
            // would wrap a negative width to 4294967295, which clears the overflow check below
            // on 64-bit and turns an invalid source into a ~17 GB allocation. The drawImage and
            // putImageData extents guard against the same wrap.
            const auto wNum = w.As<Napi::Number>().DoubleValue();
            const auto hNum = h.As<Napi::Number>().DoubleValue();
            if (!IsValidExtent(wNum) || !IsValidExtent(hNum))
            {
                throw Napi::RangeError::New(info.Env(), "Context2D.createImageData: source width and height are not valid extents");
            }

            width = static_cast<uint32_t>(wNum);
            height = static_cast<uint32_t>(hNum);
        }
        else
        {
            throw Napi::TypeError::New(info.Env(), "Context2D.createImageData: invalid arguments");
        }

        if (width == 0 || height == 0)
        {
            throw Napi::RangeError::New(info.Env(), "Context2D.createImageData: width and height must be non-zero");
        }

        // Backs an RGBA width*height allocation, so reject sizes that would overflow size_t.
        if (static_cast<uint64_t>(width) * height > std::numeric_limits<size_t>::max() / CanvasConstants::RGBA_CHANNEL_COUNT)
        {
            throw Napi::RangeError::New(info.Env(), "Context2D.createImageData: requested size is too large.");
        }

        // A null context means "do not read back the framebuffer", so the ImageData is
        // left as the transparent black the spec requires.
        return ImageData::CreateInstance(info.Env(), nullptr, 0, 0, width, height);
    }

    Napi::Value Context::GetImageData(const Napi::CallbackInfo& info)
    {
        if (info.Length() < GET_IMAGE_DATA_REQUIRED_ARGUMENT_COUNT)
        {
            throw Napi::Error::New(info.Env(), "Context2D.getImageData: invalid number of parameters");
        }

        int64_t sx = info[0].As<Napi::Number>().Int32Value();
        int64_t sy = info[1].As<Napi::Number>().Int32Value();
        const auto swInt = info[2].As<Napi::Number>().Int32Value();
        const auto shInt = info[3].As<Napi::Number>().Int32Value();

        // Parse the extents as signed. Read via Uint32Value, a width of -1 wraps to 4294967295,
        // and the size_t guard below does not catch it on 64-bit because 4294967295 * 1 is far
        // below SIZE_MAX/4, so ImageData would go on to allocate roughly 17 GB.
        //
        // A negative extent is legal: the browser treats it as a rectangle running in the
        // opposite direction and returns the normalized region, so fold the sign into the
        // origin rather than rejecting it. INT32_MIN has no positive counterpart, so it is
        // rejected outright instead of being negated into itself.
        if (swInt == std::numeric_limits<int32_t>::min() || shInt == std::numeric_limits<int32_t>::min())
        {
            throw Napi::RangeError::New(info.Env(), "Context2D.getImageData: requested region is too large.");
        }

        uint32_t sw, sh;
        if (swInt < 0)
        {
            sw = static_cast<uint32_t>(-swInt);
            sx -= static_cast<int32_t>(sw);
        }
        else
        {
            sw = static_cast<uint32_t>(swInt);
        }

        if (shInt < 0)
        {
            sh = static_cast<uint32_t>(-shInt);
            sy -= static_cast<int32_t>(sh);
        }
        else
        {
            sh = static_cast<uint32_t>(shInt);
        }

        // The region is caller-supplied and backs an RGBA width*height allocation, so reject sizes
        // that would overflow size_t before ImageData tries to allocate them.
        if (static_cast<uint64_t>(sw) * sh > std::numeric_limits<size_t>::max() / CanvasConstants::RGBA_CHANNEL_COUNT)
        {
            throw Napi::RangeError::New(info.Env(), "Context2D.getImageData: requested region is too large.");
        }

        return ImageData::CreateInstance(info.Env(), this, sx, sy, sw, sh);
    }

    void Context::SetLineDash(const Napi::CallbackInfo& info)
    {
        // NanoVG cannot draw dashed strokes. Retain valid patterns for round-tripping,
        // but draw solid and leave the previous list unchanged when validation fails.
        std::vector<double> parsed;

        if (info.Length() > 0)
        {
            if (!info[0].IsArray())
            {
                return;
            }

            const auto segments = info[0].As<Napi::Array>();
            for (uint32_t index = 0; index < segments.Length(); ++index)
            {
                const auto segment = segments.Get(index);
                if (!segment.IsNumber())
                {
                    return;
                }

                const double value = segment.As<Napi::Number>().DoubleValue();
                if (!std::isfinite(value) || value < 0.0)
                {
                    return;
                }

                parsed.push_back(value);
            }
        }

        m_state.lineDash = std::move(parsed);

        if (!m_state.lineDash.empty())
        {
            static bool warned = false;
            if (!warned)
            {
                warned = true;
                fprintf(stderr, "Context2D.setLineDash: dashed strokes are not supported; drawing solid.\n");
            }
        }
    }

    Napi::Value Context::GetLineDash(const Napi::CallbackInfo& info)
    {
        auto segments = Napi::Array::New(info.Env(), m_state.lineDash.size());
        for (size_t index = 0; index < m_state.lineDash.size(); ++index)
        {
            segments.Set(static_cast<uint32_t>(index), Napi::Number::New(info.Env(), m_state.lineDash[index]));
        }
        return segments;
    }

    void Context::StrokeText(const Napi::CallbackInfo& info)
    {
        DrawText(info, true);
    }

    Napi::Value Context::CreateLinearGradient(const Napi::CallbackInfo& info)
    {
        const auto x0 = info[0].As<Napi::Number>().FloatValue();
        const auto y0 = info[1].As<Napi::Number>().FloatValue();
        const auto x1 = info[2].As<Napi::Number>().FloatValue();
        const auto y1 = info[3].As<Napi::Number>().FloatValue();

        auto gradient = CanvasGradient::CreateLinear(info.Env(), m_nvg, x0, y0, x1, y1);
        return gradient;
    }

    Napi::Value Context::CreateRadialGradient(const Napi::CallbackInfo& info)
    {
        const auto x0 = info[0].As<Napi::Number>().FloatValue();
        const auto y0 = info[1].As<Napi::Number>().FloatValue();
        const auto r0 = info[2].As<Napi::Number>().FloatValue();
        const auto x1 = info[3].As<Napi::Number>().FloatValue();
        const auto y1 = info[4].As<Napi::Number>().FloatValue();
        const auto r1 = info[5].As<Napi::Number>().FloatValue();

        auto gradient = CanvasGradient::CreateRadial(info.Env(), m_nvg, x0, y0, r0, x1, y1, r1);
        return gradient;
    }

    Napi::Value Context::GetTransform(const Napi::CallbackInfo&)
    {
        float xform[TRANSFORM_COMPONENT_COUNT];
        nvgCurrentTransform(*m_nvg, xform);

        Napi::Object obj = Napi::Object::New(Env());
        obj.Set("a", xform[0]);
        obj.Set("b", xform[1]);
        obj.Set("c", xform[2]);
        obj.Set("d", xform[3]);
        obj.Set("e", xform[4]);
        obj.Set("f", xform[5]);
        obj.Set("m11", xform[0]);
        obj.Set("m12", xform[1]);
        obj.Set("m13", 0);
        obj.Set("m14", 0);
        obj.Set("m21", xform[2]);
        obj.Set("m22", xform[3]);
        obj.Set("m23", 0);
        obj.Set("m24", 0);
        obj.Set("m31", 0);
        obj.Set("m32", 0);
        obj.Set("m33", 1);
        obj.Set("m34", 0);
        obj.Set("m41", xform[4]);
        obj.Set("m42", xform[5]);
        obj.Set("m43", 0);
        obj.Set("m44", 1);
        obj.Set("is2D", true);
        obj.Set("isIdentity", false);
        return obj;
    }

    void Context::SetTransform(const Napi::CallbackInfo& info)
    {
        const auto a = info[0].As<Napi::Number>().FloatValue();
        const auto b = info[1].As<Napi::Number>().FloatValue();
        const auto c = info[2].As<Napi::Number>().FloatValue();
        const auto d = info[3].As<Napi::Number>().FloatValue();
        const auto e = info[4].As<Napi::Number>().FloatValue();
        const auto f = info[5].As<Napi::Number>().FloatValue();
        nvgResetTransform(*m_nvg);
        nvgTransform(*m_nvg, a, b, c, d, e, f);
    }

    void Context::Transform(const Napi::CallbackInfo& info)
    {
        const auto a = info[0].As<Napi::Number>().FloatValue();
        const auto b = info[1].As<Napi::Number>().FloatValue();
        const auto c = info[2].As<Napi::Number>().FloatValue();
        const auto d = info[3].As<Napi::Number>().FloatValue();
        const auto e = info[4].As<Napi::Number>().FloatValue();
        const auto f = info[5].As<Napi::Number>().FloatValue();
        nvgTransform(*m_nvg, a, b, c, d, e, f);
    }

    Napi::Value Context::GetLineCap(const Napi::CallbackInfo& info)
    {
        return Napi::Value::From(Env(), m_state.lineCap);
    }

    void Context::SetLineCap(const Napi::CallbackInfo& info, const Napi::Value& value)
    {
        m_state.lineCap = value.As<Napi::String>().Utf8Value();
        const auto lineCap = StringToLineCap(info.Env(), m_state.lineCap);
        nvgLineCap(*m_nvg, lineCap);
    }

    Napi::Value Context::GetLineJoin(const Napi::CallbackInfo& info)
    {
        return Napi::Value::From(Env(), m_state.lineJoin);
    }

    void Context::SetLineJoin(const Napi::CallbackInfo& info, const Napi::Value& value)
    {
        m_state.lineJoin = value.As<Napi::String>().Utf8Value();
        const auto lineJoin = StringToLineJoin(info.Env(), m_state.lineJoin);
        nvgLineJoin(*m_nvg, lineJoin);
    }

    Napi::Value Context::GetMiterLimit(const Napi::CallbackInfo& info)
    {
        return Napi::Value::From(Env(), m_state.miterLimit);
    }

    void Context::SetMiterLimit(const Napi::CallbackInfo& info, const Napi::Value& value)
    {
        m_state.miterLimit = value.As<Napi::Number>().FloatValue();
        nvgMiterLimit(*m_nvg, m_state.miterLimit);
    }

    Napi::Value Context::GetFilter(const Napi::CallbackInfo& info)
    {
        return Napi::Value::From(Env(), m_state.filter);
    }

    void Context::SetFilter(const Napi::CallbackInfo& info, const Napi::Value& value)
    {
        std::string filterString = value.As<Napi::String>().Utf8Value();
        if (nanovg_filterstack::ValidString(filterString))
        {
            m_state.filter = filterString;
        }
    }

    Napi::Value Context::GetDirection(const Napi::CallbackInfo& info)
    {
        return Napi::Value::From(Env(), m_state.direction);
    }

    void Context::SetDirection(const Napi::CallbackInfo& info, const Napi::Value& value)
    {
        std::string direction = value.As<Napi::String>().Utf8Value();
        if (direction == "ltr" || direction == "rtl")
        {
            m_state.direction = direction;
        }
    }

    Napi::Value Context::GetFont(const Napi::CallbackInfo& info)
    {
        return Napi::Value::From(Env(), static_cast<std::string>(m_state.font));
    }

    void Context::SetFont(const Napi::CallbackInfo& info, const Napi::Value& value)
    {
        if (!value.IsString())
        {
            throw Napi::Error::New(info.Env(), "invalid argument");
        }

        auto font = Font::Parse(value.ToString());
        if (!font)
        {
            return;
        }

        nvgFontSize(*m_nvg, font->Size());
        EnsureFontsLoaded();
        if (m_fonts.find(font->Familiy()) == m_fonts.end())
        {
            // TODO: handle finding font face for a specific weight and style
            m_state.currentFontId = CanvasConstants::INVALID_NANOVG_FONT;
        }
        else
        {
            m_state.currentFontId = m_fonts.at(font->Familiy());
        }

        m_state.font = std::move(*font);
    }

    Napi::Value Context::GetLetterSpacing(const Napi::CallbackInfo& info)
    {
        std::string letterSpacingStr = std::to_string(m_state.letterSpacing);
        letterSpacingStr.erase(letterSpacingStr.find_last_not_of('0') + 1, std::string::npos);
        letterSpacingStr.erase(letterSpacingStr.find_last_not_of('.') + 1, std::string::npos);
        return Napi::Value::From(Env(), letterSpacingStr + "px");
    }

    void Context::SetLetterSpacing(const Napi::CallbackInfo& info, const Napi::Value& value)
    {
        const std::string letterSpacingOption = value.ToString();

        static const std::regex letterSpacingRegex("(\\d+(\\.\\d+)?)px");
        std::smatch letterSpacingMatch;
        if (std::regex_match(letterSpacingOption, letterSpacingMatch, letterSpacingRegex))
        {
            // std::stof throws a fatal std::out_of_range for a digit run too long for a float,
            // and the regex bounds neither the length nor the magnitude. strtof cannot throw;
            // ignore a non-finite result rather than handing it to nanovg.
            const std::string letterSpacingText{letterSpacingMatch[1].str()};
            const float letterSpacing = std::strtof(letterSpacingText.c_str(), nullptr);
            if (std::isfinite(letterSpacing))
            {
                m_state.letterSpacing = letterSpacing;
            }
        }
        nvgTextLetterSpacing(*m_nvg, m_state.letterSpacing);
    }

    Napi::Value Context::GetGlobalAlpha(const Napi::CallbackInfo& info)
    {
        return Napi::Number::New(info.Env(), m_state.globalAlpha);
    }

    void Context::SetGlobalAlpha(const Napi::CallbackInfo& info, const Napi::Value& value)
    {
        const double alpha = value.As<Napi::Number>().DoubleValue();
        // Per spec a value that is not finite, or outside [0, 1], is ignored rather than
        // clamped or thrown, and leaves the previous value in place.
        if (!std::isfinite(alpha) || alpha < 0.0 || alpha > 1.0)
        {
            return;
        }

        m_state.globalAlpha = static_cast<float>(alpha);
        nvgGlobalAlpha(*m_nvg, m_state.globalAlpha);
    }

    // NanoVG has no shadow primitive. Store the attributes for spec-compliant
    // round-tripping and warn once only when a shadow is actually requested.
    void Context::WarnShadowUnsupported()
    {
        if (m_state.shadowBlur == 0.0 && m_state.shadowOffsetX == 0.0 && m_state.shadowOffsetY == 0.0)
        {
            return;
        }

        static bool warned = false;
        if (!warned)
        {
            warned = true;
            fprintf(stderr, "Context2D: shadows are not supported; drawing without a shadow.\n");
        }
    }

    Napi::Value Context::GetShadowColor(const Napi::CallbackInfo& info)
    {
        return Napi::String::New(info.Env(), m_state.shadowColor);
    }

    void Context::SetShadowColor(const Napi::CallbackInfo& info, const Napi::Value& value)
    {
        // Per spec an unparseable shadowColor is ignored, keeping the old value.
        const auto color = value.As<Napi::String>().Utf8Value();
        try
        {
            StringToColor(info.Env(), color);
        }
        catch (const Napi::Error&)
        {
            return;
        }

        m_state.shadowColor = color;
    }

    Napi::Value Context::GetShadowBlur(const Napi::CallbackInfo& info)
    {
        return Napi::Number::New(info.Env(), m_state.shadowBlur);
    }

    void Context::SetShadowBlur(const Napi::CallbackInfo& info, const Napi::Value& value)
    {
        // Per spec, negative and non-finite values are ignored.
        const double blur = value.As<Napi::Number>().DoubleValue();
        if (!std::isfinite(blur) || blur < 0.0)
        {
            return;
        }

        m_state.shadowBlur = blur;
        WarnShadowUnsupported();
    }

    Napi::Value Context::GetShadowOffsetX(const Napi::CallbackInfo& info)
    {
        return Napi::Number::New(info.Env(), m_state.shadowOffsetX);
    }

    void Context::SetShadowOffsetX(const Napi::CallbackInfo& info, const Napi::Value& value)
    {
        const double offset = value.As<Napi::Number>().DoubleValue();
        if (!std::isfinite(offset))
        {
            return;
        }

        m_state.shadowOffsetX = offset;
        WarnShadowUnsupported();
    }

    Napi::Value Context::GetShadowOffsetY(const Napi::CallbackInfo& info)
    {
        return Napi::Number::New(info.Env(), m_state.shadowOffsetY);
    }

    void Context::SetShadowOffsetY(const Napi::CallbackInfo& info, const Napi::Value& value)
    {
        const double offset = value.As<Napi::Number>().DoubleValue();
        if (!std::isfinite(offset))
        {
            return;
        }

        m_state.shadowOffsetY = offset;
        WarnShadowUnsupported();
    }
}
