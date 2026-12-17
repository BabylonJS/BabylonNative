#include "XMLHttpRequest.h"
#include <Babylon/JsRuntime.h>
#include <Babylon/Polyfills/XMLHttpRequest.h>
#include <arcana/tracing/trace_region.h>
#include <cstring>
#include <gsl/gsl>
#include <sstream>

#ifdef JSRUNTIMEHOST_JSRUNTIME_TEST_HOOKS
#include <functional>
#include <mutex>
#endif

namespace Babylon::Polyfills::Internal
{
#ifdef JSRUNTIMEHOST_JSRUNTIME_TEST_HOOKS
    namespace
    {
        std::mutex g_anchorReleaseTestHookMutex{};
        std::function<void(bool)> g_anchorReleaseTestHook{};
    }

    void SetXMLHttpRequestAnchorReleaseTestHook(std::function<void(bool)> hook)
    {
        std::scoped_lock lock{g_anchorReleaseTestHookMutex};
        g_anchorReleaseTestHook = std::move(hook);
    }

    void InvokeXMLHttpRequestAnchorReleaseTestHook(bool referenceEmpty)
    {
        std::function<void(bool)> hook{};
        {
            std::scoped_lock lock{g_anchorReleaseTestHookMutex};
            hook = g_anchorReleaseTestHook;
        }

        if (hook)
        {
            hook(referenceEmpty);
        }
    }
#endif

    namespace
    {
        namespace ResponseType
        {
            constexpr const char* Text = "text";
            constexpr const char* ArrayBuffer = "arraybuffer";
            constexpr const char* Json = "json";

            XMLHttpResponseType StringToEnum(const std::string& value)
            {
                if (value == Text)
                    return XMLHttpResponseType::Text;
                if (value == ArrayBuffer)
                    return XMLHttpResponseType::ArrayBuffer;
                if (value == Json)
                    return XMLHttpResponseType::Json;

                throw std::runtime_error{"Unsupported response type: " + value};
            }

            const char* EnumToString(XMLHttpResponseType value)
            {
                switch (value)
                {
                    case XMLHttpResponseType::Text:
                        return Text;
                    case XMLHttpResponseType::ArrayBuffer:
                        return ArrayBuffer;
                    case XMLHttpResponseType::Json:
                        return Json;
                }

                throw std::runtime_error{"Invalid response type"};
            }
        }

        namespace MethodType
        {
            constexpr const char* Get = "GET";
            constexpr const char* Post = "POST";

            UrlLib::UrlMethod StringToEnum(const std::string& value)
            {
                if (value == Get)
                    return UrlLib::UrlMethod::Get;
                else if (value == Post)
                    return UrlLib::UrlMethod::Post;

                throw std::runtime_error{"Unsupported url method: " + value};
            }
        }

        namespace EventType
        {
            constexpr const char* ReadyStateChange = "readystatechange";
            constexpr const char* LoadEnd = "loadend";
            constexpr const char* Error = "error";
            constexpr const char* Load = "load";
            constexpr const char* Abort = "abort";
#ifdef JSRUNTIMEHOST_JSRUNTIME_TEST_HOOKS
            constexpr const char* StaleRequestSettled = "__jsRuntimeHostStaleRequestSettled";
#endif
        }

        constexpr const char* JSON_PARSER_NAME = "__jsRuntimeHostParseXHRJson";
        constexpr const char* EVENT_LISTENER_STORE_NAME = "__jsRuntimeHostXMLHttpRequestEventListeners";
    }

