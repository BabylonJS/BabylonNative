#include <gtest/gtest.h>
#include <napi/env.h>
#include <JavaScriptCore/JavaScript.h>
#include <array>
#include <atomic>
#include <string>
#include "../../../Core/Node-API/Source/js_native_api_javascriptcore.h"

namespace
{
    JSObjectRef SentinelObject(napi_env env, napi_value value, JSValueRef key)
    {
        JSValueRef exception{};
        const auto sentinelValue = JSObjectGetPropertyForKey(env->context, reinterpret_cast<JSObjectRef>(value), key, &exception);
        EXPECT_EQ(exception, nullptr);
        const auto sentinel = JSValueToObject(env->context, sentinelValue, &exception);
        EXPECT_EQ(exception, nullptr);
        return sentinel;
    }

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
    };
}

TEST_F(JscNodeApi, FunctionSentinelsReuseClassButKeepCallbackDataIndependent)
{
    std::array<int32_t, 64> data{};
    auto functions = Napi::Array::New(env, data.size());
    JSValueRef prototype{};
    for (size_t i = 0; i < data.size(); ++i)
    {
        data[i] = static_cast<int32_t>(i);
        napi_value function{};
        ASSERT_EQ(napi_create_function(env, "callback", NAPI_AUTO_LENGTH, [](napi_env env, napi_callback_info info) -> napi_value {
            void* data{};
            EXPECT_EQ(napi_get_cb_info(env, info, nullptr, nullptr, nullptr, &data), napi_ok);
            napi_value result{};
            EXPECT_EQ(napi_create_int32(env, *static_cast<int32_t*>(data), &result), napi_ok);
            return result; }, &data[i], &function), napi_ok);
        functions.Set(static_cast<uint32_t>(i), Napi::Value(env, function));
        const auto sentinel = SentinelObject(env, function, env->function_info_symbol);
        EXPECT_TRUE(JSValueIsObjectOfClass(env->context, sentinel, env->function_class));
        const auto current = JSObjectGetPrototype(env->context, sentinel);
        if (i == 0)
        {
            prototype = current;
        }
        EXPECT_EQ(current, prototype);
    }
    for (size_t i = 0; i < data.size(); ++i)
    {
        EXPECT_EQ(functions.Get(static_cast<uint32_t>(i)).As<Napi::Function>().Call({}).As<Napi::Number>().Int32Value(), data[i]);
    }
}

