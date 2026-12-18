#include <Babylon/AppRuntime.h>
#include <Babylon/Polyfills/Scheduling.h>
#include <Babylon/Polyfills/XMLHttpRequest.h>
#include <Babylon/ScriptLoader.h>
#include <UrlLib/TestSupport/LoopbackHttpServer.h>
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <functional>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef JSRUNTIMEHOST_JSRUNTIME_TEST_HOOKS
#error "Tests.XMLHttpRequest.cpp requires JSRUNTIMEHOST_JSRUNTIME_TEST_HOOKS"
#endif

#ifndef JSRUNTIMEHOST_APPRUNTIME_TEST_HOOKS
#error "Tests.XMLHttpRequest.cpp requires JSRUNTIMEHOST_APPRUNTIME_TEST_HOOKS"
#endif

namespace Babylon::Internal
{
    void SetAppRuntimeTeardownTestHook(std::function<void()> hook);
}

namespace Babylon::Polyfills::Internal
{
    void SetXMLHttpRequestErrorReleaseTestHook(std::function<void(bool)> hook);
}

namespace
{
    using namespace std::chrono_literals;

    class ErrorReleaseObserver final
    {
    public:
        ErrorReleaseObserver()
        {
            Babylon::Polyfills::Internal::SetXMLHttpRequestErrorReleaseTestHook([state = m_state](bool referenceEmpty) {
                {
                    std::scoped_lock lock{state->Mutex};
                    state->Results.push_back(referenceEmpty);
                }
                state->Changed.notify_all();
            });
        }

        ~ErrorReleaseObserver()
        {
            Babylon::Polyfills::Internal::SetXMLHttpRequestErrorReleaseTestHook({});
        }

        ErrorReleaseObserver(const ErrorReleaseObserver&) = delete;
        ErrorReleaseObserver& operator=(const ErrorReleaseObserver&) = delete;

        bool WaitForCount(size_t count, std::vector<bool>& results) const
        {
            std::unique_lock lock{m_state->Mutex};
            if (!m_state->Changed.wait_for(lock, 10s, [this, count] { return m_state->Results.size() >= count; }))
            {
                return false;
            }
            results = m_state->Results;
            return true;
        }

    private:
        struct State
        {
            std::mutex Mutex{};
            std::condition_variable Changed{};
            std::vector<bool> Results{};
        };
        std::shared_ptr<State> m_state{std::make_shared<State>()};
    };

    class TeardownHookGuard final
    {
    public:
        explicit TeardownHookGuard(std::function<void()> hook)
        {
            Babylon::Internal::SetAppRuntimeTeardownTestHook(std::move(hook));
        }

        ~TeardownHookGuard()
        {
            Babylon::Internal::SetAppRuntimeTeardownTestHook({});
        }

        TeardownHookGuard(const TeardownHookGuard&) = delete;
        TeardownHookGuard& operator=(const TeardownHookGuard&) = delete;
    };

    // Exits the process if a teardown test stalls, mirroring Tests.Shutdown.cpp.
    class Watchdog final
    {
    public:
        Watchdog()
            : m_thread{[this] {
                std::unique_lock lock{m_mutex};
                if (!m_done.wait_for(lock, 60s, [this] { return m_finished; }))
                {
                    std::cerr << "XMLHttpRequest shutdown test did not finish within 60s; exiting instead of hanging." << std::endl;
                    std::quick_exit(EXIT_FAILURE);
                }
            }}
        {
        }

        ~Watchdog()
        {
            {
                std::scoped_lock lock{m_mutex};
                m_finished = true;
            }
            m_done.notify_all();
            m_thread.join();
        }

        Watchdog(const Watchdog&) = delete;
        Watchdog& operator=(const Watchdog&) = delete;

    private:
        std::mutex m_mutex{};
        std::condition_variable m_done{};
        bool m_finished{};
        std::thread m_thread;
    };
}

// The unit test host's UnhandledExceptionHandler fails the whole JavaScript
// suite, so throwing XHR event handlers cannot be exercised from the script tests.
// These tests verify natively that exceptions thrown by XHR event handlers reach
// the runtime's UnhandledExceptionHandler while allowing remaining listeners and
// subsequent lifecycle events to run.