    void XMLHttpRequest::Initialize(Napi::Env env)
    {
        static constexpr auto JS_XML_HTTP_REQUEST_CONSTRUCTOR_NAME = "XMLHttpRequest";

        Napi::Function func = DefineClass(
            env,
            JS_XML_HTTP_REQUEST_CONSTRUCTOR_NAME,
            {
                StaticValue("UNSENT", Napi::Value::From(env, 0)),
                StaticValue("OPENED", Napi::Value::From(env, 1)),
                StaticValue("HEADERS_RECEIVED", Napi::Value::From(env, 2)),
                StaticValue("LOADING", Napi::Value::From(env, 3)),
                StaticValue("DONE", Napi::Value::From(env, 4)),
                InstanceAccessor("readyState", &XMLHttpRequest::GetReadyState, nullptr),
                InstanceAccessor("response", &XMLHttpRequest::GetResponse, nullptr),
                InstanceAccessor("responseText", &XMLHttpRequest::GetResponseText, nullptr),
                InstanceAccessor("responseType", &XMLHttpRequest::GetResponseType, &XMLHttpRequest::SetResponseType),
                InstanceAccessor("responseURL", &XMLHttpRequest::GetResponseURL, nullptr),
                InstanceAccessor("status", &XMLHttpRequest::GetStatus, nullptr),
                InstanceAccessor("statusText", &XMLHttpRequest::GetStatusText, nullptr),
                // Non-standard, additive diagnostics: the normalized transport-error detail from
                // UrlLib, empty unless the request failed at the transport layer. Browsers do not
                // expose these, so spec-conformant code is unaffected; BN-aware code can read them
                // to tell a DNS failure from a refused connection or a missing local asset.
                InstanceAccessor("errorCode", &XMLHttpRequest::GetErrorCode, nullptr),
                InstanceAccessor("errorDetail", &XMLHttpRequest::GetErrorDetail, nullptr),
                InstanceMethod("getAllResponseHeaders", &XMLHttpRequest::GetAllResponseHeaders),
                InstanceMethod("getResponseHeader", &XMLHttpRequest::GetResponseHeader),
                InstanceMethod("setRequestHeader", &XMLHttpRequest::SetRequestHeader),
                InstanceMethod("addEventListener", &XMLHttpRequest::AddEventListener),
                InstanceMethod("removeEventListener", &XMLHttpRequest::RemoveEventListener),
                InstanceMethod("abort", &XMLHttpRequest::Abort),
                InstanceMethod("open", &XMLHttpRequest::Open),
                InstanceMethod("send", &XMLHttpRequest::Send),
            });
        func.Set(JSON_PARSER_NAME, Napi::Eval(env, "(function(parse) { return function(text) { try { return parse(text); } catch (error) { return null; } }; })(JSON.parse)", "XMLHttpRequestJson.js"));

        if (env.Global().Get(JS_XML_HTTP_REQUEST_CONSTRUCTOR_NAME).IsUndefined())
        {
            env.Global().Set(JS_XML_HTTP_REQUEST_CONSTRUCTOR_NAME, func);
        }

        JsRuntime::NativeObject::GetFromJavaScript(env).Set(JS_XML_HTTP_REQUEST_CONSTRUCTOR_NAME, func);
    }

    XMLHttpRequest::XMLHttpRequest(const Napi::CallbackInfo& info)
        : Napi::ObjectWrap<XMLHttpRequest>{info}
        , m_runtimeScheduler{JsRuntime::GetFromJavaScript(info.Env())}
        , m_parseJson{Napi::Persistent(JsRuntime::NativeObject::GetFromJavaScript(info.Env()).Get("XMLHttpRequest").As<Napi::Function>().Get(JSON_PARSER_NAME).As<Napi::Function>())}
    {
        // XHR performs the UTF-8 decode itself so it can remove a BOM exactly once. Some UrlLib
        // string backends return raw bytes while Windows HTTP and UWP files return decoded text.
        m_request->ResponseType(UrlLib::UrlResponseType::Buffer);
        info.This().As<Napi::Object>().DefineProperty(Napi::PropertyDescriptor::Value(EVENT_LISTENER_STORE_NAME, Napi::Array::New(info.Env()), napi_default));
    }

    Napi::Value XMLHttpRequest::GetReadyState(const Napi::CallbackInfo&)
    {
        return Napi::Value::From(Env(), arcana::underlying_cast(m_readyState));
    }

    Napi::Value XMLHttpRequest::GetResponse(const Napi::CallbackInfo&)
    {
        if (m_readyState != ReadyState::Done || m_statusCode == 0)
        {
            return m_responseType == XMLHttpResponseType::Text ? Napi::String::New(Env(), "") : Env().Null();
        }

        if (m_responseType == XMLHttpResponseType::ArrayBuffer)
        {
            gsl::span<const std::byte> responseBuffer{m_request->ResponseBuffer()};
            auto arrayBuffer{Napi::ArrayBuffer::New(Env(), responseBuffer.size())};
            std::memcpy(arrayBuffer.Data(), responseBuffer.data(), arrayBuffer.ByteLength());
            return arrayBuffer;
        }

        auto response = GetResponseString();
        if (m_responseType == XMLHttpResponseType::Text)
        {
            return response;
        }

        if (m_jsonResponse.IsEmpty())
        {
            Napi::Object responseCache{Napi::Array::New(Env(), 1)};
            responseCache.Set(0u, m_parseJson.Value().Call({response}));
            m_jsonResponse = Napi::Persistent(responseCache);
        }
        return m_jsonResponse.Value().Get(0u);
    }

