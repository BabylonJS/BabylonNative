#include <gtest/gtest.h>
#include <napi/env.h>
#include <quickjs.h>

TEST(NodeApi, TypeTagAndWrapperCannotBeCopiedWhenWeakMapWasModifiedBeforeAttach)
{
    JSRuntime* runtime{JS_NewRuntime()};
    ASSERT_NE(runtime, nullptr);
    JSContext* context{JS_NewContext(runtime)};
    ASSERT_NE(context, nullptr);
    constexpr char script[]{
        "const realSet = WeakMap.prototype.set;"
        "globalThis.stolenMaps = [];"
        "WeakMap.prototype.set = function(key, value) {"
        "  if (!stolenMaps.includes(this)) stolenMaps.push(this);"
        "  return realSet.call(this, key, value);"
        "};"};
    JSValue result{JS_Eval(context, script, sizeof(script) - 1, "<test>", JS_EVAL_TYPE_GLOBAL)};
    ASSERT_FALSE(JS_IsException(result));
    JS_FreeValue(context, result);

    {
        Napi::Env env{Napi::Attach(context)};
        {
            Napi::HandleScope scope{env};
            const napi_type_tag tag{123, 456};
            auto original{Napi::Object::New(env)};
            auto copy{Napi::Object::New(env)};
            env.Global().Set("original", original);
            env.Global().Set("copy", copy);
            original.TypeTag(&tag);
            int native{};
            ASSERT_EQ(napi_wrap(env, original, &native, nullptr, nullptr, nullptr), napi_ok);
            EXPECT_TRUE(original.CheckTypeTag(&tag));

            Napi::Eval(env,
                "for (const map of stolenMaps) {"
                "  realSet.call(map, copy, WeakMap.prototype.get.call(map, original));"
                "}",
                "");

            EXPECT_FALSE(copy.CheckTypeTag(&tag));
            void* unwrapped{};
            EXPECT_NE(napi_unwrap(env, copy, &unwrapped), napi_ok);
            EXPECT_EQ(unwrapped, nullptr);
            EXPECT_EQ(napi_unwrap(env, original, &unwrapped), napi_ok);
            EXPECT_EQ(unwrapped, &native);
            EXPECT_EQ(napi_remove_wrap(env, original, nullptr), napi_ok);
        }
        Napi::Detach(env);
    }
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
}
