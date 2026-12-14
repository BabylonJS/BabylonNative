#include "JsRuntime.h"
#include "Babylon/DebugTrace.h"

namespace Babylon
{
    struct JsRuntime::InternalState
    {
        explicit InternalState(DispatchFunctionT dispatchFunction)
            : DispatchFunction{std::move(dispatchFunction)}
        {
        }

        void Dispatch(std::function<void BABYLON_API(Napi::Env)> function)
        {
            std::scoped_lock lock{Mutex};
            if (!DispatchFunction)
            {
                return;
            }

            DispatchFunction([function = std::move(function)](Napi::Env env) {
                function(env);

                // The environment will be in a pending exceptional state if
                // Napi::Error::ThrowAsJavaScriptException is invoked within the
                // previous function. Throw and clear the pending exception here to
                // bubble up the exception to the the dispatcher.
                if (env.IsExceptionPending())
                {
                    throw env.GetAndClearPendingException();
                }
            });
        }

        void Shutdown()
        {
            DispatchFunctionT dispatchFunction{};
            std::scoped_lock lock{Mutex};
            std::swap(dispatchFunction, DispatchFunction);
        }

        DispatchFunctionT DispatchFunction;
        std::mutex Mutex;
    };

    namespace
    {
        static constexpr auto JS_RUNTIME_NAME = "runtime";
        static constexpr auto JS_WINDOW_NAME = "window";
    }

    JsRuntime::JsRuntime(Napi::Env env, DispatchFunctionT dispatchFunction)
        : m_state{std::make_shared<InternalState>(std::move(dispatchFunction))}
    {
        auto global = env.Global();

        if (global.Get(JS_WINDOW_NAME).IsUndefined())
        {
            global.Set(JS_WINDOW_NAME, global);
        }

        auto jsNative = Napi::Object::New(env);
        env.Global().Set(NativeObject::JS_NATIVE_NAME, jsNative);

        Napi::Value jsRuntime = Napi::External<JsRuntime>::New(env, this, [](Napi::Env, JsRuntime* runtime) { delete runtime; });
        jsNative.Set(JS_RUNTIME_NAME, jsRuntime);

        DEBUG_TRACE("JsRuntime created");
    }

    JsRuntime::~JsRuntime()
    {
        m_state->Shutdown();
    }

    JsRuntime& BABYLON_API JsRuntime::CreateForJavaScript(Napi::Env env, DispatchFunctionT dispatchFunction)
    {
        auto* runtime = new JsRuntime(env, std::move(dispatchFunction));
        return *runtime;
    }

    JsRuntime& BABYLON_API JsRuntime::GetFromJavaScript(Napi::Env env)
    {
        return *NativeObject::GetFromJavaScript(env)
                    .As<Napi::Object>()
                    .Get(JS_RUNTIME_NAME)
                    .As<Napi::External<JsRuntime>>()
                    .Data();
    }

    void JsRuntime::Dispatch(std::function<void BABYLON_API (Napi::Env)> function)
    {
        m_state->Dispatch(std::move(function));
    }

    JsRuntime::DispatchFunctionT JsRuntime::CreateSafeDispatchFunction() const
    {
        return [state = std::weak_ptr<InternalState>{m_state}](std::function<void BABYLON_API(Napi::Env)> function) {
            if (const auto sharedState = state.lock())
            {
                sharedState->Dispatch(std::move(function));
            }
        };
    }
}