    Napi::Value XMLHttpRequest::GetResponseText(const Napi::CallbackInfo&)
    {
        if (m_responseType != XMLHttpResponseType::Text)
        {
            auto error = Napi::Error::New(Env(), "responseText is only available for text responses");
            error.Value().Set("name", "InvalidStateError");
            throw error;
        }

        if (m_readyState != ReadyState::Done || m_statusCode == 0)
        {
            return Napi::String::New(Env(), "");
        }

        return GetResponseString();
    }

    Napi::String XMLHttpRequest::GetResponseString()
    {
        // The body may legitimately contain embedded nulls: Emscripten's EXPORT_ES6 output, for
        // example, inlines the .wasm payload as a JavaScript string literal. Supply the byte
        // length explicitly so Napi does not truncate at the first null.
        const gsl::span<const std::byte> responseBuffer{m_request->ResponseBuffer()};
        const char* responseData = responseBuffer.empty() ? "" : reinterpret_cast<const char*>(responseBuffer.data());
        size_t responseSize = responseBuffer.size();

        // Strip one BOM from the raw UTF-8 bytes before Napi decodes them. A following U+FEFF is
        // represented by a second EF BB BF sequence and must be preserved.
        if (responseSize >= 3 && std::memcmp(responseData, "\xEF\xBB\xBF", 3) == 0)
        {
            responseData += 3;
            responseSize -= 3;
        }

        return Napi::String::New(Env(), responseData, responseSize);
    }

    Napi::Value XMLHttpRequest::GetResponseType(const Napi::CallbackInfo&)
    {
        return Napi::Value::From(Env(), ResponseType::EnumToString(m_responseType));
    }

    void XMLHttpRequest::SetResponseType(const Napi::CallbackInfo&, const Napi::Value& value)
    {
        if (!value.IsString())
        {
            throw Napi::TypeError::New(Env(), "XMLHttpRequest responseType must be a string");
        }
        if (m_readyState == ReadyState::Done)
        {
            auto error = Napi::Error::New(Env(), "responseType cannot be changed after XMLHttpRequest completes");
            error.Value().Set("name", "InvalidStateError");
            throw error;
        }

        m_responseType = ResponseType::StringToEnum(value.As<Napi::String>().Utf8Value());
    }

    Napi::Value XMLHttpRequest::GetResponseURL(const Napi::CallbackInfo&)
    {
        if (m_readyState != ReadyState::Done || m_statusCode == 0)
        {
            return Napi::String::New(Env(), "");
        }

        return Napi::Value::From(Env(), m_request->ResponseUrl().data());
    }

    Napi::Value XMLHttpRequest::GetStatus(const Napi::CallbackInfo&)
    {
        return Napi::Value::From(Env(), m_statusCode);
    }

    Napi::Value XMLHttpRequest::GetStatusText(const Napi::CallbackInfo&)
    {
        // Per the XHR spec, statusText is the empty string until a response is available
        // (status 0 means UNSENT/OPENED or a network error).
        return Napi::String::New(Env(), m_statusText);
    }

    Napi::Value XMLHttpRequest::GetErrorCode(const Napi::CallbackInfo&)
    {
        // Stable symbolic token for a transport failure (e.g. "CURLE_COULDNT_CONNECT",
        // "NSURLErrorTimedOut", "AppResourceNotFound"); empty when there was no transport failure.
        return Napi::String::New(Env(), m_sendActive ? "" : std::string{m_request->ErrorSymbol()});
    }

    Napi::Value XMLHttpRequest::GetErrorDetail(const Napi::CallbackInfo&)
    {
        // Full normalized "<domain>:<symbol>(<code>): <detail>" string; empty when there was no
        // transport failure.
        return Napi::String::New(Env(), m_sendActive ? "" : std::string{m_request->ErrorString()});
    }

