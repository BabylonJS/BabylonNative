#include "Window.h"

#include <Babylon/Graphics/DeviceContext.h>
#include <Babylon/Polyfills/Scheduling.h>

#include <basen.hpp>

namespace Babylon::Polyfills::Internal
{
    namespace
    {
        constexpr auto JS_CLASS_NAME = "Window";
        constexpr auto JS_SELF_NAME = "self";
        constexpr auto JS_A_TO_B_NAME = "atob";
        constexpr auto JS_ADD_EVENT_LISTENER_NAME = "addEventListener";
        constexpr auto JS_REMOVE_EVENT_LISTENER_NAME = "removeEventListener";
        constexpr auto JS_DEVICE_PIXEL_RATIO_NAME = "devicePixelRatio";

        void ThrowIfInvalidWindowGetterReceiver(const Napi::CallbackInfo& info)
        {
            Napi::Env env{info.Env()};
            Napi::Value receiver{info.This()};
            if (!receiver.IsUndefined() && !receiver.IsNull() && !receiver.StrictEquals(env.Global()))
            {
                throw Napi::TypeError::New(env, "Illegal invocation");
            }
        }

        void DefineReplaceableGlobalProperty(Napi::Env env, Napi::Object global, const char* name, Napi::Function getter)
        {
            Napi::Object descriptor{Napi::Object::New(env)};
            descriptor.Set("enumerable", Napi::Value::From(env, true));
            descriptor.Set("configurable", Napi::Value::From(env, true));
            descriptor.Set("get", getter);
            descriptor.Set(
                "set",
                Napi::Function::New(
                    env,
                    [name](const Napi::CallbackInfo& info) {
                        Napi::Env env{info.Env()};
                        Napi::Object globalObj{env.Global()};
                        if (!info.This().StrictEquals(globalObj))
                        {
                            throw Napi::TypeError::New(env, "Illegal invocation");
                        }
                        Napi::Value value = info.Length() > 0 ? info[0] : env.Undefined();
                        Napi::Object dataDescriptor{Napi::Object::New(env)};
                        dataDescriptor.Set("value", value);
                        dataDescriptor.Set("writable", Napi::Value::From(env, true));
                        dataDescriptor.Set("enumerable", Napi::Value::From(env, true));
                        dataDescriptor.Set("configurable", Napi::Value::From(env, true));
                        Napi::Object object{globalObj.Get("Object").As<Napi::Object>()};
                        Napi::Function defineProperty{object.Get("defineProperty").As<Napi::Function>()};
                        defineProperty.Call(object, {globalObj, Napi::String::New(env, name), dataDescriptor});
                    }));
            Napi::Object object{global.Get("Object").As<Napi::Object>()};
            Napi::Function defineProperty{object.Get("defineProperty").As<Napi::Function>()};
            defineProperty.Call(object, {global, Napi::String::New(env, name), descriptor});
        }

        bool ShouldInstallWindowSelfAccessor(Napi::Env env, Napi::Object global)
        {
            Napi::Object object{global.Get("Object").As<Napi::Object>()};
            Napi::Function getOwnPropertyDescriptor{object.Get("getOwnPropertyDescriptor").As<Napi::Function>()};
            Napi::Value descValue{getOwnPropertyDescriptor.Call(object, {global, Napi::String::New(env, JS_SELF_NAME)})};
            if (descValue.IsUndefined())
            {
                return true;
            }

            // If JsRuntime already initialized a default `self = globalThis` data property
            // (see BabylonJS/BabylonNative#2277), upgrade it to the HTML Window [Replaceable]
            // accessor while preserving any custom host binding or non-default descriptor.
            Napi::Object desc{descValue.As<Napi::Object>()};
            Napi::Value currentValue{desc.Get("value")};
            const bool isDefaultValue{currentValue.IsUndefined() || currentValue.StrictEquals(global)};
            return isDefaultValue &&
                   desc.Get("writable").ToBoolean().Value() &&
                   desc.Get("enumerable").ToBoolean().Value() &&
                   desc.Get("configurable").ToBoolean().Value();
        }
    }

