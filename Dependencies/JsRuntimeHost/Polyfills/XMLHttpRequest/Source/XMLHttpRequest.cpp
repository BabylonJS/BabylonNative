#include "XMLHttpRequest.h"
#include <Babylon/JsRuntime.h>
#include <Babylon/Polyfills/XMLHttpRequest.h>
#include <arcana/tracing/trace_region.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <sstream>
#include <string_view>
#include <utility>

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

        std::mutex g_errorReleaseTestHookMutex{};
        std::function<void(bool)> g_errorReleaseTestHook{};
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

    void SetXMLHttpRequestErrorReleaseTestHook(std::function<void(bool)> hook)
    {
        std::scoped_lock lock{g_errorReleaseTestHookMutex};
        g_errorReleaseTestHook = std::move(hook);
    }

    void InvokeXMLHttpRequestErrorReleaseTestHook(bool referenceEmpty)
    {
        std::function<void(bool)> hook{};
        {
            std::scoped_lock lock{g_errorReleaseTestHookMutex};
            hook = g_errorReleaseTestHook;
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
            constexpr const char* LoadStart = "loadstart";
            constexpr const char* Progress = "progress";
            constexpr const char* Load = "load";
            constexpr const char* LoadEnd = "loadend";
            constexpr const char* Error = "error";
            constexpr const char* Abort = "abort";
            constexpr const char* Timeout = "timeout";
        }

        constexpr const char* JS_XHR_EVENT_HANDLERS_NAME = "_xhrEventHandlers";

        Napi::Object GetEventHandlerStorage(Napi::Env env)
        {
            return JsRuntime::NativeObject::GetFromJavaScript(env).Get(JS_XHR_EVENT_HANDLERS_NAME).As<Napi::Object>();
        }

        // Web IDL unsigned long conversion (https://webidl.spec.whatwg.org/#es-unsigned-long,
        // ConvertToInt with bitLength=32, signedness=unsigned, without [EnforceRange]/[Clamp]).
        // Avoids narrowing out-of-range doubles directly to uint32_t, which is undefined behavior
        // in C++ and is what Node-API-JSI's Number::Uint32Value() performs.
        uint32_t ToWebIdlUnsignedLong(double number)
        {
            if (!std::isfinite(number) || number == 0.0)
            {
                return 0;
            }

            constexpr double kTwoTo32 = 4294967296.0;
            double integer = std::fmod(std::trunc(number), kTwoTo32);
            if (integer < 0.0)
            {
                integer += kTwoTo32;
            }
            if (integer >= kTwoTo32 || integer <= 0.0)
            {
                return 0;
            }
            return static_cast<uint32_t>(integer);
        }

        char ToUpper(char c)
        {
            return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
        }

        bool IsHttpUrl(std::string_view url)
        {
            const auto hasScheme = [url](std::string_view scheme) {
                return url.size() > scheme.size() && url[scheme.size()] == ':' &&
                       std::equal(scheme.begin(), scheme.end(), url.begin(), [](char l, char r) { return ToUpper(l) == ToUpper(r); });
            };
            return hasScheme("http") || hasScheme("https");
        }

        // The `total` of the progress events of a response whose body is `loaded` bytes long: the
        // Content-Length the server announced, or 0 when the length is not known. A response with
        // a Content-Encoding announces the encoded length while `loaded` counts decoded bytes, so
        // its length counts as unknown, as it does in browsers. Local files have no headers, but
        // their length is known.
        double TotalLength(const UrlLib::UrlRequest& request, std::string_view url, double loaded)
        {
            if (!IsHttpUrl(url))
            {
                return loaded;
            }

            if (request.GetResponseHeader("content-encoding").has_value())
            {
                return 0;
            }

            const auto contentLength = request.GetResponseHeader("content-length");
            if (!contentLength.has_value() || contentLength->empty())
            {
                return 0;
            }

            double total = 0;
            for (const char c : *contentLength)
            {
                if (c < '0' || c > '9')
                {
                    return 0;
                }
                total = total * 10 + (c - '0');
            }
            return total;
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
                InstanceValue("UNSENT", Napi::Value::From(env, 0)),
                InstanceValue("OPENED", Napi::Value::From(env, 1)),
                InstanceValue("HEADERS_RECEIVED", Napi::Value::From(env, 2)),
                InstanceValue("LOADING", Napi::Value::From(env, 3)),
                InstanceValue("DONE", Napi::Value::From(env, 4)),
                InstanceAccessor("readyState", &XMLHttpRequest::GetReadyState, nullptr),
                InstanceAccessor("response", &XMLHttpRequest::GetResponse, nullptr),
                InstanceAccessor("responseText", &XMLHttpRequest::GetResponseText, nullptr),
                InstanceAccessor("responseType", &XMLHttpRequest::GetResponseType, &XMLHttpRequest::SetResponseType),
                InstanceAccessor("responseURL", &XMLHttpRequest::GetResponseURL, nullptr),
                InstanceAccessor("status", &XMLHttpRequest::GetStatus, nullptr),
                InstanceAccessor("statusText", &XMLHttpRequest::GetStatusText, nullptr),
                InstanceAccessor("timeout", &XMLHttpRequest::GetTimeout, &XMLHttpRequest::SetTimeout),
                InstanceAccessor("onreadystatechange", &XMLHttpRequest::GetOnHandler, &XMLHttpRequest::SetOnHandler, napi_default, const_cast<char*>(EventType::ReadyStateChange)),
                InstanceAccessor("onloadstart", &XMLHttpRequest::GetOnHandler, &XMLHttpRequest::SetOnHandler, napi_default, const_cast<char*>(EventType::LoadStart)),
                InstanceAccessor("onprogress", &XMLHttpRequest::GetOnHandler, &XMLHttpRequest::SetOnHandler, napi_default, const_cast<char*>(EventType::Progress)),
                InstanceAccessor("onload", &XMLHttpRequest::GetOnHandler, &XMLHttpRequest::SetOnHandler, napi_default, const_cast<char*>(EventType::Load)),
                InstanceAccessor("onloadend", &XMLHttpRequest::GetOnHandler, &XMLHttpRequest::SetOnHandler, napi_default, const_cast<char*>(EventType::LoadEnd)),
                InstanceAccessor("onerror", &XMLHttpRequest::GetOnHandler, &XMLHttpRequest::SetOnHandler, napi_default, const_cast<char*>(EventType::Error)),
                InstanceAccessor("onabort", &XMLHttpRequest::GetOnHandler, &XMLHttpRequest::SetOnHandler, napi_default, const_cast<char*>(EventType::Abort)),
                InstanceAccessor("ontimeout", &XMLHttpRequest::GetOnHandler, &XMLHttpRequest::SetOnHandler, napi_default, const_cast<char*>(EventType::Timeout)),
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

        Napi::Object nativeObject = JsRuntime::NativeObject::GetFromJavaScript(env);
        if (nativeObject.Get(JS_XHR_EVENT_HANDLERS_NAME).IsUndefined())
        {
            // Store on<event> property values in a per-environment WeakMap keyed by each JS
            // XMLHttpRequest object so handlers survive across requests on the same instance
            // without introducing a C++<->JS reference cycle or exposing own properties on xhr.
            // Capture WeakMap.prototype.get/set and Object.create up front so later script
            // mutations to globals cannot disrupt internal storage.
            const Napi::Function weakMapCtor = env.Global().Get("WeakMap").As<Napi::Function>();
            const Napi::Object weakMap = weakMapCtor.New({});
            const Napi::Object weakMapProto = weakMapCtor.Get("prototype").As<Napi::Object>();
            const Napi::Object objectCtor = env.Global().Get("Object").As<Napi::Object>();

            Napi::Object storage = Napi::Object::New(env);
            storage.Set("map", weakMap);
            storage.Set("get", weakMapProto.Get("get"));
            storage.Set("set", weakMapProto.Get("set"));
            storage.Set("create", objectCtor.Get("create"));
            nativeObject.Set(JS_XHR_EVENT_HANDLERS_NAME, storage);
        }

        if (env.Global().Get(JS_XML_HTTP_REQUEST_CONSTRUCTOR_NAME).IsUndefined())
        {
            env.Global().Set(JS_XML_HTTP_REQUEST_CONSTRUCTOR_NAME, func);
        }

        nativeObject.Set(JS_XML_HTTP_REQUEST_CONSTRUCTOR_NAME, func);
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
            // Per the XMLHttpRequest standard, non-text responses (such as "arraybuffer") return
            // null until the request reaches DONE with a valid response.
            if (!m_hasResponse || m_readyState != ReadyState::Done)
            {
                return Env().Null();
            }

            const gsl::span<const std::byte> responseBuffer = m_request.ResponseBuffer();
            auto arrayBuffer{Napi::ArrayBuffer::New(Env(), responseBuffer.size())};
            if (!responseBuffer.empty())
            {
                std::memcpy(arrayBuffer.Data(), responseBuffer.data(), arrayBuffer.ByteLength());
            }
            return arrayBuffer;
        }
    }

    Napi::Value XMLHttpRequest::GetResponseText(const Napi::CallbackInfo&)
    {
        // Per the XMLHttpRequest standard, responseText is the empty string unless readyState is
        // LOADING or DONE (and a response is available).
        if (m_responseType != UrlLib::UrlResponseType::String ||
            !m_hasResponse ||
            (m_readyState != ReadyState::Loading && m_readyState != ReadyState::Done))
        {
            return Napi::String::New(Env(), "");
        }

        // The body may legitimately contain embedded nulls: Emscripten's EXPORT_ES6 output, for
        // example, inlines the .wasm payload as a JavaScript string literal. Supply the byte
        // length explicitly so Napi does not truncate at the first null.
        const gsl::span<const std::byte> responseBuffer = m_request.ResponseBuffer();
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
        m_responseType = ResponseType::StringToEnum(value.ToString().Utf8Value());
    }

    Napi::Value XMLHttpRequest::GetResponseURL(const Napi::CallbackInfo&)
    {
        // The URL of the response after redirects, without a fragment; "" while there is no
        // response and after a network error.
        return Napi::String::New(Env(), m_hasResponse ? std::string{m_request.ResponseUrl()} : std::string{});
    }

    Napi::Value XMLHttpRequest::GetStatus(const Napi::CallbackInfo&)
    {
        return Napi::Value::From(Env(), m_hasResponse ? arcana::underlying_cast(m_request.StatusCode()) : 0);
    }

    Napi::Value XMLHttpRequest::GetStatusText(const Napi::CallbackInfo&)
    {
        // Per the XHR spec, statusText is the empty string until a response is available
        // (status 0 means UNSENT/OPENED or a network error).
        return Napi::String::New(Env(), m_hasResponse ? std::string{m_request.StatusText()} : std::string{});
    }

    Napi::Value XMLHttpRequest::GetErrorCode(const Napi::CallbackInfo&)
    {
        // Stable symbolic token for a transport failure (e.g. "CURLE_COULDNT_CONNECT",
        // "NSURLErrorTimedOut", "AppResourceNotFound"); empty while in flight, on abort/timeout,
        // or when there was no transport failure. Read from the JS-thread-owned snapshot published
        // in OnSettled() so getters never race with transport-thread writes.
        return Napi::String::New(Env(), m_errorCode);
    }

    Napi::Value XMLHttpRequest::GetErrorDetail(const Napi::CallbackInfo&)
    {
        // Full normalized "<domain>:<symbol>(<code>): <detail>" string; empty while in flight,
        // on abort/timeout, or when there was no transport failure.
        return Napi::String::New(Env(), m_errorDetail);
    }

    Napi::Value XMLHttpRequest::GetTimeout(const Napi::CallbackInfo&)
    {
        return Napi::Value::From(Env(), m_timeout);
    }

    void XMLHttpRequest::SetTimeout(const Napi::CallbackInfo& info, const Napi::Value& value)
    {
        // Milliseconds (Web IDL unsigned long); 0 means no timeout. Perform ToNumber() before
        // reading request state because valueOf()/toString() may re-enter JavaScript. When a
        // request is already fetching, recalculate or cancel the active timer relative to the
        // original send() time.
        const double number = value.ToNumber().DoubleValue();
        m_timeout = ToWebIdlUnsignedLong(number);
        if (IsInFlight() && m_sendStartTime.has_value())
        {
            ScheduleTimeout(info.This().As<Napi::Object>());
        }
    }

    Napi::Value XMLHttpRequest::GetStoredEventHandler(const Napi::Object& self, const char* eventType) const
    {
        Napi::Env env{Env()};
        const Napi::Object storage = GetEventHandlerStorage(env);
        const Napi::Object weakMap = storage.Get("map").As<Napi::Object>();
        const Napi::Function getFn = storage.Get("get").As<Napi::Function>();
        const Napi::Value entry = getFn.Call(weakMap, {self});
        if (!entry.IsObject())
        {
            return env.Null();
        }
        const Napi::Value handler = entry.As<Napi::Object>().Get(eventType);
        return (handler.IsUndefined() || handler.IsNull()) ? env.Null() : handler;
    }

    void XMLHttpRequest::SetStoredEventHandler(const Napi::Object& self, const char* eventType, const Napi::Value& value)
    {
        Napi::Env env{Env()};
        const Napi::Object storage = GetEventHandlerStorage(env);
        const Napi::Object weakMap = storage.Get("map").As<Napi::Object>();
        const Napi::Function getFn = storage.Get("get").As<Napi::Function>();
        const Napi::Value existing = getFn.Call(weakMap, {self});
        Napi::Object table{};
        if (existing.IsObject())
        {
            table = existing.As<Napi::Object>();
        }
        else
        {
            const Napi::Function objectCreate = storage.Get("create").As<Napi::Function>();
            table = objectCreate.Call({env.Null()}).As<Napi::Object>();
            const Napi::Function setFn = storage.Get("set").As<Napi::Function>();
            setFn.Call(weakMap, {self, table});
        }
        table.Set(eventType, value);
    }

    void XMLHttpRequest::ClearStoredEventHandler(const Napi::Object& self, const char* eventType)
    {
        Napi::Env env{Env()};
        const Napi::Object storage = GetEventHandlerStorage(env);
        const Napi::Object weakMap = storage.Get("map").As<Napi::Object>();
        const Napi::Function getFn = storage.Get("get").As<Napi::Function>();
        const Napi::Value existing = getFn.Call(weakMap, {self});
        if (existing.IsObject())
        {
            existing.As<Napi::Object>().Set(eventType, env.Null());
        }
    }

    Napi::Value XMLHttpRequest::GetOnHandler(const Napi::CallbackInfo& info)
    {
        const auto* eventType = static_cast<const char*>(info.Data());
        const auto it = m_eventListeners.find(eventType);
        if (it != m_eventListeners.end())
        {
            for (const auto& entry : it->second)
            {
                if (entry->IsEventHandler && !entry->Removed)
                {
                    return GetStoredEventHandler(info.This().As<Napi::Object>(), eventType);
                }
            }
        }
        return info.Env().Null();
    }

    void XMLHttpRequest::SetOnHandler(const Napi::CallbackInfo& info, const Napi::Value& value)
    {
        const auto* eventType = static_cast<const char*>(info.Data());
        const Napi::Object self{info.This().As<Napi::Object>()};
        // Per Web IDL [LegacyTreatNonObjectAsNull] callback function semantics
        // (https://webidl.spec.whatwg.org/#es-callback-function): any object (callable or
        // non-callable) is preserved, returned by the getter, and retains its registration
        // position; only non-object primitives (null, undefined, numbers, strings, booleans,
        // symbols) deactivate the handler.
        if (!value.IsNull() && (value.IsObject() || value.IsFunction()))
        {
            SetStoredEventHandler(self, eventType, value);
            auto& listeners = m_eventListeners[eventType];
            for (const auto& entry : listeners)
            {
                if (entry->IsEventHandler)
                {
                    // Replacing an active event handler preserves its registration order.
                    return;
                }
            }

            auto entry = std::make_shared<EventListenerEntry>();
            entry->IsEventHandler = true;
            listeners.push_back(std::move(entry));
        }
        else
        {
            // Assigning null (or any non-object primitive) deactivates the handler so a later
            // assignment registers anew at the end of the listener list.
            ClearStoredEventHandler(self, eventType);
            const auto itType = m_eventListeners.find(eventType);
            if (itType != m_eventListeners.end())
            {
                auto& listeners = itType->second;
                for (auto it = listeners.begin(); it != listeners.end(); ++it)
                {
                    if ((*it)->IsEventHandler)
                    {
                        (*it)->Removed = true;
                        listeners.erase(it);
                        break;
                    }
                }
            }
        }
    }

    Napi::Value XMLHttpRequest::GetResponseHeader(const Napi::CallbackInfo& info)
    {
        if (info.Length() < 1)
        {
            throw Napi::TypeError::New(info.Env(), "getResponseHeader requires 1 argument");
        }

        const auto headerName = info[0].ToString().Utf8Value();
        // Check m_hasResponse after ToString() because a custom toString() may re-enter JS.
        if (!m_hasResponse)
        {
            return info.Env().Null();
        }

        const auto header = m_request.GetResponseHeader(headerName);
        return header ? Napi::Value::From(Env(), header.value()) : info.Env().Null();
    }

    Napi::Value XMLHttpRequest::GetAllResponseHeaders(const Napi::CallbackInfo&)
    {
        // The XMLHttpRequest standard returns one "name: value\r\n" line per header, with the
        // names lower-cased and the lines sorted by the byte order of the upper-cased names (so
        // "ewok" sorts before "__custom"). UrlLib has already lower-cased the names and combined
        // the values of a repeated header with ", ".
        std::string serialized{};
        if (m_hasResponse)
        {
            const auto& responseHeaders = m_request.GetAllResponseHeaders();
            std::vector<std::pair<std::string, const std::pair<const std::string, std::string>*>> headers{};
            headers.reserve(responseHeaders.size());
            for (const auto& header : responseHeaders)
            {
                std::string sortKey{header.first};
                std::transform(sortKey.begin(), sortKey.end(), sortKey.begin(), ToUpper);
                headers.emplace_back(std::move(sortKey), &header);
            }
            std::sort(headers.begin(), headers.end(), [](const auto& l, const auto& r) { return l.first < r.first; });

            for (const auto& header : headers)
            {
                serialized += header.second->first;
                serialized += ": ";
                serialized += header.second->second;
                serialized += "\r\n";
            }
        }

        return Napi::String::New(Env(), serialized);
    }

    void XMLHttpRequest::SetRequestHeader(const Napi::CallbackInfo& info)
    {
        if (info.Length() < 2)
        {
            throw Napi::TypeError::New(info.Env(), "setRequestHeader requires 2 arguments");
        }
        const std::string name = info[0].ToString().Utf8Value();
        const std::string value = info[1].ToString().Utf8Value();
        m_request.SetRequestHeader(name, value);
    }

    void XMLHttpRequest::AddEventListener(const Napi::CallbackInfo& info)
    {
        if (info.Length() < 2)
        {
            throw Napi::TypeError::New(info.Env(), "addEventListener requires at least 2 arguments");
        }
        const std::string eventType = info[0].ToString().Utf8Value();
        if (!info[1].IsFunction())
        {
            return;
        }
        const Napi::Function eventHandler = info[1].As<Napi::Function>();

        // Read options before mutating or referencing m_eventListeners (getters can re-enter JS).
        bool once = false;
        if (info.Length() >= 3 && info[2].IsObject())
        {
            once = info[2].As<Napi::Object>().Get("once").ToBoolean().Value();
        }

        // Adding a listener that is already registered for the event has no effect. Event handler
        // properties (on<event>) are distinct from addEventListener listeners.
        auto& listeners = m_eventListeners[eventType];
        for (const auto& entry : listeners)
        {
            if (!entry->IsEventHandler && entry->Callback.Value() == eventHandler)
            {
                return;
            }
        }

        auto entry = std::make_shared<EventListenerEntry>();
        entry->Callback = Napi::Persistent(eventHandler);
        entry->Once = once;
        listeners.push_back(std::move(entry));
    }

    void XMLHttpRequest::RemoveEventListener(const Napi::CallbackInfo& info)
    {
        if (info.Length() < 2)
        {
            throw Napi::TypeError::New(info.Env(), "removeEventListener requires at least 2 arguments");
        }
        const std::string eventType = info[0].ToString().Utf8Value();
        if (!info[1].IsFunction())
        {
            return;
        }
        const Napi::Function eventHandler = info[1].As<Napi::Function>();
        const auto itType = m_eventListeners.find(eventType);
        if (itType != m_eventListeners.end())
        {
            auto& listeners = itType->second;
            for (auto it = listeners.begin(); it != listeners.end(); ++it)
            {
                if (!(*it)->IsEventHandler && (*it)->Callback.Value() == eventHandler)
                {
                    (*it)->Removed = true;
                    (*it)->Callback.Reset();
                    listeners.erase(it);
                    break;
                }
            }
        }
    }

    bool XMLHttpRequest::IsInFlight() const
    {
        return (m_readyState == ReadyState::Opened && m_sendFlag) ||
               m_readyState == ReadyState::HeadersReceived ||
               m_readyState == ReadyState::Loading;
    }

    uint32_t XMLHttpRequest::Supersede()
    {
        const uint32_t generation = ++m_generation;
        m_sendFlag = false;
        m_hasResponse = false;
        m_errorCode.clear();
        m_errorDetail.clear();
        m_sendStartTime.reset();
        if (m_requestSent)
        {
            // Stop the transfer before CancelTimeout() invokes JS clearTimeout, so reentrant JS
            // cannot replace m_request before we abort the previous one (nor observe IsInFlight()).
            m_request.Abort();
        }
        CancelTimeout();
        return generation;
    }

    void XMLHttpRequest::Abort(const Napi::CallbackInfo& info)
    {
        const Napi::Object self{info.This().As<Napi::Object>()};

        // The abort() steps of the XMLHttpRequest standard: a request that is under way ends with
        // readystatechange (DONE), abort and loadend, raised before abort() returns. The request is
        // then UNSENT again, without another readystatechange.
        if (IsInFlight())
        {
            const uint32_t previousGeneration{m_generation};
            const uint32_t generation = Supersede();
            m_abortedGeneration = previousGeneration;
            if (generation != m_generation)
            {
                // Reentrant JS inside clearTimeout superseded this abort() call.
                return;
            }
            RequestErrorSteps(self, EventType::Abort);
            if (generation != m_generation)
            {
                // One of the handlers opened a new request.
                return;
            }
            ReleaseHandlers(generation);
        }

        if (m_readyState == ReadyState::Done)
        {
            m_readyState = ReadyState::Unsent;
            m_hasResponse = false;
            m_errorCode.clear();
            m_errorDetail.clear();
        }
    }

    void XMLHttpRequest::Open(const Napi::CallbackInfo& info)
    {
        if (info.Length() < 2)
        {
            throw Napi::TypeError::New(info.Env(), "open requires at least 2 arguments");
        }

        const std::string methodString = info[0].ToString().Utf8Value();
        const std::string urlString = info[1].ToString().Utf8Value();

        // Validate method and URL on a fresh UrlRequest before terminating any ongoing transfer
        // (WHATWG XMLHttpRequest open() steps), so a throwing open() leaves an in-flight request
        // running to completion.
        UrlLib::UrlRequest nextRequest{};
        nextRequest.ResponseType(m_request.ResponseType());
        try
        {
            nextRequest.Open(MethodType::StringToEnum(methodString), urlString);
        }
        catch (const std::exception& e)
        {
            throw Napi::Error::New(info.Env(), std::string{"Error opening URL: "} + e.what());
        }
        catch (...)
        {
            throw Napi::Error::New(info.Env(), "Unknown error opening URL");
        }

        // open() abandons whatever the previous open() started. The previous UrlRequest stays
        // alive in its SendAsync() continuation until the platform finishes with it.
        const uint32_t generation = Supersede();
        if (generation != m_generation)
        {
            // Reentrant JS inside clearTimeout superseded this open() call.
            return;
        }

        m_url = urlString;
        m_request = std::move(nextRequest);
        m_requestSent = false;
        m_sendFlag = false;
        m_hasResponse = false;
        m_errorCode.clear();
        m_errorDetail.clear();

        if (m_readyState != ReadyState::Opened)
        {
            SetReadyState(info.This().As<Napi::Object>(), ReadyState::Opened);
        }
    }

    void XMLHttpRequest::Send(const Napi::CallbackInfo& info)
    {
        if (m_readyState != ReadyState::Opened)
        {
            throw Napi::Error::New(info.Env(), "XMLHttpRequest must be opened before it can be sent");
        }

        if (m_sendFlag)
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

        const Napi::Object self{info.This().As<Napi::Object>()};
        const uint32_t generation{m_generation};

        m_sendFlag = true;
        RaiseEvent(self, EventType::LoadStart);
        if (generation != m_generation || m_readyState != ReadyState::Opened || !m_sendFlag)
        {
            // A loadstart handler aborted the request or opened a new one.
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
        std::shared_ptr<Napi::ObjectReference> anchor{};
        try
        {
            m_errorCode.clear();
            m_errorDetail.clear();
            m_sendStartTime = std::chrono::steady_clock::now();
            ScheduleTimeout(self);
            if (generation != m_generation || m_readyState != ReadyState::Opened || !m_sendFlag)
            {
                // Reentrant JavaScript during timer setup aborted, reopened, or replaced this request.
                return;
            }

            anchor = std::shared_ptr<Napi::ObjectReference>{
                new Napi::ObjectReference{Napi::Persistent(self)},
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

            m_requestSent = true;
            m_request.SendAsync()
                .then(arcana::inline_scheduler, arcana::cancellation::none(), [sendRegion{std::move(sendRegion)}]() mutable {
                    sendRegion.reset();
                })
                // If the environment shuts down first, this object is destroyed while the request is in flight.
                // arcana keeps a reference to the scheduler passed to then(), so dispatch through a copy of
                // m_runtimeScheduler, and keep the shared request state alive until the continuation runs or is dropped.
                .then(arcana::inline_scheduler, arcana::cancellation::none(), [runtimeScheduler{m_runtimeScheduler}, request{m_request}, this, anchor{std::move(anchor)}, generation](const arcana::expected<void, std::exception_ptr>& result) mutable {
                    runtimeScheduler([request{std::move(request)}, this, anchor{std::move(anchor)}, generation, result]() {
                        const Napi::ObjectReference selfRef{std::move(*anchor)};
                        // Node-API-JSI's ObjectReference move constructor copies its
                        // source, so explicitly clear the anchor on the JavaScript
                        // thread. Other engines already leave it empty.
                        anchor->Reset();

                        // `request` is the UrlRequest this transfer was started on. Holding it here keeps
                        // it alive until the platform is done with it, also when abort() or open() has
                        // moved m_request on to a new one in the meantime.
                        // Run on every outcome -- a transport exception as well as a completed transfer --
                        // so the request always reaches DONE and loadend.
                        OnSettled(selfRef.Value(), generation, request, result.has_error());
                    });
                });
        }
        catch (...)
        {
            // The transfer could not be started, so there is nothing to wait for. Guard state
            // restoration by generation so a throwing reentrant timer setup that already created a
            // replacement request does not clobber the replacement request's state.
            if (anchor)
            {
                anchor->Reset();
            }
            if (generation == m_generation)
            {
                m_sendFlag = false;
                m_requestSent = false;
                m_sendStartTime.reset();
                try
                {
                    CancelTimeout();
                }
                catch (...)
                {
                }
            }
            throw;
        }
    }

    void XMLHttpRequest::OnSettled(const Napi::Object& self, uint32_t generation, const UrlLib::UrlRequest& settledRequest, bool transportFailed)
    {
        if (generation != m_generation)
        {
            // abort(), a timeout or a new open() got there first and has raised its own events.
            return;
        }

        m_sendStartTime.reset();
        try
        {
            CancelTimeout();
        }
        catch (const Napi::Error& error)
        {
            ReportUnhandledException(error);
        }
        if (generation != m_generation)
        {
            // Reentrant JavaScript inside clearTimeout aborted or reopened the request.
            return;
        }

        // A network error: the transport failed, or it finished without a response (UrlLib leaves
        // the status at 0, e.g. for a missing local file). Any HTTP status, including 404 and 500,
        // is a response and ends with load, not error.
        if (transportFailed || arcana::underlying_cast(settledRequest.StatusCode()) == 0)
        {
            // Publish transport-error diagnostics onto JS-thread-owned strings now that the
            // transport has settled (happens-after SendAsync completion).
            m_errorCode = std::string{settledRequest.ErrorSymbol()};
            m_errorDetail = std::string{settledRequest.ErrorString()};
            RequestErrorSteps(self, EventType::Error);
            ReleaseHandlers(generation);
            return;
        }

        // UrlLib delivers the response in one piece, so the states and events of receiving it are
        // raised back to back, in the order of the XMLHttpRequest standard: HEADERS_RECEIVED,
        // LOADING if there is a body, one progress event, DONE, load, loadend.
        m_hasResponse = true;
        const double loaded{static_cast<double>(settledRequest.ResponseType() == UrlLib::UrlResponseType::String ? settledRequest.ResponseString().size() : settledRequest.ResponseBuffer().size())};
        const double total{TotalLength(settledRequest, m_url, loaded)};

        // Per the XMLHttpRequest standard, a handler that calls abort() or open() during
        // HEADERS_RECEIVED or LOADING stops response processing.
        SetReadyState(self, ReadyState::HeadersReceived);
        if (generation != m_generation)
        {
            return;
        }

        if (loaded > 0)
        {
            SetReadyState(self, ReadyState::Loading);
            if (generation != m_generation)
            {
                return;
            }
        }

        // End-of-body terminal sequence (WHATWG XMLHttpRequest section 4.7.5 "handle response end-of-body"):
        // progress -> DONE readystatechange -> load -> loadend. Reopening during this terminal
        // sequence must preserve the reopened request's state (no stale state overwrite) while
        // still delivering load and loadend. If a progress handler called abort() instead, Abort()
        // already delivered DONE/abort/loadend for this generation and recorded m_abortedGeneration.
        RaiseEvent(self, EventType::Progress, loaded, total);
        if (m_abortedGeneration == generation)
        {
            return;
        }

        if (generation == m_generation)
        {
            m_sendFlag = false;
            SetReadyState(self, ReadyState::Done);
        }

        RaiseEvent(self, EventType::Load, loaded, total);
        RaiseEvent(self, EventType::LoadEnd, loaded, total);
        ReleaseHandlers(generation);
    }

    void XMLHttpRequest::RequestErrorSteps(const Napi::Object& self, const char* eventType)
    {
        // WHATWG XMLHttpRequest "request error steps": set state to DONE, fire readystatechange,
        // fire eventType (error/abort/timeout), and fire loadend unconditionally even if a handler
        // reopens the request in between.
        m_sendFlag = false;
        m_hasResponse = false;
        SetReadyState(self, ReadyState::Done);
        RaiseEvent(self, eventType);
        RaiseEvent(self, EventType::LoadEnd);
    }

    void XMLHttpRequest::ScheduleTimeout(const Napi::Object& self)
    {
        const uint32_t generation{m_generation};
        const uint32_t expectedTimeoutGeneration{m_timeoutGeneration + 1};
        CancelTimeout();

        // Revalidate after CancelTimeout(): clearTimeout may have aborted, reopened, or changed
        // xhr.timeout reentrantly.
        if (generation != m_generation || m_timeoutGeneration != expectedTimeoutGeneration ||
            m_timeout == 0 || !m_sendStartTime.has_value() || !IsInFlight())
        {
            return;
        }

        // The timer comes from the host's setTimeout; without one there is no timeout.
        Napi::Env env{Env()};
        const Napi::Value setTimeout{env.Global().Get("setTimeout")};

        // Revalidate after global property lookup: a setTimeout getter may run arbitrary JS.
        if (generation != m_generation || m_timeoutGeneration != expectedTimeoutGeneration ||
            m_timeout == 0 || !m_sendStartTime.has_value() || !IsInFlight())
        {
            return;
        }
        if (!setTimeout.IsFunction())
        {
            return;
        }

        const auto deadline = *m_sendStartTime + std::chrono::milliseconds{static_cast<int64_t>(m_timeout)};
        const auto now = std::chrono::steady_clock::now();
        const int64_t remainingMs = now >= deadline
                                        ? 0
                                        : std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        // The host setTimeout delay is converted via Int32Value(), so cap each scheduled wait to
        // INT32_MAX and re-check the original monotonic deadline before emitting timeout.
        constexpr int64_t kMaxTimerDelayMs = (std::numeric_limits<int32_t>::max)();
        const int32_t scheduledDelayMs = static_cast<int32_t>(std::min<int64_t>(remainingMs, kMaxTimerDelayMs));

        // The callback keeps the JS wrapper alive, like the anchor in Send(), for as long as the
        // timer holds on to it.
        auto anchor = std::make_shared<Napi::ObjectReference>(Napi::Persistent(self));
        const uint32_t timeoutGeneration{m_timeoutGeneration};
        const Napi::Function callback = Napi::Function::New(env, [this, anchor{std::move(anchor)}, generation, timeoutGeneration](const Napi::CallbackInfo&) {
            if (anchor->IsEmpty())
            {
                return;
            }

            const Napi::ObjectReference selfRef{std::move(*anchor)};
            anchor->Reset();

            if (generation != m_generation || timeoutGeneration != m_timeoutGeneration || !IsInFlight())
            {
                return;
            }

            m_timeoutId.reset();
            if (m_timeout == 0 || !m_sendStartTime.has_value())
            {
                return;
            }

            // Re-check the original monotonic deadline before emitting timeout (handles waits
            // that exceeded kMaxTimerDelayMs as well as early timer callbacks).
            const auto currentDeadline = *m_sendStartTime + std::chrono::milliseconds{static_cast<int64_t>(m_timeout)};
            if (std::chrono::steady_clock::now() < currentDeadline)
            {
                ScheduleTimeout(selfRef.Value());
                return;
            }

            const uint32_t timedOutGeneration = Supersede();
            if (timedOutGeneration != m_generation)
            {
                return;
            }
            RequestErrorSteps(selfRef.Value(), EventType::Timeout);
            ReleaseHandlers(timedOutGeneration);
        });

        const Napi::Value timeoutId{setTimeout.As<Napi::Function>().Call({callback, Napi::Value::From(env, scheduledDelayMs)})};

        // Revalidate after calling setTimeout: a custom setTimeout may have aborted, reopened,
        // or updated xhr.timeout reentrantly. Cancel any orphaned timer without touching the
        // replacement request's m_timeoutId.
        if (generation != m_generation || timeoutGeneration != m_timeoutGeneration ||
            m_timeout == 0 || !m_sendStartTime.has_value() || !IsInFlight())
        {
            if (timeoutId.IsNumber())
            {
                try
                {
                    const Napi::Value clearTimeout{env.Global().Get("clearTimeout")};
                    if (clearTimeout.IsFunction())
                    {
                        clearTimeout.As<Napi::Function>().Call({timeoutId});
                    }
                }
                catch (const Napi::Error& error)
                {
                    ReportUnhandledException(error);
                }
            }
            return;
        }

        if (timeoutId.IsNumber())
        {
            m_timeoutId = timeoutId.As<Napi::Number>().DoubleValue();
        }
    }

    void XMLHttpRequest::CancelTimeout()
    {
        ++m_timeoutGeneration;
        if (!m_timeoutId.has_value())
        {
            return;
        }

        // Detach the stored timer ID before calling into JS clearTimeout so reentrant JS cannot
        // observe the stale ID or have a newly scheduled ID cleared on return.
        const double timeoutId = *m_timeoutId;
        m_timeoutId.reset();

        Napi::Env env{Env()};
        const Napi::Value clearTimeout{env.Global().Get("clearTimeout")};
        if (clearTimeout.IsFunction())
        {
            clearTimeout.As<Napi::Function>().Call({Napi::Value::From(env, timeoutId)});
        }
    }

    void XMLHttpRequest::ReportUnhandledException(const Napi::Error& error)
    {
        if (error.IsEmpty())
        {
            return;
        }

        // Queue the exception onto the runtime's dispatch queue so it reaches the host's
        // configured UnhandledExceptionHandler without aborting the remaining listeners or
        // lifecycle events in this turn.
        //
        // Use the same shutdown-safe deleter as Send()'s anchor: if the runtime shuts down before
        // the queued dispatch runs, the lambda is dropped without running and must not release an
        // engine handle into a destroyed environment.
        std::shared_ptr<Napi::Error> errorRef{
            new Napi::Error{error},
            [](Napi::Error* reference) {
                const bool referenceEmpty = reference->IsEmpty();
#ifdef JSRUNTIMEHOST_JSRUNTIME_TEST_HOOKS
                InvokeXMLHttpRequestErrorReleaseTestHook(referenceEmpty);
#endif
                if (referenceEmpty)
                {
                    delete reference;
                    return;
                }

                reference->SuppressDestruct();
                ::operator delete(reference);
            }};

        m_runtimeScheduler([errorRef{std::move(errorRef)}]() {
            const Napi::Error localError{std::move(*errorRef)};
            // Node-API-JSI's Error move constructor copies its source, so explicitly clear
            // errorRef on the JavaScript thread before the deleter runs.
            errorRef->Reset();
            localError.ThrowAsJavaScriptException();
        });
    }

    void XMLHttpRequest::ReleaseHandlers(uint32_t generation)
    {
        if (generation != m_generation)
        {
            // A handler opened a new request; the handlers now belong to it.
            return;
        }

        // Release addEventListener strong refs when a request ends. Event handler properties
        // (on<event>) hold no C++ Napi::Reference (values live in the per-env WeakMap) and
        // persist across requests on the same XMLHttpRequest instance.
        for (auto it = m_eventListeners.begin(); it != m_eventListeners.end();)
        {
            auto& listeners = it->second;
            listeners.erase(
                std::remove_if(listeners.begin(), listeners.end(), [](const std::shared_ptr<EventListenerEntry>& entry) {
                    if (entry->IsEventHandler)
                    {
                        return false;
                    }
                    entry->Removed = true;
                    entry->Callback.Reset();
                    return true;
                }),
                listeners.end());

            if (listeners.empty())
            {
                it = m_eventListeners.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    void XMLHttpRequest::SetReadyState(const Napi::Object& self, ReadyState readyState)
    {
        m_readyState = readyState;
        RaiseEvent(self, EventType::ReadyStateChange);
    }

    void XMLHttpRequest::RaiseEvent(const Napi::Object& self, const char* eventType, double loaded, double total)
    {
        std::string traceName = (std::ostringstream{} << "XMLHttpRequest::RaiseEvent [" << eventType << "] [" << m_url << "]").str();
        arcana::trace_region raiseEventRegion{traceName.c_str()};

        // Take a snapshot of listener entries in registration order: a handler may add or remove
        // listeners, or end the request. Entries removed before their turn are skipped via their
        // Removed flag; listeners added during dispatch are not part of this snapshot.
        std::vector<std::shared_ptr<EventListenerEntry>> snapshot{};
        if (const auto it = m_eventListeners.find(eventType); it != m_eventListeners.end())
        {
            snapshot = it->second;
        }
        if (snapshot.empty())
        {
            return;
        }

        // A plain object with the members of a ProgressEvent. For readystatechange, which is not a
        // progress event, loaded and total are 0.
        Napi::Env env{Env()};
        Napi::Object event = Napi::Object::New(env);
        event.Set("type", Napi::String::New(env, eventType));
        event.Set("target", self);
        event.Set("currentTarget", self);
        event.Set("lengthComputable", Napi::Boolean::New(env, total != 0));
        event.Set("loaded", Napi::Number::New(env, loaded));
        event.Set("total", Napi::Number::New(env, total));

        for (const auto& entry : snapshot)
        {
            if (entry->Removed)
            {
                continue;
            }

            Napi::Function callback{};
            if (entry->IsEventHandler)
            {
                const Napi::Value handler = GetStoredEventHandler(self, eventType);
                if (!handler.IsFunction())
                {
                    // Non-callable objects assigned to on<event> remain registered in slot order
                    // but are not invoked during dispatch.
                    continue;
                }
                callback = handler.As<Napi::Function>();
            }
            else
            {
                if (entry->Callback.IsEmpty())
                {
                    continue;
                }
                callback = entry->Callback.Value();
                if (entry->Once)
                {
                    entry->Removed = true;
                    entry->Callback.Reset();
                    if (const auto it = m_eventListeners.find(eventType); it != m_eventListeners.end())
                    {
                        auto& listeners = it->second;
                        const auto entryIt = std::find(listeners.begin(), listeners.end(), entry);
                        if (entryIt != listeners.end())
                        {
                            listeners.erase(entryIt);
                        }
                    }
                }
            }

            // As in a browser, an exception thrown by a handler does not reach the caller of
            // open(), send() or abort() and does not keep the remaining handlers and events from
            // running, while still being reported through the runtime's unhandled-exception path.
            try
            {
                callback.Call(self, {event});
            }
            catch (const Napi::Error& error)
            {
                ReportUnhandledException(error);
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
