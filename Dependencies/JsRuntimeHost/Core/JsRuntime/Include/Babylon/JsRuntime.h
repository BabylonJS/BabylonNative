#pragma once

#include <napi/env.h>
#include <Babylon/Api.h>

#include <functional>
#include <memory>
#include <mutex>

namespace Babylon
{
    class JsRuntime
    {
    public:
        class NativeObject
        {
            friend class JsRuntime;
            static constexpr auto JS_NATIVE_NAME = "_native";

        public:
            static Napi::Object BABYLON_API GetFromJavaScript(Napi::Env env)
            {
                return env.Global().Get(JS_NATIVE_NAME).As<Napi::Object>();
            }
        };

        struct InternalState;
        friend struct InternalState;

        // Any JavaScript errors that occur will bubble up as a Napi::Error C++ exception.
        // JsRuntime expects the provided dispatch function to handle this exception,
        // such as with a try/catch and logging the exception message.
        using DispatchFunctionT = std::function<void BABYLON_API (std::function<void BABYLON_API (Napi::Env)>)>;

        // Note: It is the contract of JsRuntime that its dispatch function must be usable
        // at the moment of construction. JsRuntime cannot be built with dispatch function
        // that captures a reference to a not-yet-completed object that will be completed
        // later -- an instance of an inheriting type, for example. The dispatch function
        // must be safely callable as soon as it is passed to the JsRuntime constructor.
        static JsRuntime& BABYLON_API CreateForJavaScript(Napi::Env, DispatchFunctionT);
        static JsRuntime& BABYLON_API GetFromJavaScript(Napi::Env);
        void Dispatch(std::function<void BABYLON_API (Napi::Env)>);

    protected:
        JsRuntime(const JsRuntime&) = delete;
        JsRuntime& operator=(const JsRuntime&) = delete;

    private:
        friend class JsRuntimeScheduler;

        JsRuntime(Napi::Env, DispatchFunctionT);
        ~JsRuntime();

        // Returns a dispatch function that can outlive this JsRuntime. Calls made after
        // the JsRuntime is destroyed are dropped.
        DispatchFunctionT CreateSafeDispatchFunction() const;

        std::shared_ptr<InternalState> m_state{};
    };
}
