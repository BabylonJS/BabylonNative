#include <gtest/gtest.h>
#include <napi/env.h>
#include <JavaScriptCore/JavaScript.h>

TEST(NodeApi, UnwrapIgnoresDescriptorFunctionReplacedBeforeAttach)
{
    JSGlobalContextRef context{JSGlobalContextCreate(nullptr)};
    ASSERT_NE(context, nullptr);
    // Answers lookups on `copy` with the descriptor of `original`'s wrapper.
    JSStringRef script{JSStringCreateWithUTF8CString(
        "const realDescriptor = Object.getOwnPropertyDescriptor;"
        "Object.getOwnPropertyDescriptor = function(object, key) {"
        "  return realDescriptor(object === globalThis.copy ? globalThis.original : object, key);"
        "};")};
    JSValueRef exception{};
    JSEvaluateScript(context, script, nullptr, nullptr, 1, &exception);
    JSStringRelease(script);
    ASSERT_EQ(exception, nullptr);

    Napi::Env env{Napi::Attach(context)};
    auto original{Napi::Object::New(env)};
    auto copy{Napi::Object::New(env)};
    env.Global().Set("original", original);
    env.Global().Set("copy", copy);
    int native{};
    ASSERT_EQ(napi_wrap(env, original, &native, nullptr, nullptr, nullptr), napi_ok);
    void* unwrapped{};
    EXPECT_NE(napi_unwrap(env, copy, &unwrapped), napi_ok);
    EXPECT_EQ(napi_unwrap(env, original, &unwrapped), napi_ok);
    EXPECT_EQ(unwrapped, &native);
    EXPECT_EQ(napi_remove_wrap(env, original, nullptr), napi_ok);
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
