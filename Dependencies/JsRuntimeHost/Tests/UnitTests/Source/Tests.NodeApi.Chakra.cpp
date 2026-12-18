#define USE_EDGEMODE_JSRT
#include <Babylon/AppRuntime.h>
#include <gtest/gtest.h>
#include <jsrt.h>
#include <cstdint>
#include <future>
#include <string>
#include <thread>

TEST(NodeApi, ChakraDetachThrowsEnotsupAndLeavesBufferUsable)
{
    Babylon::AppRuntime runtime{};
    struct Observed
    {
        bool detachedStatusPending{};
        std::string errorCode;
        bool isDetachedFalse{};
        bool emptyIsDetachedFalse{};
        size_t lengthAfter{};
        bool bytesIntactAndUsable{};
        bool nonBufferRejected{};
    };
    std::promise<Observed> result;

    runtime.Dispatch([&result](Napi::Env env) {
        napi_env rawEnv{env};
        Observed observed{};

        napi_value buffer{Napi::Eval(env, R"(
            var buffer = new ArrayBuffer(16);
            var view = new Uint8Array(buffer);
            for (var i = 0; i < 16; ++i) view[i] = i + 1;
            buffer;
        )",
            "")};
        napi_value empty{Napi::Eval(env, "new ArrayBuffer(0)", "")};

        const napi_status status{napi_detach_arraybuffer(rawEnv, buffer)};
        observed.detachedStatusPending = (status == napi_pending_exception);
        if (observed.detachedStatusPending)
        {
            napi_value pending{};
            napi_get_and_clear_last_exception(rawEnv, &pending);
            napi_value code{};
            if (pending != nullptr && napi_get_named_property(rawEnv, pending, "code", &code) == napi_ok)
            {
                char buf[32]{};
                size_t written{};
                if (napi_get_value_string_utf8(rawEnv, code, buf, sizeof(buf), &written) == napi_ok)
                {
                    observed.errorCode.assign(buf, written);
                }
            }
        }

        bool detached{true};
        bool emptyDetached{true};
        observed.isDetachedFalse =
            napi_is_detached_arraybuffer(rawEnv, buffer, &detached) == napi_ok && !detached;
        observed.emptyIsDetachedFalse =
            napi_is_detached_arraybuffer(rawEnv, empty, &emptyDetached) == napi_ok && !emptyDetached;

        void* data{};
        size_t length{};
        napi_get_arraybuffer_info(rawEnv, buffer, &data, &length);
        observed.lengthAfter = length;

        bool intact{data != nullptr && length == 16};
        if (intact)
        {
            auto* bytes{static_cast<uint8_t*>(data)};
            for (size_t i = 0; i < 16; ++i)
            {
                if (bytes[i] != static_cast<uint8_t>(i + 1))
                {
                    intact = false;
                    break;
                }
            }
            if (intact)
            {
                bytes[0] = 0x5A;
            }
        }
        const bool jsUsable{
            Napi::Eval(env, "buffer.byteLength === 16 && view.byteLength === 16 && view[0] === 0x5A", "")
                .As<Napi::Boolean>()
                .Value()};
        observed.bytesIntactAndUsable = intact && jsUsable;

        const napi_status nonBufferStatus{napi_detach_arraybuffer(rawEnv, Napi::Eval(env, "({})", ""))};
        const napi_extended_error_info* info{};
        observed.nonBufferRejected =
            nonBufferStatus == napi_arraybuffer_expected &&
            napi_get_last_error_info(rawEnv, &info) == napi_ok &&
            info != nullptr && info->error_code == napi_arraybuffer_expected && info->error_message != nullptr;

        result.set_value(std::move(observed));
    });

    const Observed observed{result.get_future().get()};
    EXPECT_TRUE(observed.detachedStatusPending);
    EXPECT_EQ(observed.errorCode, "ENOTSUP");
    EXPECT_TRUE(observed.isDetachedFalse);
    EXPECT_TRUE(observed.emptyIsDetachedFalse);
    EXPECT_EQ(observed.lengthAfter, 16u);
    EXPECT_TRUE(observed.bytesIntactAndUsable);
    EXPECT_TRUE(observed.nonBufferRejected);
}

TEST(NodeApi, CachedHasOwnPropertySurvivesReplacementAndCollection)
{
    Babylon::AppRuntime runtime{};
    std::promise<bool> result;
    runtime.Dispatch([&result](Napi::Env env) {
        napi_env rawEnv{env};
        Napi::Object prototype{env.Global().Get("Object").As<Napi::Function>().Get("prototype").As<Napi::Object>()};
        prototype.Set("hasOwnProperty", Napi::Function::New(env, [](const Napi::CallbackInfo& info) {
            return Napi::Boolean::New(info.Env(), false);
        }));

        JsContextRef context{};
        JsRuntimeHandle jsRuntime{};
        if (JsGetCurrentContext(&context) != JsNoError ||
            JsGetRuntime(context, &jsRuntime) != JsNoError ||
            JsCollectGarbage(jsRuntime) != JsNoError)
        {
            result.set_value(false);
            return;
        }

        Napi::Object object{Napi::Object::New(env)};
        object.Set("owned", true);
        Napi::String key{Napi::String::New(env, "owned")};
        bool hasOwn{};
        result.set_value(napi_has_own_property(rawEnv, object, key, &hasOwn) == napi_ok && hasOwn);
    });
    EXPECT_TRUE(result.get_future().get());
}

TEST(NodeApi, DirectChakraEmbeddingDisposesBeforeDetach)
{
    std::packaged_task<bool()> lifecycle{[] {
        JsRuntimeHandle runtime{};
        JsContextRef context{};
        if (JsCreateRuntime(JsRuntimeAttributeNone, nullptr, &runtime) != JsNoError ||
            JsCreateContext(runtime, &context) != JsNoError ||
            JsSetCurrentContext(context) != JsNoError)
        {
            return false;
        }

        Napi::Env env{Napi::Attach()};
        struct FinalizerState
        {
            bool called{};
            bool envAlive{};
        } finalizer;
        napi_value external{};
        napi_value global{};
        napi_value objectConstructor{};
        const auto onFinalize = [](napi_env callbackEnv, void* data, void*) {
            auto& state{*static_cast<FinalizerState*>(data)};
            const napi_extended_error_info* error{};
            state.called = true;
            state.envAlive = napi_get_last_error_info(callbackEnv, &error) == napi_ok && error != nullptr;
        };
        if (napi_create_external(env, &finalizer, onFinalize, nullptr, &external) != napi_ok ||
            napi_get_global(env, &global) != napi_ok ||
            napi_get_named_property(env, global, "Object", &objectConstructor) != napi_ok ||
            napi_set_named_property(env, objectConstructor, "teardownExternal", external) != napi_ok ||
            JsSetCurrentContext(JS_INVALID_REFERENCE) != JsNoError ||
            JsDisposeRuntime(runtime) != JsNoError)
        {
            return false;
        }

        Napi::Detach(env);
        return finalizer.called && finalizer.envAlive;
    }};
    auto outcome{lifecycle.get_future()};
    std::thread worker{std::move(lifecycle)};
    worker.join();
    EXPECT_TRUE(outcome.get());
}
