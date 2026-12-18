// Tests for what UrlRequest reports about an HTTP response -- status text, response URL, the
// redirected flag and headers -- against an HTTP/1.1 server on the loopback interface, so they do
// not depend on a public host.

#include <UrlLib/UrlLib.h>
#include <UrlLib/TestSupport/LoopbackHttpServer.h>

#include <arcana/threading/cancellation.h>

#include <gtest/gtest.h>

#include <chrono>
#include <future>
#include <memory>
#include <string>

namespace
{
    // Sends the request and blocks until it settles. False on timeout.
    // Capturing a copy of `request` (which shares ownership of its Impl) in the continuation keeps
    // the underlying transport alive until the async completion callback actually runs -- even on
    // Apple when SendAndWait times out, calls Abort(), and the caller destroys its local request.
    [[nodiscard]] bool SendAndWait(UrlLib::UrlRequest& request)
    {
        auto done = std::make_shared<std::promise<void>>();
        auto future = done->get_future();

        request.SendAsync().then(arcana::inline_scheduler, arcana::cancellation::none(),
            [done, keepAlive{request}](const arcana::expected<void, std::exception_ptr>&) mutable {
                done->set_value();
                static_cast<void>(keepAlive);
            });

        if (future.wait_for(std::chrono::seconds{30}) != std::future_status::ready)
        {
            request.Abort();
            return false;
        }

        return true;
    }

    class UrlRequestHttpResponse : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            ASSERT_TRUE(m_server.Valid());
        }

        std::string Url(const std::string& pathAndQuery) const
        {
            return m_server.Origin() + pathAndQuery;
        }

        UrlLib::TestSupport::LoopbackHttpServer m_server{};
    };
}

// libcurl and Windows report the reason phrase of an HTTP/1.x status line; Apple NSURLSession and
// Android HttpURLConnection do not, and there the status text is the standard phrase for the status code.
TEST_F(UrlRequestHttpResponse, StatusTextOfAnHttp1Response)
{
    UrlLib::UrlRequest request{};
    request.Open(UrlLib::UrlMethod::Get, Url("/xhr/resources/status.py?code=200&text=Fine&type=text%2Fplain&content=body"));
    ASSERT_TRUE(SendAndWait(request));

    EXPECT_EQ(static_cast<int>(request.StatusCode()), 200);
    EXPECT_EQ(request.ResponseString(), "body");
#if defined(__APPLE__) || defined(__ANDROID__)
    // Tracked in BabylonJS/BabylonNative#2305: Apple NSURLSession and Android HttpURLConnection do
    // not expose HTTP/1.x wire reason phrases; remove each platform's branch once its backend
    // exposes wire phrases.
    EXPECT_EQ(request.StatusText(), "OK");
#else
    EXPECT_EQ(request.StatusText(), "Fine");
#endif
}

TEST_F(UrlRequestHttpResponse, StatusTextOfAnErrorStatus)
{
    UrlLib::UrlRequest request{};
    request.Open(UrlLib::UrlMethod::Get, Url("/xhr/resources/status.py?code=404&text=NOT%20HERE&type=text%2Fplain"));
    ASSERT_TRUE(SendAndWait(request));

    // An HTTP error status is a response, not a transport failure.
    EXPECT_EQ(static_cast<int>(request.StatusCode()), 404);
    EXPECT_TRUE(request.ErrorString().empty()) << request.ErrorString();
#if defined(__APPLE__) || defined(__ANDROID__)
    // Tracked in BabylonJS/BabylonNative#2305: Apple NSURLSession and Android HttpURLConnection do
    // not expose HTTP/1.x wire reason phrases; remove each platform's branch once its backend
    // exposes wire phrases.
    EXPECT_EQ(request.StatusText(), "Not Found");
#else
    EXPECT_EQ(request.StatusText(), "NOT HERE");
#endif
}

