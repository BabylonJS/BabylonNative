#define USE_EDGEMODE_JSRT
#include <Babylon/AppRuntime.h>
#include <gtest/gtest.h>
#include <jsrt.h>
#include <future>
#include <thread>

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

TEST(NodeApi, TypeTagCannotBeCopiedWhenWeakMapWasModifiedBeforeAttach)
{
    std::packaged_task<int()> lifecycle{[] {
        JsRuntimeHandle runtime{};
        JsContextRef context{};
        JsValueRef ignored{};
        if (JsCreateRuntime(JsRuntimeAttributeNone, nullptr, &runtime) != JsNoError ||
            JsCreateContext(runtime, &context) != JsNoError ||
            JsSetCurrentContext(context) != JsNoError ||
            JsRunScript(
                L"var stolenMap; var realSet = WeakMap.prototype.set;"
                L"WeakMap.prototype.set = function(key, value) {"
                L"  stolenMap = this; return realSet.call(this, key, value);"
                L"};",
                0, L"", &ignored) != JsNoError)
        {
            return -1;
        }

        int outcome{-1};
        Napi::Env env{Napi::Attach()};
        {
            const napi_type_tag tag{123, 456};
            napi_value global{}, original{}, copy{};
            bool originalTagged{}, copyTagged{};
            if (napi_get_global(env, &global) == napi_ok &&
                napi_create_object(env, &original) == napi_ok &&
                napi_create_object(env, &copy) == napi_ok &&
                napi_set_named_property(env, global, "original", original) == napi_ok &&
                napi_set_named_property(env, global, "copy", copy) == napi_ok &&
                napi_type_tag_object(env, original, &tag) == napi_ok &&
                napi_check_object_type_tag(env, original, &tag, &originalTagged) == napi_ok &&
                originalTagged &&
                JsRunScript(
                    L"if (stolenMap) {"
                    L"  realSet.call(stolenMap, copy, WeakMap.prototype.get.call(stolenMap, original));"
                    L"}",
                    0, L"", &ignored) == JsNoError &&
                napi_check_object_type_tag(env, copy, &tag, &copyTagged) == napi_ok)
            {
                outcome = copyTagged ? 1 : 0;
            }
        }
        JsSetCurrentContext(JS_INVALID_REFERENCE);
        JsDisposeRuntime(runtime);
        Napi::Detach(env);
        return outcome;
    }};
    auto outcome{lifecycle.get_future()};
    std::thread worker{std::move(lifecycle)};
    worker.join();
    // 0: the copy is rejected; 1: the tag was copied; -1: setup failed.
    EXPECT_EQ(outcome.get(), 0);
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
