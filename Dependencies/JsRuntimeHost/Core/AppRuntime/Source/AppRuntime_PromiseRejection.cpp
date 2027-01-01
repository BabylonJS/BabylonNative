#include "AppRuntime.h"

// Only built for engines with a promise rejection hook; see CMakeLists.txt.
namespace Babylon
{
    namespace
    {
        // The host handler takes an error, but a promise can be rejected with any value.
        Napi::Error ToError(Napi::Env env, Napi::Value reason)
        {
            // Reading `message` and converting to a string can both run script that throws.
            try
            {
                // An object with a message keeps its own message and stack even if it isn't a native
                // Error. Other objects are converted, because their message would be empty.
                if (reason.IsObject() && reason.As<Napi::Object>().Get("message").IsString())
                {
                    return Napi::Error{env, reason};
                }

                return Napi::Error::New(env, reason.ToString().Utf8Value());
            }
            catch (const Napi::Error&)
            {
                return Napi::Error::New(env, "Promise rejected with a value that can't be converted to a string");
            }
        }
    }

    void AppRuntime::OnUnhandledRejection(Napi::Value /*promise*/, Napi::Value reason)
    {
        // The handler is host code. A failure to report a failure must not end the process.
        try
        {
            m_options.UnhandledExceptionHandler(ToError(reason.Env(), reason));
        }
        catch (...)
        {
        }
    }
}
