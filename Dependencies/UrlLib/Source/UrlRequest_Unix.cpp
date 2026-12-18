#include "UrlRequest_Base.h"

#include <curl/curl.h>
#include <unistd.h>
#include <array>
#include <cstring>
#include <filesystem>
#include <cassert>
#include <sstream>
#include <thread>

namespace
{
    void curl_check(CURLcode code)
    {
        if (code != CURLE_OK)
        {
            throw std::runtime_error{(std::stringstream{} << "CURL call failed with code (" << code << ")").str()};
        }
    }

    // Stable symbolic names for the CURLcodes most likely to be diagnostic in the field.
    // Restricted to constants that have existed in libcurl for a long time so this compiles
    // against older system curl headers; anything else gets a synthesized "CURLE_<n>" token.
    std::string curl_error_symbol(CURLcode code)
    {
        switch (code)
        {
            case CURLE_UNSUPPORTED_PROTOCOL: return "CURLE_UNSUPPORTED_PROTOCOL";
            case CURLE_URL_MALFORMAT: return "CURLE_URL_MALFORMAT";
            case CURLE_COULDNT_RESOLVE_PROXY: return "CURLE_COULDNT_RESOLVE_PROXY";
            case CURLE_COULDNT_RESOLVE_HOST: return "CURLE_COULDNT_RESOLVE_HOST";
            case CURLE_COULDNT_CONNECT: return "CURLE_COULDNT_CONNECT";
            case CURLE_REMOTE_ACCESS_DENIED: return "CURLE_REMOTE_ACCESS_DENIED";
            case CURLE_PARTIAL_FILE: return "CURLE_PARTIAL_FILE";
            case CURLE_HTTP_RETURNED_ERROR: return "CURLE_HTTP_RETURNED_ERROR";
            case CURLE_WRITE_ERROR: return "CURLE_WRITE_ERROR";
            case CURLE_UPLOAD_FAILED: return "CURLE_UPLOAD_FAILED";
            case CURLE_READ_ERROR: return "CURLE_READ_ERROR";
            case CURLE_OUT_OF_MEMORY: return "CURLE_OUT_OF_MEMORY";
            case CURLE_OPERATION_TIMEDOUT: return "CURLE_OPERATION_TIMEDOUT";
            case CURLE_RANGE_ERROR: return "CURLE_RANGE_ERROR";
            case CURLE_HTTP_POST_ERROR: return "CURLE_HTTP_POST_ERROR";
            case CURLE_SSL_CONNECT_ERROR: return "CURLE_SSL_CONNECT_ERROR";
            case CURLE_BAD_DOWNLOAD_RESUME: return "CURLE_BAD_DOWNLOAD_RESUME";
            case CURLE_FILE_COULDNT_READ_FILE: return "CURLE_FILE_COULDNT_READ_FILE";
            case CURLE_TOO_MANY_REDIRECTS: return "CURLE_TOO_MANY_REDIRECTS";
            case CURLE_GOT_NOTHING: return "CURLE_GOT_NOTHING";
            case CURLE_SEND_ERROR: return "CURLE_SEND_ERROR";
            case CURLE_RECV_ERROR: return "CURLE_RECV_ERROR";
            case CURLE_SSL_CERTPROBLEM: return "CURLE_SSL_CERTPROBLEM";
            case CURLE_SSL_CIPHER: return "CURLE_SSL_CIPHER";
            case CURLE_PEER_FAILED_VERIFICATION: return "CURLE_PEER_FAILED_VERIFICATION";
            case CURLE_BAD_CONTENT_ENCODING: return "CURLE_BAD_CONTENT_ENCODING";
            case CURLE_SSL_CACERT_BADFILE: return "CURLE_SSL_CACERT_BADFILE";
            case CURLE_REMOTE_FILE_NOT_FOUND: return "CURLE_REMOTE_FILE_NOT_FOUND";
            case CURLE_ABORTED_BY_CALLBACK: return "CURLE_ABORTED_BY_CALLBACK";
            default: return "CURLE_" + std::to_string(static_cast<int>(code));
        }
    }

    void curl_check(CURLUcode code)
    {
        if (code != CURLUE_OK)
        {
            throw std::runtime_error{(std::stringstream{} << "CURLU call failed with code (" << code << ")").str()};
        }
    }
}

namespace UrlLib
{
    class UrlRequest::Impl : public ImplBase
    {
    public:
        ~Impl()
        {
            Cleanup();
        }

