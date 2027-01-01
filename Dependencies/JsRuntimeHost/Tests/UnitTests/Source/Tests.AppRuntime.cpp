#include <Babylon/AppRuntime.h>
#include <gtest/gtest.h>
#include <arcana/threading/blocking_concurrent_queue.h>
#include <napi/env.h>
#include <chrono>
#include <cstdlib>
#include <future>
#include <memory>
#include <stdexcept>
#include <thread>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

TEST(AppRuntime, DestroyDoesNotDeadlock)
{
    // Regression test verifying AppRuntime destruction doesn't deadlock.
    // Uses a global arcana hook to sleep while holding the queue mutex
    // before wait(), ensuring the worker is in the vulnerable window
    // when the destructor fires. See #147 for details on the bug and fix.
    //
    // The entire test runs on a separate thread so the gtest thread can
    // detect a deadlock via timeout without hanging the process.
    //
    // Test flow:
    //
    //   Test Thread                    Worker Thread
    //   -----------                    -------------
    //   1. Create AppRuntime           Worker starts, enters blocking_tick
    //      Wait for init to complete
    //   2. Install hook
    //      Dispatch(no-op)             Worker wakes, runs no-op,
    //                                  returns to blocking_tick
    //                                  Hook fires:
    //                                    signal workerInHook
    //                                    sleep 200ms (holding mutex!)
    //   3. workerInHook.wait()
    //      Worker is sleeping in hook
    //   4. ~AppRuntime():
    //          cancel()
    //          Append(no-op):
    //            push() blocks ------> (worker holds mutex)
    //                                  200ms sleep ends
    //                                  wait(lock) releases mutex
    //            push() acquires mutex
    //            pushes, notifies ---> wakes up!
    //            join() waits          drains no-op, cancelled -> exit
    //            join() returns <----- thread exits
    //   5. destroy completes -> PASS

    bool hookSignaled{false};
    std::promise<void> workerInHook;
    std::promise<void> testDone;

    // Run the full lifecycle on a separate thread so the gtest thread
    // can detect a deadlock via timeout.
    std::thread testThread([&]() {
        auto runtime = std::make_unique<Babylon::AppRuntime>();

        // Wait for the runtime to fully initialize. The constructor dispatches
        // CreateForJavaScript which must complete before we install the hook
        // so the worker is idle and ready to enter the hook on the next wait.
        std::promise<void> ready;
        runtime->Dispatch([&ready](Napi::Env) {
            ready.set_value();
        });
        ready.get_future().wait();

        // JavaScriptCore on Apple and Linux waits in the thread's run loop (CFRunLoop or a GLib main
        // context) instead of blocking_tick, so the queue hook never fires there; the destructor
        // must still wake the run loop.
#if defined(__APPLE__) || (defined(__linux__) && !defined(__ANDROID__))
        constexpr bool waitsInDispatcherQueue{std::string_view{NAPI_JAVASCRIPT_ENGINE} != "JavaScriptCore"};
#else
        constexpr bool waitsInDispatcherQueue{true};
#endif
        if (waitsInDispatcherQueue)
        {
            // Install the hook and dispatch a no-op to wake the worker,
            // ensuring it cycles through the hook on its way back to idle.
            arcana::test_hooks::blocking_concurrent_queue::set_before_wait_callback([&]() {
                if (hookSignaled)
                {
                    return;
                }
                hookSignaled = true;
                workerInHook.set_value();
                // This sleep is not truly deterministic. Its purpose is to hold the
                // mutex long enough for runtime.reset() (called by the test thread
                // after workerInHook signals) to reach push() while the mutex is
                // still held. When the sleep ends, the worker enters wait() which
                // releases the mutex, allowing push() to acquire it and deliver the
                // wake-up notification. If runtime.reset() hasn't reached push()
                // by the time the sleep ends, the test still passes but doesn't
                // exercise the intended contention window.
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
            });
            runtime->Dispatch([](Napi::Env) {});

            // Wait for the worker to be in the hook (holding mutex, sleeping)
            workerInHook.get_future().wait();
        }

        // Destroy — if the fix works, the destructor completes.
        // If broken, it deadlocks and the timeout detects it.
        runtime.reset();
        testDone.set_value();
    });

    auto status = testDone.get_future().wait_for(std::chrono::seconds(5));

    arcana::test_hooks::blocking_concurrent_queue::set_before_wait_callback([]() {});

    if (status == std::future_status::timeout)
    {
        testThread.detach();
        FAIL() << "Deadlock detected: AppRuntime destructor did not complete within 5 seconds";
    }

    testThread.join();
}

namespace
{
    struct UnhandledError
    {
        std::string Message{};
        std::string Stack{};
    };

