#include "UrlRequest_Base.h"

#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <Unknwn.h>
#include <PathCch.h>
#include <arcana/threading/task_conversions.h>
#include <arcana/threading/task_schedulers.h>
#include <robuffer.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Web.Http.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Web.Http.Headers.h>
#include <winrt/Windows.Web.Http.Filters.h>
#include <winapifamily.h>

namespace UrlLib
{
    using namespace winrt::Windows;

    namespace
    {
        Web::Http::HttpMethod ConvertHttpMethod(UrlMethod method)
        {
            switch (method)
            {
                case UrlMethod::Get:
                    return Web::Http::HttpMethod::Get();
                case UrlMethod::Post:
                    return Web::Http::HttpMethod::Post();
                default:
                    throw std::runtime_error("Unsupported method");
            }
        }

        winrt::hstring GetInstalledLocation();

        std::wstring GetLocalPath(Foundation::Uri url)
        {
            std::wstring path{std::wstring_view{Foundation::Uri::UnescapeComponent(url.Path())}.substr(1)};
            std::replace(path.begin(), path.end(), '/', '\\');
            return std::move(path);
        }
    }

    class UrlRequest::Impl : public ImplBase
    {
    public:
        void Open(UrlMethod method, const std::string& url)
        {
            ResetForOpen();
            m_responseBuffer = nullptr;
#if WINAPI_FAMILY_PARTITION(WINAPI_PARTITION_DESKTOP)
            m_fileResponseBuffer.clear();
#endif

            m_method = method;
            try
            {
                m_uri = Foundation::Uri{winrt::to_hstring(url)};
            }
            catch (const winrt::hresult_error& error)
            {
                // Foundation::Uri rejects some inputs (e.g. malformed or unsupported URLs)
                // by throwing a WinRT hresult_error, which is not a std::exception. Rethrow
                // as std::runtime_error so callers (e.g. the XMLHttpRequest polyfill) surface
                // the real reason instead of a generic "Unknown error opening URL".
                std::ostringstream message;
                message << "Unable to open URL '" << url << "': " << winrt::to_string(error.message())
                        << " (HRESULT 0x" << std::hex << std::uppercase << static_cast<uint32_t>(error.code()) << ")";
                throw std::runtime_error{message.str()};
            }
        }

        arcana::task<void, std::exception_ptr> SendAsync();

        gsl::span<const std::byte> ResponseBuffer() const;

    private:
        struct HttpRedirectState
        {
            HttpRedirectState(
                Web::Http::HttpClient client,
                UrlMethod method,
                std::string body,
                std::unordered_map<std::string, std::string> headers)
                : client{std::move(client)}
                , method{method}
                , body{std::move(body)}
                , headers{std::move(headers)}
            {
            }

            Web::Http::HttpClient client;
            UrlMethod method;
            std::string body;
            std::unordered_map<std::string, std::string> headers;
            bool redirected{false};
        };

        arcana::task<void, std::exception_ptr> LoadHttpAsync()
        {
            // Bypass reads from the WinINet cache: bodies of cache-served responses are
            // retained in process memory after the response is released, so repeated
            // loads of the same URL grow memory without bound.
            // Disable automatic redirects so Redirected() tracks actual redirect hops
            // (including A -> B -> A cycles whose final URL equals the original URL).
            Web::Http::Filters::HttpBaseProtocolFilter filter;
            filter.CacheControl().ReadBehavior(Web::Http::Filters::HttpCacheReadBehavior::NoCache);
            filter.AllowAutoRedirect(false);

            auto state = std::make_shared<HttpRedirectState>(
                Web::Http::HttpClient{filter},
                m_method,
                m_requestBody,
                std::move(m_requestHeaders));
            m_requestHeaders.clear();

            return SendHttpHopAsync(std::move(state), m_uri, 0);
        }

