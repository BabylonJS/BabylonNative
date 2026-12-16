#if !__has_feature(objc_arc)
#error "ARC is off"
#endif

#include "UrlRequest_Base.h"

#import <Foundation/Foundation.h>

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace
{
    // Safely convert an NSString* to std::string. [nil UTF8String] (and, rarely, a UTF-8
    // encoding failure) yields a null pointer, and std::string{nullptr} is undefined
    // behavior, so fall back to an empty string.
    std::string ToStdString(NSString* string)
    {
        const char* utf8{[string UTF8String]};
        return utf8 != nullptr ? std::string{utf8} : std::string{};
    }

    struct AppleTaskMetadata
    {
        std::mutex mutex{};
        // The ALPN name of the last transaction ("http/1.1", "h2", "h3"), or empty when unknown.
        std::string networkProtocolName{};
        // True whenever NSURLSession actually followed at least one HTTP redirect for the task.
        bool redirected{false};
    };
}

// Session-level task delegate shared across all requests. Using a session delegate rather than
// NSURLSessionTask.delegate (macOS 12 / iOS 15+) tracks actual HTTP redirects and protocol
// metrics on every supported Apple OS version without falling back to final-URL comparison.
@interface UrlLibSessionDelegate : NSObject <NSURLSessionTaskDelegate>
- (std::shared_ptr<AppleTaskMetadata>)registerMetadataForTaskIdentifier:(NSUInteger)taskIdentifier;
- (void)unregisterMetadataForTaskIdentifier:(NSUInteger)taskIdentifier;
@end

@implementation UrlLibSessionDelegate
{
    std::mutex _mutex;
    std::unordered_map<NSUInteger, std::shared_ptr<AppleTaskMetadata>> _tasks;
}

- (std::shared_ptr<AppleTaskMetadata>)registerMetadataForTaskIdentifier:(NSUInteger)taskIdentifier
{
    auto metadata = std::make_shared<AppleTaskMetadata>();
    std::lock_guard<std::mutex> lock{_mutex};
    _tasks[taskIdentifier] = metadata;
    return metadata;
}

- (void)unregisterMetadataForTaskIdentifier:(NSUInteger)taskIdentifier
{
    std::lock_guard<std::mutex> lock{_mutex};
    _tasks.erase(taskIdentifier);
}

- (std::shared_ptr<AppleTaskMetadata>)metadataForTaskIdentifier:(NSUInteger)taskIdentifier
{
    std::lock_guard<std::mutex> lock{_mutex};
    const auto it = _tasks.find(taskIdentifier);
    return it != _tasks.end() ? it->second : nullptr;
}

- (void)URLSession:(NSURLSession*)session
                          task:(NSURLSessionTask*)task
    willPerformHTTPRedirection:(NSHTTPURLResponse*)response
                    newRequest:(NSURLRequest*)request
             completionHandler:(void (^)(NSURLRequest*))completionHandler
{
    static_cast<void>(session);
    static_cast<void>(response);
    if (const auto metadata = [self metadataForTaskIdentifier:task.taskIdentifier])
    {
        std::lock_guard<std::mutex> lock{metadata->mutex};
        metadata->redirected = true;
    }
    completionHandler(request);
}

- (void)URLSession:(NSURLSession*)session task:(NSURLSessionTask*)task didFinishCollectingMetrics:(NSURLSessionTaskMetrics*)metrics
{
    static_cast<void>(session);
    if (const auto metadata = [self metadataForTaskIdentifier:task.taskIdentifier])
    {
        std::lock_guard<std::mutex> lock{metadata->mutex};
        metadata->networkProtocolName = ToStdString(metrics.transactionMetrics.lastObject.networkProtocolName);
        if (metrics.redirectCount > 0)
        {
            metadata->redirected = true;
        }
    }
}
@end

namespace
{
    struct SharedAppleSession
    {
        NSURLSession* session;
        UrlLibSessionDelegate* delegate;
    };

    const SharedAppleSession& GetSharedSession()
    {
        static const SharedAppleSession shared = []() {
            UrlLibSessionDelegate* delegate = [[UrlLibSessionDelegate alloc] init];
            NSURLSession* session = [NSURLSession sessionWithConfiguration:[NSURLSessionConfiguration defaultSessionConfiguration]
                                                                  delegate:delegate
                                                             delegateQueue:nil];
            return SharedAppleSession{session, delegate};
        }();
        return shared;
    }

    auto URLAllowedCharacterSet = []()
    {
        NSRange range;
        range.location = 0x21;
        range.length = 0x7e - range.location + 1;
        return [NSCharacterSet characterSetWithRange:range];
    }();

