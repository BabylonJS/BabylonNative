#include <gtest/gtest.h>
#include <napi/env.h>
#include <JavaScriptCore/JavaScript.h>
#include <cmath>
#include <limits>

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

TEST_F(JscNodeApi, DateApisRoundTripAndValidateTypes)
{
    for (double timestamp : {0.0, -86400000.0, 1700000000123.0})
    {
        napi_value date{};
        ASSERT_EQ(napi_create_date(env, timestamp, &date), napi_ok);
        bool isDate{false};
        ASSERT_EQ(napi_is_date(env, date, &isDate), napi_ok);
        EXPECT_TRUE(isDate);
        double roundTrip{};
        ASSERT_EQ(napi_get_date_value(env, date, &roundTrip), napi_ok);
        EXPECT_DOUBLE_EQ(roundTrip, timestamp);
    }

    for (double invalid : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()})
    {
        napi_value date{};
        ASSERT_EQ(napi_create_date(env, invalid, &date), napi_ok);
        bool isDate{false};
        ASSERT_EQ(napi_is_date(env, date, &isDate), napi_ok);
        EXPECT_TRUE(isDate);
        double roundTrip{0.0};
        ASSERT_EQ(napi_get_date_value(env, date, &roundTrip), napi_ok);
        EXPECT_TRUE(std::isnan(roundTrip));
    }

    for (const char* expr : {"42", "'date'", "null", "undefined", "{}", "Object.create(Date.prototype)"})
    {
        napi_value nonDate{Eval(expr)};
        bool isDate{true};
        ASSERT_EQ(napi_is_date(env, nonDate, &isDate), napi_ok) << expr;
        EXPECT_FALSE(isDate) << expr;
        double value{123.0};
        EXPECT_EQ(napi_get_date_value(env, nonDate, &value), napi_date_expected) << expr;
        const napi_extended_error_info* errorInfo{nullptr};
        ASSERT_EQ(napi_get_last_error_info(env, &errorInfo), napi_ok) << expr;
        ASSERT_NE(errorInfo, nullptr) << expr;
        EXPECT_EQ(errorInfo->error_code, napi_date_expected) << expr;
        EXPECT_STREQ(errorInfo->error_message, "A date was expected") << expr;
    }

    napi_value date{};
    bool isDate{};
    double out{};
    EXPECT_EQ(napi_create_date(nullptr, 0.0, &date), napi_invalid_arg);
    EXPECT_EQ(napi_create_date(env, 0.0, nullptr), napi_invalid_arg);
    EXPECT_EQ(napi_is_date(nullptr, Eval("new Date(0)"), &isDate), napi_invalid_arg);
    EXPECT_EQ(napi_is_date(env, nullptr, &isDate), napi_invalid_arg);
    EXPECT_EQ(napi_is_date(env, Eval("new Date(0)"), nullptr), napi_invalid_arg);
    EXPECT_EQ(napi_get_date_value(nullptr, Eval("new Date(0)"), &out), napi_invalid_arg);
    EXPECT_EQ(napi_get_date_value(env, nullptr, &out), napi_invalid_arg);
    EXPECT_EQ(napi_get_date_value(env, Eval("new Date(0)"), nullptr), napi_invalid_arg);
}

TEST_F(JscNodeApi, DateApisIgnorePatchedGlobalsAndMethods)
{
    napi_value date{Eval("new Date(1549183351)")};
    Eval(R"(
        Date.prototype.getTime = function () { throw new Error("patched prototype"); };
        Date = function () { throw new Error("patched global"); };
    )");

    double value{};
    ASSERT_EQ(napi_get_date_value(env, date, &value), napi_ok);
    EXPECT_DOUBLE_EQ(value, 1549183351.0);

    napi_value created{};
    ASSERT_EQ(napi_create_date(env, 1700000000123.0, &created), napi_ok);
    bool isDate{false};
    ASSERT_EQ(napi_is_date(env, created, &isDate), napi_ok);
    EXPECT_TRUE(isDate);
    ASSERT_EQ(napi_get_date_value(env, created, &value), napi_ok);
    EXPECT_DOUBLE_EQ(value, 1700000000123.0);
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
