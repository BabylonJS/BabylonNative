#include "TestAssetRoot.h"
#include <Babylon/AppRuntime.h>
#include <Babylon/ScriptLoader.h>
#include <Babylon/Polyfills/Scheduling.h>
#include <Babylon/Polyfills/URL.h>
#if defined(JSRUNTIMEHOST_TEST_WORKER)
#include <Babylon/Polyfills/Worker.h>
#endif
#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <stdexcept>
#include <string>
#if defined(__ANDROID__)
#include <AndroidExtensions/Globals.h>
#include <memory>
#endif

#if defined(JSRUNTIMEHOST_TEST_WORKER) &&                                           \
    (defined(JSR_NAPI_ENGINE_JAVASCRIPTCORE) || defined(JSR_NAPI_ENGINE_QUICKJS) || \
        defined(JSR_NAPI_ENGINE_V8) || defined(JSR_NAPI_ENGINE_HERMES))
TEST(Worker, ParentTeardownWithPendingDelivery)
{
    for (const bool terminateImmediately : {false, true})
    {
        for (size_t iteration = 0; iteration < 16; ++iteration)
        {
            auto completed = std::make_shared<std::promise<void>>();
            auto ready = completed->get_future();
            Babylon::AppRuntime runtime{};
            runtime.Dispatch([completed, terminateImmediately](Napi::Env env) {
                try
                {
                    Babylon::Polyfills::Worker::Initialize(env, {});
                    Napi::Eval(env,
                        terminateImmediately
                            ? "var worker = new Worker(\"data:text/javascript,postMessage('ready')\"); worker.terminate();"
                            : "var worker = new Worker(\"data:text/javascript,postMessage('ready')\");",
                        "worker-parent-teardown.js");
                    completed->set_value();
                }
                catch (const Napi::Error& error)
                {
                    completed->set_exception(std::make_exception_ptr(std::runtime_error{Napi::GetErrorString(error)}));
                }
                catch (...)
                {
                    completed->set_exception(std::current_exception());
                }
            });
            ASSERT_EQ(ready.wait_for(std::chrono::seconds{10}), std::future_status::ready);
            EXPECT_NO_THROW(ready.get());
            // Destruction must safely discard work posted by a worker during parent teardown.
        }
    }
}

TEST(Worker, PreservesHostDOMException)
{
    std::promise<void> done;
    Babylon::AppRuntime runtime{};

    runtime.Dispatch([&done](Napi::Env env) {
        auto global = env.Global();
        const auto hostDOMException =
            Napi::Function::New(env, [](const Napi::CallbackInfo&) {}, "HostDOMException");
        global.Set("DOMException", hostDOMException);

        Babylon::Polyfills::Worker::Options options{};
        options.ScriptRoot = TestAssetRoot().string();
        Babylon::Polyfills::Worker::Initialize(env, std::move(options));

        // Worker is composed with independent browser polyfills. Installing
        // its lifecycle/event glue must not invalidate exceptions created by
        // IndexedDB (or another host implementation) before Worker starts.
        EXPECT_TRUE(global.Get("DOMException").StrictEquals(hostDOMException));
        done.set_value();
    });

    done.get_future().get();
}

TEST(Worker, UndefinedTypeMeansClassic)
{
    // WorkerOptions is a WebIDL dictionary, so `{ type: undefined }` is the same as passing no type
    // (a spread of optional options produces exactly that); only a value that is present and not
    // "classic"/"module" is a TypeError.
    std::promise<void> done;
    bool undefinedTypeAccepted{false};
    bool bogusTypeRejected{false};
    Babylon::AppRuntime runtime{};

    runtime.Dispatch([&](Napi::Env env) {
        Babylon::Polyfills::Scheduling::Initialize(env);
        Babylon::Polyfills::URL::Initialize(env);

        Babylon::Polyfills::Worker::Options options{};
        options.ScriptRoot = TestAssetRoot().string();
        Babylon::Polyfills::Worker::Initialize(env, std::move(options));

        const auto workerConstructor = env.Global().Get("Worker").As<Napi::Function>();
        const auto scriptUrl = Napi::String::New(env, "app:///Assets/symlink_target.js");

        auto undefinedType = Napi::Object::New(env);
        undefinedType.Set("type", env.Undefined());
        try
        {
            auto worker = workerConstructor.New({scriptUrl, undefinedType});
            worker.Get("terminate").As<Napi::Function>().Call(worker, {});
            undefinedTypeAccepted = true;
        }
        catch (const Napi::Error&)
        {
        }

        auto bogusType = Napi::Object::New(env);
        bogusType.Set("type", Napi::String::New(env, "bogus"));
        try
        {
            workerConstructor.New({scriptUrl, bogusType});
        }
        catch (const Napi::Error& error)
        {
            bogusTypeRejected = error.Get("name").ToString().Utf8Value() == "TypeError";
        }

        done.set_value();
    });

    done.get_future().get();
    EXPECT_TRUE(undefinedTypeAccepted);
    EXPECT_TRUE(bogusTypeRejected);
}