        arcana::task<void, std::exception_ptr> SendHttpHopAsync(std::shared_ptr<HttpRedirectState> state, Foundation::Uri uri, int redirectCount)
        {
            Web::Http::HttpRequestMessage requestMessage;
            requestMessage.RequestUri(uri);
            requestMessage.Method(ConvertHttpMethod(state->method));

            std::string contentType;
            for (const auto& requestHeader : state->headers)
            {
                // content type needs to be set separately
                if (Http::ToLower(requestHeader.first) == "content-type")
                {
                    contentType = requestHeader.second;
                }
                else
                {
                    requestMessage.Headers().Append(winrt::to_hstring(requestHeader.first), winrt::to_hstring(requestHeader.second));
                }
            }

            // check the method
            if (state->method == UrlMethod::Post)
            {
                // if post, set the content type
                requestMessage.Content(Web::Http::HttpStringContent(
                    winrt::to_hstring(state->body),
                    winrt::Windows::Storage::Streams::UnicodeEncoding::Utf8,
                    winrt::to_hstring(contentType))
                );
            }

            auto sendOperation = state->client.SendRequestAsync(requestMessage);

            // The continuations below are guarded by m_cancellationSource, but that alone does not stop
            // the in-flight WinRT operation, so Abort() would otherwise wait for the transport's own
            // timeout. Cancelling the operation completes it with AsyncStatus::Canceled, which
            // surfaces as an error. The listener reaches the operation through a holder that is
            // cleared once the send finishes, so a long-lived request does not keep the completed
            // operation (and the response it buffers) alive. emplace releases the previous hop's or
            // send's listener.
            auto pendingSend = std::make_shared<PendingSend>(sendOperation);
            m_sendCancellationTicket.emplace(m_cancellationSource.add_listener([pendingSend]() {
                pendingSend->Cancel();
            }));

            return arcana::create_task<std::exception_ptr>(sendOperation)
                .then(arcana::inline_scheduler, arcana::cancellation::none(), [pendingSend](const arcana::expected<Web::Http::HttpResponseMessage, std::exception_ptr>& result)
                {
                    pendingSend->Release();
                    return result;
                })
                .then(arcana::inline_scheduler, m_cancellationSource, [this, state, uri, redirectCount](Web::Http::HttpResponseMessage responseMessage) -> arcana::task<void, std::exception_ptr>
                {
                    const int statusCode = static_cast<int>(responseMessage.StatusCode());
                    if (Http::IsRedirectStatus(statusCode))
                    {
                        std::optional<std::string> locationValue{};
                        for (auto&& iter : responseMessage.Headers())
                        {
                            if (Http::ToLower(winrt::to_string(iter.Key())) == "location")
                            {
                                locationValue = winrt::to_string(iter.Value());
                                break;
                            }
                        }

                        if (locationValue.has_value())
                        {
                            if (redirectCount >= Http::MaxRedirects)
                            {
                                // Exceeded redirect limit: retain status 0 (network error).
                                return arcana::task_from_result<std::exception_ptr>();
                            }

                            const std::string previousUrl = winrt::to_string(uri.RawUri());
                            const std::string trimmedLocation{Http::TrimOws(*locationValue)};
                            Foundation::Uri nextUri{nullptr};
                            if (trimmedLocation.empty())
                            {
                                // RFC 9110 section 15.4 / RFC 3986 section 5.2.2: a present-but-empty
                                // Location header resolves to the current request URL (without fragment),
                                // e.g. POST -> 303 (Location: ) -> GET.
                                const std::string_view withoutFragment = Http::WithoutFragment(previousUrl);
                                nextUri = withoutFragment.size() == previousUrl.size()
                                    ? uri
                                    : Foundation::Uri{winrt::to_hstring(std::string{withoutFragment})};
                            }
                            else
                            {
                                const std::string locationScheme = Http::SchemeOf(trimmedLocation);
                                if (!locationScheme.empty() && locationScheme != "http" && locationScheme != "https")
                                {
                                    // Reject redirects to non-HTTP(S) schemes such as file://.
                                    return arcana::task_from_result<std::exception_ptr>();
                                }

                                try
                                {
                                    nextUri = locationScheme.empty()
                                        ? uri.CombineUri(winrt::to_hstring(trimmedLocation))
                                        : Foundation::Uri{winrt::to_hstring(trimmedLocation)};
                                }
                                catch (const winrt::hresult_error&)
                                {
                                    return arcana::task_from_result<std::exception_ptr>();
                                }
                            }

                            const std::string resolvedScheme = Http::ToLower(winrt::to_string(nextUri.SchemeName()));
                            if (resolvedScheme != "http" && resolvedScheme != "https")
                            {
                                return arcana::task_from_result<std::exception_ptr>();
                            }

                            const std::string nextUrl = winrt::to_string(nextUri.RawUri());
                            if (!Http::SameOrigin(previousUrl, nextUrl))
                            {
                                Http::StripCrossOriginRequestHeaders(state->headers);
                            }

                            if ((statusCode == 301 || statusCode == 302) && state->method == UrlMethod::Post)
                            {
                                state->method = UrlMethod::Get;
                                state->body.clear();
                                Http::EraseHeaderCaseInsensitive(state->headers, "content-type");
                            }
                            else if (statusCode == 303 && state->method != UrlMethod::Get)
                            {
                                state->method = UrlMethod::Get;
                                state->body.clear();
                                Http::EraseHeaderCaseInsensitive(state->headers, "content-type");
                            }

                            state->redirected = true;
                            return SendHttpHopAsync(state, nextUri, redirectCount + 1);
                        }
                    }

                    m_statusCode = static_cast<UrlStatusCode>(statusCode);
                    m_statusText = winrt::to_string(responseMessage.ReasonPhrase());

                    // An HTTP/1.x status line carries the reason phrase; HTTP/2 and later have none.
                    switch (responseMessage.Version())
                    {
                        case Web::Http::HttpVersion::Http10:
                        case Web::Http::HttpVersion::Http11:
                            m_reasonPhrase = Http::ReasonPhrase::OnWire;
                            break;
                        case Web::Http::HttpVersion::None:
                            break;
                        default:
                            m_reasonPhrase = Http::ReasonPhrase::None;
                            break;
                    }

                    // The URL of the final response of a redirect chain.
                    m_responseUrl = winrt::to_string(responseMessage.RequestMessage().RequestUri().RawUri());
                    m_redirected = state->redirected;

                    for (auto&& iter : responseMessage.Headers())
                    {
                        AddResponseHeader(winrt::to_string(iter.Key()), winrt::to_string(iter.Value()));
                    }
                    // WinRT keeps the content headers (Content-Type, Content-Length, Content-Encoding,
                    // ...) in a collection of their own, apart from the other response headers.
                    if (const auto content = responseMessage.Content())
                    {
                        for (auto&& iter : content.Headers())
                        {
                            AddResponseHeader(winrt::to_string(iter.Key()), winrt::to_string(iter.Value()));
                        }
                    }

                    if (!responseMessage.IsSuccessStatusCode())
                    {
                        return arcana::task_from_result<std::exception_ptr>();
                    }

                    switch (m_responseType)
                    {
                        case UrlResponseType::String:
                        {
                            return arcana::create_task<std::exception_ptr>(responseMessage.Content().ReadAsStringAsync())
                                .then(arcana::inline_scheduler, m_cancellationSource, [this](winrt::hstring string)
                                {
                                    m_responseString = winrt::to_string(string);
                                });
                        }
                        case UrlResponseType::Buffer:
                        {
                            return arcana::create_task<std::exception_ptr>(responseMessage.Content().ReadAsBufferAsync())
                                .then(arcana::inline_scheduler, m_cancellationSource, [this](Storage::Streams::IBuffer buffer)
                                {
                                    m_responseBuffer = std::move(buffer);
                                });
                        }
                        default:
                        {
                            throw std::runtime_error{"Invalid response type"};
                        }
                    }
                });
        }

#if !WINAPI_FAMILY_PARTITION(WINAPI_PARTITION_DESKTOP)
        arcana::task<void, std::exception_ptr> LoadFileAsync(Storage::StorageFile file);
#else
        arcana::task<void, std::exception_ptr> LoadFileAsync(const std::wstring& path);

        std::vector<std::byte> m_fileResponseBuffer;
#endif

        // Shared between the Abort() listener and the send's completion, which can run on different
        // threads. Cancel() calls into WinRT outside the lock because cancelling can complete the
        // operation (and so call Release()) synchronously.
        class PendingSend
        {
        public:
            using Operation = Foundation::IAsyncOperationWithProgress<Web::Http::HttpResponseMessage, Web::Http::HttpProgress>;

            explicit PendingSend(Operation operation)
                : m_operation{std::move(operation)}
            {
            }

            void Cancel()
            {
                Operation operation{nullptr};
                {
                    std::lock_guard<std::mutex> lock{m_mutex};
                    operation = m_operation;
                }

                if (operation)
                {
                    operation.Cancel();
                }
            }

            void Release()
            {
                std::lock_guard<std::mutex> lock{m_mutex};
                m_operation = nullptr;
            }

        private:
            std::mutex m_mutex{};
            Operation m_operation{nullptr};
        };

        Storage::Streams::IBuffer m_responseBuffer{};
        Foundation::Uri m_uri{nullptr};
        std::optional<arcana::cancellation::ticket> m_sendCancellationTicket{};
    };
}
