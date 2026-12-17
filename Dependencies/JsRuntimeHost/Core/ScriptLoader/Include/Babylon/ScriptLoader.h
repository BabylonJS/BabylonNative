#pragma once

#include <napi/env.h>
#include <Babylon/Api.h>

#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>

namespace Babylon
{
    class ScriptLoader
    {
    public:
        using DispatchFunctionT = std::function<void BABYLON_API (std::function<void BABYLON_API (Napi::Env)>)>;

        ScriptLoader(DispatchFunctionT dispatchFunction);

        template<typename T>
        ScriptLoader(T& dispatcher)
            : ScriptLoader(CreateDispatchFunction(dispatcher))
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
        template<typename T, typename = void>
        struct HasSafeDispatchFunction : std::false_type
        {
        };

        template<typename T>
        struct HasSafeDispatchFunction<T, std::void_t<decltype(std::declval<T&>().CreateSafeDispatchFunction())>> : std::true_type
        {
        };

        // Prefers a dispatch function that can outlive the dispatcher, so loads that
        // complete after the dispatcher is destroyed are dropped instead of calling into it.
        template<typename T>
        static DispatchFunctionT CreateDispatchFunction(T& dispatcher)
        {
            if constexpr (HasSafeDispatchFunction<T>::value)
            {
                static_assert(std::is_convertible_v<decltype(dispatcher.CreateSafeDispatchFunction()), DispatchFunctionT>,
                    "CreateSafeDispatchFunction must return a callable convertible to ScriptLoader::DispatchFunctionT");
                return dispatcher.CreateSafeDispatchFunction();
            }
            else
            {
                return [&dispatcher](auto func) { dispatcher.Dispatch(std::move(func)); };
            }
        }

        class Impl;
        std::unique_ptr<Impl> m_impl{};
    };
}
