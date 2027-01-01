#include "AppRuntime.h"
#include "AppRuntime_PromiseRejection.h"
#include <napi/env.h>

#include <optional>
#include <utility>

// Calls `function` with (promise, reason) for each promise that is still unhandled once the microtask
// queue is empty. Only declared in a private header (JSContextRefPrivate.h), and missing before macOS
// 10.15.4 and iOS 13.4. The declaration is weak so that it is null where it's missing.
extern "C" __attribute__((weak)) void JSGlobalContextSetUnhandledRejectionCallback(JSGlobalContextRef context, JSObjectRef function, JSValueRef* exception);

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#elif defined(JSRUNTIMEHOST_JAVASCRIPTCORE_GLIB)
#include <glib.h>
#include <future>
#include <mutex>
#include <thread>

namespace WTF
{
    // Exported by libjavascriptcoregtk but not declared in its public headers.
    void initializeMainThread();
}

namespace
{
    // JavaScriptCore's full collection timer uses WTF::MemoryPressureHandler, which on Linux
    // needs WTF's main RunLoop. WebKit creates it in WTF::initializeMainThread, which the
    // JavaScriptCore C API never calls, so the first timer-driven collection would crash.
    // initializeMainThread only has an effect once per process and binds the main RunLoop to
    // the calling thread, so it can't run on an AppRuntime thread that may exit while later
    // runtimes still use the RunLoop. Give it a dedicated thread that lives for the rest of
    // the process and keeps the RunLoop's GLib context pumped.
    void EnsureWtfMainRunLoop()
    {
        static std::once_flag once;
        std::call_once(once, [] {
            std::promise<void> initialized;
            std::thread{[&initialized] {
                // WTF's RunLoop adopts the thread-default context; use a private one rather
                // than the process-wide default context, which belongs to the application.
                GMainContext* context = g_main_context_new();
                g_main_context_push_thread_default(context);
                WTF::initializeMainThread();
                GMainLoop* loop = g_main_loop_new(context, FALSE);
                initialized.set_value();
                g_main_loop_run(loop);
            }}.detach();
            initialized.get_future().wait();
        });
    }
}
#endif

namespace Babylon
{
    namespace
    {
        // In the JavaScriptCore Node-API implementation, a napi_value is a JSValueRef.
        JSValueRef ToJSValue(napi_value value)
        {
            return reinterpret_cast<JSValueRef>(value);
        }

        class JavaScriptCoreRejection final
        {
        public:
            JavaScriptCoreRejection(JSContextRef context, napi_value promise, napi_value reason)
                : m_context{context}
                , m_promise{promise}
                , m_reason{reason}
            {
                JSValueProtect(m_context, ToJSValue(m_promise));
                JSValueProtect(m_context, ToJSValue(m_reason));
            }

            JavaScriptCoreRejection(JavaScriptCoreRejection&& other) noexcept
                : m_context{std::exchange(other.m_context, nullptr)}
                , m_promise{other.m_promise}
                , m_reason{other.m_reason}
            {
            }

            JavaScriptCoreRejection& operator=(JavaScriptCoreRejection&&) = delete;

            ~JavaScriptCoreRejection()
            {
                if (m_context != nullptr)
                {
                    JSValueUnprotect(m_context, ToJSValue(m_promise));
                    JSValueUnprotect(m_context, ToJSValue(m_reason));
                }
            }

            napi_value Promise() const
            {
                return m_promise;
            }

            napi_value Reason() const
            {
                return m_reason;
            }

        private:
            JSContextRef m_context;
            napi_value m_promise;
            napi_value m_reason;
        };
    }

