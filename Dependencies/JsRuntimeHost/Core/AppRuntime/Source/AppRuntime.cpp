#include "AppRuntime.h"

#include "DelayedTaskScheduler.h"

#include <arcana/threading/cancellation.h>
#include <arcana/threading/dispatcher.h>

#include <cassert>
#include <optional>
#include <mutex>
#include <thread>
#include <type_traits>

namespace Babylon
{
#ifdef JSRUNTIMEHOST_JSRUNTIME_TEST_HOOKS
    namespace Internal
    {
        // Test-only hook defined in JsRuntime.cpp.
        void InvokeDroppedDispatchTestHook();
    }
#endif

    class AppRuntime::Impl
    {
    public:
        template<typename CallableT>
        void Append(CallableT callable)
        {
            if constexpr (std::is_copy_constructible<CallableT>::value)
            {
                m_dispatcher.queue([this, callable = std::move(callable)]() {
                    callable(m_env.value());
                });
            }
            else
            {
                m_dispatcher.queue([this, callablePtr = std::make_shared<CallableT>(std::move(callable))]() {
                    (*callablePtr)(m_env.value());
                });
            }

            std::scoped_lock lock{m_dispatchLoopWakerMutex};
            if (m_dispatchLoopWaker)
            {
                m_dispatchLoopWaker();
            }
        }

        std::mutex m_dispatchLoopWakerMutex{};
        std::function<void()> m_dispatchLoopWaker{};

        struct SafeDispatchState
        {
            std::mutex Mutex{};
            AppRuntime* Runtime{};
        };
        std::shared_ptr<SafeDispatchState> m_safeDispatchState{std::make_shared<SafeDispatchState>()};

        std::optional<Napi::Env> m_env{};
        std::optional<std::scoped_lock<std::mutex>> m_suspensionLock{};
        arcana::cancellation_source m_cancelSource{};
        arcana::manual_dispatcher<128> m_dispatcher{};
        std::unique_ptr<Internal::DelayedTaskScheduler> m_delayedTaskScheduler{std::make_unique<Internal::DelayedTaskScheduler>()};
        bool m_delayedTaskSchedulerRegistered{};
        std::function<void()> m_beforeEnvironmentShutdown;
        std::thread m_thread;
    };

#ifdef JSRUNTIMEHOST_APPRUNTIME_TEST_HOOKS
    namespace
    {
        std::mutex g_teardownTestHookMutex{};
        std::function<void()> g_teardownTestHook{};

        // Test-only: runs on the destroying thread after ~AppRuntime has cancelled the dispatch
        // loop and before it joins the JavaScript thread.
        void InvokeTeardownTestHook()
        {
            std::function<void()> hook{};
            {
                std::scoped_lock lock{g_teardownTestHookMutex};
                hook = g_teardownTestHook;
            }

            if (hook)
            {
                hook();
            }
        }
    }

    namespace Internal
    {
        void SetAppRuntimeTeardownTestHook(std::function<void()> hook)
        {
            std::scoped_lock lock{g_teardownTestHookMutex};
            g_teardownTestHook = std::move(hook);
        }
    }
#endif

    void AppRuntime::RunDispatcher()
    {
        while (!m_impl->m_cancelSource.cancelled())
        {
            m_impl->m_dispatcher.blocking_tick(m_impl->m_cancelSource);
        }
    }

    void AppRuntime::TickDispatcher()
    {
        m_impl->m_dispatcher.tick(m_impl->m_cancelSource);
    }

    bool AppRuntime::IsDispatchLoopCancelled() const
    {
        return m_impl->m_cancelSource.cancelled();
    }

    void AppRuntime::SetDispatchLoopWaker(std::function<void()> waker)
    {
        std::scoped_lock lock{m_impl->m_dispatchLoopWakerMutex};
        m_impl->m_dispatchLoopWaker = std::move(waker);
    }

    AppRuntime::AppRuntime() :
        AppRuntime{{}}
    {
    }

    AppRuntime::AppRuntime(Options options)
        : AppRuntime{std::move(options), {}}
    {
    }

    AppRuntime::AppRuntime(Options options, std::function<void()> beforeEnvironmentShutdown)
        : m_options{std::move(options)}
        , m_impl{std::make_unique<Impl>()}
    {
        m_impl->m_safeDispatchState->Runtime = this;
        m_impl->m_beforeEnvironmentShutdown = std::move(beforeEnvironmentShutdown);
        m_impl->m_thread = std::thread{[this] { RunPlatformTier(); }};

        Dispatch([this](Napi::Env env) {
            JsRuntime::CreateForJavaScript(env, CreateSafeDispatchFunction());
            Internal::DelayedTaskScheduler::SetForJavaScript(env, GetDelayedTaskScheduler());
            m_impl->m_delayedTaskSchedulerRegistered = true;
        });
    }

