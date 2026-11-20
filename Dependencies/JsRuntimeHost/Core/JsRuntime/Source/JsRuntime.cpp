#include "JsRuntime.h"
#include "Babylon/DebugTrace.h"

#include <mutex>
#include <utility>

namespace Babylon
{
#ifdef JSRUNTIMEHOST_JSRUNTIME_TEST_HOOKS
    namespace
    {
        std::mutex g_droppedDispatchTestHookMutex{};
        std::function<void()> g_droppedDispatchTestHook{};
    }

    namespace Internal
    {
        // Test-only: lets tests observe that work dispatched after shutdown was dropped.
        void SetDroppedDispatchTestHook(std::function<void()> hook)
        {
            std::scoped_lock lock{g_droppedDispatchTestHookMutex};
            g_droppedDispatchTestHook = std::move(hook);
        }

        // Called on the dropping thread after the dropped work has been destroyed.
        void InvokeDroppedDispatchTestHook()
        {
            std::function<void()> hook{};
            {
                std::scoped_lock lock{g_droppedDispatchTestHookMutex};
                hook = g_droppedDispatchTestHook;
            }

            if (hook)
            {
                hook();
            }
        }
    }
#endif

    namespace
    {
        void OnDispatchDropped(std::function<void BABYLON_API(Napi::Env)>& function)
        {
            function = nullptr;
#ifdef JSRUNTIMEHOST_JSRUNTIME_TEST_HOOKS
            Internal::InvokeDroppedDispatchTestHook();
#endif
        }
    }

    struct JsRuntime::InternalState
    {
        explicit InternalState(DispatchFunctionT dispatchFunction)
            : DispatchFunction{std::move(dispatchFunction)}
        {
        }

        void Dispatch(std::function<void BABYLON_API(Napi::Env)> function)
        {
            {
                // Keep the host enqueue and Shutdown mutually exclusive: copying the dispatch
                // function out of the lock would allow it to run after the host is gone.
                std::scoped_lock lock{Mutex};
                if (DispatchFunction)
                {
                    DispatchFunction([function = std::move(function)](Napi::Env env) {
                        function(env);

                        // The environment will be in a pending exceptional state if
                        // Napi::Error::ThrowAsJavaScriptException is invoked within the
                        // previous function. Throw and clear the pending exception here to
                        // bubble up the exception to the dispatcher.
                        if (env.IsExceptionPending())
                        {
                            throw env.GetAndClearPendingException();
                        }
                    });
                    return;
                }
            }

            OnDispatchDropped(function);
        }

        void Shutdown()
        {
            DispatchFunctionT dispatchFunction{};
            {
                std::scoped_lock lock{Mutex};
                std::swap(dispatchFunction, DispatchFunction);
            }
            // Captured objects may dispatch from their destructors. Release them unlocked.
        }

        DispatchFunctionT DispatchFunction;
        std::mutex Mutex;
    };

    namespace
    {
        static constexpr auto JS_RUNTIME_NAME = "runtime";
        static constexpr auto JS_BABYLON_NAME = "_babylon";
    }

    JsRuntime::JsRuntime(Napi::Env env, DispatchFunctionT dispatchFunction)
        : m_state{std::make_shared<InternalState>(std::move(dispatchFunction))}
    {
        auto global = env.Global();

        if (global.Get(NativeObject::JS_NATIVE_NAME).IsUndefined())
        {
            auto nativeObject = Napi::Object::New(env);
            global.Set(NativeObject::JS_NATIVE_NAME, nativeObject);
        }

        auto babylon = Napi::Object::New(env);
        global.Set(JS_BABYLON_NAME, babylon);

        auto value = Napi::External<JsRuntime>::New(env, this, [](Napi::Env, JsRuntime* runtime) { delete runtime; });
        auto prop = Napi::PropertyDescriptor::Value(JS_RUNTIME_NAME, value, napi_default);
        babylon.DefineProperty(prop);

        DEBUG_TRACE("JsRuntime created");
    }

    JsRuntime::~JsRuntime()
    {
        Close(m_state);
    }

    void JsRuntime::Close(const std::shared_ptr<InternalState>& state)
    {
        if (state)
        {
            state->Shutdown();
        }
    }

    JsRuntime& BABYLON_API JsRuntime::CreateForJavaScript(Napi::Env env, DispatchFunctionT dispatchFunction)
    {
        auto* runtime = new JsRuntime(env, std::move(dispatchFunction));
        return *runtime;
    }

    JsRuntime& JsRuntime::GetFromJavaScript(Napi::Env env)
    {
        return *env.Global()
                    .Get(JS_BABYLON_NAME)
                    .As<Napi::Object>()
                    .Get(JS_RUNTIME_NAME)
                    .As<Napi::External<JsRuntime>>()
                    .Data();
    }

    void JsRuntime::Dispatch(std::function<void BABYLON_API(Napi::Env)> function)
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
            else
            {
                OnDispatchDropped(function);
            }
        };
    }
}
