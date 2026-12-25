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
        std::promise<std::string> completed;
        auto future = completed.get_future();
        Babylon::AppRuntime runtime{};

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

// HTML Standard ([Replaceable] readonly attribute WindowProxy self).
// Original descriptor assertions match WPT html/browsers/the-window-object/window-properties.https.html;
// replacement, borrowed-receiver rejection, deletion, and existing-binding preservation are added here.
TEST(WindowPolyfill, SelfAliasesGlobalThisAndPreservesExistingBinding)
{
    RunWindowTest(R"JS(
        "use strict";
        const root = Function("return this")();
        if (self !== root) {
            throw new Error("Expected global self === global object");
        }
        const desc = Object.getOwnPropertyDescriptor(root, "self");
        if (!desc || desc.enumerable !== true || desc.configurable !== true || typeof desc.get !== "function" || typeof desc.set !== "function") {
            throw new Error("Expected [Replaceable] accessor descriptor on globalThis.self");
        }
        const foreign = {};
        let getterThrew = false;
        try {
            desc.get.call(foreign);
        } catch (e) {
            getterThrew = e instanceof TypeError;
        }
        if (!getterThrew) {
            throw new Error("Expected borrowed self getter on non-window receiver to throw TypeError");
        }
        let setterThrew = false;
        try {
            desc.set.call(foreign, 123);
        } catch (e) {
            setterThrew = e instanceof TypeError;
        }
        if (!setterThrew || "self" in foreign) {
            throw new Error("Expected borrowed self setter on non-window receiver to throw TypeError without mutating receiver");
        }
        root.self = "replaced";
        if (self !== "replaced") {
            throw new Error("Expected replaced self === 'replaced', got " + self);
        }
        const replaced = Object.getOwnPropertyDescriptor(root, "self");
        if (!replaced || replaced.value !== "replaced" || !replaced.writable || !replaced.enumerable || !replaced.configurable) {
            throw new Error("Expected replaced self to be a writable/enumerable/configurable data property");
        }
        if (!delete root.self || "self" in root) {
            throw new Error("Expected self to be configurable/deletable");
        }
    )JS");

    std::promise<std::string> completed;
    auto future = completed.get_future();
    Babylon::AppRuntime runtime{};
    runtime.Dispatch([&](Napi::Env env) {
        try
        {
            auto custom = Napi::Object::New(env);
            custom.Set("marker", Napi::Boolean::New(env, true));
            env.Global().Set("self", custom);
            Babylon::Polyfills::Window::Initialize(env);
            Napi::Eval(
                env,
                R"JS(
                "use strict";
                if (!self || self.marker !== true) {
                    throw new Error("Window::Initialize overwrote an existing globalThis.self binding");
                }
            )JS",
                "window_test.js");
            completed.set_value("");
        }
        catch (const std::exception& ex)
        {
            completed.set_value(ex.what());
        }
    });
    ASSERT_EQ(future.wait_for(std::chrono::seconds{30}), std::future_status::ready);
    EXPECT_EQ(future.get(), "");

    // When the runtime pre-populates a default `self = globalThis` data property before
    // Window::Initialize runs (BabylonJS/BabylonNative#2277), Window::Initialize upgrades it
    // to the HTML Window [Replaceable] accessor rather than leaving a plain data property.
    std::promise<std::string> upgradedCompleted;
    auto upgradedFuture = upgradedCompleted.get_future();
    Babylon::AppRuntime upgradedRuntime{};
    upgradedRuntime.Dispatch([&](Napi::Env env) {
        try
        {
            auto global = env.Global();
            global.Set("self", global);
            Babylon::Polyfills::Window::Initialize(env);
            Napi::Eval(
                env,
                R"JS(
                "use strict";
                const root = Function("return this")();
                const desc = Object.getOwnPropertyDescriptor(root, "self");
                if (self !== root || !desc || desc.enumerable !== true || desc.configurable !== true ||
                    typeof desc.get !== "function" || typeof desc.set !== "function") {
                    throw new Error("Expected Window::Initialize to upgrade default self=global data property to [Replaceable] accessor");
                }
            )JS",
                "window_test.js");
            upgradedCompleted.set_value("");
        }
        catch (const std::exception& ex)
        {
            upgradedCompleted.set_value(ex.what());
        }
    });
    ASSERT_EQ(upgradedFuture.wait_for(std::chrono::seconds{30}), std::future_status::ready);
    EXPECT_EQ(upgradedFuture.get(), "");
}

// CSSOM View ([Replaceable] readonly attribute double devicePixelRatio).
// Original descriptor assertions match WPT html/browsers/the-window-object/window-properties.https.html;
// strict-mode assignment replacement, borrowed-receiver rejection, deletion, and no-device 1.0 fallback are added here.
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
        // Borrowed getter/setter on a non-window receiver must throw TypeError without mutating receiver.
        const foreign = {};
        let getterThrew = false;
        try {
            desc.get.call(foreign);
        } catch (e) {
            getterThrew = e instanceof TypeError;
        }
        if (!getterThrew) {
            throw new Error("Expected borrowed devicePixelRatio getter on non-window receiver to throw TypeError");
        }
        let setterThrew = false;
        try {
            desc.set.call(foreign, 2.5);
        } catch (e) {
            setterThrew = e instanceof TypeError;
        }
        if (!setterThrew || "devicePixelRatio" in foreign) {
            throw new Error("Expected borrowed devicePixelRatio setter on non-window receiver to throw TypeError without mutating receiver");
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
