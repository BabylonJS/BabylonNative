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
        }

        void Attach()
        {
            ASSERT_EQ(env, nullptr);
            env = Napi::Attach(context);
            ASSERT_NE(env, nullptr);
        }

        void Detach()
        {
            if (env != nullptr)
            {
                Napi::Detach(env);
                env = nullptr;
            }
        }

        void TearDown() override
        {
            Detach();
            if (context != nullptr)
            {
                JSGlobalContextRelease(context);
                context = nullptr;
            }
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
    Attach();

    for (double timestamp : {0.0, -86400000.0, 1700000000123.0, -8640000000000000.0, 8640000000000000.0})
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

    for (double invalid : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(), 8640000000000001.0, -8640000000000001.0})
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

    for (const char* expr : {"42", "'date'", "null", "undefined", "{}", "Object.create(Date.prototype)", "({ getTime: function () { return 12345; } })", "Object.assign(Object.create(Date.prototype), { getTime: function () { return 12345; } })"})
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

    // Verify a Date created in a sibling context within the same JSContextGroupRef.
    JSGlobalContextRef siblingContext{JSGlobalContextCreateInGroup(JSContextGetGroup(context), nullptr)};
    ASSERT_NE(siblingContext, nullptr);
    JSValueRef siblingArg{JSValueMakeNumber(siblingContext, 123456789.0)};
    JSValueRef siblingException{};
    JSObjectRef siblingDate{JSObjectMakeDate(siblingContext, 1, &siblingArg, &siblingException)};
    ASSERT_EQ(siblingException, nullptr);
    ASSERT_NE(siblingDate, nullptr);
    bool isSiblingDate{false};
    ASSERT_EQ(napi_is_date(env, reinterpret_cast<napi_value>(siblingDate), &isSiblingDate), napi_ok);
    EXPECT_TRUE(isSiblingDate);
    double siblingValue{};
    ASSERT_EQ(napi_get_date_value(env, reinterpret_cast<napi_value>(siblingDate), &siblingValue), napi_ok);
    EXPECT_DOUBLE_EQ(siblingValue, 123456789.0);
    JSGlobalContextRelease(siblingContext);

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
    Attach();

    Eval(R"(
        var postAttachDate = new Date(1549183351);
        var nullProtoDate = Object.setPrototypeOf(new Date(424242), null);
        Date.prototype.getTime = function () { throw new Error("patched prototype"); };
        Date = function () { throw new Error("patched global"); };
    )");

    double value{};
    ASSERT_EQ(napi_get_date_value(env, Eval("postAttachDate"), &value), napi_ok);
    EXPECT_DOUBLE_EQ(value, 1549183351.0);

    bool isNullProtoDate{false};
    ASSERT_EQ(napi_is_date(env, Eval("nullProtoDate"), &isNullProtoDate), napi_ok);
    EXPECT_TRUE(isNullProtoDate);
    ASSERT_EQ(napi_get_date_value(env, Eval("nullProtoDate"), &value), napi_ok);
    EXPECT_DOUBLE_EQ(value, 424242.0);

    napi_value created{};
    ASSERT_EQ(napi_create_date(env, 1700000000123.0, &created), napi_ok);
    bool isDate{false};
    ASSERT_EQ(napi_is_date(env, created, &isDate), napi_ok);
    EXPECT_TRUE(isDate);
    ASSERT_EQ(napi_get_date_value(env, created, &value), napi_ok);
    EXPECT_DOUBLE_EQ(value, 1700000000123.0);
}