        void Open(UrlMethod method, const std::string& url)
        {
            Cleanup();

            ResetForOpen();
            m_responseBuffer.clear();

            m_method = method;

            if (m_method == UrlMethod::Post)
            {
                // TODO: Implement POST
                throw std::runtime_error{"Not implemented"};
            }

            m_curl = curl_easy_init();
            if (m_curl)
            {
                m_curlu = curl_url();
                if (!m_curlu)
                {
                    throw std::runtime_error{"Out of memory"};
                }

                CURLUcode rc = curl_url_set(m_curlu, CURLUPART_URL, url.data(), CURLU_URLENCODE | CURLU_NON_SUPPORT_SCHEME | CURLU_ALLOW_SPACE);
                if (rc != CURLUE_OK)
                {
                    throw std::runtime_error{"Unable to build URL"};
                }

                char* scheme{};
                auto schemeScope = gsl::finally([&scheme] { curl_free(scheme); });
                if (curl_url_get(m_curlu, CURLUPART_SCHEME, &scheme, 0) == CURLUE_OK)
                {
                    if (std::strcmp(scheme, "app") == 0)
                    {
                        curl_check(curl_url_set(m_curlu, CURLUPART_SCHEME, "file", 0));

                        char exe[1024];
                        int ret = readlink("/proc/self/exe", exe, std::size(exe) - 1);
                        if (ret == -1)
                        {
                            throw std::runtime_error{"Unable to get executable location"};
                        }
                        exe[ret] = 0;

                        char* host{};
                        auto hostScope = gsl::finally([&host] { curl_free(host); });
                        curl_check(curl_url_get(m_curlu, CURLUPART_HOST, &host, 0));

                        char* path{};
                        auto pathScope = gsl::finally([&path] { curl_free(path); });
                        curl_check(curl_url_get(m_curlu, CURLUPART_PATH, &path, 0));

                        auto newPath = std::filesystem::path{exe}.parent_path() / host / (path + 1);
                        curl_check(curl_url_set(m_curlu, CURLUPART_PATH, reinterpret_cast<const char*>(newPath.generic_u8string().data()), 0));

                        m_file = true;
                    }
                    else if (std::strcmp(scheme, "file") == 0)
                    {
                        m_file = true;
                    }
                }

                curl_check(curl_easy_setopt(m_curl, CURLOPT_CURLU, m_curlu));
                curl_check(curl_easy_setopt(m_curl, CURLOPT_HEADERDATA, this));
                curl_check(curl_easy_setopt(m_curl, CURLOPT_HEADERFUNCTION, HeaderCallback));
                curl_check(curl_easy_setopt(m_curl, CURLOPT_FOLLOWLOCATION, 1L));
                curl_check(curl_easy_setopt(m_curl, CURLOPT_MAXREDIRS, static_cast<long>(Http::MaxRedirects)));
                // Request-specific failure detail (host/port/path specifics) lands here during
                // the transfer; see the error handling in PerformAsync.
                curl_check(curl_easy_setopt(m_curl, CURLOPT_ERRORBUFFER, m_curlErrorBuffer.data()));

#if defined(URLLIB_ATTEMPT_HTTP3)
                // Attempt HTTP/3 first on https and let libcurl fall back to HTTP/2 or 1.1. Checked
                // at run time so one binary follows the system curl: the fallback exists from
                // 8.0.0 (earlier versions treat CURL_HTTP_VERSION_3 as HTTP/3 or fail), and only
                // builds with a QUIC backend report CURL_VERSION_HTTP3.
                if (scheme != nullptr && std::strcmp(scheme, "https") == 0)
                {
                    const curl_version_info_data* versionInfo{curl_version_info(CURLVERSION_NOW)};
                    if ((versionInfo->features & CURL_VERSION_HTTP3) != 0 && versionInfo->version_num >= 0x080000)
                    {
                        curl_check(curl_easy_setopt(m_curl, CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_3)));
                    }
                }
#endif
            }
        }

        arcana::task<void, std::exception_ptr> SendAsync()
        {
            switch (m_responseType)
            {
                case UrlResponseType::String:
                {
                    return PerformAsync(m_responseString);
                }
                case UrlResponseType::Buffer:
                {
                    return PerformAsync(m_responseBuffer);
                }
            }

            throw std::runtime_error{"Invalid response type"};
        }

        gsl::span<const std::byte> ResponseBuffer() const
        {
            return m_responseBuffer;
        }

