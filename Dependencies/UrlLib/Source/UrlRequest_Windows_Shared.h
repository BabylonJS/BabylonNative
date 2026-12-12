#include "UrlRequest_Base.h"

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
        arcana::task<void, std::exception_ptr> LoadHttpAsync()
        {
            Web::Http::HttpRequestMessage requestMessage;
            requestMessage.RequestUri(m_uri);
            requestMessage.Method(ConvertHttpMethod(m_method));

            std::string contentType;

            for (auto request : m_requestHeaders)
            {
                // content type needs to be set separately
                if (request.first == "Content-Type")
                {
                    contentType = request.second;
                }
                else
                {
                    requestMessage.Headers().Append(winrt::to_hstring(request.first), winrt::to_hstring(request.second));
                }
            }

            m_requestHeaders.clear();

            // check the method
            if (m_method == UrlMethod::Post)
            {
                // if post, set the content type
                requestMessage.Content(Web::Http::HttpStringContent(
                    winrt::to_hstring(m_requestBody),
                    winrt::Windows::Storage::Streams::UnicodeEncoding::Utf8,
                    winrt::to_hstring(contentType))
                );
            }

            // Bypass reads from the WinINet cache: bodies of cache-served responses are
            // retained in process memory after the response is released, so repeated
            // loads of the same URL grow memory without bound.
            Web::Http::Filters::HttpBaseProtocolFilter filter;
            filter.CacheControl().ReadBehavior(Web::Http::Filters::HttpCacheReadBehavior::NoCache);
            Web::Http::HttpClient client{filter};
            auto sendOperation = client.SendRequestAsync(requestMessage);

            // The continuations below are guarded by m_cancellationSource, but that alone does not stop
            // the in-flight WinRT operation, so Abort() would otherwise wait for the transport's own
            // timeout. Cancelling the operation completes it with AsyncStatus::Canceled, which
            // surfaces as an error. emplace releases the previous send's listener.
            m_sendCancellationTicket.emplace(m_cancellationSource.add_listener([sendOperation]() {
                sendOperation.Cancel();
            }));

            return arcana::create_task<std::exception_ptr>(sendOperation)
                .then(arcana::inline_scheduler, m_cancellationSource, [this](Web::Http::HttpResponseMessage responseMessage)
                {
                    m_statusCode = static_cast<UrlStatusCode>(responseMessage.StatusCode());
                    m_statusText = winrt::to_string(responseMessage.ReasonPhrase());
                    if (!responseMessage.IsSuccessStatusCode())
                    {
                        return arcana::task_from_result<std::exception_ptr>();
                    }

                    m_responseUrl = winrt::to_string(responseMessage.RequestMessage().RequestUri().RawUri());

                    for (auto&& iter : responseMessage.Headers())
                    {
                        m_headers.insert(std::make_pair(winrt::to_string(iter.Key()), winrt::to_string(iter.Value())));
                    }
                    // process the content type response header
                    std::string contentTypeValue = winrt::to_string(responseMessage.Content().Headers().ContentType().ToString());
                    std::string contentTypeKey = "content-type";
                    m_headers.insert(std::make_pair(contentTypeKey, contentTypeValue));

                    switch (m_responseType)
                    {
                        case UrlResponseType::String:
                        {
                            return arcana::create_task<std::exception_ptr>(responseMessage.Content().ReadAsStringAsync())
                                .then(arcana::inline_scheduler, m_cancellationSource, [this](winrt::hstring string)
                                {
                                    m_responseString = winrt::to_string(string);
                                    // This backend normalizes any successful (2xx) response to Ok once the
                                    // body has been read. Clear the wire phrase so StatusText() stays
                                    // consistent with the normalized status code (falls back to "OK").
                                    m_statusCode = UrlStatusCode::Ok;
                                    m_statusText.clear();
                                });
                        }
                        case UrlResponseType::Buffer:
                        {
                            return arcana::create_task<std::exception_ptr>(responseMessage.Content().ReadAsBufferAsync())
                                .then(arcana::inline_scheduler, m_cancellationSource, [this](Storage::Streams::IBuffer buffer)
                                {
                                    m_responseBuffer = std::move(buffer);
                                    // See the String case: keep StatusText() consistent with the
                                    // status code that this backend normalizes to Ok on success.
                                    m_statusCode = UrlStatusCode::Ok;
                                    m_statusText.clear();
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

        Storage::Streams::IBuffer m_responseBuffer{};
        Foundation::Uri m_uri{nullptr};
        std::optional<arcana::cancellation::ticket> m_sendCancellationTicket{};
    };
}