    // Stable symbolic names for the NSURLErrorDomain codes most likely to be diagnostic in
    // the field. Anything else gets a synthesized "NSURLError_<n>" token. (The numeric code
    // is always reported alongside, so unmapped codes lose nothing but readability.)
    std::string NSURLErrorSymbol(NSInteger code)
    {
        switch (code)
        {
            case NSURLErrorUnknown: return "NSURLErrorUnknown";
            case NSURLErrorCancelled: return "NSURLErrorCancelled";
            case NSURLErrorBadURL: return "NSURLErrorBadURL";
            case NSURLErrorTimedOut: return "NSURLErrorTimedOut";
            case NSURLErrorUnsupportedURL: return "NSURLErrorUnsupportedURL";
            case NSURLErrorCannotFindHost: return "NSURLErrorCannotFindHost";
            case NSURLErrorCannotConnectToHost: return "NSURLErrorCannotConnectToHost";
            case NSURLErrorNetworkConnectionLost: return "NSURLErrorNetworkConnectionLost";
            case NSURLErrorDNSLookupFailed: return "NSURLErrorDNSLookupFailed";
            case NSURLErrorHTTPTooManyRedirects: return "NSURLErrorHTTPTooManyRedirects";
            case NSURLErrorResourceUnavailable: return "NSURLErrorResourceUnavailable";
            case NSURLErrorNotConnectedToInternet: return "NSURLErrorNotConnectedToInternet";
            case NSURLErrorRedirectToNonExistentLocation: return "NSURLErrorRedirectToNonExistentLocation";
            case NSURLErrorBadServerResponse: return "NSURLErrorBadServerResponse";
            case NSURLErrorUserCancelledAuthentication: return "NSURLErrorUserCancelledAuthentication";
            case NSURLErrorUserAuthenticationRequired: return "NSURLErrorUserAuthenticationRequired";
            case NSURLErrorZeroByteResource: return "NSURLErrorZeroByteResource";
            case NSURLErrorCannotDecodeRawData: return "NSURLErrorCannotDecodeRawData";
            case NSURLErrorCannotDecodeContentData: return "NSURLErrorCannotDecodeContentData";
            case NSURLErrorCannotParseResponse: return "NSURLErrorCannotParseResponse";
            case NSURLErrorAppTransportSecurityRequiresSecureConnection: return "NSURLErrorAppTransportSecurityRequiresSecureConnection";
            case NSURLErrorFileDoesNotExist: return "NSURLErrorFileDoesNotExist";
            case NSURLErrorFileIsDirectory: return "NSURLErrorFileIsDirectory";
            case NSURLErrorNoPermissionsToReadFile: return "NSURLErrorNoPermissionsToReadFile";
            case NSURLErrorDataLengthExceedsMaximum: return "NSURLErrorDataLengthExceedsMaximum";
            case NSURLErrorSecureConnectionFailed: return "NSURLErrorSecureConnectionFailed";
            case NSURLErrorServerCertificateHasBadDate: return "NSURLErrorServerCertificateHasBadDate";
            case NSURLErrorServerCertificateUntrusted: return "NSURLErrorServerCertificateUntrusted";
            case NSURLErrorServerCertificateHasUnknownRoot: return "NSURLErrorServerCertificateHasUnknownRoot";
            case NSURLErrorServerCertificateNotYetValid: return "NSURLErrorServerCertificateNotYetValid";
            case NSURLErrorClientCertificateRejected: return "NSURLErrorClientCertificateRejected";
            case NSURLErrorClientCertificateRequired: return "NSURLErrorClientCertificateRequired";
            case NSURLErrorCannotLoadFromNetwork: return "NSURLErrorCannotLoadFromNetwork";
            default: return "NSURLError_" + std::to_string(static_cast<long>(code));
        }
    }
}

namespace UrlLib
{
    class UrlRequest::Impl : public ImplBase
    {
    public:
        void Open(UrlMethod method, const std::string& url)
        {
            ResetForOpen();
            m_responseBuffer = nil;

            m_method = method;
            m_url = [NSURL URLWithString:[[NSString stringWithUTF8String:url.data()] stringByAddingPercentEncodingWithAllowedCharacters:URLAllowedCharacterSet]];
            if (!m_url || !m_url.scheme)
            {
                throw std::runtime_error{"URL does not have a valid scheme: '" + url + "'"};
            }
            NSString* scheme{m_url.scheme};
            if ([scheme isEqual:@"app"])
            {
                NSString* path = [[NSBundle mainBundle] pathForResource:[m_url.path substringFromIndex:1] ofType:nil];
                if (path == nil)
                {
                    // No bundled resource at this path. Don't throw -- let SendAsync's existing
                    // `if (m_url == nil)` branch complete the task and retain the default status
                    // code of 0 to indicate a client side error. This matches Win32 / UWP / Unix
                    // semantics for missing local files. Record why so ErrorString() consumers
                    // can distinguish a missing bundled asset from a network failure.
                    SetError("urllib", "AppResourceNotFound", 0, "no bundled resource for '" + url + "'");
                    m_url = nil;
                    return;
                }
                m_url = [NSURL fileURLWithPath:path];
            }
        }

