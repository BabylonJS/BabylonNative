#pragma once

#include <napi/napi.h>
#include <Babylon/Api.h>

#include <functional>
#include <memory>
#include <mutex>

namespace Babylon
{
    class JsRuntime
    {
    public:
        struct InternalState;
        using DispatchFunctionT = std::function<void(std::function<void BABYLON_API(Napi::Env)>)>;

        // Note: It is the contract of JsRuntime that its dispatch function must be usable
        // at the moment of construction. JsRuntime cannot be built with dispatchers that
        // capture initializing objects, for example, because a reference to an uninitialized
        // instance is dangerous at best and completely broken (calling pure virtual functions,
        // for example) at worst. Validating that this rule is followed inside JsRuntime by
        // calling Dispatch during construction does not work because the mechanism runs
        // asynchronously, meaning validation races with initialization and usually loses.
        static JsRuntime& BABYLON_API CreateForJavaScript(Napi::Env, DispatchFunctionT);
        static JsRuntime& BABYLON_API GetFromJavaScript(Napi::Env);
        void BABYLON_API Dispatch(std::function<void BABYLON_API(Napi::Env)>);

        class NativeObject
        {
        public:
            static Napi::Object BABYLON_API GetFromJavaScript(Napi::Env env)
            {
                return env.Global().Get(JS_NATIVE_NAME).As<Napi::Object>();
            }

        private:
            friend class JsRuntime;
            static constexpr auto JS_NATIVE_NAME = "_native";
        };

        JsRuntime(const JsRuntime&) = delete;
        JsRuntime(JsRuntime&&) = delete;
        JsRuntime& operator=(const JsRuntime&) = delete;

    private:
        friend class AppRuntime;
        friend class JsRuntimeScheduler;

        JsRuntime(Napi::Env, DispatchFunctionT);
        ~JsRuntime();

        // Returns a dispatch function that can outlive this JsRuntime. Calls made after
        // the JsRuntime is closed or destroyed are dropped.
        DispatchFunctionT CreateSafeDispatchFunction() const;
        static void Close(const std::shared_ptr<InternalState>&);

        std::shared_ptr<InternalState> m_state{};
    };
}