TEST_F(UrlRequestHttpResponse, ResponseUrlOfADirectResponseExcludesTheFragment)
{
    UrlLib::UrlRequest request{};
    EXPECT_EQ(request.ResponseUrl(), "");

    request.Open(UrlLib::UrlMethod::Get, Url("/xhr/resources/well-formed.xml#fragment"));
    EXPECT_EQ(request.ResponseUrl(), "");
    ASSERT_TRUE(SendAndWait(request));

    EXPECT_EQ(static_cast<int>(request.StatusCode()), 200);
    EXPECT_EQ(request.ResponseUrl(), Url("/xhr/resources/well-formed.xml"));
    EXPECT_FALSE(request.Redirected());
}

TEST_F(UrlRequestHttpResponse, ResponseUrlOfAnErrorStatus)
{
    UrlLib::UrlRequest request{};
    request.Open(UrlLib::UrlMethod::Get, Url("/xhr/resources/foo.html"));
    ASSERT_TRUE(SendAndWait(request));

    EXPECT_EQ(static_cast<int>(request.StatusCode()), 404);
    EXPECT_EQ(request.ResponseUrl(), Url("/xhr/resources/foo.html"));
    EXPECT_FALSE(request.Redirected());
}

TEST_F(UrlRequestHttpResponse, ResponseUrlAfterRedirects)
{
    // redirect.py -> redirect.py -> content.py
    UrlLib::UrlRequest request{};
    request.Open(UrlLib::UrlMethod::Get, Url("/xhr/resources/redirect.py?code=301&location=redirect.py%3Flocation%3Dcontent.py"));
    ASSERT_TRUE(SendAndWait(request));

    EXPECT_EQ(static_cast<int>(request.StatusCode()), 200);
    EXPECT_EQ(request.ResponseUrl(), Url("/xhr/resources/content.py"));
    EXPECT_TRUE(request.Redirected());

    // The headers are those of the final response, not of the redirects on the way.
    EXPECT_FALSE(request.GetResponseHeader("location").has_value());
    ASSERT_TRUE(request.GetResponseHeader("x-request-method").has_value());
    EXPECT_EQ(*request.GetResponseHeader("x-request-method"), "GET");
}

TEST_F(UrlRequestHttpResponse, RedirectedIsTrueForRedirectCycleReturningToOriginalUrl)
{
    // A -> B -> A: the final URL equals the original request URL, so Redirected() must track
    // actual redirects rather than comparing the final URL to the requested one.
    const std::string urlA = Url("/redirect-cycle/a?id=urllib-cycle-302&code=302");
    UrlLib::UrlRequest request{};
    request.Open(UrlLib::UrlMethod::Get, urlA);
    ASSERT_TRUE(SendAndWait(request));

    EXPECT_EQ(static_cast<int>(request.StatusCode()), 200);
    EXPECT_EQ(request.ResponseString(), "CYCLE_COMPLETE");
    EXPECT_EQ(request.ResponseUrl(), urlA);
    EXPECT_TRUE(request.Redirected());
}

TEST_F(UrlRequestHttpResponse, Post303WithEmptyLocationFollowsWithGetToSameUrl)
{
#if defined(__APPLE__) || (defined(__linux__) && !defined(__ANDROID__))
    // Tracked in BabylonJS/BabylonNative#2307: NSURLSession and libcurl ignore empty Location
    // headers, and UrlRequest_Unix.cpp does not implement UrlMethod::Post. Remove once each
    // backend follows redirects with a present-but-empty Location header.
    GTEST_SKIP() << "Apple NSURLSession and Unix libcurl do not follow empty Location redirects (BabylonJS/BabylonNative#2307)";
#else
    const std::string url = Url("/redirect-empty-location");
    UrlLib::UrlRequest request{};
    request.Open(UrlLib::UrlMethod::Post, url);
    request.SetRequestHeader("Content-Type", "text/plain");
    request.SetRequestBody("payload");
    ASSERT_TRUE(SendAndWait(request));

    EXPECT_EQ(static_cast<int>(request.StatusCode()), 200);
    EXPECT_EQ(request.ResponseString(), "EMPTY_LOCATION_FOLLOWED");
    EXPECT_EQ(request.ResponseUrl(), url);
    EXPECT_TRUE(request.Redirected());
    ASSERT_TRUE(request.GetResponseHeader("x-request-method").has_value());
    EXPECT_EQ(*request.GetResponseHeader("x-request-method"), "GET");
#endif
}

