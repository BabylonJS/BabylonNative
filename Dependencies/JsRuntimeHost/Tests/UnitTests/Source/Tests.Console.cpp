#include <Babylon/AppRuntime.h>
#include <gtest/gtest.h>
#include <Babylon/ScriptLoader.h>
#include <Babylon/Polyfills/Console.h>
#include <chrono>
#include <cstring>
#include <future>
#include <iostream>
#include <string>

TEST(Console, Log)
{
    Babylon::AppRuntime runtime{};

    runtime.Dispatch([](Napi::Env env) mutable {
        Babylon::Polyfills::Console::Initialize(env, [](const char* message, Babylon::Polyfills::Console::LogLevel logLevel) {
            const char* test = "foo bar";
            if (strcmp(message, test) != 0)
            {
                std::cout << "Expected: " << test << std::endl;
                std::cout << "Received: " << message << std::endl;
                std::cout.flush();
                ADD_FAILURE();
            }
        });
    });

    std::promise<void> done;

    Babylon::ScriptLoader loader{runtime};
    loader.Eval("console.log('foo', 'bar')", "");
    loader.Dispatch([&done](auto) {
        done.set_value();
    });

    done.get_future().get();
}

TEST(Console, CaptureCurrentJsStack)
{
    // Regression: Console::CaptureCurrentJsStack must return a non-empty stack when called from
    // within a callback fired by `console.error`, and when called from `console.log` (any frame
    // produced by JS execution).
    Babylon::AppRuntime runtime{};

    std::promise<std::string> errorStackPromise;
    std::promise<std::string> logStackPromise;

    runtime.Dispatch([&errorStackPromise, &logStackPromise](Napi::Env env) mutable {
        Babylon::Polyfills::Console::Initialize(env, [env, &errorStackPromise, &logStackPromise](const char* /*message*/, Babylon::Polyfills::Console::LogLevel logLevel) {
            std::string stack = Babylon::Polyfills::Console::CaptureCurrentJsStack(env);
            if (logLevel == Babylon::Polyfills::Console::LogLevel::Error)
            {
                errorStackPromise.set_value(std::move(stack));
            }
            else if (logLevel == Babylon::Polyfills::Console::LogLevel::Log)
            {
                logStackPromise.set_value(std::move(stack));
            }
        });
    });

    Babylon::ScriptLoader loader{runtime};
    loader.Eval("console.log('log message');", "");
    loader.Eval("function inner() { console.error('error message'); } inner();", "");

    auto errorFuture = errorStackPromise.get_future();
    auto logFuture = logStackPromise.get_future();
    constexpr auto timeout = std::chrono::seconds(30);
    ASSERT_EQ(errorFuture.wait_for(timeout), std::future_status::ready)
        << "console.error callback did not fire within timeout";
    ASSERT_EQ(logFuture.wait_for(timeout), std::future_status::ready)
        << "console.log callback did not fire within timeout";

    std::string errorStack = errorFuture.get();
    std::string logStack = logFuture.get();

    EXPECT_FALSE(errorStack.empty()) << "console.error path must capture a non-empty JS stack";
    EXPECT_FALSE(logStack.empty()) << "console.log path must capture a non-empty JS stack";
}

