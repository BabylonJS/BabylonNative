#include "AppRuntime.h"
#include "AppRuntime_PromiseRejection.h"
#include <napi/env.h>

#ifdef _WIN32
#pragma warning(push)
// cast from int64 to int32
#pragma warning(disable : 4244)
#endif
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wshorten-64-to-32"
#endif
#include <quickjs.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
#ifdef _WIN32
#pragma warning(pop)
#endif

#include <utility>

namespace Babylon
{
    namespace
    {
        class QuickJSRejection final
        {
        public:
            QuickJSRejection(JSContext* context, JSValueConst promise, JSValueConst reason)
                : m_context{context}
                , m_promise{JS_DupValue(context, promise)}
                , m_reason{JS_DupValue(context, reason)}
            {
            }

            QuickJSRejection(QuickJSRejection&& other) noexcept
                : m_context{other.m_context}
                , m_promise{std::exchange(other.m_promise, JS_UNDEFINED)}
                , m_reason{std::exchange(other.m_reason, JS_UNDEFINED)}
            {
            }

            QuickJSRejection& operator=(QuickJSRejection&& other) noexcept
            {
                std::swap(m_context, other.m_context);
                std::swap(m_promise, other.m_promise);
                std::swap(m_reason, other.m_reason);
                return *this;
            }

            ~QuickJSRejection()
            {
                JS_FreeValue(m_context, m_promise);
                JS_FreeValue(m_context, m_reason);
            }

            // In the QuickJS Node-API implementation, a napi_value points to a JSValue.
            napi_value Promise() const
            {
                return reinterpret_cast<napi_value>(const_cast<JSValue*>(&m_promise));
            }

            napi_value Reason() const
            {
                return reinterpret_cast<napi_value>(const_cast<JSValue*>(&m_reason));
            }

            bool IsPromise(JSValueConst promise) const
            {
                return JS_VALUE_GET_PTR(m_promise) == JS_VALUE_GET_PTR(promise);
            }

        private:
            JSContext* m_context;
            JSValue m_promise;
            JSValue m_reason;
        };

        using QuickJSRejectionTracker = Internal::PromiseRejectionTracker<QuickJSRejection>;

        void OnPromiseRejection(JSContext* context, JSValueConst promise, JSValueConst reason, bool isHandled, void* opaque)
        {
            auto& tracker = *static_cast<QuickJSRejectionTracker*>(opaque);
            if (isHandled)
            {
                tracker.Remove([promise](const QuickJSRejection& rejection) { return rejection.IsPromise(promise); });
            }
            else
            {
                tracker.Add({context, promise, reason});
            }
        }
    }

    void AppRuntime::RunEnvironmentTier(const char* /*executablePath*/)
    {
        // Create the runtime.
        JSRuntime* runtime = JS_NewRuntime();
        if (!runtime)
        {
            throw std::runtime_error{"Failed to create QuickJS runtime"};
        }

        // Create the context.
        JSContext* context = JS_NewContext(runtime);
        if (!context)
        {
            JS_FreeRuntime(runtime);
            throw std::runtime_error{"Failed to create QuickJS context"};
        }

        // Use the context within a scope.
        {
            Napi::Env env = Napi::Attach(context);

            {
                const auto report = [this](Napi::Value promise, Napi::Value reason) {
                    OnUnhandledRejection(promise, reason);
                };
                QuickJSRejectionTracker rejectionTracker{*this, report};
                JS_SetHostPromiseRejectionTracker(runtime, OnPromiseRejection, &rejectionTracker);

                Run(env);

                JS_SetHostPromiseRejectionTracker(runtime, nullptr, nullptr);
            }

            Napi::Detach(env);
        }

        // Destroy the context and runtime.
        JS_FreeContext(context);
        JS_FreeRuntime(runtime);
    }

    bool AppRuntime::SupportsUnhandledRejectionTracking()
    {
        return true;
    }

    void AppRuntime::ShutdownEnvironment(Napi::Env)
    {
    }

    void AppRuntime::DrainMicrotasks(Napi::Env env)
    {
        // QuickJS does not auto-drain its job queue. Promise continuations,
        // queueMicrotask callbacks, etc. are queued as "pending jobs" and only
        // run when explicitly pumped. We drain them here, after each user
        // callback, so async code observes the same "between turns" semantics
        // it gets on the auto-draining engines (V8/Chakra/JSC).
        JSRuntime* runtime = JS_GetRuntime(Napi::GetContext(env));
        JSContext* pending_ctx;
        while (JS_ExecutePendingJob(runtime, &pending_ctx) > 0)
        {
        }
    }

    void AppRuntime::RunDispatchLoop()
    {
        RunDispatcher();
    }
}
