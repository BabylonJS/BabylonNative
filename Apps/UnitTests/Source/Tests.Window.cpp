#include <gtest/gtest.h>

#include <Babylon/AppRuntime.h>
#include <Babylon/Polyfills/Window.h>
#include <napi/env.h>

#include <chrono>
#include <future>
#include <string>

namespace
{
    void RunWindowTest(const char* script, bool initializeWindow = true)
    {
        Babylon::AppRuntime runtime{};
        std::promise<std::string> completed;
        auto future = completed.get_future();

        runtime.Dispatch([&](Napi::Env env) {
            try
            {
                if (initializeWindow)
                {
                    Babylon::Polyfills::Window::Initialize(env);
                }
                Napi::Eval(env, script, "window_test.js");
                completed.set_value("");
            }
            catch (const std::exception& ex)
            {
                completed.set_value(ex.what());
            }
        });

        const auto status = future.wait_for(std::chrono::seconds{30});
        EXPECT_EQ(status, std::future_status::ready);
        const auto error = status == std::future_status::ready ? future.get() : "Window polyfill test timed out";
        EXPECT_EQ(error, "");
    }
}

// HTML Standard (WindowOrWorkerGlobalScope.self) / WPT html/browsers/the-window-object/window-properties.https.html
TEST(WindowPolyfill, SelfAliasesGlobalThisAndPreservesExistingBinding)
{
    RunWindowTest(R"JS(
        "use strict";
        const root = Function("return this")();
        if (self !== root) {
            throw new Error("Expected global self === global object");
        }
        const desc = Object.getOwnPropertyDescriptor(root, "self");
        if (!desc || !desc.enumerable || !desc.configurable) {
            throw new Error("Expected enumerable, configurable globalThis.self");
        }
    )JS");

    Babylon::AppRuntime runtime{};
    std::promise<std::string> completed;
    auto future = completed.get_future();
    runtime.Dispatch([&](Napi::Env env) {
        try
        {
            auto custom = Napi::Object::New(env);
            custom.Set("marker", Napi::Boolean::New(env, true));
            env.Global().Set("self", custom);
            Babylon::Polyfills::Window::Initialize(env);
            Napi::Eval(env, R"JS(
                "use strict";
                if (!self || self.marker !== true) {
                    throw new Error("Window::Initialize overwrote an existing globalThis.self binding");
                }
            )JS", "window_test.js");
            completed.set_value("");
        }
        catch (const std::exception& ex)
        {
            completed.set_value(ex.what());
        }
    });
    ASSERT_EQ(future.wait_for(std::chrono::seconds{30}), std::future_status::ready);
    EXPECT_EQ(future.get(), "");
}

// CSSOM View ([Replaceable] readonly attribute double devicePixelRatio) / WPT css/cssom-view/window-devicePixelRatio.html
TEST(WindowPolyfill, DevicePixelRatioDefaultsToOneAndIsReplaceable)
{
    RunWindowTest(R"JS(
        "use strict";
        if (devicePixelRatio !== 1) {
            throw new Error("Expected default devicePixelRatio === 1, got " + devicePixelRatio);
        }
        const root = Function("return this")();
        const desc = Object.getOwnPropertyDescriptor(root, "devicePixelRatio");
        if (!desc || desc.enumerable !== true || desc.configurable !== true || typeof desc.get !== "function" || typeof desc.set !== "function") {
            throw new Error("Expected [Replaceable] accessor descriptor on devicePixelRatio");
        }
        // Strict-mode assignment must replace the accessor with a writable, enumerable, configurable data property.
        root.devicePixelRatio = 2.5;
        if (devicePixelRatio !== 2.5) {
            throw new Error("Expected replaced devicePixelRatio === 2.5, got " + devicePixelRatio);
        }
        const replaced = Object.getOwnPropertyDescriptor(root, "devicePixelRatio");
        if (!replaced || replaced.value !== 2.5 || !replaced.writable || !replaced.enumerable || !replaced.configurable) {
            throw new Error("Expected replaced devicePixelRatio to be a writable/enumerable/configurable data property");
        }
        if (!delete root.devicePixelRatio || "devicePixelRatio" in root) {
            throw new Error("Expected devicePixelRatio to be configurable/deletable");
        }
    )JS");
}