    Napi::Value XMLHttpRequest::GetResponseHeader(const Napi::CallbackInfo& info)
    {
        const auto headerName = info[0].As<Napi::String>().Utf8Value();
        if (m_readyState != ReadyState::Done || m_statusCode == 0)
        {
            return info.Env().Null();
        }

        const auto header = m_request->GetResponseHeader(headerName);
        return header ? Napi::Value::From(Env(), header.value()) : info.Env().Null();
    }

    Napi::Value XMLHttpRequest::GetAllResponseHeaders(const Napi::CallbackInfo&)
    {
        Napi::Object responseHeadersObject = Napi::Object::New(Env());
        if (m_readyState != ReadyState::Done || m_statusCode == 0)
        {
            return responseHeadersObject;
        }

        const auto responseHeaders = m_request->GetAllResponseHeaders();
        for (const auto& iter : responseHeaders)
        {
            auto key = Napi::String::New(Env(), iter.first);
            auto value = Napi::String::New(Env(), iter.second);
            responseHeadersObject.Set(key, value);
        }

        return responseHeadersObject;
    }

    void XMLHttpRequest::SetRequestHeader(const Napi::CallbackInfo& info)
    {
        if (m_sendActive)
        {
            throw Napi::Error::New(Env(), "Cannot change request headers while XMLHttpRequest is sending");
        }
        if (info.Length() < 2 || !info[0].IsString() || !info[1].IsString())
        {
            throw Napi::TypeError::New(Env(), "XMLHttpRequest request headers must be strings");
        }

        m_request->SetRequestHeader(info[0].As<Napi::String>().Utf8Value(), info[1].As<Napi::String>().Utf8Value());
    }

    void XMLHttpRequest::AddEventListener(const Napi::CallbackInfo& info)
    {
        const std::string eventType = info[0].As<Napi::String>().Utf8Value();
        const Napi::Function eventHandler = info[1].As<Napi::Function>();
        auto eventListenerStore = GetEventListenerStore(info.This().As<Napi::Object>());

        const auto& eventListeners = m_eventListeners[eventType];
        for (const auto& listener : eventListeners)
        {
            const auto callback = eventListenerStore.Get(listener->Id);
            if (listener->Active && callback.IsFunction() && callback.As<Napi::Function>() == eventHandler)
            {
                return;
            }
        }

        auto listener = std::make_shared<EventListener>(m_nextEventListenerId++);
        eventListenerStore.Set(listener->Id, eventHandler);
        m_eventListeners[eventType].push_back(std::move(listener));
    }

    void XMLHttpRequest::RemoveEventListener(const Napi::CallbackInfo& info)
    {
        const std::string eventType = info[0].As<Napi::String>().Utf8Value();
        const Napi::Function eventHandler = info[1].As<Napi::Function>();
        auto eventListenerStore = GetEventListenerStore(info.This().As<Napi::Object>());
        const auto itType = m_eventListeners.find(eventType);
        if (itType != m_eventListeners.end())
        {
            auto& eventListeners = itType->second;
            for (auto it = eventListeners.begin(); it != eventListeners.end(); ++it)
            {
                const auto callback = eventListenerStore.Get((*it)->Id);
                if ((*it)->Active && callback.IsFunction() && callback.As<Napi::Function>() == eventHandler)
                {
                    (*it)->Active = false;
                    eventListenerStore.Delete((*it)->Id);
                    eventListeners.erase(it);
                    break;
                }
            }
        }
    }

    void XMLHttpRequest::Abort(const Napi::CallbackInfo& info)
    {
        if (!m_sendActive && m_readyState != ReadyState::Done)
        {
            return;
        }

        auto request = CreateRequest();
        const bool abortingTerminalSend = m_terminalEventSendId && *m_terminalEventSendId == m_sendId;
        const auto abortedSendId = abortingTerminalSend ? m_sendId : ++m_sendId;
        m_statusCode = 0;
        m_statusText.clear();
        m_jsonResponse.Reset();

        if (m_readyState == ReadyState::Done)
        {
            m_request = std::move(request);
            m_readyState = ReadyState::Unsent;
            return;
        }

        m_sendActive = false;
        m_request->Abort();
        m_request = std::move(request);

        const auto target = info.This().As<Napi::Object>();
        SetReadyState(target, ReadyState::Done);
        if (m_sendId != abortedSendId)
        {
            return;
        }
        RaiseEvent(target, EventType::Abort);
        if (m_sendId != abortedSendId)
        {
            return;
        }
        RaiseEvent(target, EventType::LoadEnd);
        if (m_sendId == abortedSendId)
        {
            m_readyState = ReadyState::Unsent;
        }
    }