TEST_F(JscNodeApi, NativePayloadClassesAreReusedWithinButNotAcrossKinds)
{
    ASSERT_NE(env->function_class, nullptr);
    ASSERT_NE(env->wrapper_class, nullptr);
    ASSERT_NE(env->reference_class, nullptr);
    ASSERT_NE(env->external_class, nullptr);
    EXPECT_NE(env->function_class, env->wrapper_class);
    EXPECT_NE(env->function_class, env->reference_class);
    EXPECT_NE(env->function_class, env->external_class);
    EXPECT_NE(env->wrapper_class, env->reference_class);
    EXPECT_NE(env->wrapper_class, env->external_class);
    EXPECT_NE(env->reference_class, env->external_class);

    auto first = Napi::Object::New(env);
    auto second = Napi::Object::New(env);
    int firstData{1};
    int secondData{2};
    ASSERT_EQ(napi_wrap(env, first, &firstData, nullptr, nullptr, nullptr), napi_ok);
    ASSERT_EQ(napi_wrap(env, second, &secondData, nullptr, nullptr, nullptr), napi_ok);
    const auto firstWrapperSentinel = SentinelObject(env, first, env->wrapper_info_symbol);
    const auto secondWrapperSentinel = SentinelObject(env, second, env->wrapper_info_symbol);
    EXPECT_TRUE(JSValueIsObjectOfClass(env->context, firstWrapperSentinel, env->wrapper_class));
    EXPECT_TRUE(JSValueIsObjectOfClass(env->context, secondWrapperSentinel, env->wrapper_class));
    EXPECT_FALSE(JSValueIsObjectOfClass(env->context, firstWrapperSentinel, env->function_class));
    EXPECT_FALSE(JSValueIsObjectOfClass(env->context, firstWrapperSentinel, env->reference_class));
    EXPECT_FALSE(JSValueIsObjectOfClass(env->context, firstWrapperSentinel, env->external_class));
    const auto wrapper = JSObjectGetPrototype(env->context, firstWrapperSentinel);
    EXPECT_EQ(wrapper, JSObjectGetPrototype(env->context, secondWrapperSentinel));
    void* data{};
    ASSERT_EQ(napi_unwrap(env, first, &data), napi_ok);
    EXPECT_EQ(data, &firstData);
    ASSERT_EQ(napi_unwrap(env, second, &data), napi_ok);
    EXPECT_EQ(data, &secondData);

    napi_ref firstRef{}, secondRef{};
    ASSERT_EQ(napi_create_reference(env, first, 0, &firstRef), napi_ok);
    ASSERT_EQ(napi_create_reference(env, second, 0, &secondRef), napi_ok);
    const auto firstRefSentinel = SentinelObject(env, first, env->reference_info_symbol);
    const auto secondRefSentinel = SentinelObject(env, second, env->reference_info_symbol);
    EXPECT_TRUE(JSValueIsObjectOfClass(env->context, firstRefSentinel, env->reference_class));
    EXPECT_TRUE(JSValueIsObjectOfClass(env->context, secondRefSentinel, env->reference_class));
    EXPECT_FALSE(JSValueIsObjectOfClass(env->context, firstRefSentinel, env->function_class));
    EXPECT_FALSE(JSValueIsObjectOfClass(env->context, firstRefSentinel, env->wrapper_class));
    EXPECT_FALSE(JSValueIsObjectOfClass(env->context, firstRefSentinel, env->external_class));
    const auto reference = JSObjectGetPrototype(env->context, firstRefSentinel);
    EXPECT_EQ(reference, JSObjectGetPrototype(env->context, secondRefSentinel));
    EXPECT_NE(reference, wrapper);
    ASSERT_EQ(napi_delete_reference(env, firstRef), napi_ok);
    ASSERT_EQ(napi_delete_reference(env, secondRef), napi_ok);

    napi_value firstExternal{}, secondExternal{};
    ASSERT_EQ(napi_create_external(env, &firstData, nullptr, nullptr, &firstExternal), napi_ok);
    ASSERT_EQ(napi_create_external(env, &secondData, nullptr, nullptr, &secondExternal), napi_ok);
    const auto firstExternalValue = reinterpret_cast<JSValueRef>(firstExternal);
    const auto secondExternalValue = reinterpret_cast<JSValueRef>(secondExternal);
    EXPECT_TRUE(JSValueIsObjectOfClass(env->context, firstExternalValue, env->external_class));
    EXPECT_TRUE(JSValueIsObjectOfClass(env->context, secondExternalValue, env->external_class));
    EXPECT_FALSE(JSValueIsObjectOfClass(env->context, firstExternalValue, env->wrapper_class));
    EXPECT_FALSE(JSValueIsObjectOfClass(env->context, firstExternalValue, env->reference_class));
    EXPECT_FALSE(JSValueIsObjectOfClass(env->context, firstExternalValue, env->function_class));

    napi_value firstPrototype{}, secondPrototype{};
    ASSERT_EQ(napi_get_prototype(env, firstExternal, &firstPrototype), napi_ok);
    ASSERT_EQ(napi_get_prototype(env, secondExternal, &secondPrototype), napi_ok);
    const auto firstPrototypeValue = reinterpret_cast<JSValueRef>(firstPrototype);
    const auto secondPrototypeValue = reinterpret_cast<JSValueRef>(secondPrototype);
    EXPECT_FALSE(JSValueIsStrictEqual(env->context, firstPrototypeValue, secondPrototypeValue));
    EXPECT_FALSE(JSValueIsObjectOfClass(env->context, firstPrototypeValue, env->external_class));
    EXPECT_NE(firstPrototypeValue, wrapper);
    EXPECT_NE(firstPrototypeValue, reference);

    auto objectPrototype = Napi::Env{env}.Global().Get("Object").As<Napi::Function>().Get("prototype");
    const auto objectPrototypeValue = reinterpret_cast<JSValueRef>(static_cast<napi_value>(objectPrototype));
    EXPECT_FALSE(JSValueIsStrictEqual(env->context, firstPrototypeValue, objectPrototypeValue));
    EXPECT_FALSE(JSValueIsStrictEqual(env->context, secondPrototypeValue, objectPrototypeValue));
    napi_value firstGrandPrototype{}, secondGrandPrototype{};
    ASSERT_EQ(napi_get_prototype(env, firstPrototype, &firstGrandPrototype), napi_ok);
    ASSERT_EQ(napi_get_prototype(env, secondPrototype, &secondGrandPrototype), napi_ok);
    EXPECT_TRUE(JSValueIsStrictEqual(env->context, reinterpret_cast<JSValueRef>(firstGrandPrototype), objectPrototypeValue));
    EXPECT_TRUE(JSValueIsStrictEqual(env->context, reinterpret_cast<JSValueRef>(secondGrandPrototype), objectPrototypeValue));

    Napi::Object(env, firstPrototype).Set("marker", Napi::Number::New(env, 42));
    EXPECT_EQ(Napi::Object(env, firstExternal).Get("marker").As<Napi::Number>().Int32Value(), 42);
    EXPECT_TRUE(Napi::Object(env, secondExternal).Get("marker").IsUndefined());
    EXPECT_TRUE(Napi::Object::New(env).Get("marker").IsUndefined());

    napi_valuetype type{};
    ASSERT_EQ(napi_typeof(env, firstExternal, &type), napi_ok);
    EXPECT_EQ(type, napi_external);
    ASSERT_EQ(napi_typeof(env, secondExternal, &type), napi_ok);
    EXPECT_EQ(type, napi_external);
    ASSERT_EQ(napi_typeof(env, firstPrototype, &type), napi_ok);
    EXPECT_EQ(type, napi_object);

    auto toString = objectPrototype.As<Napi::Object>().Get("toString").As<Napi::Function>();
    EXPECT_EQ(toString.Call(Napi::Value(env, firstExternal), {}).As<Napi::String>().Utf8Value(), std::string{"[object Native (External)]"});

    ASSERT_EQ(napi_get_value_external(env, firstExternal, &data), napi_ok);
    EXPECT_EQ(data, &firstData);
    ASSERT_EQ(napi_get_value_external(env, secondExternal, &data), napi_ok);
    EXPECT_EQ(data, &secondData);
}

