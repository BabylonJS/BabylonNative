#include "UrlRequest_Base.h"

#include <arcana/threading/task_schedulers.h>
#include <android/asset_manager.h>
#include <AndroidExtensions/Globals.h>
#include <AndroidExtensions/JavaWrappers.h>
#include <mutex>
#include <optional>
#include <system_error>
#include <unordered_map>

using namespace android::global;
using namespace android::net;
using namespace java::lang;
using namespace java::io;
using namespace java::net;

namespace UrlLib
{
    namespace
    {
        template<typename T> void LoadAsset(AAssetManager* assetManager, const char* url, T& data)
        {
            AAsset* asset = AAssetManager_open(assetManager, url, AASSET_MODE_UNKNOWN);
            if (asset == nullptr)
            {
                throw std::runtime_error("Failed to open asset");
            }

            data.resize(AAsset_getLength64(asset));
            AAsset_read(asset, data.data(), data.size());
            AAsset_close(asset);
        }

        void ThrowIfJniException(JNIEnv* env)
        {
            if (env->ExceptionCheck())
            {
                auto throwable{env->ExceptionOccurred()};
                env->ExceptionClear();
                throw Throwable{throwable};
            }
        }

        void SetInstanceFollowRedirects(const HttpURLConnection& connection, bool follow)
        {
            JNIEnv* env{GetEnvForCurrentThread()};
            jclass cls{env->GetObjectClass(static_cast<jobject>(connection))};
            jmethodID method{env->GetMethodID(cls, "setInstanceFollowRedirects", "(Z)V")};
            env->CallVoidMethod(static_cast<jobject>(connection), method, follow ? JNI_TRUE : JNI_FALSE);
            env->DeleteLocalRef(cls);
            ThrowIfJniException(env);
        }

        std::optional<std::string> GetHeaderFieldByName(const URLConnection& connection, const char* name)
        {
            JNIEnv* env{GetEnvForCurrentThread()};
            jclass cls{env->GetObjectClass(static_cast<jobject>(connection))};
            jmethodID method{env->GetMethodID(cls, "getHeaderField", "(Ljava/lang/String;)Ljava/lang/String;")};
            jstring nameStr{env->NewStringUTF(name)};
            auto value{static_cast<jstring>(env->CallObjectMethod(static_cast<jobject>(connection), method, nameStr))};
            env->DeleteLocalRef(nameStr);
            env->DeleteLocalRef(cls);
            ThrowIfJniException(env);
            if (value == nullptr)
            {
                return std::nullopt;
            }
            std::string result{static_cast<std::string>(String{value})};
            env->DeleteLocalRef(value);
            return result;
        }

        std::string ResolveUrlString(const URL& baseUrl, const std::string& location)
        {
            JNIEnv* env{GetEnvForCurrentThread()};
            jclass cls{env->FindClass("java/net/URL")};
            jmethodID ctor{env->GetMethodID(cls, "<init>", "(Ljava/net/URL;Ljava/lang/String;)V")};
            jstring specStr{env->NewStringUTF(location.c_str())};
            jobject resolved{env->NewObject(cls, ctor, static_cast<jobject>(baseUrl), specStr)};
            env->DeleteLocalRef(specStr);
            if (env->ExceptionCheck())
            {
                env->DeleteLocalRef(cls);
                ThrowIfJniException(env);
            }
            jmethodID toStringMethod{env->GetMethodID(cls, "toString", "()Ljava/lang/String;")};
            auto resolvedStr{static_cast<jstring>(env->CallObjectMethod(resolved, toStringMethod))};
            env->DeleteLocalRef(resolved);
            env->DeleteLocalRef(cls);
            ThrowIfJniException(env);
            std::string result{static_cast<std::string>(String{resolvedStr})};
            env->DeleteLocalRef(resolvedStr);
            return result;
        }

        class PendingConnection
        {
        public:
            ~PendingConnection()
            {
                Release();
            }

            void Set(const HttpURLConnection& connection)
            {
                JNIEnv* env{GetEnvForCurrentThread()};
                jobject connectionRef{env->NewGlobalRef(static_cast<jobject>(connection))};
                jobject previousRef{};
                bool disconnect{};
                {
                    std::lock_guard<std::mutex> lock{m_mutex};
                    disconnect = m_disconnected;
                    if (!disconnect)
                    {
                        previousRef = m_connection;
                        m_connection = connectionRef;
                        connectionRef = nullptr;
                    }
                }

                if (previousRef != nullptr)
                {
                    env->DeleteGlobalRef(previousRef);
                }

                if (connectionRef != nullptr)
                {
                    DisconnectReference(connectionRef);
                    env->DeleteGlobalRef(connectionRef);
                }
            }