        arcana::task<void, std::exception_ptr> SendAsync()
        {
            if (m_url == nil)
            {
                // Complete the task, but retain the default status code of 0 to indicate a client side error.
                return arcana::task_from_result<std::exception_ptr>();
            }
            const auto& sharedSession = GetSharedSession();
            NSURLSession* session{sharedSession.session};
            UrlLibSessionDelegate* sessionDelegate{sharedSession.delegate};
            NSURLRequest* request{[NSURLRequest requestWithURL:m_url]};

            NSMutableURLRequest* mutableRequest{[request mutableCopy]};

            // set header requests
            for (auto requestHeader : m_requestHeaders)
            {
                [mutableRequest setValue:@(requestHeader.second.data()) forHTTPHeaderField:@(requestHeader.first.data())];
            }

            if (m_method == UrlMethod::Post)
            {
                mutableRequest.HTTPMethod = @"POST";
                // set the body
                NSString* stringBody = [NSString stringWithUTF8String:m_requestBody.data()];
                NSData* requestBodyData = [stringBody dataUsingEncoding:NSUTF8StringEncoding];
                mutableRequest.HTTPBody = requestBodyData;
            }

#if defined(URLLIB_ATTEMPT_HTTP3) && ( \
    (defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 110300) || \
    (defined(__IPHONE_OS_VERSION_MAX_ALLOWED) && __IPHONE_OS_VERSION_MAX_ALLOWED >= 140500) || \
    (defined(__TV_OS_VERSION_MAX_ALLOWED) && __TV_OS_VERSION_MAX_ALLOWED >= 140500))
            // Race QUIC against TCP for this request instead of waiting to learn HTTP/3 support
            // from DNS or a previous response. QUIC is TLS-only, so https only (app:// is file://
            // by now). The SDK check keeps the property out of builds against older SDKs, and
            // @available keeps it off older systems.
            if ([m_url.scheme caseInsensitiveCompare:@"https"] == NSOrderedSame)
            {
                if (@available(macOS 11.3, iOS 14.5, tvOS 14.5, *))
                {
                    mutableRequest.assumesHTTP3Capable = YES;
                }
            }
#endif

            request = [mutableRequest copy];

            __block arcana::task_completion_source<void, std::exception_ptr> taskCompletionSource{};
            __block std::shared_ptr<AppleTaskMetadata> taskMetadata{};
            __block NSUInteger taskId{0};