    void Window::Initialize(Napi::Env env)
    {
        Napi::HandleScope scope{env};

        Napi::Function constructor = DefineClass(
            env,
            JS_CLASS_NAME,
            {});

        auto global = env.Global();
        auto jsNative = JsRuntime::NativeObject::GetFromJavaScript(env);
        auto jsWindow = constructor.New({});

        jsNative.Set(JS_WINDOW_NAME, jsWindow);

        Scheduling::Initialize(env);

        if (ShouldInstallWindowSelfAccessor(env, global))
        {
            // HTML declares Window.self as [Replaceable]: configurable,
            // enumerable accessor returning the global Window object whose
            // setter replaces the own property with a plain data property.
            DefineReplaceableGlobalProperty(
                env,
                global,
                JS_SELF_NAME,
                Napi::Function::New(
                    env,
                    [](const Napi::CallbackInfo& info) -> Napi::Value {
                        ThrowIfInvalidWindowGetterReceiver(info);
                        return info.Env().Global();
                    },
                    JS_SELF_NAME));
        }

        if (global.Get(JS_A_TO_B_NAME).IsUndefined())
        {
            global.Set(JS_A_TO_B_NAME, Napi::Function::New(env, &Window::DecodeBase64, JS_A_TO_B_NAME));
        }

        if (global.Get(JS_ADD_EVENT_LISTENER_NAME).IsUndefined())
        {
            global.Set(JS_ADD_EVENT_LISTENER_NAME, Napi::Function::New(env, &Window::AddEventListener, JS_ADD_EVENT_LISTENER_NAME));
        }

        if (global.Get(JS_REMOVE_EVENT_LISTENER_NAME).IsUndefined())
        {
            global.Set(JS_REMOVE_EVENT_LISTENER_NAME, Napi::Function::New(env, &Window::RemoveEventListener, JS_REMOVE_EVENT_LISTENER_NAME));
        }

        if (global.Get(JS_DEVICE_PIXEL_RATIO_NAME).IsUndefined())
        {
            // CSSOM View declares Window.devicePixelRatio as [Replaceable]:
            // configurable, enumerable, and assigning shadows the getter with a
            // plain own data property without throwing in strict mode.
            DefineReplaceableGlobalProperty(
                env,
                global,
                JS_DEVICE_PIXEL_RATIO_NAME,
                Napi::Function::New(env, &Window::GetDevicePixelRatio, JS_DEVICE_PIXEL_RATIO_NAME));
        }
    }

    Window& Window::GetFromJavaScript(Napi::Env env)
    {
        return *Window::Unwrap(JsRuntime::NativeObject::GetFromJavaScript(env).Get(JS_WINDOW_NAME).As<Napi::Object>());
    }

    Window::Window(const Napi::CallbackInfo& info)
        : Napi::ObjectWrap<Window>{info}
        , m_runtime{JsRuntime::GetFromJavaScript(info.Env())}
    {
    }

    Napi::Value Window::DecodeBase64(const Napi::CallbackInfo& info)
    {
        std::string encodedData = info[0].As<Napi::String>().Utf8Value();
        std::u16string decodedData;
        bn::decode_b64(encodedData.begin(), encodedData.end(), std::back_inserter(decodedData));
        return Napi::Value::From(info.Env(), decodedData);
    }

    void Window::AddEventListener(const Napi::CallbackInfo& /*info*/)
    {
        // TODO: handle events
    }

    void Window::RemoveEventListener(const Napi::CallbackInfo& /*info*/)
    {
        // TODO: handle events
    }

    Napi::Value Window::GetDevicePixelRatio(const Napi::CallbackInfo& info)
    {
        ThrowIfInvalidWindowGetterReceiver(info);
        auto env{info.Env()};
        try
        {
            return Napi::Value::From(env, Graphics::DeviceContext::GetFromJavaScript(env).GetDevicePixelRatio());
        }
        catch (const Napi::Error&)
        {
            // No graphics device context is registered (e.g. the NativeWebGPU /
            // WebGPU backend, which does not create a bgfx Graphics device).
            // Default to a 1.0 device-pixel ratio so windowing consumers — e.g.
            // WebGPUEngine's constructor, which reads devicePixelRatio — work
            // without a bgfx device rather than throwing "Invalid argument".
            return Napi::Value::From(env, 1.0f);
        }
    }
}

namespace Babylon::Polyfills::Window
{
    void BABYLON_API Initialize(Napi::Env env)
    {
        Internal::Window::Initialize(env);
    }
}
