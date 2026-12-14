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
