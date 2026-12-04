#include <Babylon/Polyfills/Console.h>

#include <array>
#include <functional>
#include <memory>
#include <sstream>

namespace
{
    constexpr const char* JS_INSTANCE_NAME{"console"};

    void Call(Napi::Function func, const Napi::CallbackInfo& info)
    {
        std::array<Napi::Value, 6> staticArgs{};
        const size_t argc = info.Length();

        if (info.Length() < std::size(staticArgs))
        {
            for (size_t i = 0; i < argc; ++i)
            {
                staticArgs[i] = info[i];
            }

            func.Call(argc, staticArgs.data());
        }
        else
        {
            std::vector<Napi::Value> args(argc);
            for (size_t i = 0; i < argc; ++i)
            {
                args[i] = info[i];
            }

            func.Call(argc, args.data());
        }
    }

    // The intrinsics the Console Standard's Formatter converts arguments with, cached when the
    // polyfill is installed so that a script replacing the globals doesn't change them.
    struct Conversions
    {
        Napi::FunctionReference String;
        Napi::FunctionReference ParseInt;
        Napi::FunctionReference ParseFloat;
    };

    // Formatter (https://console.spec.whatwg.org/#formatter) converts %s with %String%(current), and the
    // Printer prints the other arguments the same way. Unlike ECMAScript ToString, String gives a Symbol's
    // description instead of throwing. Strings and numbers don't call into JavaScript.
    std::string FormatString(const Conversions& conversions, const Napi::Value& value)
    {
        // Napi::Value::Type() would be one check, but aborts for a BigInt on JSI.
        if (value.IsString())
        {
            return value.As<Napi::String>().Utf8Value();
        }

        if (value.IsSymbol())
        {
            return conversions.String.Value().Call({value}).As<Napi::String>().Utf8Value();
        }

        return value.ToString().Utf8Value();
    }

    // Formatter (https://console.spec.whatwg.org/#formatter): %d and %i convert with %parseInt%(current, 10)
    // and %f with %parseFloat%(current), or to NaN if current is a Symbol. Unlike ECMAScript ToNumber, both
    // accept a BigInt, since they convert their argument with ToString.
    std::string FormatNumber(const Conversions& conversions, char specifier, const Napi::Value& value)
    {
        if (value.IsSymbol())
        {
            return "NaN";
        }

        if (specifier == 'f')
        {
            return conversions.ParseFloat.Value().Call({value}).ToString().Utf8Value();
        }

        return conversions.ParseInt.Value().Call({value, Napi::Number::New(value.Env(), 10)}).ToString().Utf8Value();
    }

    void InvokeCallback(Babylon::Polyfills::Console::CallbackT callback, const Conversions& conversions, const Napi::CallbackInfo& info, Babylon::Polyfills::Console::LogLevel logLevel)
    {
        std::ostringstream ss{};
        if (info.Length() > 0)
        {
            std::string firstArg = FormatString(conversions, info[0]);
            size_t currArgIndex = 1;

            std::size_t j = 0;
            while (j < firstArg.size())
            {
                const char currChar = firstArg[j];
                // When a '%' is encountered, check the next character to determine the type of string we have
                if (currChar == '%' && j < firstArg.size() - 1 && currArgIndex < info.Length())
                {
                    char nextChar = firstArg[j + 1];
                    Napi::Value currArg = info[currArgIndex];
                    // the next character can be one of: [soO], when the substitution string specifies a string
                    if (nextChar == 'o' || nextChar == 'O' || nextChar == 's')
                    {
                        ss << FormatString(conversions, currArg);
                        currArgIndex++;
                    }
                    // or [dif], when it specifies a number
                    else if (nextChar == 'd' || nextChar == 'i' || nextChar == 'f')
                    {
                        ss << FormatNumber(conversions, nextChar, currArg);
                        currArgIndex++;
                    }
                    // otherwise it's an invalid format string, just dump it on the stream
                    else
                    {
                        ss << currChar << nextChar;
                    }
                    // walk forward two characters
                    j += 2;
                }
                else
                {
                    // walk forward one character and print it on the stream
                    ss << currChar;
                    j++;
                }
            }

            // if any arguments are remaining after we done all substitutions we could, then dump them into the stream
            for (; currArgIndex < info.Length(); currArgIndex++)
            {
                ss << " ";
                Napi::Value currArg = info[currArgIndex];
                ss << FormatString(conversions, currArg);
            }
        }

        callback(ss.str().c_str(), logLevel);
    }

    void AddMethod(Napi::Object& console, const char* functionName, Babylon::Polyfills::Console::LogLevel logLevel, Babylon::Polyfills::Console::CallbackT callback, std::shared_ptr<const Conversions> conversions)
    {
        auto existingFunction = std::make_shared<Napi::FunctionReference>(Napi::Persistent(console.Get(functionName).As<Napi::Function>()));
        console.Set(functionName,
            Napi::Function::New(
                console.Env(), [callback, conversions = std::move(conversions), existingFunction = std::move(existingFunction), logLevel](const Napi::CallbackInfo& info) {
                    InvokeCallback(callback, *conversions, info, logLevel);

                    if (!existingFunction->Value().IsUndefined())
                    {
                        Call(existingFunction->Value(), info);
                    }
                },
                functionName));
    }
}

namespace Babylon::Polyfills::Console
{
    void BABYLON_API Initialize(Napi::Env env, CallbackT callback)
    {
        Napi::HandleScope scope{env};

        auto console = env.Global().Get(JS_INSTANCE_NAME).As<Napi::Object>();
        if (console.IsUndefined())
        {
            console = Napi::Object::New(env);
            env.Global().Set(JS_INSTANCE_NAME, console);
        }

        const auto global = env.Global();
        const auto conversions = std::make_shared<const Conversions>(Conversions{
            Napi::Persistent(global.Get("String").As<Napi::Function>()),
            Napi::Persistent(global.Get("parseInt").As<Napi::Function>()),
            Napi::Persistent(global.Get("parseFloat").As<Napi::Function>())});

        AddMethod(console, "log", LogLevel::Log, callback, conversions);
        AddMethod(console, "warn", LogLevel::Warn, callback, conversions);
        AddMethod(console, "error", LogLevel::Error, callback, conversions);
    }

    std::string BABYLON_API CaptureCurrentJsStack(Napi::Env env)
    {
        // Construct a JS `Error` object via N-API which fills its `stack` property using the
        // engine's current JS frames; on every backend we support (V8 / JSC / ChakraCore) the
        // resulting string omits the C++ Napi wrapper frame, so the topmost JS frame is the
        // user's call site. Best effort -- any failure (no `Error` global, engine doesn't expose
        // a `stack` property, etc.) returns an empty string.
        std::string stack{};
        try
        {
            Napi::HandleScope scope{env};
            Napi::Value errorCtorValue = env.Global().Get("Error");
            if (errorCtorValue.IsFunction())
            {
                Napi::Object errObj = errorCtorValue.As<Napi::Function>().New({});
                Napi::Value stackValue = errObj.Get("stack");
                if (stackValue.IsString())
                {
                    stack = stackValue.As<Napi::String>().Utf8Value();
                }
            }
        }
        catch (...)
        {
        }

        // N-API operations can leave a pending JS exception on `env` independently of throwing a
        // C++ exception (e.g., `Object::Get` on a property accessor that throws); returning from
        // the callback with a pending exception would cause `console.*` itself to throw on the
        // JS side. Clear it so stack capture is truly side-effect free.
        if (env.IsExceptionPending())
        {
            (void)env.GetAndClearPendingException();
        }

        return stack;
    }
}