    // Runs a script and returns every error that reached UnhandledExceptionHandler. The script can call
    // rejectNatively() for a promise that native code rejected, as fetch() does.
    std::vector<UnhandledError> RunAndCollectUnhandledErrors(const char* script)
    {
        std::vector<UnhandledError> errors{};

        Babylon::AppRuntime::Options options{};
        options.UnhandledExceptionHandler = [&errors](const Napi::Error& error) {
            errors.push_back({error.Message(), Napi::GetErrorString(error)});
        };

        {
            Babylon::AppRuntime runtime{options};
            runtime.Dispatch([script](Napi::Env env) {
                env.Global().Set("rejectNatively", Napi::Function::New(env, [](const Napi::CallbackInfo& info) -> Napi::Value {
                    const auto deferred = Napi::Promise::Deferred::New(info.Env());
                    deferred.Reject(Napi::Error::New(info.Env(), "native").Value());

                    // Keep using the engine after the rejection, as a real native function would.
                    Napi::Object::New(info.Env()).Set("key", "value");
                    return deferred.Promise();
                }));
                Napi::Eval(env, script, "rejection.js");
            });

            // Rejections are reported from a dispatch queued during the turn that rejected them. The
            // first wait ends after that turn, so the second one ends after its report.
            for (int i = 0; i < 2; ++i)
            {
                std::promise<void> done;
                runtime.Dispatch([&done](Napi::Env) { done.set_value(); });
                done.get_future().wait();
            }
        }

        return errors;
    }
}

#define SKIP_WITHOUT_REJECTION_TRACKING()                           \
    if (!Babylon::AppRuntime::SupportsUnhandledRejectionTracking()) \
    GTEST_SKIP() << "this JavaScript engine does not track promise rejections"

TEST(AppRuntime, SupportsUnhandledRejectionTracking)
{
    // The other rejection tests skip themselves where tracking is unsupported. Name the engines that
    // support it, so that losing it on one of them fails instead of skipping.
    constexpr std::string_view engine{NAPI_JAVASCRIPT_ENGINE};
#if defined(__ANDROID__)
    constexpr bool expected{engine == "V8" || engine == "QuickJS"};
#else
    constexpr bool expected{engine == "V8" || engine == "QuickJS" || engine == "JavaScriptCore"};
#endif
    EXPECT_EQ(Babylon::AppRuntime::SupportsUnhandledRejectionTracking(), expected);
}

TEST(AppRuntime, UnhandledRejectionsReachHandler)
{
    SKIP_WITHOUT_REJECTION_TRACKING();

    const std::pair<const char*, const char*> cases[]{
        {"Promise.reject(new Error('direct'));", "direct"},
        {"(async function() { throw new Error('async function'); })();", "async function"},
        {"Promise.resolve().then(() => { throw new Error('then callback'); });", "then callback"},
        {"Promise.reject(new Error('rethrown')).catch(error => { throw error; });", "rethrown"},
        {"Promise.reject(new Error('finally')).finally(() => {});", "finally"},
        {"rejectNatively();", "native"},
    };

    for (const auto& [script, message] : cases)
    {
        SCOPED_TRACE(script);
        const auto errors = RunAndCollectUnhandledErrors(script);
        ASSERT_EQ(errors.size(), 1u);
        EXPECT_EQ(errors[0].Message, message);
    }
}

TEST(AppRuntime, UnhandledRejectionKeepsTheStackOfItsReason)
{
    SKIP_WITHOUT_REJECTION_TRACKING();

    const auto errors = RunAndCollectUnhandledErrors(
        "async function loadScene() { throw new Error('missing mesh'); }\n"
        "loadScene();");
    ASSERT_EQ(errors.size(), 1u);
    EXPECT_NE(errors[0].Stack.find("loadScene"), std::string::npos) << errors[0].Stack;
}

TEST(AppRuntime, HandledRejectionsDoNotReachHandler)
{
    SKIP_WITHOUT_REJECTION_TRACKING();

    for (const char* script : {
             "Promise.reject(new Error()).catch(() => {});",
             "const p = Promise.reject(new Error()); p.catch(() => {});",
             "const p = Promise.reject(new Error()); Promise.resolve().then(() => p.catch(() => {}));",
             "(async () => { try { await Promise.reject(new Error()); } catch {} })();",
             "rejectNatively().catch(() => {});",
             "(async () => { try { await rejectNatively(); } catch {} })();",
             "Promise.allSettled([Promise.reject(new Error())]);",
             "Promise.race([Promise.resolve(), Promise.reject(new Error())]);",
             "new Promise((resolve, reject) => { resolve(); reject(new Error()); });"})
    {
        SCOPED_TRACE(script);
        EXPECT_TRUE(RunAndCollectUnhandledErrors(script).empty());
    }
}