    private:
        void Cleanup()
        {
            if (m_thread.has_value())
            {
                // A completion handler can hold the last reference to the request, so the request
                // can be destroyed on its own worker thread. The worker doesn't touch `this` after
                // completing the task, so let it finish on its own instead of joining itself.
                if (m_thread->get_id() == std::this_thread::get_id())
                {
                    m_thread->detach();
                }
                else
                {
                    m_thread->join();
                }
                m_thread = {};
            }

            if (m_curlu)
            {
                curl_url_cleanup(m_curlu);
                m_curlu = nullptr;
            }

            if (m_curl)
            {
                curl_easy_cleanup(m_curl);
                m_curl = nullptr;
            }
        }

        static void Append(std::string& string, char* buffer, size_t nitems)
        {
            string.insert(string.end(), buffer, buffer + nitems);
        }

        static void Append(std::vector<std::byte>& byteVector, char* buffer, size_t nitems)
        {
            auto bytes = reinterpret_cast<std::byte*>(buffer);
            byteVector.insert(byteVector.end(), bytes, bytes + nitems);   
        }

        // Drives the transfer through the libcurl *multi* interface rather than curl_easy_perform so
        // that Abort() is observed promptly. curl_easy_perform blocks in an internal poll that, when
        // a peer accepts the connection but sends nothing, can wait indefinitely without invoking any
        // callback -- so a cancelled request would hang until the peer or OS gave up. Polling with a
        // bounded timeout lets the loop re-check m_cancellationSource between waits, bounding abort
        // latency to ~kPollTimeoutMs regardless of peer activity. Runs on the worker thread.
        CURLcode PerformWithCancellation()
        {
            CURLM* multi = curl_multi_init();
            if (multi == nullptr)
            {
                return CURLE_OUT_OF_MEMORY;
            }
            auto multiScope = gsl::finally([this, multi] {
                curl_multi_remove_handle(multi, m_curl);
                curl_multi_cleanup(multi);
            });

            if (curl_multi_add_handle(multi, m_curl) != CURLM_OK)
            {
                return CURLE_FAILED_INIT;
            }

            constexpr int kPollTimeoutMs = 100;
            int runningHandles = 0;
            do
            {
                if (m_cancellationSource.cancelled())
                {
                    return CURLE_ABORTED_BY_CALLBACK;
                }

                if (curl_multi_perform(multi, &runningHandles) != CURLM_OK)
                {
                    return CURLE_RECV_ERROR;
                }

                // Wait for socket activity but wake at least every kPollTimeoutMs so the cancellation
                // check above runs even when the peer is idle (curl_multi_poll waits the full timeout
                // even when there are no fds, so this never busy-loops during DNS resolution).
                if (runningHandles != 0 && curl_multi_poll(multi, nullptr, 0, kPollTimeoutMs, nullptr) != CURLM_OK)
                {
                    return CURLE_RECV_ERROR;
                }
            } while (runningHandles != 0);

            // The transfer finished; surface the per-easy-handle result code.
            CURLcode result = CURLE_OK;
            int messagesInQueue = 0;
            while (CURLMsg* message = curl_multi_info_read(multi, &messagesInQueue))
            {
                if (message->msg == CURLMSG_DONE && message->easy_handle == m_curl)
                {
                    result = message->data.result;
                }
            }
            return result;
        }