            void Disconnect() noexcept
            {
                Disconnect(true);
            }

            bool DisconnectIfRequested() noexcept
            {
                return Disconnect(false);
            }

            void Release() noexcept
            {
                JNIEnv* env{};
                jobject connectionRef{};
                try
                {
                    env = GetEnvForCurrentThread();
                    {
                        std::lock_guard<std::mutex> lock{m_mutex};
                        connectionRef = m_connection;
                        m_connection = nullptr;
                    }
                }
                catch (...)
                {
                }

                if (env != nullptr && connectionRef != nullptr)
                {
                    env->DeleteGlobalRef(connectionRef);
                }
            }

        private:
            bool Disconnect(bool request) noexcept
            {
                {
                    std::lock_guard<std::mutex> lock{m_mutex};
                    if (request)
                    {
                        m_disconnected = true;
                    }
                    if (!m_disconnected)
                    {
                        return false;
                    }
                }

                JNIEnv* env{};
                jobject connectionRef{};
                try
                {
                    env = GetEnvForCurrentThread();
                    {
                        std::lock_guard<std::mutex> lock{m_mutex};
                        if (m_connection != nullptr)
                        {
                            connectionRef = env->NewGlobalRef(m_connection);
                        }
                    }

                    if (connectionRef != nullptr)
                    {
                        DisconnectReference(connectionRef);
                    }
                }
                catch (...)
                {
                }

                if (env != nullptr && connectionRef != nullptr)
                {
                    env->DeleteGlobalRef(connectionRef);
                }

                return true;
            }

            static void DisconnectReference(jobject connectionRef) noexcept
            {
                try
                {
                    HttpURLConnection{connectionRef}.Disconnect();
                }
                catch (...)
                {
                }
            }

            std::mutex m_mutex{};
            jobject m_connection{};
            bool m_disconnected{};
        };

        class ConnectionScope
        {
        public:
            explicit ConnectionScope(std::shared_ptr<PendingConnection> connection)
                : m_connection{std::move(connection)}
            {
            }

            ~ConnectionScope()
            {
                m_connection->Release();
            }

        private:
            std::shared_ptr<PendingConnection> m_connection;
        };
    }

    class UrlRequest::Impl : public ImplBase
    {
    public:
        void Open(UrlMethod method, const std::string& url)
        {
            ResetForOpen();
            m_responseBuffer.clear();

            m_method = method;
            Uri uri{Uri::Parse(url.data())};
            // If the URL string doesn't contain a scheme, the URI object's scheme will be null. We throw in this case
            // The path is never null, even if it's empty it will be an empty string
            if ((jstring)uri.getScheme() == nullptr)
            {
                throw std::runtime_error("Cannot parse a URI without a scheme");
            }
            if ((std::string)uri.getScheme() == "app")
            {
                m_schemeIsApp = true;
                m_appPathOrUrl = uri.getPath();
            }
            else
            {
                // Platform API can handle both http:// and file:// schemes
                m_schemeIsApp = false;
                m_appPathOrUrl = std::move(url);
            }
        }