    AppRuntime::~AppRuntime()
    {
        // Stop accepting work from dispatch functions that can outlive this object
        // (JsRuntime, ScriptLoader, scheduled continuations) before it is destroyed.
        {
            std::scoped_lock lock{m_impl->m_safeDispatchState->Mutex};
            m_impl->m_safeDispatchState->Runtime = nullptr;
        }

        if (m_impl->m_suspensionLock.has_value())
        {
            m_impl->m_suspensionLock.reset();
        }

        // Cancel immediately so pending work is dropped promptly, then append
        // a no-op work item to wake the worker thread from blocking_tick. The
        // no-op goes through push() which acquires the queue mutex, avoiding
        // the race where a bare notify_all() can be missed by wait().
        //
        // NOTE: This preserves the existing shutdown behavior where pending
        // callbacks are dropped on cancellation. A more complete solution
        // would add cooperative shutdown (e.g. NotifyDisposing/Rundown) so
        // consumers can finish cleanup work before the runtime is destroyed.
        m_impl->m_cancelSource.cancel();
        m_impl->Append([](Napi::Env) {});

#ifdef JSRUNTIMEHOST_APPRUNTIME_TEST_HOOKS
        InvokeTeardownTestHook();
#endif

        m_impl->m_thread.join();
    }

    void AppRuntime::Run(Napi::Env env)
    {
        m_impl->m_env = std::make_optional(env);

        m_impl->m_dispatcher.set_affinity(std::this_thread::get_id());

        RunDispatchLoop();

        Napi::HandleScope scope{env};
        if (auto cleanup = std::move(m_impl->m_beforeEnvironmentShutdown))
        {
            cleanup();
        }
        ShutdownEnvironment(env);

        if (m_impl->m_delayedTaskSchedulerRegistered)
        {
            Internal::DelayedTaskScheduler::ClearFromJavaScript(env);
            m_impl->m_delayedTaskSchedulerRegistered = false;
        }
        GetDelayedTaskScheduler().Shutdown();

        // The dispatcher can be non-empty if something is dispatched after cancellation.
        m_impl->m_dispatcher.clear();
    }

    Internal::DelayedTaskScheduler& AppRuntime::GetDelayedTaskScheduler()
    {
        return *m_impl->m_delayedTaskScheduler;
    }

    void AppRuntime::Suspend()
    {
        auto suspensionMutex = std::make_shared<std::mutex>();
        m_impl->m_suspensionLock.emplace(*suspensionMutex);
        m_impl->Append([suspensionMutex{std::move(suspensionMutex)}](Napi::Env) {
            std::scoped_lock lock{*suspensionMutex};
        });
    }

    void AppRuntime::Resume()
    {
        m_impl->m_suspensionLock.reset();
    }

    void AppRuntime::Dispatch(Dispatchable<void(Napi::Env)> func)
    {
        m_impl->Append([this, func{std::move(func)}](Napi::Env env) mutable {
            Execute([this, env, func{std::move(func)}]() mutable {
                // Some engines (notably Hermes) require an open NAPI handle
                // scope before any napi_* call that materializes a value.
                // The other engines (V8/Chakra/JSC) already provide an outer
                // scope at the RunEnvironmentTier level, so this extra
                // scope is harmless there but mandatory for Hermes.
                Napi::HandleScope scope{env};

                try
                {
                    func(env);
                }
                catch (const Napi::Error& error)
                {
                    m_options.UnhandledExceptionHandler(error);
                }
                catch (...)
                {
                    assert(false);
                    std::abort();
                }

                // Drain engine-level microtasks/jobs queued during the
                // callback (Promise continuations, queueMicrotask, etc.) so
                // they run before the next top-level Dispatch.  No-op for
                // engines that drain automatically; Hermes needs an explicit
                // pump.
                DrainMicrotasks(env);
            });
        });
    }

    JsRuntime::DispatchFunctionT AppRuntime::CreateSafeDispatchFunction() const
    {
        return [state = m_impl->m_safeDispatchState](std::function<void BABYLON_API(Napi::Env)> func) {
            {
                // Held across Dispatch so ~AppRuntime, which clears Runtime under this mutex, can't
                // destroy the runtime mid-call. Dispatch only queues the work and doesn't block.
                std::scoped_lock lock{state->Mutex};
                if (state->Runtime != nullptr)
                {
                    state->Runtime->Dispatch(std::move(func));
                    return;
                }
            }

#ifdef JSRUNTIMEHOST_JSRUNTIME_TEST_HOOKS
            func = nullptr;
            Internal::InvokeDroppedDispatchTestHook();
#endif
        };
    }
}