            id completionHandler{^(NSData* data, NSURLResponse* response, NSError* error)
            {
                [sessionDelegate unregisterMetadataForTaskIdentifier:taskId];

                if (error != nil)
                {
                    // Complete the task, but retain the default status code of 0 to indicate a
                    // client side error -- and record what actually went wrong so consumers can
                    // surface it. NSURLErrorDomain codes get stable symbols; other domains pass
                    // through verbatim. One level of NSUnderlyingErrorKey is appended because
                    // that is where CFNetwork/POSIX specifics (e.g. "Connection refused") live.
                    // Note the human-readable detail is localized by the OS; the domain, symbol,
                    // and numeric code are the stable, filterable parts.
                    std::string domain{"nsurl"};
                    std::string symbol;
                    if ([error.domain isEqualToString:NSURLErrorDomain])
                    {
                        symbol = NSURLErrorSymbol(error.code);
                    }
                    else
                    {
                        domain = ToStdString(error.domain);
                        symbol = "NSError_" + std::to_string(static_cast<long>(error.code));
                    }

                    std::string detail{ToStdString([error localizedDescription])};

                    // Walk the underlying-error chain (bounded), appending only levels that carry
                    // a different numeric code, so POSIX-level specifics like "Connection refused"
                    // surface while the kCFErrorDomainCFNetwork echo of the same code (Apple keeps
                    // NSURL and CFNetwork codes aligned) is skipped.
                    NSInteger previousCode = error.code;
                    NSError* underlying = error.userInfo[NSUnderlyingErrorKey];
                    for (int depth = 0; underlying != nil && depth < 3; ++depth)
                    {
                        if (underlying.code != previousCode)
                        {
                            detail += " <- ";
                            detail += ToStdString(underlying.domain);
                            detail += "(" + std::to_string(static_cast<long>(underlying.code)) + "): ";
                            detail += ToStdString([underlying localizedDescription]);
                        }
                        previousCode = underlying.code;
                        underlying = underlying.userInfo[NSUnderlyingErrorKey];
                    }

                    SetError(domain, symbol, static_cast<int32_t>(error.code), detail);
                    taskCompletionSource.complete();
                    return;
                }

                std::string networkProtocolName{};
                bool redirected{false};
                if (taskMetadata)
                {
                    std::lock_guard<std::mutex> lock{taskMetadata->mutex};
                    networkProtocolName = taskMetadata->networkProtocolName;
                    redirected = taskMetadata->redirected;
                }

                if ([response class] == [NSHTTPURLResponse class])
                {
                    NSHTTPURLResponse* httpResponse{(NSHTTPURLResponse*)response};
                    m_statusCode = static_cast<UrlStatusCode>(httpResponse.statusCode);

                    // NSURLSession does not report the reason phrase of an HTTP/1.x status line,
                    // so the status text is the standard phrase for the status code, except over
                    // HTTP/2 and HTTP/3, which have no reason phrase.
                    if (Http::IsHttp2OrLater(networkProtocolName))
                    {
                        m_reasonPhrase = Http::ReasonPhrase::None;
                    }

                    // The URL of the final response of a redirect chain. Local file responses keep
                    // the URL the request was opened with (app:// maps to a bundle path here).
                    m_responseUrl = ToStdString(httpResponse.URL.absoluteString);
                    m_redirected = redirected;

                    // allHeaderFields has one entry per name, with the values of a repeated header
                    // already joined by ", ".
                    for (id key in httpResponse.allHeaderFields)
                    {
                        id value = [httpResponse.allHeaderFields objectForKey:key];
                        AddResponseHeader(ToStdString(key), ToStdString(value));
                    }
                }
                else
                {
                    m_statusCode = UrlStatusCode::Ok;
                }

                if (data != nil)
                {
                    switch (m_responseType)
                    {
                        case UrlResponseType::String:
                        {
                            m_responseString = std::string{static_cast<const char*>(data.bytes), data.length};
                            break;
                        }
                        case UrlResponseType::Buffer:
                        {
                            m_responseBuffer = data;
                            break;
                        }
                        default:
                        {
                            taskCompletionSource.complete(arcana::make_unexpected(std::make_exception_ptr(std::runtime_error{"Invalid response type"})));
                        }
                    }
                }

                taskCompletionSource.complete();
            }};

            NSURLSessionDataTask* task{[session dataTaskWithRequest:request completionHandler:completionHandler]};
            taskId = task.taskIdentifier;
            taskMetadata = [sessionDelegate registerMetadataForTaskIdentifier:taskId];
            [task resume];

            // Observe Abort(): NSURLSession runs the request asynchronously and does not watch
            // m_cancellationSource on its own. Cancelling the task makes its completion handler fire
            // with NSURLErrorCancelled (recorded as the transport error). The task is captured
            // *weakly* so the listener does not keep a finished task alive -- NSURLSession releases
            // the task once its completion handler has run, after which a late Abort() loads a nil
            // strong reference and the -cancel is a safe no-op. The listener fires synchronously if
            // the request was already aborted; the ticket is reset on each send and released before
            // m_cancellationSource (a base member) is destroyed. emplace() (not assignment) is used
            // because arcana::cancellation::ticket is a move-only final_action whose assignment
            // operators are deleted, so std::optional::operator= would not compile; emplace destroys
            // any prior ticket (releasing the previous send's listener) and move-constructs the new one.
            __weak NSURLSessionDataTask* weakTask = task;
            m_cancellationTicket.emplace(m_cancellationSource.add_listener([weakTask]() {
                NSURLSessionDataTask* strongTask = weakTask;
                [strongTask cancel];
            }));

            return taskCompletionSource.as_task();
        }

        gsl::span<const std::byte> ResponseBuffer() const
        {
            if (m_responseBuffer)
            {
                return {reinterpret_cast<const std::byte*>(m_responseBuffer.bytes), m_responseBuffer.length};
            }

            return {};
        }

    private:
        NSURL* m_url{};
        NSData* m_responseBuffer{};
        std::optional<arcana::cancellation::ticket> m_cancellationTicket{};
    };
}

#include "UrlRequest_Shared.h"