        arcana::task<void, std::exception_ptr> SendAsync()
        {
            auto pendingConnection = std::make_shared<PendingConnection>();
            m_connectionCancellationTicket.emplace(m_cancellationSource.add_listener([pendingConnection]() {
                pendingConnection->Disconnect();
            }));

            return arcana::make_task(arcana::threadpool_scheduler, m_cancellationSource, [this, pendingConnection]()
            {
                const ConnectionScope connectionScope{pendingConnection};
                const auto throwIfCancelled = [this, pendingConnection]() {
                    if (pendingConnection->DisconnectIfRequested() || m_cancellationSource.cancelled())
                    {
                        throw std::system_error{std::make_error_code(std::errc::operation_canceled)};
                    }
                };
                try
                {
                    if (m_schemeIsApp)
                    {
                        std::string path{m_appPathOrUrl.substr(1)};
                        AAssetManager* assetsManager{GetAppContext().getAssets()};

                        switch (m_responseType)
                        {
                            case UrlResponseType::String:
                            {
                                LoadAsset(assetsManager, path.data(), m_responseString);
                                break;
                            }
                            case UrlResponseType::Buffer:
                            {
                                LoadAsset(assetsManager, path.data(), m_responseBuffer);
                                break;
                            }
                            default:
                            {
                                throw std::runtime_error{"Invalid response type"};
                            }
                        }

                        m_statusCode = UrlStatusCode::Ok;
                    }
                    else
                    {
                        std::string currentUrl{m_appPathOrUrl};
                        UrlMethod method{m_method};
                        std::string requestBody{m_requestBody};
                        std::unordered_map<std::string, std::string> requestHeaders{std::move(m_requestHeaders)};
                        m_requestHeaders.clear();

                        bool redirected{false};
                        int redirectCount{0};

                        for (;;)
                        {
                            throwIfCancelled();

                            URL url{currentUrl.data()};
                            URLConnection connection{url.OpenConnection()};
                            const bool isHttp{connection.GetClass().IsAssignableFrom(HttpURLConnection::Class())};
                            if (isHttp)
                            {
                                HttpURLConnection httpConnection{static_cast<HttpURLConnection>(connection)};
                                pendingConnection->Set(httpConnection);
                                throwIfCancelled();
                                // Follow redirects explicitly so Redirected() tracks actual redirect
                                // hops (including A -> B -> A cycles whose final URL matches the
                                // original URL).
                                SetInstanceFollowRedirects(httpConnection, false);
                            }
                            else
                            {
                                throwIfCancelled();
                            }

                            // set request headers
                            for (const auto& requestHeader : requestHeaders)
                            {
                                connection.SetRequestProperty(requestHeader.first, requestHeader.second);
                            }

                            // if this is a POST request
                            if (method == UrlMethod::Post)
                            {
                                if (isHttp)
                                {
                                    static_cast<HttpURLConnection>(connection).SetRequestMethod("POST");
                                }
                                connection.SetDoOutput(true);

                                // need to manually set the content length of the request body
                                const size_t numBytes = requestBody.size();
                                connection.SetRequestProperty("Content-Length", std::to_string(numBytes));

                                throwIfCancelled();
                                OutputStream outputStream{connection.GetOutputStream()};
                                throwIfCancelled();
                                OutputStreamWriter writer{outputStream};
                                writer.Write(requestBody);
                                writer.Close();
                            }

                            throwIfCancelled();
                            connection.Connect();
                            // disconnect() is a no-op until HttpURLConnection creates its transport.
                            // Repeat a cancellation requested during setup now that Connect() has done so.
                            throwIfCancelled();

                            int statusCode{static_cast<int>(UrlStatusCode::Ok)};
                            if (isHttp)
                            {
                                statusCode = static_cast<HttpURLConnection>(connection).GetResponseCode();
                                throwIfCancelled();
                                if (Http::IsRedirectStatus(statusCode))
                                {
                                    const std::optional<std::string> location = GetHeaderFieldByName(connection, "Location");
                                    if (location.has_value())
                                    {
                                        pendingConnection->Release();
                                        static_cast<HttpURLConnection>(connection).Disconnect();
                                        throwIfCancelled();
                                        if (redirectCount >= Http::MaxRedirects)
                                        {
                                            // Exceeded redirect limit: retain status 0 (network error).
                                            break;
                                        }

                                        const std::string previousUrl{static_cast<std::string>(url.ToString())};
                                        const std::string_view trimmedLocation{Http::TrimOws(*location)};
                                        // RFC 9110 section 15.4 / RFC 3986 section 5.2.2: a present-but-empty Location
                                        // header resolves to the current request URL (without fragment),
                                        // e.g. POST -> 303 (Location: ) -> GET.
                                        const std::string nextUrl{trimmedLocation.empty()
                                                                      ? std::string{Http::WithoutFragment(previousUrl)}
                                                                      : ResolveUrlString(url, std::string{trimmedLocation})};
                                        const std::string nextScheme{Http::SchemeOf(nextUrl)};
                                        if (nextScheme != "http" && nextScheme != "https")
                                        {
                                            // Reject redirects to non-HTTP(S) schemes such as file://.
                                            break;
                                        }

                                        if (!Http::SameOrigin(previousUrl, nextUrl))
                                        {
                                            Http::StripCrossOriginRequestHeaders(requestHeaders);
                                        }

                                        if ((statusCode == 301 || statusCode == 302) && method == UrlMethod::Post)
                                        {
                                            method = UrlMethod::Get;
                                            requestBody.clear();
                                            Http::EraseHeaderCaseInsensitive(requestHeaders, "content-type");
                                        }
                                        else if (statusCode == 303 && method != UrlMethod::Get)
                                        {
                                            method = UrlMethod::Get;
                                            requestBody.clear();
                                            Http::EraseHeaderCaseInsensitive(requestHeaders, "content-type");
                                        }

                                        currentUrl = nextUrl;
                                        redirected = true;
                                        ++redirectCount;
                                        continue;
                                    }
                                }
                            }

                            m_statusCode = static_cast<UrlStatusCode>(statusCode);
                            m_redirected = redirected;

                            for (int n = 0;; ++n)
                            {
                                String key = connection.GetHeaderFieldKey(n);
                                String value = connection.GetHeaderField(n);
                                if ((jstring)key == nullptr && (jstring)value == nullptr)
                                {
                                    break;
                                }
                                if ((jstring)key == nullptr || (jstring)value == nullptr)
                                {
                                    // Entry 0 on HttpURLConnection is the HTTP status line (null key).
                                    continue;
                                }

                                std::string lowerCaseKey = key;
                                ToLower(lowerCaseKey);
                                std::string headerValue = value;

                                // HttpURLConnection reports its own bookkeeping as response headers
                                // (X-Android-Sent-Millis, X-Android-Selected-Protocol, ...). They were
                                // not sent by the server, so they are not response headers; the
                                // protocol decides whether the response has a reason phrase.
                                if (lowerCaseKey.rfind("x-android-", 0) == 0)
                                {
                                    if (lowerCaseKey == "x-android-selected-protocol" && Http::IsHttp2OrLater(headerValue))
                                    {
                                        m_reasonPhrase = Http::ReasonPhrase::None;
                                    }
                                    continue;
                                }

                                AddResponseHeader(lowerCaseKey, headerValue);
                            }

                            // The URL of the final response of a redirect chain. Set here as well as
                            // after the body, because reading the body of an error status throws.
                            m_responseUrl = connection.GetURL().ToString();

                            int contentLength = connection.GetContentLength();
                            if (contentLength < 0)
                            {
                                contentLength = 0;
                            }

                            InputStream inputStream{connection.GetInputStream()};
                            ByteArrayOutputStream byteArrayOutputStream{contentLength};

                            ByteArray byteArray{4096};
                            int bytesRead{};
                            while ((bytesRead = inputStream.Read(byteArray)) != -1)
                            {
                                byteArrayOutputStream.Write(byteArray, 0, bytesRead);
                            }

                            switch (m_responseType)
                            {
                                case UrlResponseType::String:
                                {
                                    // Copy the raw UTF-8 bytes. Going through a Java String would return JNI
                                    // "modified UTF-8" (NUL as C0 80, 4-byte characters as surrogate pairs).
                                    const std::vector<std::byte> bytes = byteArrayOutputStream.ToByteArray();
                                    m_responseString.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
                                    break;
                                }
                                case UrlResponseType::Buffer:
                                {
                                    m_responseBuffer = byteArrayOutputStream.ToByteArray();
                                    break;
                                }
                                default:
                                {
                                    throw std::runtime_error{"Invalid response type"};
                                }
                            }

                            // Must happen after getting the content to get the redirected URL.
                            m_responseUrl = connection.GetURL().ToString();
                            break;
                        }
                    }
                }
                catch (const Throwable&)
                {
                    // Catch Java exceptions, but retain the default status code of 0 to indicate a client side error.
                }

                if (pendingConnection->DisconnectIfRequested() || m_cancellationSource.cancelled())
                {
                    ResetForOpen();
                    m_responseBuffer.clear();
                    throw std::system_error{std::make_error_code(std::errc::operation_canceled)};
                }
            });
        }

        gsl::span<const std::byte> ResponseBuffer() const
        {
            return m_responseBuffer;
        }

    private:
        bool m_schemeIsApp{};
        std::string m_appPathOrUrl{};
        std::vector<std::byte> m_responseBuffer{};
        std::optional<arcana::cancellation::ticket> m_connectionCancellationTicket{};
    };
}

#include "UrlRequest_Shared.h"