// Structured clone keeps a Date's time value, and an invalid Date's is NaN (HTML structured clone,
// StructuredSerializeInternal; ECMA-262 Date objects). JSON has no NaN, so the transport must not turn
// it into null, which a Date reads back as 1970-01-01.
TEST(Worker, PostMessagePreservesInvalidDate)
{
    std::promise<std::string> received;
    std::atomic_bool settled{false};
    Babylon::AppRuntime runtime{};
    runtime.Dispatch([&received, &settled](Napi::Env env) {
        Babylon::Polyfills::Scheduling::Initialize(env);
        Babylon::Polyfills::URL::Initialize(env);
        Babylon::Polyfills::Worker::Options options{};
        options.ScriptRoot = TestAssetRoot().string();
        Babylon::Polyfills::Worker::Initialize(env, std::move(options));
        env.Global().Set("__jsrhSettle", Napi::Function::New(env, [&received, &settled](const Napi::CallbackInfo& info) {
            if (!settled.exchange(true))
            {
                received.set_value(info[0].ToString().Utf8Value());
            }
        }));
    });

    Babylon::ScriptLoader loader{runtime};
    loader.Eval(R"(
        const worker = new Worker("data:text/javascript,onmessage%20%3D%20event%20%3D%3E%20postMessage(event.data)%3B");
        worker.onmessage = event => {
            worker.terminate();
            const { invalid, valid } = event.data;
            __jsrhSettle([
                invalid instanceof Date, String(invalid.getTime()),
                valid instanceof Date, String(valid.getTime()),
            ].join(" "));
        };
        worker.onerror = event => { worker.terminate(); __jsrhSettle("error " + event.message); };
        worker.postMessage({ invalid: new Date(NaN), valid: new Date(5) });
    )",
        "invalid-date.js");

    auto future = received.get_future();
    ASSERT_EQ(future.wait_for(std::chrono::seconds{30}), std::future_status::ready);
    EXPECT_EQ("true NaN true 5", future.get());
}

// structuredClone (HTML, "Structured cloning API") uses the same serializer as postMessage within one
// realm: it keeps cycles and aliases, copies buffers, reads each getter once, rejects functions with a
// DataCloneError, and detaches transferred buffers.
TEST(Worker, StructuredCloneInTheCurrentRealm)
{
    std::promise<std::string> received;
    std::atomic_bool settled{false};
    Babylon::AppRuntime runtime{};
    runtime.Dispatch([&received, &settled](Napi::Env env) {
        Babylon::Polyfills::Worker::Options options{};
        options.ScriptRoot = TestAssetRoot().string();
        Babylon::Polyfills::Worker::Initialize(env, std::move(options));
        env.Global().Set("__jsrhSettle", Napi::Function::New(env, [&received, &settled](const Napi::CallbackInfo& info) {
            if (!settled.exchange(true))
            {
                received.set_value(info[0].ToString().Utf8Value());
            }
        }));
    });

    Babylon::ScriptLoader loader{runtime};
    loader.Eval(R"(
        const failures = [];
        const check = (ok, what) => { if (!ok) failures.push(what); };
        try {
            const original = { view: new Uint8Array([23]) };
            original.self = original;
            original.alias = original.view;
            const copy = structuredClone(original);
            copy.view[0] = 31;
            check(copy !== original && copy.self === copy && copy.alias === copy.view, "cycle or alias lost");
            check(original.view[0] === 23, "buffer shared with the clone");

            const invalid = structuredClone(new Date(NaN));
            check(invalid instanceof Date && Number.isNaN(invalid.getTime()), "invalid Date became valid");

            let visits = 0;
            const snapshot = structuredClone({ get item() { ++visits; return original; } });
            check(visits === 1 && snapshot.item !== original && snapshot.item.self === snapshot.item,
                "getter not read once and cloned");

            let cloneError = "";
            try { structuredClone(() => {}); } catch (error) { cloneError = error.name; }
            check(cloneError === "DataCloneError", "function did not throw DataCloneError: " + cloneError);

            const bytes = new Uint8Array([7]);
            try {
                const moved = structuredClone(bytes, { transfer: [bytes.buffer] });
                check(moved[0] === 7 && bytes.buffer.byteLength === 0, "transfer did not move the buffer");
            } catch (error) {
                // Engines without a detach operation reject the transfer and keep the buffer.
                check(error.code === "ENOTSUP" && bytes.buffer.byteLength === 1, "unexpected transfer failure: " + error);
            }
        } catch (error) {
            failures.push(String(error && error.stack || error));
        }
        __jsrhSettle(failures.join("; "));
    )",
        "structured-clone.js");

    auto future = received.get_future();
    ASSERT_EQ(future.wait_for(std::chrono::seconds{30}), std::future_status::ready);
    EXPECT_EQ("", future.get());
}