TEST(XMLHttpRequest, EventHandlerExceptionIsReportedAndRemainingHandlersRun)
{
    ErrorReleaseObserver errorRelease{};
    UrlLib::TestSupport::LoopbackHttpServer httpServer{};
    ASSERT_TRUE(httpServer.Valid());

    std::mutex errorMutex{};
    std::condition_variable errorCv{};
    std::vector<std::string> unhandledErrors{};

    std::promise<std::string> eventsPromise{};
    auto eventsFuture = eventsPromise.get_future();

    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [&errorMutex, &errorCv, &unhandledErrors](const Napi::Error& error) {
        {
            std::scoped_lock lock{errorMutex};
            unhandledErrors.push_back(error.Message());
        }
        errorCv.notify_all();
    };

    Babylon::AppRuntime runtime{options};
    runtime.Dispatch([&eventsPromise, origin = httpServer.Origin()](Napi::Env env) {
        Babylon::Polyfills::Scheduling::Initialize(env);
        Babylon::Polyfills::XMLHttpRequest::Initialize(env);

        env.Global().Set("loopbackOrigin", Napi::String::New(env, origin));
        env.Global().Set("reportEvents", Napi::Function::New(env, [&eventsPromise](const Napi::CallbackInfo& info) {
            eventsPromise.set_value(info[0].As<Napi::String>().Utf8Value());
        }));
    });

    Babylon::ScriptLoader loader{runtime};
    loader.Eval(R"(
        var events = [];
        var xhr = new XMLHttpRequest();
        xhr.addEventListener('load', function () {
            events.push('load-1');
            throw new Error('xhr load listener 1 boom');
        });
        xhr.onload = function () {
            events.push('onload');
            throw new Error('xhr onload handler boom');
        };
        xhr.addEventListener('load', function () {
            events.push('load-2');
        });
        xhr.addEventListener('loadend', function () {
            events.push('loadend');
            reportEvents(events.join(','));
        });
        xhr.open('GET', loopbackOrigin + '/xhr/resources/content.py?content=ok');
        xhr.send();
    )",
        "xhr_handler_exception.js");

    ASSERT_EQ(eventsFuture.wait_for(std::chrono::seconds(10)), std::future_status::ready)
        << "loadend did not run after throwing load handlers";
    EXPECT_EQ(eventsFuture.get(), "load-1,onload,load-2,loadend");

    {
        std::unique_lock lock{errorMutex};
        ASSERT_TRUE(errorCv.wait_for(lock, std::chrono::seconds(10), [&unhandledErrors]() {
            return unhandledErrors.size() >= 2;
        })) << "expected 2 unhandled exceptions, observed "
            << unhandledErrors.size();

        ASSERT_EQ(unhandledErrors.size(), static_cast<size_t>(2));
        EXPECT_NE(unhandledErrors[0].find("xhr load listener 1 boom"), std::string::npos) << unhandledErrors[0];
        EXPECT_NE(unhandledErrors[1].find("xhr onload handler boom"), std::string::npos) << unhandledErrors[1];
    }

    std::vector<bool> releaseResults{};
    ASSERT_TRUE(errorRelease.WaitForCount(2, releaseResults));
    ASSERT_EQ(releaseResults.size(), static_cast<size_t>(2));
    EXPECT_TRUE(releaseResults[0]) << "executed exception retained its engine handle";
    EXPECT_TRUE(releaseResults[1]) << "executed exception retained its engine handle";
}

TEST(XMLHttpRequest, SynchronousEventHandlerExceptionDoesNotEscapeAndIsReported)
{
    UrlLib::TestSupport::LoopbackHttpServer httpServer{};
    ASSERT_TRUE(httpServer.Valid());

    std::mutex errorMutex{};
    std::condition_variable errorCv{};
    std::vector<std::string> unhandledErrors{};

    std::promise<std::string> resultPromise{};
    auto resultFuture = resultPromise.get_future();

    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [&errorMutex, &errorCv, &unhandledErrors](const Napi::Error& error) {
        {
            std::scoped_lock lock{errorMutex};
            unhandledErrors.push_back(error.Message());
        }
        errorCv.notify_all();
    };

    Babylon::AppRuntime runtime{options};
    runtime.Dispatch([&resultPromise, origin = httpServer.Origin()](Napi::Env env) {
        Babylon::Polyfills::Scheduling::Initialize(env);
        Babylon::Polyfills::XMLHttpRequest::Initialize(env);

        env.Global().Set("loopbackOrigin", Napi::String::New(env, origin));
        env.Global().Set("reportResult", Napi::Function::New(env, [&resultPromise](const Napi::CallbackInfo& info) {
            resultPromise.set_value(info[0].As<Napi::String>().Utf8Value());
        }));
    });

    Babylon::ScriptLoader loader{runtime};
    loader.Eval(R"(
        var log = [];
        var xhr = new XMLHttpRequest();
        xhr.addEventListener('readystatechange', function () {
            if (xhr.readyState === 1) {
                log.push('open-1');
                throw new Error('open handler boom');
            }
        });
        xhr.addEventListener('readystatechange', function () {
            if (xhr.readyState === 1) {
                log.push('open-2');
            }
        });
        xhr.addEventListener('loadstart', function () {
            log.push('loadstart-1');
            throw new Error('loadstart handler boom');
        });
        xhr.addEventListener('loadstart', function () {
            log.push('loadstart-2');
        });
        xhr.addEventListener('abort', function () {
            log.push('abort-1');
            throw new Error('abort handler boom');
        });
        xhr.addEventListener('abort', function () {
            log.push('abort-2');
        });
        xhr.addEventListener('loadend', function () {
            log.push('loadend');
        });
        xhr.open('GET', loopbackOrigin + '/xhr/resources/delay.py?ms=20000');
        log.push('after-open');
        xhr.send();
        log.push('after-send');
        xhr.abort();
        log.push('after-abort');
        reportResult(log.join(','));
    )",
        "xhr_sync_handler_exception.js");

    ASSERT_EQ(resultFuture.wait_for(std::chrono::seconds(10)), std::future_status::ready);
    EXPECT_EQ(resultFuture.get(), "open-1,open-2,after-open,loadstart-1,loadstart-2,after-send,abort-1,abort-2,loadend,after-abort");

    {
        std::unique_lock lock{errorMutex};
        ASSERT_TRUE(errorCv.wait_for(lock, std::chrono::seconds(10), [&unhandledErrors]() {
            return unhandledErrors.size() >= 3;
        })) << "expected 3 unhandled exceptions, observed "
            << unhandledErrors.size();

        ASSERT_EQ(unhandledErrors.size(), static_cast<size_t>(3));
        EXPECT_NE(unhandledErrors[0].find("open handler boom"), std::string::npos) << unhandledErrors[0];
        EXPECT_NE(unhandledErrors[1].find("loadstart handler boom"), std::string::npos) << unhandledErrors[1];
        EXPECT_NE(unhandledErrors[2].find("abort handler boom"), std::string::npos) << unhandledErrors[2];
    }
}

