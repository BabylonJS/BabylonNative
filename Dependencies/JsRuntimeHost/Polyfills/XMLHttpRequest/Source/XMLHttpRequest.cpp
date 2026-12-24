#include "XMLHttpRequest.h"
#include <Babylon/JsRuntime.h>
#include <Babylon/Polyfills/XMLHttpRequest.h>
#include <arcana/tracing/trace_region.h>
#include <cstring>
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

            UrlLib::UrlResponseType StringToEnum(const std::string& value)
            {
                if (value == Text)
                    return UrlLib::UrlResponseType::String;
                if (value == ArrayBuffer)
                    return UrlLib::UrlResponseType::Buffer;

                throw std::runtime_error{"Unsupported response type: " + value};
            }

            const char* EnumToString(UrlLib::UrlResponseType value)
            {
                switch (value)
                {
                    case UrlLib::UrlResponseType::String:
                        return Text;
                    case UrlLib::UrlResponseType::Buffer:
                        return ArrayBuffer;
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
            constexpr const char* Load = "load";
            constexpr const char* LoadEnd = "loadend";
            constexpr const char* Error = "error";
        }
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

        if (env.Global().Get(JS_XML_HTTP_REQUEST_CONSTRUCTOR_NAME).IsUndefined())
        {
            env.Global().Set(JS_XML_HTTP_REQUEST_CONSTRUCTOR_NAME, func);
        }

        JsRuntime::NativeObject::GetFromJavaScript(env).Set(JS_XML_HTTP_REQUEST_CONSTRUCTOR_NAME, func);
    }

    XMLHttpRequest::XMLHttpRequest(const Napi::CallbackInfo& info)
        : Napi::ObjectWrap<XMLHttpRequest>{info}
        , m_runtimeScheduler{JsRuntime::GetFromJavaScript(info.Env())}
    {
        // XHR performs the UTF-8 decode itself so it can remove a BOM exactly once. Some UrlLib
        // string backends return raw bytes while Windows HTTP and UWP files return decoded text.
        m_request.ResponseType(UrlLib::UrlResponseType::Buffer);
    }

    Napi::Value XMLHttpRequest::GetReadyState(const Napi::CallbackInfo&)
    {
        return Napi::Value::From(Env(), arcana::underlying_cast(m_readyState));
    }

    Napi::Value XMLHttpRequest::GetResponse(const Napi::CallbackInfo& info)
    {
        if (m_responseType == UrlLib::UrlResponseType::String)
        {
            return GetResponseText(info);
        }
        else
        {
            gsl::span<const std::byte> responseBuffer{m_request.ResponseBuffer()};
            auto arrayBuffer{Napi::ArrayBuffer::New(Env(), responseBuffer.size())};
            std::memcpy(arrayBuffer.Data(), responseBuffer.data(), arrayBuffer.ByteLength());
            return arrayBuffer;
        }
    }

    Napi::Value XMLHttpRequest::GetResponseText(const Napi::CallbackInfo&)
    {
        if (m_responseType != UrlLib::UrlResponseType::String)
        {
            return Napi::String::New(Env(), "");
        }

        // The body may legitimately contain embedded nulls: Emscripten's EXPORT_ES6 output, for
        // example, inlines the .wasm payload as a JavaScript string literal. Supply the byte
        // length explicitly so Napi does not truncate at the first null.
        const gsl::span<const std::byte> responseBuffer{m_request.ResponseBuffer()};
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
        m_responseType = ResponseType::StringToEnum(value.As<Napi::String>().Utf8Value());
    }

    Napi::Value XMLHttpRequest::GetResponseURL(const Napi::CallbackInfo&)
    {
        return Napi::Value::From(Env(), m_request.ResponseUrl().data());
    }

    Napi::Value XMLHttpRequest::GetStatus(const Napi::CallbackInfo&)
    {
        return Napi::Value::From(Env(), arcana::underlying_cast(m_request.StatusCode()));
    }

    Napi::Value XMLHttpRequest::GetStatusText(const Napi::CallbackInfo&)
    {
        // Per the XHR spec, statusText is the empty string until a response is available
        // (status 0 means UNSENT/OPENED or a network error).
        if (arcana::underlying_cast(m_request.StatusCode()) == 0)
        {
            return Napi::String::New(Env(), "");
        }

        return Napi::String::New(Env(), std::string{m_request.StatusText()});
    }

    Napi::Value XMLHttpRequest::GetErrorCode(const Napi::CallbackInfo&)
    {
        // Stable symbolic token for a transport failure (e.g. "CURLE_COULDNT_CONNECT",
        // "NSURLErrorTimedOut", "AppResourceNotFound"); empty when there was no transport failure.
        return Napi::String::New(Env(), std::string{m_request.ErrorSymbol()});
    }

    Napi::Value XMLHttpRequest::GetErrorDetail(const Napi::CallbackInfo&)
    {
        // Full normalized "<domain>:<symbol>(<code>): <detail>" string; empty when there was no
        // transport failure.
        return Napi::String::New(Env(), std::string{m_request.ErrorString()});
    }

    Napi::Value XMLHttpRequest::GetResponseHeader(const Napi::CallbackInfo& info)
    {
        const auto headerName = info[0].As<Napi::String>().Utf8Value();
        const auto header = m_request.GetResponseHeader(headerName);
        return header ? Napi::Value::From(Env(), header.value()) : info.Env().Null();
    }

    Napi::Value XMLHttpRequest::GetAllResponseHeaders(const Napi::CallbackInfo&)
    {
        auto responseHeaders = m_request.GetAllResponseHeaders();
        Napi::Object responseHeadersObject = Napi::Object::New(Env());

        for (auto& iter : responseHeaders)
        {
            auto key = Napi::String::New(Env(), iter.first);
            auto value = Napi::String::New(Env(), iter.second);
            responseHeadersObject.Set(key, value);
        }

        return responseHeadersObject;
    }

    void XMLHttpRequest::SetRequestHeader(const Napi::CallbackInfo& info)
    {
        m_request.SetRequestHeader(info[0].As<Napi::String>().Utf8Value(), info[1].As<Napi::String>().Utf8Value());
    }

    void XMLHttpRequest::AddEventListener(const Napi::CallbackInfo& info)
    {
        const std::string eventType = info[0].As<Napi::String>().Utf8Value();
        const Napi::Function eventHandler = info[1].As<Napi::Function>();

        const auto& eventHandlerRefs = m_eventHandlerRefs[eventType];
        for (auto it = eventHandlerRefs.begin(); it != eventHandlerRefs.end(); ++it)
        {
            if (it->Value() == eventHandler)
            {
                throw Napi::Error::New(info.Env(), "Cannot add the same event handler twice");
            }
        }

        m_eventHandlerRefs[eventType].push_back(Napi::Persistent(eventHandler));
    }

    void XMLHttpRequest::RemoveEventListener(const Napi::CallbackInfo& info)
    {
        const std::string eventType = info[0].As<Napi::String>().Utf8Value();
        const Napi::Function eventHandler = info[1].As<Napi::Function>();
        const auto itType = m_eventHandlerRefs.find(eventType);
        if (itType != m_eventHandlerRefs.end())
        {
            auto& eventHandlerRefs = itType->second;
            for (auto it = eventHandlerRefs.begin(); it != eventHandlerRefs.end(); ++it)
            {
                if (it->Value() == eventHandler)
                {
                    eventHandlerRefs.erase(it);
                    break;
                }
            }
        }
    }

    void XMLHttpRequest::Abort(const Napi::CallbackInfo&)
    {
        ++m_requestGeneration;
        m_request.Abort();
        if (m_openErrorSent && m_readyState == ReadyState::Opened)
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

        UrlLib::UrlMethod method;
        try
        {
            method = MethodType::StringToEnum(info[0].As<Napi::String>().Utf8Value());
        }
        catch (const std::exception& e)
        {
            throw Napi::Error::New(info.Env(), e.what());
        }

        m_url = info[1].As<Napi::String>();
        ++m_requestGeneration;
        m_openError.reset();
        m_openErrorSent = false;

        try
        {
            m_request.Open(method, m_url);
        }
        catch (const std::exception& e)
        {
            m_openError = std::string{"Error opening URL: "} + e.what();
        }
        catch (...)
        {
            m_openError = "Unknown error opening URL";
        }

        SetReadyState(ReadyState::Opened);
    }

    void XMLHttpRequest::Send(const Napi::CallbackInfo& info)
    {
        if (m_readyState != ReadyState::Opened)
        {
            throw Napi::Error::New(info.Env(), "XMLHttpRequest must be opened before it can be sent");
        }

        if (m_openErrorSent)
        {
            throw Napi::Error::New(info.Env(), "XMLHttpRequest has already been sent");
        }

        if (info.Length() > 0)
        {
            if (!info[0].IsString() && !info[0].IsUndefined() && !info[0].IsNull())
            {
                throw Napi::Error::New(info.Env(), "Only strings are supported in XMLHttpRequest body");
            }

            if (info[0].IsString())
            {
                m_request.SetRequestBody(info[0].As<Napi::String>().Utf8Value());
            }
        }

        if (m_openError)
        {
            m_openErrorSent = true;
            const auto requestGeneration = m_requestGeneration;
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

            m_runtimeScheduler([this, anchor{std::move(anchor)}, requestGeneration]() {
                const Napi::ObjectReference self{std::move(*anchor)};
                anchor->Reset();
                if (requestGeneration != m_requestGeneration)
                {
                    return;
                }

                SetReadyState(ReadyState::Done);
                if (requestGeneration != m_requestGeneration)
                {
                    return;
                }
                RaiseEvent(EventType::Error);
                if (requestGeneration != m_requestGeneration)
                {
                    return;
                }
                RaiseEvent(EventType::LoadEnd);
                if (requestGeneration == m_requestGeneration)
                {
                    m_eventHandlerRefs.clear();
                }
            });
            return;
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

        m_request.SendAsync()
            .then(arcana::inline_scheduler, arcana::cancellation::none(), [sendRegion{std::move(sendRegion)}]() mutable {
                sendRegion.reset();
            })
            // If the environment shuts down first, this object is destroyed while the request is in flight.
            // arcana keeps a reference to the scheduler passed to then(), so dispatch through a copy of
            // m_runtimeScheduler, and keep the shared request state alive until the continuation runs or is dropped.
            .then(arcana::inline_scheduler, arcana::cancellation::none(), [runtimeScheduler{m_runtimeScheduler}, request{m_request}, this, anchor{std::move(anchor)}](const arcana::expected<void, std::exception_ptr>& result) mutable {
                runtimeScheduler([request{std::move(request)}, this, anchor{std::move(anchor)}, result]() {
                    const Napi::ObjectReference self{std::move(*anchor)};
                    // Node-API-JSI's ObjectReference move constructor copies its
                    // source, so explicitly clear the anchor on the JavaScript
                    // thread. Other engines already leave it empty.
                    anchor->Reset();
                    // A completed HTTP response is a load even when its status is non-2xx. Status
                    // zero is UrlLib's sentinel for a request that obtained no response.
                    const auto statusCode = arcana::underlying_cast(m_request.StatusCode());
                    const bool failed = result.has_error() || statusCode == 0;

                    SetReadyState(ReadyState::Done);
                    if (failed)
                    {
                        RaiseEvent(EventType::Error);
                    }
                    else
                    {
                        RaiseEvent(EventType::Load);
                    }
                    RaiseEvent(EventType::LoadEnd);

                    // Assume the XMLHttpRequest will only be used for a single request and clear the event handlers.
                    // Single use seems to be the standard pattern, and we need to release our strong refs to event handlers.
                    m_eventHandlerRefs.clear();
                });
            });
    }

    void XMLHttpRequest::SetReadyState(ReadyState readyState)
    {
        m_readyState = readyState;
        RaiseEvent(EventType::ReadyStateChange);
    }

    void XMLHttpRequest::RaiseEvent(const char* eventType)
    {
        std::string traceName = (std::ostringstream{} << "XMLHttpRequest::RaiseEvent [" << eventType << "] [" << m_url << "]").str();
        arcana::trace_region raiseEventRegion{traceName.c_str()};
        const auto it = m_eventHandlerRefs.find(eventType);
        if (it != m_eventHandlerRefs.end())
        {
            const auto& eventHandlerRefs = it->second;
            for (const auto& eventHandlerRef : eventHandlerRefs)
            {
                eventHandlerRef.Call({});
            }
        }
    }
}

namespace Babylon::Polyfills::XMLHttpRequest
{
    void BABYLON_API Initialize(Napi::Env env)
    {
        Internal::XMLHttpRequest::Initialize(env);
    }
}
