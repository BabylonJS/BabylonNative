#include <Babylon/AppRuntime.h>
#include <Babylon/Polyfills/Scheduling.h>
#include <Babylon/Polyfills/XMLHttpRequest.h>
#include <Babylon/ScriptLoader.h>
#include <UrlLib/TestSupport/LoopbackHttpServer.h>
#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <future>
#include <mutex>
#include <string>
#include <vector>

// The unit test host's UnhandledExceptionHandler fails the whole JavaScript
// suite, so throwing XHR event handlers cannot be exercised from the script tests.
// These tests verify natively that exceptions thrown by XHR event handlers reach
// the runtime's UnhandledExceptionHandler while allowing remaining listeners and
// subsequent lifecycle events to run.

TEST(XMLHttpRequest, EventHandlerExceptionIsReportedAndRemainingHandlersRun)
{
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
    std::promise<void> threwPromise{};
    auto threwFuture = threwPromise.get_future();

    Babylon::AppRuntime::Options options{};
    options.UnhandledExceptionHandler = [](const Napi::Error&) {};

    {
        Babylon::AppRuntime runtime{options};
        runtime.Dispatch([&threwPromise](Napi::Env env) {
            Babylon::Polyfills::XMLHttpRequest::Initialize(env);
            Napi::Eval(env, R"(
                var xhr = new XMLHttpRequest();
                xhr.onreadystatechange = function () {
                    throw new Error('shutdown exception boom');
                };
                xhr.open('GET', 'http://127.0.0.1:1/');
            )",
                "xhr_shutdown_exception.js");
            threwPromise.set_value();
        });

        ASSERT_EQ(threwFuture.wait_for(std::chrono::seconds(10)), std::future_status::ready);
        // Destroy runtime immediately while the queued exception dispatch may still be pending.
    }
}