    void XMLHttpRequest::Open(const Napi::CallbackInfo& info)
    {
        if (info.Length() < 2 || !info[0].IsString() || !info[1].IsString())
        {
            throw Napi::TypeError::New(info.Env(), "XMLHttpRequest method and URL must be strings");
        }

        try
        {
            auto url = info[1].As<Napi::String>().Utf8Value();
            auto request = CreateRequest();
            request->Open(MethodType::StringToEnum(info[0].As<Napi::String>().Utf8Value()), url);

            if (m_sendActive)
            {
                m_request->Abort();
                m_sendActive = false;
            }

            ++m_sendId;
            m_request = std::move(request);
            m_url = std::move(url);
            m_statusCode = 0;
            m_statusText.clear();
            m_jsonResponse.Reset();
        }
        catch (const std::exception& e)
        {
            throw Napi::Error::New(info.Env(), std::string{"Error opening URL: "} + e.what());
        }
        catch (...)
        {
            throw Napi::Error::New(info.Env(), "Unknown error opening URL");
        }

        if (m_readyState != ReadyState::Opened)
        {
            SetReadyState(info.This().As<Napi::Object>(), ReadyState::Opened);
        }
    }

    void XMLHttpRequest::Send(const Napi::CallbackInfo& info)
    {
        if (m_readyState != ReadyState::Opened || m_sendActive)
        {
            auto error = Napi::Error::New(info.Env(), "XMLHttpRequest must be opened before it can be sent");
            error.Value().Set("name", "InvalidStateError");
            throw error;
        }

        if (info.Length() > 0)
        {
            if (!info[0].IsString() && !info[0].IsUndefined() && !info[0].IsNull())
            {
                throw Napi::Error::New(info.Env(), "Only strings are supported in XMLHttpRequest body");
            }

            if (info[0].IsString())
            {
                m_request->SetRequestBody(info[0].As<Napi::String>().Utf8Value());
            }
        }

        std::string traceName = (std::ostringstream{} << "XMLHttpRequest::Send [" << m_url << "]").str();
        auto sendRegion = std::make_optional<arcana::trace_region>(traceName.c_str());

        // Keep the JS wrapper (and therefore this C++ object) alive for the
        // duration of the asynchronous request. The continuation below captures
        // `this` raw and dereferences members when the request settles; without
        // an anchor, GC may collect the wrapper while the request is in flight
        // (e.g. once the requesting script drops its reference) and the
        // continuation would then run on a freed `this`. The anchor lives in a
        // shared_ptr owned by the continuation lambda, so it is released
        // automatically once the request settles -- no member self-reference to
        // clear. (Mirrors FileReader's anchor.)
        //
        // The continuation releases the reference on the JavaScript thread. If the
        // runtime shuts down first, the continuation is dropped without running,
        // possibly on another thread after the environment is gone, so the
        // reference must not be released then. SuppressDestruct() is not enough:
        // it is a no-op on JSI, where the destructor releases an engine handle.
        // Free the storage without running the destructor instead. On Node-API
        // engines the suppressed destructor would do nothing more; on JSI the
        // engine handle is leaked rather than released into a destroyed runtime.
        std::shared_ptr<Napi::ObjectReference> anchor{
            new Napi::ObjectReference{Napi::Persistent(info.This().As<Napi::Object>())},
            [](Napi::ObjectReference* reference) {
                const bool referenceEmpty = reference->IsEmpty();
#ifdef JSRUNTIMEHOST_JSRUNTIME_TEST_HOOKS
                InvokeXMLHttpRequestAnchorReleaseTestHook(referenceEmpty);
#endif
                if (referenceEmpty)
                {
                    delete reference;
                    return;
                }

                reference->SuppressDestruct();
                ::operator delete(reference);
            }};
        const auto request = m_request;
        const auto sendId = ++m_sendId;
        m_sendActive = true;

        request->SendAsync()
            .then(arcana::inline_scheduler, arcana::cancellation::none(), [sendRegion{std::move(sendRegion)}]() mutable {
                sendRegion.reset();
            })
            // If the environment shuts down first, this object is destroyed while the request is in flight.
            // arcana keeps a reference to the scheduler passed to then(), so dispatch through a copy of
            // m_runtimeScheduler, and keep the shared request state alive until the continuation runs or is dropped.
            .then(arcana::inline_scheduler, arcana::cancellation::none(), [runtimeScheduler{m_runtimeScheduler}, request, sendId, this, anchor{std::move(anchor)}](const arcana::expected<void, std::exception_ptr>& result) mutable {
                runtimeScheduler([request{std::move(request)}, sendId, this, anchor{std::move(anchor)}, result]() {
                    const Napi::ObjectReference self{std::move(*anchor)};
                    // Node-API-JSI's ObjectReference move constructor copies its
                    // source, so explicitly clear the anchor on the JavaScript
                    // thread. Other engines already leave it empty.
                    anchor->Reset();
                    if (sendId != m_sendId)
                    {
#ifdef JSRUNTIMEHOST_JSRUNTIME_TEST_HOOKS
                        RaiseEvent(self.Value(), EventType::StaleRequestSettled);
#endif
                        return;
                    }

                    m_sendActive = false;
                    // A completed HTTP response is a load even when its status is non-2xx. Status
                    // zero is UrlLib's sentinel for a request that obtained no response, including
                    // a missing local resource reported without an exception.
                    const auto statusCode = arcana::underlying_cast(request->StatusCode());
                    const bool failed = result.has_error() || statusCode == 0;
                    m_statusCode = failed ? 0 : statusCode;
                    m_statusText = failed ? "" : std::string{request->StatusText()};
                    SetReadyState(self.Value(), ReadyState::Done);
                    if (sendId != m_sendId)
                    {
#ifdef JSRUNTIMEHOST_JSRUNTIME_TEST_HOOKS
                        RaiseEvent(self.Value(), EventType::StaleRequestSettled);
#endif
                        return;
                    }
                    m_terminalEventSendId = sendId;
                    {
                        const auto resetTerminalEvent = gsl::finally([this] {
                            m_terminalEventSendId.reset();
                        });
                        if (failed)
                        {
                            RaiseEvent(self.Value(), EventType::Error);
                        }
                        else
                        {
                            RaiseEvent(self.Value(), EventType::Load);
                        }
                    }
                    if (sendId == m_sendId)
                    {
                        RaiseEvent(self.Value(), EventType::LoadEnd);
                    }
#ifdef JSRUNTIMEHOST_JSRUNTIME_TEST_HOOKS
                    else
                    {
                        RaiseEvent(self.Value(), EventType::StaleRequestSettled);
                    }
#endif
                });
            });
    }

