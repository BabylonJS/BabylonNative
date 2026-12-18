#pragma once

#include <Babylon/JsRuntimeScheduler.h>

#include <napi/napi.h>
#include <UrlLib/UrlLib.h>

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace Babylon::Polyfills::Internal
{
    class XMLHttpRequest final : public Napi::ObjectWrap<XMLHttpRequest>
    {
    public:
        static void Initialize(Napi::Env env);

        explicit XMLHttpRequest(const Napi::CallbackInfo& info);

    private:
        enum class ReadyState
        {
            Unsent = 0,
            Opened = 1,
            Done = 4,
        };

        Napi::Value GetReadyState(const Napi::CallbackInfo& info);
        Napi::Value GetResponse(const Napi::CallbackInfo& info);
        Napi::Value GetResponseText(const Napi::CallbackInfo& info);
        Napi::Value GetResponseType(const Napi::CallbackInfo& info);
        void SetResponseType(const Napi::CallbackInfo& info, const Napi::Value& value);
        Napi::Value GetResponseHeader(const Napi::CallbackInfo& info);
        void SetRequestHeader(const Napi::CallbackInfo& info);
        Napi::Value GetAllResponseHeaders(const Napi::CallbackInfo& info);
        Napi::Value GetResponseURL(const Napi::CallbackInfo& info);
        Napi::Value GetStatus(const Napi::CallbackInfo& info);
        Napi::Value GetStatusText(const Napi::CallbackInfo& info);
        Napi::Value GetErrorCode(const Napi::CallbackInfo& info);
        Napi::Value GetErrorDetail(const Napi::CallbackInfo& info);

        void AddEventListener(const Napi::CallbackInfo& info);
        void RemoveEventListener(const Napi::CallbackInfo& info);
        void Abort(const Napi::CallbackInfo& info);
        void Open(const Napi::CallbackInfo& info);
        void Send(const Napi::CallbackInfo& info);

        void SetReadyState(ReadyState readyState);
        void RaiseEvent(const char* eventType);

        std::string m_url{};
        UrlLib::UrlRequest m_request{};
        UrlLib::UrlResponseType m_responseType{UrlLib::UrlResponseType::String};
        JsRuntimeScheduler m_runtimeScheduler;
        ReadyState m_readyState{ReadyState::Unsent};
        std::optional<std::string> m_openError{};
        uint64_t m_requestGeneration{};
        bool m_openErrorSent{};
        std::unordered_map<std::string, std::vector<Napi::FunctionReference>> m_eventHandlerRefs;
    };
}
