#pragma once

#include "JsRuntime.h"
#include <memory>
#include <type_traits>
#include <utility>

namespace Babylon
{
    /**
     * Scheduler that invokes continuations via JsRuntime::Dispatch.
     * Intended to be consumed by arcana.cpp tasks. Continuations scheduled
     * after the JsRuntime is closed or destroyed are dropped without running.
     */
    class JsRuntimeScheduler
    {
    public:
        explicit JsRuntimeScheduler(JsRuntime& runtime)
            : m_dispatchFunction{runtime.CreateSafeDispatchFunction()}
        {
        }

        template<typename CallableT>
        void operator()(CallableT&& callable) const
        {
            m_dispatchFunction([callable{std::forward<CallableT>(callable)}](Napi::Env env) mutable {
                // Preserve the original const, zero-argument invocation when available.
                if constexpr (std::is_invocable_v<const decltype(callable)&>)
                {
                    std::as_const(callable)();
                }
                else if constexpr (std::is_invocable_v<decltype(callable)&>)
                {
                    callable();
                }
                else
                {
                    callable(env);
                }
            });
        }

        template<typename JavaScriptStateT, typename CallableT>
        void DispatchWithJavaScriptState(std::unique_ptr<JavaScriptStateT> state, CallableT&& callable) const
        {
            // The state is created on the JavaScript thread and reclaimed there when dispatch runs.
            // If shutdown drops dispatch, retain only that JavaScript-bearing state; native captures
            // in callable are still released on the thread that observes the drop.
            auto callablePtr{std::make_shared<std::decay_t<CallableT>>(std::forward<CallableT>(callable))};
            auto* statePtr{state.release()};
            m_dispatchFunction([statePtr, callablePtr{std::move(callablePtr)}](Napi::Env) mutable {
                std::unique_ptr<JavaScriptStateT> state{statePtr};
                (*callablePtr)(*state);
            });
        }

    private:
        JsRuntime::DispatchFunctionT m_dispatchFunction;
    };
}
