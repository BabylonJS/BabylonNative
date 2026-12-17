#pragma once

#include <Babylon/JsRuntimeScheduler.h>

#include <napi/napi.h>
#include <UrlLib/UrlLib.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

namespace Babylon::Polyfills::Internal
{
    enum class XMLHttpResponseType
    {
        Text,
        ArrayBuffer,
        Json,
    };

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
        Napi::String GetResponseString();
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

        void SetReadyState(const Napi::Object& target, ReadyState readyState);
        void RaiseEvent(const Napi::Object& target, const char* eventType);
        Napi::Array GetEventListenerStore(const Napi::Object& target);
        std::shared_ptr<UrlLib::UrlRequest> CreateRequest() const;

        struct EventListener
        {
            explicit EventListener(uint32_t id)
                : Id{id}
            {
            }

            uint32_t Id;
            bool Active{true};
        };

        std::string m_url{};
        std::shared_ptr<UrlLib::UrlRequest> m_request{std::make_shared<UrlLib::UrlRequest>()};
        XMLHttpResponseType m_responseType{XMLHttpResponseType::Text};
        JsRuntimeScheduler m_runtimeScheduler;
        Napi::FunctionReference m_parseJson;
        Napi::ObjectReference m_jsonResponse;
        ReadyState m_readyState{ReadyState::Unsent};
        uint32_t m_statusCode{};
        std::string m_statusText{};
        uint64_t m_sendId{};
        bool m_sendActive{};
        std::optional<uint64_t> m_terminalEventSendId{};
        uint32_t m_nextEventListenerId{};
        std::unordered_map<std::string, std::vector<std::shared_ptr<EventListener>>> m_eventListeners;
    };
}