TEST_F(JscNodeApi, ConstructorPrototypesRemainIndependent)
{
    napi_value first{}, second{};
    const auto constructor = [](napi_env, napi_callback_info) -> napi_value { return nullptr; };
    ASSERT_EQ(napi_define_class(env, "First", NAPI_AUTO_LENGTH, constructor, nullptr, 0, nullptr, &first), napi_ok);
    ASSERT_EQ(napi_define_class(env, "Second", NAPI_AUTO_LENGTH, constructor, nullptr, 0, nullptr, &second), napi_ok);
    napi_value firstPrototype{}, secondPrototype{};
    ASSERT_EQ(napi_get_named_property(env, first, "prototype", &firstPrototype), napi_ok);
    ASSERT_EQ(napi_get_named_property(env, second, "prototype", &secondPrototype), napi_ok);
    EXPECT_NE(firstPrototype, secondPrototype);
}

TEST(NodeApi, SharedSentinelClassesFinalizeInEachContext)
{
    JSClassRef functionClass{};
    JSClassRef externalClass{};
    JSClassRef referenceClass{};
    JSClassRef wrapperClass{};
    for (int iteration = 0; iteration < 3; ++iteration)
    {
        auto context = JSGlobalContextCreate(nullptr);
        auto env = Napi::Attach(context);
        napi_env rawEnv = env;
        if (iteration == 0)
        {
            functionClass = rawEnv->function_class;
            externalClass = rawEnv->external_class;
            referenceClass = rawEnv->reference_class;
            wrapperClass = rawEnv->wrapper_class;
        }
        else
        {
            EXPECT_EQ(rawEnv->function_class, functionClass);
            EXPECT_EQ(rawEnv->external_class, externalClass);
            EXPECT_EQ(rawEnv->reference_class, referenceClass);
            EXPECT_EQ(rawEnv->wrapper_class, wrapperClass);
        }
        std::atomic<unsigned> finalized{};
        const auto finalizer = [](napi_env, void* data, void* hint) {
            EXPECT_EQ(data, hint);
            ++*static_cast<std::atomic<unsigned>*>(data);
        };
        for (unsigned i = 0; i < 64; ++i)
        {
            napi_value external{}, object{}, function{};
            ASSERT_EQ(napi_create_external(env, &finalized, finalizer, &finalized, &external), napi_ok);
            ASSERT_EQ(napi_create_object(env, &object), napi_ok);
            ASSERT_EQ(napi_wrap(env, object, &finalized, finalizer, &finalized, nullptr), napi_ok);
            ASSERT_EQ(napi_create_function(env, "callback", NAPI_AUTO_LENGTH, [](napi_env, napi_callback_info) -> napi_value { return nullptr; }, nullptr, &function), napi_ok);
            ASSERT_EQ(napi_add_finalizer(env, function, &finalized, finalizer, &finalized, nullptr), napi_ok);
        }
        JSGlobalContextRelease(context);
        Napi::Detach(env);
        EXPECT_EQ(finalized.load(), 3u * 64u);
    }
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