#if defined(__ANDROID__)
// Without a ScriptRoot or ScriptResolver, an Android Worker reads app:// scripts from the APK's assets,
// which are not files, through the same UrlLib transport as ScriptLoader.
TEST(Worker, LoadsPackagedAppScriptWithoutResolver)
{
    std::promise<std::string> received;
    std::atomic_bool settled{false};
    Babylon::AppRuntime runtime{};
    runtime.Dispatch([&received, &settled](Napi::Env env) {
        Babylon::Polyfills::Scheduling::Initialize(env);
        Babylon::Polyfills::URL::Initialize(env);
        Babylon::Polyfills::Worker::Initialize(env, {});
        env.Global().Set("__jsrhSettle", Napi::Function::New(env, [&received, &settled](const Napi::CallbackInfo& info) {
            if (!settled.exchange(true))
            {
                received.set_value(info[0].ToString().Utf8Value());
            }
        }));
    });

    Babylon::ScriptLoader loader{runtime};
    loader.Eval(R"(
        const worker = new Worker("app:///Assets/WebPlatformTests/workers/constructors/Worker/terminate.js");
        worker.onmessage = event => { worker.terminate(); __jsrhSettle("message " + event.data); };
        worker.onerror = event => { worker.terminate(); __jsrhSettle("error " + event.message); };
    )",
        "packaged-worker.js");

    auto future = received.get_future();
    ASSERT_EQ(future.wait_for(std::chrono::seconds{30}), std::future_status::ready);
    EXPECT_EQ("message 1", future.get());
}
#endif

TEST(Worker, WebPlatformTests)
{
    struct Result
    {
        bool Passed{};
        std::string Detail{};
    };

    std::promise<Result> completion;
    std::atomic_bool completed{false};

    Babylon::AppRuntime::Options runtimeOptions{};
    runtimeOptions.UnhandledExceptionHandler = [&completion, &completed](const Napi::Error& error) {
        if (!completed.exchange(true))
        {
            completion.set_value({false, Napi::GetErrorString(error)});
        }
    };

    Babylon::AppRuntime runtime{std::move(runtimeOptions)};
    runtime.Dispatch([&completion, &completed](Napi::Env env) {
        Babylon::Polyfills::Scheduling::Initialize(env);
        Babylon::Polyfills::URL::Initialize(env);

        Babylon::Polyfills::Worker::Options options{};
#if defined(__ANDROID__)
        // Android packages the fixture tree in the APK, not beside an executable.
        options.ScriptRoot = "Assets/WebPlatformTests";
        options.ScriptResolver = [](const std::string& path) {
            std::unique_ptr<AAsset, decltype(&AAsset_close)> asset{
                AAssetManager_open(android::global::GetAssetManager(), path.c_str(), AASSET_MODE_BUFFER), AAsset_close};
            if (!asset || !AAsset_getBuffer(asset.get()))
            {
                throw std::runtime_error{"Unable to read worker test asset: " + path};
            }
            return std::string{static_cast<const char*>(AAsset_getBuffer(asset.get())), static_cast<size_t>(AAsset_getLength(asset.get()))};
        };
#else
        options.ScriptRoot = (TestAssetRoot() / "Assets" / "WebPlatformTests").string();
#endif
        options.ConsoleCallback = [](const char* message) {
            std::cerr << "[Worker] " << message << std::endl;
        };
        Babylon::Polyfills::Worker::Initialize(env, std::move(options));

#if defined(JSR_NAPI_ENGINE_JAVASCRIPTCORE) && ((!defined(__APPLE__) && !defined(__ANDROID__)) || defined(JSR_ENABLE_JSC_WATCHDOG))
        // System JSC exposes the execution-time-limit hook used to interrupt
        // a worker stuck in top-level evaluation. Other adapters currently
        // terminate cooperatively between dispatches, so the infinite-loop
        // WPT regression is intentionally JSC-only for now.
        env.Global().Set("__jsrhCanInterruptWorker", Napi::Boolean::New(env, true));
#else
        env.Global().Set("__jsrhCanInterruptWorker", Napi::Boolean::New(env, false));
#endif

        env.Global().Set("__jsrhWptDone", Napi::Function::New(
                                              env,
                                              [&completion, &completed](const Napi::CallbackInfo& info) {
                                                  if (!completed.exchange(true))
                                                  {
                                                      completion.set_value({
                                                          info[0].ToBoolean().Value(),
                                                          info[1].ToString().Utf8Value(),
                                                      });
                                                  }
                                              },
                                              "__jsrhWptDone"));
        env.Global().Set("__jsrhWptProgress", Napi::Function::New(
                                                  env,
                                                  [](const Napi::CallbackInfo& info) {
                                                      std::cerr << "[Worker WPT] " << info[0].ToString().Utf8Value() << std::endl;
                                                  },
                                                  "__jsrhWptProgress"));
    });

    Babylon::ScriptLoader loader{runtime};
    loader.LoadScript("app:///Assets/WebPlatformTests/runner.js");

    auto future = completion.get_future();
    ASSERT_EQ(future.wait_for(std::chrono::seconds{90}), std::future_status::ready)
        << "Worker WPT subset timed out";
    const auto result = future.get();
    EXPECT_TRUE(result.Passed) << result.Detail;
}
#endif
