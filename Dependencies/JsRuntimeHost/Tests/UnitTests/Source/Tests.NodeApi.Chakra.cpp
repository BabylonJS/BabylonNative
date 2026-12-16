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

// Script must not be able to move a wrapper between objects: not by copying or
// redefining own properties, and not through a WeakMap method replaced before
// attach.
TEST(NodeApi, WrapperCannotBeCopiedOrReplaced)
{
    std::packaged_task<int()> lifecycle{[] {
        JsRuntimeHandle runtime{};
        JsContextRef context{};
        JsValueRef ignored{};
        if (JsCreateRuntime(JsRuntimeAttributeNone, nullptr, &runtime) != JsNoError ||
            JsCreateContext(runtime, &context) != JsNoError ||
            JsSetCurrentContext(context) != JsNoError ||
            JsRunScript(
                L"var stolenMaps = []; var realSet = WeakMap.prototype.set;"
                L"WeakMap.prototype.set = function(key, value) {"
                L"  if (stolenMaps.indexOf(this) < 0) stolenMaps.push(this);"
                L"  return realSet.call(this, key, value);"
                L"};",
                0, L"", &ignored) != JsNoError)
        {
            return -1;
        }

        int outcome{-1};
        Napi::Env env{Napi::Attach()};
        {
            static int dataA{};
            static int dataB{};
            napi_value global{}, a{}, b{}, plain{};
            void* unwrapped{};
            if (napi_get_global(env, &global) == napi_ok &&
                napi_create_object(env, &a) == napi_ok &&
                napi_create_object(env, &b) == napi_ok &&
                napi_create_object(env, &plain) == napi_ok &&
                napi_wrap(env, a, &dataA, nullptr, nullptr, nullptr) == napi_ok &&
                napi_wrap(env, b, &dataB, nullptr, nullptr, nullptr) == napi_ok &&
                napi_set_named_property(env, global, "a", a) == napi_ok &&
                napi_set_named_property(env, global, "b", b) == napi_ok &&
                napi_set_named_property(env, global, "plain", plain) == napi_ok &&
                JsRunScript(
                    L"var copy = function(from, to) {"
                    L"  var keys = Object.getOwnPropertyNames(from).concat(Object.getOwnPropertySymbols(from));"
                    L"  for (var i = 0; i < keys.length; ++i) {"
                    L"    try { Object.defineProperty(to, keys[i], Object.getOwnPropertyDescriptor(from, keys[i])); } catch (e) {}"
                    L"  }"
                    L"};"
                    L"copy(a, plain); copy(b, a);"
                    L"for (var i = 0; i < stolenMaps.length; ++i) {"
                    L"  try { realSet.call(stolenMaps[i], plain, WeakMap.prototype.get.call(stolenMaps[i], b)); } catch (e) {}"
                    L"}",
                    0, L"", &ignored) == JsNoError)
            {
                const bool plainRejected{napi_unwrap(env, plain, &unwrapped) != napi_ok};
                const bool aIsStillA{napi_unwrap(env, a, &unwrapped) == napi_ok && unwrapped == &dataA};
                outcome = plainRejected && aIsStillA ? 0 : 1;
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
    // 0: wrappers stayed with their objects; 1: one moved; -1: setup failed.
    EXPECT_EQ(outcome.get(), 0);
}