        template<typename DataT>
        arcana::task<void, std::exception_ptr> PerformAsync(DataT& data)
        {
            data.clear();

            curl_write_callback callback = [](char* buffer, size_t /*size*/, size_t nitems, void* userData) {
                auto& data = *static_cast<DataT*>(userData);
                Append(data, buffer, nitems);
                return nitems;
            };

            curl_check(curl_easy_setopt(m_curl, CURLOPT_WRITEFUNCTION, callback));
            curl_check(curl_easy_setopt(m_curl, CURLOPT_WRITEDATA, &data));

            arcana::task_completion_source<void, std::exception_ptr> taskCompletionSource{};

            m_thread.emplace([this, taskCompletionSource]() mutable
            {
                m_curlErrorBuffer[0] = '\0';
                const CURLcode performResult = PerformWithCancellation();
                if (performResult != CURLE_OK)
                {
                    // Retain the default status code of 0 to indicate a client side error,
                    // matching the convention of UrlRequest_UWP.cpp's catch(winrt::hresult_error)
                    // and UrlRequest_Apple.mm's error branch -- but record what actually went
                    // wrong so consumers can surface it. Prefer libcurl's per-request
                    // CURLOPT_ERRORBUFFER detail (it includes host/port/path specifics, e.g.
                    // "Failed to connect to 127.0.0.1 port 47651 ...") over the generic
                    // curl_easy_strerror text.
                    const char* detail = m_curlErrorBuffer[0] != '\0' ? m_curlErrorBuffer.data() : curl_easy_strerror(performResult);
                    SetError("curl", curl_error_symbol(performResult), static_cast<int32_t>(performResult), detail);
                }
                else
                {
                    try
                    {
                        long codep{};
                        curl_check(curl_easy_getinfo(m_curl, CURLINFO_RESPONSE_CODE, &codep));
                        if (codep == 0 && m_file)
                        {
                            // File scheme always returns 0
                            m_statusCode = UrlStatusCode::Ok;
                        }
                        else
                        {
                            m_statusCode = static_cast<UrlStatusCode>(codep);

                            // The URL of the final response of a redirect chain. Local file
                            // responses keep the URL the request was opened with (app:// maps to
                            // a path next to the executable here).
                            char* effectiveUrl{};
                            if (!m_file && curl_easy_getinfo(m_curl, CURLINFO_EFFECTIVE_URL, &effectiveUrl) == CURLE_OK && effectiveUrl != nullptr)
                            {
                                m_responseUrl = effectiveUrl;
                            }

                            long redirectCount{};
                            if (curl_easy_getinfo(m_curl, CURLINFO_REDIRECT_COUNT, &redirectCount) == CURLE_OK)
                            {
                                m_redirected = redirectCount > 0;
                            }
                        }
                    }
                    catch (const std::exception& e)
                    {
                        // Keep status 0 and record why. Without this catch the exception would
                        // escape this std::thread and call std::terminate. "GetInfoFailed" is not
                        // a real CURLcode, so it deliberately omits the "CURLE_" prefix to avoid
                        // implying libcurl produced this code.
                        SetError("curl", "GetInfoFailed", -1, e.what());
                    }
                }

                taskCompletionSource.complete();
            });

            return taskCompletionSource.as_task();
        }

        static size_t HeaderCallback(char* buffer, size_t size, size_t nitems, void* userdata)
        {
            // libcurl passes the header bytes as `size` chunks of `nitems`; the valid length is
            // their product. (curl currently always uses size == 1 for headers, but don't rely on it.)
            const size_t length = size * nitems;
            if (length > 0)
            {
                char* bufferEnd = buffer + length;

                // Status line: "HTTP/<version> <code>[ <reason>]\r\n". HTTP/1.x carries a reason
                // phrase; HTTP/2+ has none. curl delivers a status line and a set of headers for
                // every response in the chain (each redirect hop, a 100 Continue), so start over
                // on each one and let the final response win.
                const Http::StatusLine statusLine{Http::ParseStatusLine({buffer, length})};
                if (statusLine.majorVersion != 0)
                {
                    auto& impl = *static_cast<Impl*>(userdata);
                    impl.m_headers.clear();
                    impl.m_reasonPhrase = statusLine.reasonPhrase;
                    impl.m_statusText.assign(statusLine.phrase);

                    return nitems * size;
                }

                char* keyStart = buffer;
                char* keyEnd = keyStart;
                for (; keyEnd < bufferEnd; ++keyEnd)
                {
                    if (*keyEnd == ':')
                    {
                        break;
                    }
                }

                if (keyEnd != bufferEnd)
                {
                    char* valueStart = keyEnd + 1;
                    for (; valueStart < bufferEnd; ++valueStart)
                    {
                        if (*valueStart != ' ' && *valueStart != '\t')
                        {
                            break;
                        }
                    }

                    char* valueEnd = bufferEnd;
                    for (; valueEnd - 1 >= valueStart; --valueEnd)
                    {
                        auto ch = *(valueEnd - 1);
                        if (ch != '\r' && ch != '\n' && ch != ' ' && ch != '\t')
                        {
                            break;
                        }
                    }

                    // Names are stored lower-cased and the values of a repeated name are combined.
                    const std::string_view key{keyStart, static_cast<size_t>(keyEnd - keyStart)};
                    const std::string_view value{valueStart, static_cast<size_t>(valueEnd - valueStart)};
                    static_cast<Impl*>(userdata)->AddResponseHeader(key, value);
                }
            }

            return nitems * size;
        }

        std::vector<std::byte> m_responseBuffer{};
        CURL* m_curl{};
        CURLU* m_curlu{};
        bool m_file{};
        std::array<char, CURL_ERROR_SIZE> m_curlErrorBuffer{};
        std::optional<std::thread> m_thread{};
    };
}

#include "UrlRequest_Shared.h"
