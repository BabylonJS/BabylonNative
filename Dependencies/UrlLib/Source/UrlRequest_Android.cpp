#include "UrlRequest_Base.h"

#include <arcana/threading/task_schedulers.h>
#include <android/asset_manager.h>
#include <AndroidExtensions/Globals.h>
#include <AndroidExtensions/JavaWrappers.h>
#include <mutex>
#include <optional>
#include <system_error>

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
                bool disconnect{};
                {
                    std::lock_guard<std::mutex> lock{m_mutex};
                    disconnect = m_disconnected;
                    if (!disconnect)
                    {
                        m_connection = connectionRef;
                        connectionRef = nullptr;
                    }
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
                        URL url{m_appPathOrUrl.data()};

                        URLConnection connection{url.OpenConnection()};
                        const bool isHttpConnection = connection.GetClass().IsAssignableFrom(HttpURLConnection::Class());
                        if (isHttpConnection)
                        {
                            pendingConnection->Set(static_cast<HttpURLConnection>(connection));
                        }

                        throwIfCancelled();

                        // set request headers
                        for (auto request : m_requestHeaders)
                        {
                            const std::string& key = request.first;
                            const std::string& value = request.second;
                            connection.SetRequestProperty(key, value);
                        }
                        m_requestHeaders.clear();

                        // if this a POST request
                        if (m_method == UrlMethod::Post)
                        {
                            ((HttpURLConnection)connection).SetRequestMethod("POST");
                            connection.SetDoOutput(true);

                            // need to manually set the content length of the request body
                            size_t numBytes = m_requestBody.size();
                            connection.SetRequestProperty("Content-Length", std::to_string(numBytes));

                            throwIfCancelled();
                            OutputStream outputStream{connection.GetOutputStream()};
                            throwIfCancelled();
                            OutputStreamWriter writer{outputStream};
                            writer.Write(m_requestBody);
                            writer.Close();
                        }

                        throwIfCancelled();
                        connection.Connect();
                        // disconnect() is a no-op until HttpURLConnection creates its transport.
                        // Repeat a cancellation requested during setup now that Connect() has done so.
                        throwIfCancelled();
                        if (isHttpConnection)
                        {
                            m_statusCode = static_cast<UrlStatusCode>(((HttpURLConnection)connection).GetResponseCode());
                        }
                        else
                        {
                            m_statusCode = UrlStatusCode::Ok;
                        }

                        for (int n = 0;; ++n)
                        {
                            String key = connection.GetHeaderFieldKey(n);
                            String value = connection.GetHeaderField(n);
                            if ((jstring)key == nullptr || (jstring)value == nullptr)
                            {
                                break;
                            }

                            std::string lowerCaseKey = key;
                            ToLower(lowerCaseKey);

                            m_headers.insert({lowerCaseKey, value});
                        }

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
                                // TODO: use the charset from the content type?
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
                    }
                }
                catch (const Throwable&)
                {
                    // getInputStream() throws for a 4xx or 5xx status, which is still a completed response. Any
                    // other Java exception is a client side error, including a connection that drops after the
                    // status and headers arrived, so discard them to report a status code of 0.
                    if (static_cast<int>(m_statusCode) < 400)
                    {
                        ResetForOpen();
                        m_responseBuffer.clear();
                    }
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