TEST_F(UrlRequestHttpResponse, RedirectStatusWithoutLocationHeaderIsNotFollowed)
{
    const std::string url = Url("/redirect-missing-location");
    UrlLib::UrlRequest request{};
    request.Open(UrlLib::UrlMethod::Get, url);
    ASSERT_TRUE(SendAndWait(request));

    EXPECT_EQ(static_cast<int>(request.StatusCode()), 303);
    EXPECT_EQ(request.ResponseUrl(), url);
    EXPECT_FALSE(request.Redirected());
}

TEST_F(UrlRequestHttpResponse, ResponseUrlIsEmptyAfterATransportFailure)
{
    const std::string closedPort = UrlLib::TestSupport::LoopbackHttpServer::ClosedPortOrigin();
    ASSERT_FALSE(closedPort.empty());

    UrlLib::UrlRequest request{};
    request.Open(UrlLib::UrlMethod::Get, closedPort + "/");
    ASSERT_TRUE(SendAndWait(request));

    EXPECT_EQ(request.StatusCode(), UrlLib::UrlStatusCode::None);
    EXPECT_EQ(request.ResponseUrl(), "");
    EXPECT_EQ(request.StatusText(), "");
    EXPECT_FALSE(request.Redirected());
    EXPECT_TRUE(request.GetAllResponseHeaders().empty());
}

// The response of headers.asis repeats a header under names that differ only in case.
TEST_F(UrlRequestHttpResponse, HeaderNamesAreLowerCasedAndRepeatedHeadersCombined)
{
    UrlLib::UrlRequest request{};
    request.Open(UrlLib::UrlMethod::Get, Url("/xhr/resources/headers.asis"));
    ASSERT_TRUE(SendAndWait(request));

    EXPECT_EQ(static_cast<int>(request.StatusCode()), 200);

    const auto& headers = request.GetAllResponseHeaders();
    ASSERT_EQ(headers.count("foo-test"), static_cast<size_t>(1));
    EXPECT_EQ(headers.at("foo-test"), "1, 2");
    ASSERT_EQ(headers.count("also-here"), static_cast<size_t>(1));
    EXPECT_EQ(headers.at("also-here"), "Mr. PB");
    ASSERT_EQ(headers.count("__custom"), static_cast<size_t>(1));
    EXPECT_EQ(headers.at("__custom"), "token");
    for (const auto& header : headers)
    {
        for (const char c : header.first)
        {
            EXPECT_FALSE(c >= 'A' && c <= 'Z') << header.first;
        }
    }

    // Lookup is case-insensitive.
    ASSERT_TRUE(request.GetResponseHeader("FOO-Test").has_value());
    EXPECT_EQ(*request.GetResponseHeader("FOO-Test"), "1, 2");
    EXPECT_FALSE(request.GetResponseHeader("no-such-header").has_value());
}

TEST_F(UrlRequestHttpResponse, ReopenClearsThePreviousResponse)
{
    UrlLib::UrlRequest request{};
    request.Open(UrlLib::UrlMethod::Get, Url("/xhr/resources/redirect.py?location=headers.py"));
    ASSERT_TRUE(SendAndWait(request));
    ASSERT_EQ(static_cast<int>(request.StatusCode()), 200);
    ASSERT_TRUE(request.Redirected());
    ASSERT_TRUE(request.GetResponseHeader("x-custom-header").has_value());

    request.Open(UrlLib::UrlMethod::Get, Url("/xhr/resources/well-formed.xml"));
    EXPECT_EQ(request.ResponseUrl(), "");
    EXPECT_FALSE(request.Redirected());
    EXPECT_TRUE(request.GetAllResponseHeaders().empty());
    ASSERT_TRUE(SendAndWait(request));

    EXPECT_EQ(request.ResponseUrl(), Url("/xhr/resources/well-formed.xml"));
    EXPECT_FALSE(request.Redirected());
    EXPECT_FALSE(request.GetResponseHeader("x-custom-header").has_value());
}
