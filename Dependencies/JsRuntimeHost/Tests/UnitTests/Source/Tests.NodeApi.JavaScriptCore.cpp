#include <gtest/gtest.h>
#include <napi/env.h>
#include <JavaScriptCore/JavaScript.h>

TEST(NodeApi, TypeTagCannotBeCopiedWhenWeakMapWasModifiedBeforeAttach)
{
    JSGlobalContextRef context{JSGlobalContextCreate(nullptr)};
    ASSERT_NE(context, nullptr);
    JSStringRef script{JSStringCreateWithUTF8CString(
        "const realSet = WeakMap.prototype.set;"
        "const realCall = Function.prototype.call;"
        "Function.prototype.call = function(...args) {"
        "  if (this.name === 'set' && args.length === 3) globalThis.stolenMap = args[0];"
        "  return Reflect.apply(realCall, this, args);"
        "};"
        "WeakMap.prototype.set = function(key, value) {"
        "  globalThis.stolenMap = this; return realSet.call(this, key, value);"
        "};")};
    JSValueRef exception{};
    JSEvaluateScript(context, script, nullptr, nullptr, 1, &exception);
    JSStringRelease(script);
    ASSERT_EQ(exception, nullptr);

    Napi::Env env{Napi::Attach(context)};
    const napi_type_tag tag{123, 456};
    auto original{Napi::Object::New(env)};
    auto copy{Napi::Object::New(env)};
    env.Global().Set("original", original);
    env.Global().Set("copy", copy);
    original.TypeTag(&tag);
    EXPECT_TRUE(original.CheckTypeTag(&tag));
    Napi::Eval(env,
        "if (globalThis.stolenMap) {"
        "  realSet.call(stolenMap, copy, WeakMap.prototype.get.call(stolenMap, original));"
        "}",
        "");
    EXPECT_FALSE(copy.CheckTypeTag(&tag));
    Napi::Detach(env);
    JSGlobalContextRelease(context);
}

TEST(NodeApi, ReferenceSentinelCanFinalizeAfterDetach)
{
    JSGlobalContextRef context{JSGlobalContextCreate(nullptr)};
    ASSERT_NE(context, nullptr);
    Napi::Env env{Napi::Attach(context)};
    napi_env rawEnv{env};
    napi_value object{};
    napi_value global{};
    napi_ref ref{};
    const bool created{
        napi_create_object(rawEnv, &object) == napi_ok &&
        napi_get_global(rawEnv, &global) == napi_ok &&
        napi_set_named_property(rawEnv, global, "retained", object) == napi_ok &&
        napi_create_reference(rawEnv, object, 1, &ref) == napi_ok};
    EXPECT_TRUE(created);
    if (ref != nullptr)
    {
        EXPECT_EQ(napi_delete_reference(rawEnv, ref), napi_ok);
    }
    Napi::Detach(env);

    JSStringRef name{JSStringCreateWithUTF8CString("retained")};
    EXPECT_TRUE(JSObjectDeleteProperty(context, JSContextGetGlobalObject(context), name, nullptr));
    JSStringRelease(name);
    JSGarbageCollect(context);
    JSGarbageCollect(context);
    JSGlobalContextRelease(context);
}