TEST(XMLHttpRequest, QueuedEventHandlerExceptionDroppedCleanlyOnShutdown)
{
    Watchdog watchdog{};
    ErrorReleaseObserver errorRelease{};

    std::atomic_bool unhandledInvoked{false};
    std::atomic_bool handlerRan{false};

    std::promise<void> exceptionQueuedPromise{};
    auto exceptionQueuedFuture = exceptionQueuedPromise.get_future();

    std::promise<void> teardownStartedPromise{};
    std::shared_future<void> teardownStartedFuture = teardownStartedPromise.get_future().share();
    std::once_flag teardownOnce{};

    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [&unhandledInvoked](const Napi::Error&) {
        unhandledInvoked.store(true);
    };

    {
        TeardownHookGuard teardownGuard{[&teardownOnce, &teardownStartedPromise]() {
            std::call_once(teardownOnce, [&teardownStartedPromise]() {
                teardownStartedPromise.set_value();
            });
        }};

        Babylon::AppRuntime runtime{options};
        runtime.Dispatch([&handlerRan, &exceptionQueuedPromise, teardownStartedFuture](Napi::Env env) {
            Babylon::Polyfills::XMLHttpRequest::Initialize(env);
            const Napi::Value ran = Napi::Eval(env, R"(
                (function () {
                    var ran = false;
                    var xhr = new XMLHttpRequest();
                    xhr.onreadystatechange = function () {
                        ran = true;
                        throw new Error('shutdown exception boom');
                    };
                    xhr.open('GET', 'http://127.0.0.1:1/');
                    return ran;
                })()
            )",
                "xhr_shutdown_exception.js");
            handlerRan.store(ran.IsBoolean() && ran.As<Napi::Boolean>().Value());

            // The handler exception has now been queued onto AppRuntime's dispatcher behind this
            // callback. Hold the JavaScript thread until ~AppRuntime() has cancelled the dispatch
            // loop so the queued exception dispatch is guaranteed to stay pending and be dropped
            // during teardown rather than executing before shutdown.
            exceptionQueuedPromise.set_value();
            teardownStartedFuture.wait_for(10s);
        });

        ASSERT_EQ(exceptionQueuedFuture.wait_for(10s), std::future_status::ready);
        ASSERT_TRUE(handlerRan.load()) << "onreadystatechange handler did not execute";
        // Exiting this scope runs ~AppRuntime(), which cancels the dispatch loop, invokes the
        // teardown hook to release the JS thread, shuts down the environment, and drops the
        // queued exception dispatch without executing it.
    }

    EXPECT_FALSE(unhandledInvoked.load()) << "queued exception ran instead of being dropped on shutdown";

    std::vector<bool> releaseResults{};
    ASSERT_TRUE(errorRelease.WaitForCount(1, releaseResults)) << "queued exception reference was never released on shutdown";
    ASSERT_EQ(releaseResults.size(), static_cast<size_t>(1));
    EXPECT_FALSE(releaseResults[0]) << "queued exception was cleared as if executed instead of dropped during teardown";
}
