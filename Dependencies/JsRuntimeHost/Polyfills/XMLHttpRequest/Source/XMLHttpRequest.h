#pragma once

#include <Babylon/JsRuntimeScheduler.h>

#include <napi/napi.h>
#include <UrlLib/UrlLib.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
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
            HeadersReceived = 2,
            Loading = 3,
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
        Napi::Value GetTimeout(const Napi::CallbackInfo& info);
        void SetTimeout(const Napi::CallbackInfo& info, const Napi::Value& value);
        Napi::Value GetOnHandler(const Napi::CallbackInfo& info);
        void SetOnHandler(const Napi::CallbackInfo& info, const Napi::Value& value);

        void AddEventListener(const Napi::CallbackInfo& info);
        void RemoveEventListener(const Napi::CallbackInfo& info);
        void Abort(const Napi::CallbackInfo& info);
        void Open(const Napi::CallbackInfo& info);
        void Send(const Napi::CallbackInfo& info);

        // Whether a request has been sent and has not settled yet.
        bool IsInFlight() const;

        // Abandons the request of the current open(): what it still delivers is ignored.
        // Returns the new generation captured before invoking JavaScript clearTimeout so callers
        // can detect reentrant JavaScript that supersedes the request again.
        uint32_t Supersede();

        // The methods below that raise events take the JavaScript object of this request as
        // `self`: it is the receiver and the target of the events. (ObjectWrap::Value() is not
        // available on every Node-API backend.)

        // Runs when the transfer started by the open() numbered `generation` has settled.
        void OnSettled(const Napi::Object& self, uint32_t generation, const UrlLib::UrlRequest& settledRequest, bool transportFailed);

        // The "request error steps" of the XMLHttpRequest standard, for a network error ("error"),
        // abort() ("abort") and an expired timeout ("timeout").
        void RequestErrorSteps(const Napi::Object& self, const char* eventType);

        struct EventListenerEntry
        {
            // Populated only for addEventListener listeners. Values assigned to on<event>
            // properties live in a per-environment WeakMap keyed by the JS XMLHttpRequest object
            // so they persist across requests without creating a C++<->JS reference cycle.
            Napi::FunctionReference Callback{};
            // True for an on<event> IDL event handler attribute, false for addEventListener.
            bool IsEventHandler{false};
            bool Once{false};
            bool Removed{false};
        };

        Napi::Value GetStoredEventHandler(const Napi::Object& self, const char* eventType) const;
        void SetStoredEventHandler(const Napi::Object& self, const char* eventType, const Napi::Value& value);
        void ClearStoredEventHandler(const Napi::Object& self, const char* eventType);

        void ScheduleTimeout(const Napi::Object& self);
        void CancelTimeout();

        // Queues an exception thrown by an event handler onto the runtime's unhandled-exception
        // path without interrupting the remaining listeners or lifecycle events in this turn.
        void ReportUnhandledException(const Napi::Error& error);

        // Drops addEventListener strong refs once the request numbered `generation` is over;
        // on<event> properties are preserved across requests on the same instance.
        void ReleaseHandlers(uint32_t generation);

        void SetReadyState(const Napi::Object& self, ReadyState readyState);
        void RaiseEvent(const Napi::Object& self, const char* eventType, double loaded = 0, double total = 0);

        std::string m_url{};
        UrlLib::UrlRequest m_request{};
        UrlLib::UrlResponseType m_responseType{UrlLib::UrlResponseType::String};
        JsRuntimeScheduler m_runtimeScheduler;
        ReadyState m_readyState{ReadyState::Unsent};

        // The send() flag of the XMLHttpRequest standard: set from send() until the request settles.
        bool m_sendFlag{false};
        // m_request has been sent, so the next open() needs a new one.
        bool m_requestSent{false};
        // m_request holds a response. False before the response arrives, after a network error and
        // after abort(); the response members then report their empty values.
        bool m_hasResponse{false};
        // Counts open(), abort() and timeouts. A transfer that settles for an older count has been
        // superseded and is ignored.
        uint32_t m_generation{0};
        // Generation whose terminal sequence (DONE/abort/loadend) was already dispatched by
        // Abort(), so an enclosing OnSettled() end-of-body sequence does not also fire load/loadend.
        std::optional<uint32_t> m_abortedGeneration{};

        // JavaScript-thread-owned snapshot of UrlLib transport-error diagnostics, published only
        // after settlement in OnSettled() so getters never race with transport-thread writes.
        std::string m_errorCode{};
        std::string m_errorDetail{};

        uint32_t m_timeout{0};
        // Incremented whenever the active timeout is cancelled or rescheduled, invalidating any
        // already-queued callback from an earlier timer.
        uint32_t m_timeoutGeneration{0};
        // Timestamp when Send() started the active transfer; empty once settled or superseded.
        std::optional<std::chrono::steady_clock::time_point> m_sendStartTime{};
        std::optional<double> m_timeoutId{};

        std::unordered_map<std::string, std::vector<std::shared_ptr<EventListenerEntry>>> m_eventListeners{};
    };
}
