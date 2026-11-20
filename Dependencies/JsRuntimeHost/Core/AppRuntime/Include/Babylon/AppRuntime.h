#pragma once

#include "Dispatchable.h"

#include <Babylon/JsRuntime.h>

#include <napi/utilities.h>

#include <memory>
#include <functional>
#include <exception>

namespace Babylon
{
    namespace Internal
    {
        class DelayedTaskScheduler;
    }

    class AppRuntime final
    {
    public:
        class Options
        {
        public:
            // Optional handler for unhandled exceptions.
            std::function<void(const Napi::Error&)> UnhandledExceptionHandler{DefaultUnhandledExceptionHandler};



            // Defines whether to enable the debugger. Only implemented for V8 and Chakra.
            bool EnableDebugger{false};

            // Waits for the debugger to be attached before the execution of any script. Only implemented for V8.
            bool WaitForDebugger{false};

            // Optional final runtime-thread notification after engine and
            // environment teardown. The callback is the thread's last action
            // and must not access that runtime's Napi objects.
            std::function<void()> ThreadExitHandler{};
        };

        AppRuntime();
        AppRuntime(Options options);
        ~AppRuntime();

        // Copy semantics
        AppRuntime(const AppRuntime&) = delete;
        AppRuntime& operator=(const AppRuntime&) = delete;

        // Move semantics
        AppRuntime(AppRuntime&&) = delete;
        AppRuntime& operator=(AppRuntime&&) = delete;

        void Suspend();
        void Resume();

        // Permanently stop accepting work and exit after the currently
        // executing dispatch returns. Unlike Terminate(), this does not
        // interrupt JavaScript in the middle of its current task.
        void Close();

        // Permanently stop accepting work and request interruption of any
        // JavaScript currently executing. The interruption is immediate on
        // engines with an interrupt hook (including system JavaScriptCore) and
        // cooperative between dispatches on the remaining engines.
        void Terminate();

        void Dispatch(Dispatchable<void(Napi::Env)> callback);

        // Returns a dispatch function that can outlive this AppRuntime. Calls made after
        // the AppRuntime starts shutting down are dropped without running.
        JsRuntime::DispatchFunctionT CreateSafeDispatchFunction() const;

        // Default unhandled exception handler that outputs the error message to the program output.
        static void BABYLON_API DefaultUnhandledExceptionHandler(const Napi::Error& error);

    private:
        // These three methods are the mechanism by which platform- and JavaScript-specific
        // code can be "injected" into the execution of the JavaScript thread. These three
        // functions are implemented in separate files, thus allowing implementations to be
        // mixed and matched by the build system based on the platform and JavaScript engine
        // being targeted, without resorting to virtuality. An important nuance of these
        // functions is that they are all intended to call each other: RunPlatformTier MUST
        // call RunEnvironmentTier, which MUST create the initial Napi::Env and pass it to
        // Run. This arrangement allows not only for an arbitrary assemblage of platforms,
        // but it also allows us to respect the requirement by certain platforms (notably V8)
        // that certain program state be allocated and stored only on the stack.
        void RunPlatformTier();
        void RunEnvironmentTier(const char* executablePath = ".");
        void Run(Napi::Env);

        // Engine-specific hook to stop task routing before joining the scheduler
        // and discarding queued work, while the environment is still attached.
        void ShutdownEnvironment(Napi::Env env);

        // This method is called from Dispatch to allow platform-specific code to add
        // extra logic around the invocation of a dispatched callback.
        void Execute(Dispatchable<void()> callback);

        // Engine-specific hook called from Dispatch immediately after each user
        // callback completes. Its job is to drain the engine's microtask/job
        // queue (Promise continuations, queueMicrotask callbacks, etc.) so they
        // run before the next top-level dispatch. Most engines auto-drain at
        // scope exit, so the implementation is a no-op for Chakra/V8/JSC/JSI.
        // Hermes and QuickJS do NOT auto-drain: their implementations pump the
        // queue explicitly (Napi::DrainJobs / JS_ExecutePendingJob).
        void DrainMicrotasks(Napi::Env env);

        // Engine-specific hook that runs the JavaScript thread's dispatch loop until the runtime
        // is destroyed. Most engines call RunDispatcher, which blocks on the dispatcher queue.
        // JavaScriptCore on Apple platforms runs the thread's CFRunLoop instead, because
        // JavaScriptCore completes some engine work there (notably async WebAssembly promises).
        void RunDispatchLoop();

        // Helpers for RunDispatchLoop implementations. RunDispatcher blocks on the dispatcher
        // queue until cancelled. A loop that waits on something else instead calls TickDispatcher
        // to run queued work, and registers a waker that Dispatch calls after queueing work.
        void RunDispatcher();
        void TickDispatcher();
        bool IsDispatchLoopCancelled() const;
        void SetDispatchLoopWaker(std::function<void()> waker);

        Internal::DelayedTaskScheduler& GetDelayedTaskScheduler();

        // Engine tiers may query the shared termination flag without exposing
        // engine types in the public API.
        bool IsTerminationRequested() const noexcept;

        // Execution watchdogs use a separate flag so Close() can finish the
        // current task while Terminate() can still interrupt a tight loop.
        bool IsExecutionTerminationRequested() const noexcept;

        Options m_options;

        class Impl;
        std::unique_ptr<Impl> m_impl;
    };
}
