#include <gtest/gtest.h>
#include <napi/env.h>
#include <JavaScriptCore/JavaScript.h>

TEST(NodeApi, TypeTagCannotBeCopiedWhenIntrinsicsWereModifiedBeforeAttach)
{
    JSGlobalContextRef context{JSGlobalContextCreate(nullptr)};
    ASSERT_NE(context, nullptr);
    // Each hook records any WeakMap that passes through it.
    JSStringRef script{JSStringCreateWithUTF8CString(
        "const stolenMaps = [];"
        "const toString = Object.prototype.toString;"
        "const steal = (value) => {"
        "  if (Reflect.apply(toString, value, []) === '[object WeakMap]' && !stolenMaps.includes(value)) {"
        "    stolenMaps.push(value);"
        "  }"
        "};"
        "const realSet = WeakMap.prototype.set;"
        "const realGet = WeakMap.prototype.get;"
        "const realCall = Function.prototype.call;"
        "const realDescriptor = Object.getOwnPropertyDescriptor;"
        "Function.prototype.call = function(...args) {"
        "  steal(args[0]); return Reflect.apply(realCall, this, args);"
        "};"
        "WeakMap.prototype.set = function(key, value) {"
        "  steal(this); return Reflect.apply(realSet, this, [key, value]);"
        "};"
        "Object.getOwnPropertyDescriptor = function(object, key) {"
        "  steal(object); return realDescriptor(object, key);"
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
        "for (const map of stolenMaps) {"
        "  Reflect.apply(realSet, map, [copy, Reflect.apply(realGet, map, [original])]);"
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