    void XMLHttpRequest::SetReadyState(const Napi::Object& target, ReadyState readyState)
    {
        m_readyState = readyState;
        RaiseEvent(target, EventType::ReadyStateChange);
    }

    void XMLHttpRequest::RaiseEvent(const Napi::Object& target, const char* eventType)
    {
        std::string traceName = (std::ostringstream{} << "XMLHttpRequest::RaiseEvent [" << eventType << "] [" << m_url << "]").str();
        arcana::trace_region raiseEventRegion{traceName.c_str()};
        std::vector<std::shared_ptr<EventListener>> listeners;
        const auto it = m_eventListeners.find(eventType);
        if (it != m_eventListeners.end())
        {
            listeners = it->second;
        }

        for (const auto& listener : listeners)
        {
            if (listener->Active)
            {
                auto callback = GetEventListenerStore(target).Get(listener->Id);
                if (callback.IsFunction())
                {
                    callback.As<Napi::Function>().Call({});
                }
            }
        }
    }

    Napi::Array XMLHttpRequest::GetEventListenerStore(const Napi::Object& target)
    {
        return target.Get(EVENT_LISTENER_STORE_NAME).As<Napi::Array>();
    }

    std::shared_ptr<UrlLib::UrlRequest> XMLHttpRequest::CreateRequest() const
    {
        auto request = std::make_shared<UrlLib::UrlRequest>();
        request->ResponseType(UrlLib::UrlResponseType::Buffer);
        return request;
    }
}

namespace Babylon::Polyfills::XMLHttpRequest
{
    void BABYLON_API Initialize(Napi::Env env)
    {
        Internal::XMLHttpRequest::Initialize(env);
    }
}
