#pragma once

#include "JsRuntime.h"

namespace Babylon
{
    /**
     * Scheduler that invokes continuations via JsRuntime::Dispatch.
     * Intended to be consumed by arcana.cpp tasks. Continuations scheduled
     * after the JsRuntime is destroyed are dropped without running.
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
            m_dispatchFunction([callable{std::forward<CallableT>(callable)}](Napi::Env) {
                callable();
            });
        }

    private:
        JsRuntime::DispatchFunctionT m_dispatchFunction;
    };
}