TEST(AppRuntime, EachUnhandledRejectionIsReportedOnce)
{
    SKIP_WITHOUT_REJECTION_TRACKING();

    const auto errors = RunAndCollectUnhandledErrors(
        "Promise.reject(new Error('first'));\n"
        "const handled = Promise.reject(new Error('handled'));\n"
        "Promise.reject(new Error('second'));\n"
        "handled.catch(() => {});");
    ASSERT_EQ(errors.size(), 2u);
    EXPECT_EQ(errors[0].Message, "first");
    EXPECT_EQ(errors[1].Message, "second");
}

TEST(AppRuntime, UnhandledRejectionWithoutAnErrorStillHasAMessage)
{
    SKIP_WITHOUT_REJECTION_TRACKING();

    const std::pair<const char*, const char*> cases[]{
        {"Promise.reject('a string');", "a string"},
        {"Promise.reject(42);", "42"},
        {"Promise.reject();", "undefined"},
        {"Promise.reject({ message: 'error-like' });", "error-like"},
        {"Promise.reject({ code: 42 });", "[object Object]"},
        {"Promise.reject({ toString() { throw new Error(); } });", "Promise rejected with a value that can't be converted to a string"},
        {"Promise.reject(Symbol());", "Promise rejected with a value that can't be converted to a string"},
    };

    for (const auto& [script, message] : cases)
    {
        SCOPED_TRACE(script);
        const auto errors = RunAndCollectUnhandledErrors(script);
        ASSERT_EQ(errors.size(), 1u);
        EXPECT_EQ(errors[0].Message, message);
    }
}

TEST(AppRuntime, ThrowingHandlerDoesNotStopRejectionReports)
{
    SKIP_WITHOUT_REJECTION_TRACKING();

    std::promise<void> reportedTwice;
    int reportCount{};

    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [&](const Napi::Error&) {
        if (++reportCount == 2)
        {
            reportedTwice.set_value();
        }
        throw std::runtime_error{"handler failed"};
    };

    Babylon::AppRuntime runtime{options};
    runtime.Dispatch([](Napi::Env env) {
        Napi::Eval(env, "Promise.reject(new Error('first')); Promise.reject(new Error('second'));", "rejection.js");
    });
    EXPECT_EQ(reportedTwice.get_future().wait_for(std::chrono::seconds(30)), std::future_status::ready);
}

#if defined(__linux__) && !defined(__ANDROID__)
#include <spawn.h>
#include <sys/wait.h>

extern char** environ;

TEST(AppRuntime, TimerDrivenCollectionAfterFirstRuntimeExits)
{
    // On Linux JavaScriptCore, the full collection timer needs WTF's process-wide main RunLoop,
    // which is set up only once per process. It must outlive the runtime whose thread set it up:
    // destroy a runtime that never collects, then let a second runtime run collection timers.
    // Run in a fresh copy of this executable so this is the first runtime and the first
    // timer-driven collection in that process.
    constexpr const char* childVariable{"JSRUNTIMEHOST_TIMER_COLLECTION_CHILD"};
    if (getenv(childVariable) == nullptr)
    {
        std::vector<std::string> variables{
            std::string{childVariable} + "=1",
            "GTEST_FILTER=AppRuntime.TimerDrivenCollectionAfterFirstRuntimeExits"};
        std::vector<char*> envp;
        for (std::string& variable : variables)
        {
            envp.push_back(variable.data());
        }
        for (char** variable = environ; *variable != nullptr; ++variable)
        {
            if (std::string_view{*variable}.rfind("GTEST_FILTER=", 0) != 0)
            {
                envp.push_back(*variable);
            }
        }
        envp.push_back(nullptr);

        char path[]{"/proc/self/exe"};
        char* argv[]{path, nullptr};
        pid_t pid{};
        ASSERT_EQ(posix_spawn(&pid, path, nullptr, nullptr, argv, envp.data()), 0);
        int status{};
        ASSERT_EQ(waitpid(pid, &status, 0), pid);
        EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0) << "Child status " << status;
        return;
    }

    {
        Babylon::AppRuntime first{};
        std::promise<void> ready;
        first.Dispatch([&ready](Napi::Env) { ready.set_value(); });
        ready.get_future().wait();
    }

    Babylon::AppRuntime second{};
    const auto end{std::chrono::steady_clock::now() + std::chrono::seconds(3)};
    while (std::chrono::steady_clock::now() < end)
    {
        std::promise<void> allocated;
        second.Dispatch([&allocated](Napi::Env env) {
            Napi::Eval(env, "{ const a = []; for (let i = 0; i < 100000; ++i) a.push({ i }); }", "garbage.js");
            allocated.set_value();
        });
        allocated.get_future().wait();

        // Leave the runtime's dispatch loop idle so it runs pending collection timers.
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}
#endif