namespace
{
    // Evaluates script with check(specifier, name, value, expected), which compares the message
    // console.log(specifier, value) logs with expected. Returns the checks that failed.
    std::string EvaluateFormatChecks(const char* script)
    {
        Babylon::AppRuntime runtime{};
        std::promise<std::string> failures;

        runtime.Dispatch([&failures, script](Napi::Env env) {
            auto message = std::make_shared<std::string>();
            Babylon::Polyfills::Console::Initialize(env, [message](const char* logged, Babylon::Polyfills::Console::LogLevel) {
                *message = logged;
            });
            env.Global().Set("lastMessage", Napi::Function::New(env, [message](const Napi::CallbackInfo& info) -> Napi::Value {
                return Napi::String::New(info.Env(), *message);
            }));
            try
            {
                failures.set_value(Napi::Eval(env, (std::string{R"(
                    const failures = [];
                    const check = (specifier, name, value, expected) => {
                        let actual;
                        try { console.log(specifier, value); actual = lastMessage(); }
                        catch (e) { actual = "threw " + e; }
                        if (actual !== expected) failures.push(specifier + " " + name + ": " + actual);
                    };
                )"} + script + "\nfailures.join('; ');").c_str(), "").As<Napi::String>().Utf8Value());
            }
            catch (const std::exception& e)
            {
                failures.set_value(e.what());
            }
        });

        return failures.get_future().get();
    }
}

// Console Standard Formatter (https://console.spec.whatwg.org/#formatter): %d and %i convert with
// %parseInt%(current, 10), and %f with %parseFloat%(current).
TEST(Console, NumberSubstitutionsConvertNumbersAndStrings)
{
    EXPECT_EQ(EvaluateFormatChecks(R"JS(
        for (const specifier of ["%d", "%i"]) {
            check(specifier, "42", 42, "42");
            check(specifier, "-1.5", -1.5, "-1");
            check(specifier, "1e21", 1e21, "1");
            check(specifier, '"42.9px"', "42.9px", "42");
            check(specifier, '"x"', "x", "NaN");
        }
        check("%f", "1.5", 1.5, "1.5");
        check("%f", "-0.25", -0.25, "-0.25");
        check("%f", '"1.5px"', "1.5px", "1.5");
        check("%f", '"x"', "x", "NaN");
        check("a %d b", "42", 42, "a 42 b");
    )JS"), "");
}

// parseInt and parseFloat convert their argument with ToString, which accepts a BigInt, where ToNumber throws.
TEST(Console, NumberSubstitutionsAcceptBigInt)
{
    EXPECT_EQ(EvaluateFormatChecks(R"JS(
        if (typeof BigInt === "function") {
            for (const specifier of ["%d", "%i", "%f"]) {
                check(specifier, "1n", BigInt(1), "1");
                check(specifier, "-12n", BigInt(-12), "-12");
                check(specifier, "Object(1n)", Object(BigInt(1)), "1");
            }
        }
    )JS"), "");
}

// A Symbol formats as NaN. Ported from WPT console/console-number-format-specifiers-symbol.html.
TEST(Console, NumberSubstitutionsGiveNaNForSymbol)
{
    EXPECT_EQ(EvaluateFormatChecks(R"JS(
        for (const specifier of ["%i", "%d", "%f"]) {
            check(specifier, "Symbol", Symbol.for("description"), "NaN");
        }
    )JS"), "");
}

TEST(Console, FormattingUsesIntrinsicsCapturedAtInitialization)
{
    EXPECT_EQ(EvaluateFormatChecks(R"JS(
        const reject = () => { throw new Error("replaced intrinsic called"); };
        const nativeString = String;
        const nativeParseInt = parseInt;
        const nativeParseFloat = parseFloat;
        try {
            String = reject;
            parseInt = reject;
            parseFloat = reject;
            check("%d", "integer", "42px", "42");
            check("%i", "integer", "42px", "42");
            check("%f", "fraction", "1.5px", "1.5");
            check("%s", "number", 42, "42");
            check("%s", "object", { toString() { return "object"; } }, "object");
            check("%s", "symbol", Symbol("label"), "Symbol(label)");
        } finally {
            String = nativeString;
            parseInt = nativeParseInt;
            parseFloat = nativeParseFloat;
        }
    )JS"), "");
}

// Formatter converts %s with %String%(current), which gives a Symbol's description where ToString throws.
TEST(Console, StringSubstitutionsConvertWithString)
{
    EXPECT_EQ(EvaluateFormatChecks(R"JS(
        check("%s", '"abc"', "abc", "abc");
        check("%s", "1.5", 1.5, "1.5");
        check("%s", "null", null, "null");
        check("%s", "object", {toString() { return "object"; }}, "object");
        check("%s", "Symbol()", Symbol(), "Symbol()");
        check("%s", "Symbol(abc)", Symbol("abc"), "Symbol(abc)");
        check("a %s b", "Symbol.iterator", Symbol.iterator, "a Symbol(Symbol.iterator) b");
        if (typeof BigInt === "function") {
            check("%s", "1n", BigInt(1), "1");
        }
    )JS"), "");
}

// Logging a Symbol, alone or after other arguments, logs it instead of throwing.
// Ported from WPT console/console-log-symbol.any.js.
TEST(Console, LogSymbol)
{
    EXPECT_EQ(EvaluateFormatChecks(R"JS(
        const logs = (name, args, expected) => {
            let actual;
            try { console.log(...args); actual = lastMessage(); }
            catch (e) { actual = "threw " + e; }
            if (actual !== expected) failures.push(name + ": " + actual);
        };
        logs("Symbol()", [Symbol()], "Symbol()");
        logs('Symbol("abc")', [Symbol("abc")], "Symbol(abc)");
        logs('Symbol.for("def")', [Symbol.for("def")], "Symbol(def)");
        logs("Symbol.isConcatSpreadable", [Symbol.isConcatSpreadable], "Symbol(Symbol.isConcatSpreadable)");
        logs("after a string", ["a", Symbol("b")], "a Symbol(b)");
        logs("before a string", [Symbol("a"), "b"], "Symbol(a) b");
    )JS"), "");
}
