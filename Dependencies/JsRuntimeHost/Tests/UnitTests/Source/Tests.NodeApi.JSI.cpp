#include <gtest/gtest.h>
#include <napi/env.h>
#include <V8JsiRuntime.h>

TEST(NodeApi, TypeTagCannotBeCopiedWhenWeakMapWasModifiedBeforeAttach)
{
    auto runtime{v8runtime::makeV8Runtime({})};
    runtime->evaluateJavaScript(
        std::make_shared<facebook::jsi::StringBuffer>(
            "const realSet = WeakMap.prototype.set;"
            "WeakMap.prototype.set = function(key, value) {"
            "  globalThis.stolenMap = this; return realSet.call(this, key, value);"
            "};"),
        "setup.js");
    auto env{Napi::Attach(*runtime)};
    {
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
    }
    Napi::Detach(env);
}

// The JSI adapter's C++ wrappers follow V8 for primitives.
TEST(NodeApi, TypeTagsTreatPrimitivesLikeV8)
{
    auto runtime{v8runtime::makeV8Runtime({})};
    auto env{Napi::Attach(*runtime)};
    {
        const napi_type_tag tag{1, 2};
        const auto throwsTypeError = [](auto&& action) {
            try
            {
                action();
            }
            catch (const Napi::Error& error)
            {
                return error.Value().Get("name").As<Napi::String>().Utf8Value() == "TypeError";
            }
            return false;
        };
        // UWP's V8JSI has no BigInt, so it checks a number instead.
        for (const char* script : {"1", "'s'", "true", "typeof BigInt === 'function' ? BigInt(1) : 1"})
        {
            Napi::Object primitive{env, static_cast<facebook::jsi::Value&&>(Napi::Eval(env, script, ""))};
            EXPECT_NO_THROW(primitive.TypeTag(&tag)) << script;
            EXPECT_FALSE(primitive.CheckTypeTag(&tag)) << script;
        }
        for (const char* script : {"null", "undefined"})
        {
            Napi::Object empty{env, static_cast<facebook::jsi::Value&&>(Napi::Eval(env, script, ""))};
            EXPECT_TRUE(throwsTypeError([&] { empty.TypeTag(&tag); })) << script;
            EXPECT_TRUE(throwsTypeError([&] { empty.CheckTypeTag(&tag); })) << script;
        }
    }
    Napi::Detach(env);
}