    void AppRuntime::RunEnvironmentTier(const char*)
    {
#ifdef JSRUNTIMEHOST_JAVASCRIPTCORE_GLIB
        EnsureWtfMainRunLoop();

        // The VM binds to this thread's WTF RunLoop, which adopts the thread-default GLib main
        // context when it is first created. Make that a context RunDispatchLoop can iterate.
        GMainContext* mainContext = g_main_context_new();
        g_main_context_push_thread_default(mainContext);
#endif

        auto globalContext = JSGlobalContextCreateInGroup(nullptr, nullptr);

#if __APPLE__
        if (__builtin_available(iOS 16.4, macOS 13.3, *))
        {
            JSGlobalContextSetInspectable(globalContext, m_options.EnableDebugger);
        }
#endif

        Napi::Env env = Napi::Attach(globalContext);

        // JavaScriptCore has no way to remove the callback, so it checks whether the tracker is still there.
        std::optional<Internal::PromiseRejectionTracker<JavaScriptCoreRejection>> rejectionTracker{};
        if (SupportsUnhandledRejectionTracking())
        {
            rejectionTracker.emplace(*this, [this](Napi::Value promise, Napi::Value reason) {
                OnUnhandledRejection(promise, reason);
            });

            const napi_value callback{Napi::Function::New(env, [globalContext, &rejectionTracker](const Napi::CallbackInfo& info) {
                if (rejectionTracker.has_value())
                {
                    rejectionTracker->Add({globalContext, info[0], info[1]});
                }
            })};
            JSGlobalContextSetUnhandledRejectionCallback(
                globalContext, const_cast<JSObjectRef>(ToJSValue(callback)), nullptr);
        }

        Run(env);

        rejectionTracker.reset();

        JSGlobalContextRelease(globalContext);

        // Detach must come after JSGlobalContextRelease since it triggers finalizers which require env.
        Napi::Detach(env);

#ifdef JSRUNTIMEHOST_JAVASCRIPTCORE_GLIB
        g_main_context_pop_thread_default(mainContext);
        g_main_context_unref(mainContext);
#endif
    }

    bool AppRuntime::SupportsUnhandledRejectionTracking()
    {
        // Before the version in macOS 12 and iOS 15, JavaScriptCore empties the microtask queue whenever
        // a native function that a script called uses the JavaScriptCore API. If that function returns a
        // rejected promise, the callback runs before the script can handle it, so handled rejections
        // would be reported. The version used on Android is older than that too. Nothing in the engine's
        // API tells these versions apart, so this has to check the platform.
#if defined(__ANDROID__)
        return false;
#else
#if defined(__APPLE__)
        if (__builtin_available(macOS 12.0, iOS 15.0, *))
#endif
        {
            return JSGlobalContextSetUnhandledRejectionCallback != nullptr;
        }
        return false;
#endif
    }

    void AppRuntime::ShutdownEnvironment(Napi::Env)
    {
    }

    void AppRuntime::DrainMicrotasks(Napi::Env)
    {
        // JavaScriptCore drains microtasks automatically at script boundaries.
    }

#if defined(__APPLE__)
    // JavaScriptCore schedules some engine work on the CFRunLoop of the thread that created its
    // VM, notably settling asynchronous WebAssembly compile/instantiate promises (its
    // DeferredWorkTimer). Run this thread's CFRunLoop so that work executes, and wake it through
    // a run loop source whenever work is dispatched.
    void AppRuntime::RunDispatchLoop()
    {
        CFRunLoopSourceContext context{};
        context.info = this;
        context.perform = [](void* info) {
            static_cast<AppRuntime*>(info)->TickDispatcher();
        };

        CFRunLoopRef runLoop = CFRunLoopGetCurrent();
        CFRunLoopSourceRef source = CFRunLoopSourceCreate(kCFAllocatorDefault, 0, &context);
        CFRunLoopAddSource(runLoop, source, kCFRunLoopDefaultMode);

        SetDispatchLoopWaker([runLoop, source]() {
            CFRunLoopSourceSignal(source);
            CFRunLoopWakeUp(runLoop);
        });

        // Drain work queued before the waker was registered.
        CFRunLoopSourceSignal(source);

        while (!IsDispatchLoopCancelled())
        {
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, 1.0e10, true);
        }

        SetDispatchLoopWaker({});

        CFRunLoopSourceInvalidate(source);
        CFRelease(source);
    }
#elif defined(JSRUNTIMEHOST_JAVASCRIPTCORE_GLIB)
    // WebKitGTK's JavaScriptCore schedules the same engine work (such as settling asynchronous
    // WebAssembly promises) as GLib sources on the main context RunEnvironmentTier made
    // thread-default. Iterate that context, and wake it whenever work is dispatched.
    // g_main_context_wakeup makes the next iteration return immediately if the loop isn't
    // blocked yet, so a wake-up between TickDispatcher and the iteration isn't lost.
    void AppRuntime::RunDispatchLoop()
    {
        GMainContext* mainContext = g_main_context_get_thread_default();

        SetDispatchLoopWaker([mainContext]() {
            g_main_context_wakeup(mainContext);
        });

        while (!IsDispatchLoopCancelled())
        {
            TickDispatcher();
            g_main_context_iteration(mainContext, TRUE);
        }

        SetDispatchLoopWaker({});
    }
#else
    void AppRuntime::RunDispatchLoop()
    {
        RunDispatcher();
    }
#endif
}