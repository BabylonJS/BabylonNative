#include <gtest/gtest.h>
#include <napi/env.h>
#include <JavaScriptCore/JavaScript.h>

namespace
{
    class JscNodeApi : public testing::Test
    {
    protected:
        JSGlobalContextRef context{};
        napi_env env{};

        void SetUp() override
        {
            context = JSGlobalContextCreate(nullptr);
            ASSERT_NE(context, nullptr);
            env = Napi::Attach(context);
        }

        void TearDown() override
        {
            if (env != nullptr)
            {
                Napi::Detach(env);
            }
            JSGlobalContextRelease(context);
        }

        napi_value Eval(const char* source)
        {
            JSStringRef script{JSStringCreateWithUTF8CString(source)};
            JSValueRef exception{};
            JSValueRef value{JSEvaluateScript(context, script, nullptr, nullptr, 1, &exception)};
            JSStringRelease(script);
            EXPECT_EQ(exception, nullptr) << source;
            return reinterpret_cast<napi_value>(const_cast<OpaqueJSValue*>(value));
        }
    };
}

TEST_F(JscNodeApi, PropertyOperationsPreserveSymbolIdentity)
{
    const auto array{Eval("[]")};
    const auto iterator{Eval("Symbol.iterator")};
    const auto key{Eval("Symbol('iterator')")};
    const auto other{Eval("Symbol('iterator')")};
    bool present{};
    napi_value value{};
    ASSERT_EQ(napi_get_property(env, array, iterator, &value), napi_ok);
    EXPECT_TRUE(Napi::Value(env, value).StrictEquals(Napi::Value(env, Eval("Array.prototype.values"))));
    ASSERT_EQ(napi_set_property(env, array, key, iterator), napi_ok);
    ASSERT_EQ(napi_get_property(env, array, key, &value), napi_ok);
    EXPECT_TRUE(Napi::Value(env, value).StrictEquals(Napi::Value(env, iterator)));
    ASSERT_EQ(napi_has_property(env, array, other, &present), napi_ok);
    EXPECT_FALSE(present);
    ASSERT_EQ(napi_delete_property(env, array, key, &present), napi_ok);
    EXPECT_TRUE(present);
    ASSERT_EQ(napi_has_property(env, array, key, &present), napi_ok);
    EXPECT_FALSE(present);
    ASSERT_EQ(napi_has_property(env, array, iterator, &present), napi_ok);
    EXPECT_TRUE(present);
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