TEST_F(JscNodeApi, DateApisIgnoreGetTimeReplacedBeforeAttach)
{
    Eval(R"(
        var preAttachValid = new Date(1549183351);
        var preAttachPreEpoch = new Date(-86400000);
        var preAttachInvalid = new Date(NaN);
        var preAttachNullProto = Object.setPrototypeOf(new Date(424242), null);
        var preAttachSpoofed = Object.assign(Object.create(Date.prototype), { getTime: function () { return 999999; } });
        Date.prototype.getTime = function () { return 999999; };
        this.Date = {};
    )");

    Attach();

    double value{};
    bool isDate{false};

    ASSERT_EQ(napi_is_date(env, Eval("preAttachValid"), &isDate), napi_ok);
    EXPECT_TRUE(isDate);
    ASSERT_EQ(napi_get_date_value(env, Eval("preAttachValid"), &value), napi_ok);
    EXPECT_DOUBLE_EQ(value, 1549183351.0);

    ASSERT_EQ(napi_is_date(env, Eval("preAttachPreEpoch"), &isDate), napi_ok);
    EXPECT_TRUE(isDate);
    ASSERT_EQ(napi_get_date_value(env, Eval("preAttachPreEpoch"), &value), napi_ok);
    EXPECT_DOUBLE_EQ(value, -86400000.0);

    ASSERT_EQ(napi_is_date(env, Eval("preAttachInvalid"), &isDate), napi_ok);
    EXPECT_TRUE(isDate);
    value = 0.0;
    ASSERT_EQ(napi_get_date_value(env, Eval("preAttachInvalid"), &value), napi_ok);
    EXPECT_TRUE(std::isnan(value));

    ASSERT_EQ(napi_is_date(env, Eval("preAttachNullProto"), &isDate), napi_ok);
    EXPECT_TRUE(isDate);
    ASSERT_EQ(napi_get_date_value(env, Eval("preAttachNullProto"), &value), napi_ok);
    EXPECT_DOUBLE_EQ(value, 424242.0);

    isDate = true;
    ASSERT_EQ(napi_is_date(env, Eval("preAttachSpoofed"), &isDate), napi_ok);
    EXPECT_FALSE(isDate);
    EXPECT_EQ(napi_get_date_value(env, Eval("preAttachSpoofed"), &value), napi_date_expected);

    napi_value created{};
    ASSERT_EQ(napi_create_date(env, 1700000000123.0, &created), napi_ok);
    isDate = false;
    ASSERT_EQ(napi_is_date(env, created, &isDate), napi_ok);
    EXPECT_TRUE(isDate);
    ASSERT_EQ(napi_get_date_value(env, created, &value), napi_ok);
    EXPECT_DOUBLE_EQ(value, 1700000000123.0);

    // Replace Date.prototype.getTime with a throwing function, then detach and re-attach on the same context.
    Eval(R"(
        Object.getPrototypeOf(preAttachValid).getTime = function () { throw new Error("throwing getTime before re-attach"); };
    )");
    Detach();
    Attach();

    ASSERT_EQ(napi_get_date_value(env, Eval("preAttachValid"), &value), napi_ok);
    EXPECT_DOUBLE_EQ(value, 1549183351.0);
    ASSERT_EQ(napi_create_date(env, -123456.0, &created), napi_ok);
    ASSERT_EQ(napi_get_date_value(env, created, &value), napi_ok);
    EXPECT_DOUBLE_EQ(value, -123456.0);
}

TEST_F(JscNodeApi, DateApisIgnoreDeletedDateAndGetTimeBeforeAttach)
{
    Eval(R"(
        var preAttachValid = new Date(1549183351);
        var preAttachPreEpoch = new Date(-86400000);
        var preAttachInvalid = new Date(NaN);
        var preAttachSpoofed = Object.create(Date.prototype);
        delete Date.prototype.getTime;
        delete this.Date;
    )");

    Attach();

    double value{};
    bool isDate{false};

    ASSERT_EQ(napi_is_date(env, Eval("preAttachValid"), &isDate), napi_ok);
    EXPECT_TRUE(isDate);
    ASSERT_EQ(napi_get_date_value(env, Eval("preAttachValid"), &value), napi_ok);
    EXPECT_DOUBLE_EQ(value, 1549183351.0);

    ASSERT_EQ(napi_is_date(env, Eval("preAttachPreEpoch"), &isDate), napi_ok);
    EXPECT_TRUE(isDate);
    ASSERT_EQ(napi_get_date_value(env, Eval("preAttachPreEpoch"), &value), napi_ok);
    EXPECT_DOUBLE_EQ(value, -86400000.0);

    ASSERT_EQ(napi_is_date(env, Eval("preAttachInvalid"), &isDate), napi_ok);
    EXPECT_TRUE(isDate);
    value = 0.0;
    ASSERT_EQ(napi_get_date_value(env, Eval("preAttachInvalid"), &value), napi_ok);
    EXPECT_TRUE(std::isnan(value));

    isDate = true;
    ASSERT_EQ(napi_is_date(env, Eval("preAttachSpoofed"), &isDate), napi_ok);
    EXPECT_FALSE(isDate);
    EXPECT_EQ(napi_get_date_value(env, Eval("preAttachSpoofed"), &value), napi_date_expected);

    napi_value created{};
    ASSERT_EQ(napi_create_date(env, 1700000000123.0, &created), napi_ok);
    isDate = false;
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
