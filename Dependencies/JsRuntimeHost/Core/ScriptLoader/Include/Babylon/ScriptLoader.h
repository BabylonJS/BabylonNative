#pragma once

#include <napi/env.h>
#include <Babylon/Api.h>

#include <functional>
#include <memory>
#include <string>

namespace Babylon
{
    class ScriptLoader
    {
    public:
        using DispatchFunctionT = std::function<void BABYLON_API (std::function<void BABYLON_API (Napi::Env)>)>;

        ScriptLoader(DispatchFunctionT dispatchFunction);

        template<typename T>
        ScriptLoader(T& dispatcher)
            : ScriptLoader([&dispatcher](auto func) { dispatcher.Dispatch(std::move(func)); })
        {
        }

        ~ScriptLoader();

        // Move semantics
        ScriptLoader(ScriptLoader&&) noexcept;
        ScriptLoader& operator=(ScriptLoader&&) noexcept;

        // After the URL request is set up, a reported transport error, non-2xx response, or source
        // containing NUL characters is rejected through the runtime's unhandled exception handler, and
        // queued work after it does not run. Request setup errors may throw synchronously from UrlRequest::Open.
        void LoadScript(std::string url);
        // Source containing NUL characters is rejected through the runtime's unhandled exception handler.
        void Eval(std::string source, std::string url);
        void Dispatch(std::function<void BABYLON_API (Napi::Env)> callback);

    private:
        class Impl;
        std::unique_ptr<Impl> m_impl{};
    };
}
