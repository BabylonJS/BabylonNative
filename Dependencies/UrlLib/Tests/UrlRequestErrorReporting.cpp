// Tests for UrlRequest's transport-level error reporting (ErrorString / ErrorSymbol /
// ErrorCode). All scenarios are offline-deterministic: a local file that exists, a local
// file that doesn't, a loopback port with no listener, and a hostname under the reserved
// `.invalid` TLD (RFC 6761 guarantees it never resolves).

#include <UrlLib/UrlLib.h>

#include <arcana/threading/cancellation.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <future>
#include <limits>
#include <memory>
#include <mutex>
#include <regex>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#include <process.h>
#else
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

// The Windows backend leaves the transport-error accessors empty (see the platform-support
// note in README.md). Each test runs its status, response, reuse and cancellation checks on every
// backend first, then skips the ErrorString/ErrorSymbol/ErrorCode assertions where they aren't
// populated, so the gap stays visible in test output without hiding the shared checks. A test that
// fails a shared check is still reported as failed.
#if defined(_WIN32)
#define SKIP_WITHOUT_TRANSPORT_ERROR_DETAIL() \
    GTEST_SKIP() << "the Windows backend does not populate transport-error detail yet"
#else
#define SKIP_WITHOUT_TRANSPORT_ERROR_DETAIL() (void)0
#endif

namespace
{
#if defined(_WIN32)
    using NativeSocket = SOCKET;
    using SocketLength = int;
    constexpr NativeSocket InvalidSocket = INVALID_SOCKET;

    void CloseSocket(NativeSocket socket)
    {
        ::closesocket(socket);
    }

    // Wakes a thread blocked in accept()/recv() on this socket. Closing the socket alone does not
    // reliably interrupt a blocking call in another thread.
    void ShutdownSocket(NativeSocket socket)
    {
        ::shutdown(socket, SD_BOTH);
    }

    void ShutdownSendSocket(NativeSocket socket)
    {
        ::shutdown(socket, SD_SEND);
    }

    int SelectDescriptorCount(NativeSocket)
    {
        return 0;
    }

    bool EnsureSocketsInitialized()
    {
        static const bool initialized = [] {
            WSADATA data{};
            return ::WSAStartup(MAKEWORD(2, 2), &data) == 0;
        }();
        return initialized;
    }

    int CurrentProcessId()
    {
        return ::_getpid();
    }
#else
    using NativeSocket = int;
    using SocketLength = socklen_t;
    constexpr NativeSocket InvalidSocket = -1;

    void CloseSocket(NativeSocket socket)
    {
        ::close(socket);
    }

    // Wakes a thread blocked in accept()/recv() on this socket. On Linux, close() in another thread
    // does NOT interrupt a blocking accept(); shutdown() does.
    void ShutdownSocket(NativeSocket socket)
    {
        ::shutdown(socket, SHUT_RDWR);
    }

    void ShutdownSendSocket(NativeSocket socket)
    {
        ::shutdown(socket, SHUT_WR);
    }

    int SelectDescriptorCount(NativeSocket socket)
    {
        return socket + 1;
    }

    bool EnsureSocketsInitialized()
    {
        return true;
    }

    int CurrentProcessId()
    {
        return ::getpid();
    }
#endif
    // Block until SendAsync completes; false on timeout. On timeout the request is
    // aborted and the shared promise keeps the continuation's target alive regardless.
    // (UrlRequest::Abort() currently only interrupts the Windows backend's transport, so
    // the timeout is a CI backstop; the scenarios in this suite are offline-deterministic
    // and complete quickly by construction.)
    [[nodiscard]] bool SendAndWait(UrlLib::UrlRequest& request)
    {
        auto done = std::make_shared<std::promise<void>>();
        auto future = done->get_future();

        request.SendAsync().then(arcana::inline_scheduler, arcana::cancellation::none(),
            [done](const arcana::expected<void, std::exception_ptr>&) {
                done->set_value();
            });

        if (future.wait_for(std::chrono::seconds{30}) != std::future_status::ready)
        {
            request.Abort();
            return false;
        }

        return true;
    }

    // A loopback TCP port that deterministically refuses connections. On Linux the socket
    // is kept bound (reserving the port against reuse by any other process) but never
    // listen()ed on; SYNs to a bound-but-not-listening port are refused with RST, so the
    // setup is race-free. On Darwin that same SYN is silently dropped instead (the connect
    // attempt times out rather than being refused -- verified empirically), so there the
    // socket is closed after reserving the port number and connects get an immediate RST
    // from the now-unbound port; the reuse window between close and connect is
    // microseconds wide, which is acceptable for CI.
    class RefusingPort
    {
    public:
        static std::optional<RefusingPort> Acquire()
        {
            if (!EnsureSocketsInitialized())
            {
                return std::nullopt;
            }

            NativeSocket fd = ::socket(AF_INET, SOCK_STREAM, 0);
            if (fd == InvalidSocket)
            {
                return std::nullopt;
            }

            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            address.sin_port = 0;
            SocketLength addressLength = static_cast<SocketLength>(sizeof(address));
            if (::bind(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
                ::getsockname(fd, reinterpret_cast<sockaddr*>(&address), &addressLength) != 0)
            {
                CloseSocket(fd);
                return std::nullopt;
            }

#if defined(__APPLE__)
            CloseSocket(fd);
            fd = InvalidSocket;
#endif

            return RefusingPort{fd, ntohs(address.sin_port)};
        }

        RefusingPort(RefusingPort&& other) noexcept
            : m_fd{other.m_fd}
            , m_port{other.m_port}
        {
            other.m_fd = InvalidSocket;
        }

        RefusingPort(const RefusingPort&) = delete;
        RefusingPort& operator=(const RefusingPort&) = delete;
        RefusingPort& operator=(RefusingPort&&) = delete;

        ~RefusingPort()
        {
            if (m_fd != InvalidSocket)
            {
                CloseSocket(m_fd);
            }
        }

        std::string Url() const
        {
            return "http://127.0.0.1:" + std::to_string(m_port) + "/";
        }

    private:
        RefusingPort(NativeSocket fd, uint16_t port)
            : m_fd{fd}
            , m_port{port}
        {
        }

        NativeSocket m_fd;
        uint16_t m_port;
    };

    class RespondingServer
    {
    public:
        explicit RespondingServer(std::string response)
        {
            if (!EnsureSocketsInitialized())
            {
                return;
            }

            NativeSocket listener = ::socket(AF_INET, SOCK_STREAM, 0);
            if (listener == InvalidSocket)
            {
                return;
            }

            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            address.sin_port = 0;
            SocketLength addressLength = static_cast<SocketLength>(sizeof(address));
            if (::bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
                ::getsockname(listener, reinterpret_cast<sockaddr*>(&address), &addressLength) != 0 ||
                ::listen(listener, 1) != 0)
            {
                CloseSocket(listener);
                return;
            }

            m_listener = listener;
            m_port = ntohs(address.sin_port);
            m_thread = std::thread{[this, response = std::move(response)]() {
                if (!WaitForReadable(m_listener, std::chrono::steady_clock::now() + SocketTimeout))
                {
                    return;
                }

                NativeSocket connection = ::accept(m_listener, nullptr, nullptr);
                if (connection == InvalidSocket)
                {
                    return;
                }

                std::string requestHeaders{};
                char buffer[1024];
                const auto requestDeadline = std::chrono::steady_clock::now() + SocketTimeout;
                while (requestHeaders.find("\r\n\r\n") == std::string::npos &&
                    requestHeaders.size() < MaxRequestHeaderSize)
                {
                    if (!WaitForReadable(connection, requestDeadline))
                    {
                        CloseSocket(connection);
                        return;
                    }

                    const std::size_t remainingCapacity = MaxRequestHeaderSize - requestHeaders.size();
                    const int receiveCapacity = static_cast<int>(
                        remainingCapacity < sizeof(buffer) ? remainingCapacity : sizeof(buffer));
                    const auto received = ::recv(connection, buffer, receiveCapacity, 0);
                    if (received <= 0)
                    {
                        CloseSocket(connection);
                        return;
                    }
                    requestHeaders.append(buffer, static_cast<std::size_t>(received));
                }

                if (requestHeaders.find("\r\n\r\n") == std::string::npos)
                {
                    CloseSocket(connection);
                    return;
                }

                std::size_t offset = 0;
                while (offset < response.size())
                {
                    constexpr auto MaxSendSize = static_cast<std::size_t>((std::numeric_limits<int>::max)());
                    const std::size_t remaining = response.size() - offset;
                    const int chunkSize = static_cast<int>(remaining > MaxSendSize ? MaxSendSize : remaining);
                    const auto sent = ::send(connection, response.data() + offset,
                        chunkSize, 0);
                    if (sent <= 0)
                    {
                        break;
                    }
                    offset += static_cast<std::size_t>(sent);
                }

                ShutdownSendSocket(connection);

                const auto closeDeadline = std::chrono::steady_clock::now() + SocketTimeout;
                while (WaitForReadable(connection, closeDeadline))
                {
                    const auto received = ::recv(connection, buffer, static_cast<int>(sizeof(buffer)), 0);
                    if (received <= 0)
                    {
                        break;
                    }
                }
                CloseSocket(connection);
            }};
        }

        RespondingServer(const RespondingServer&) = delete;
        RespondingServer& operator=(const RespondingServer&) = delete;
        RespondingServer(RespondingServer&&) = delete;
        RespondingServer& operator=(RespondingServer&&) = delete;

        ~RespondingServer()
        {
            m_stopRequested.store(true, std::memory_order_relaxed);
            if (m_thread.joinable())
            {
                m_thread.join();
            }
            if (m_listener != InvalidSocket)
            {
                CloseSocket(m_listener);
            }
        }

        bool Valid() const
        {
            return m_listener != InvalidSocket;
        }

        std::string Url() const
        {
            return "http://127.0.0.1:" + std::to_string(m_port) + "/";
        }

    private:
        bool WaitForReadable(NativeSocket socket, std::chrono::steady_clock::time_point deadline) const
        {
            while (!m_stopRequested.load(std::memory_order_relaxed))
            {
                const auto now = std::chrono::steady_clock::now();
                if (now >= deadline)
                {
                    return false;
                }

                const auto pollDeadline = now + PollInterval;
                const auto waitUntil = pollDeadline < deadline ? pollDeadline : deadline;
                const auto remaining = std::chrono::duration_cast<std::chrono::microseconds>(waitUntil - now);
                timeval timeout{};
                timeout.tv_sec = static_cast<decltype(timeout.tv_sec)>(remaining.count() / 1'000'000);
                timeout.tv_usec = static_cast<decltype(timeout.tv_usec)>(remaining.count() % 1'000'000);
                fd_set readSet;
                FD_ZERO(&readSet);
                FD_SET(socket, &readSet);

                const int result = ::select(SelectDescriptorCount(socket), &readSet, nullptr, nullptr, &timeout);
                if (result > 0)
                {
                    return FD_ISSET(socket, &readSet);
                }
                if (result < 0)
                {
                    return false;
                }
            }
            return false;
        }

        static constexpr auto SocketTimeout = std::chrono::seconds{5};
        static constexpr auto PollInterval = std::chrono::milliseconds{50};
        static constexpr std::size_t MaxRequestHeaderSize = 16 * 1024;

        NativeSocket m_listener{InvalidSocket};
        uint16_t m_port{0};
        std::atomic_bool m_stopRequested{false};
        std::thread m_thread{};
    };

    // A loopback TCP server that accepts connections but never responds, so an HTTP request to it
    // hangs until it is aborted. A background thread accept()s connections and holds them open
    // until teardown. Used to verify that UrlRequest::Abort() interrupts an in-flight request
    // rather than waiting for the transport's own timeout. Non-movable: the accept thread captures
    // `this`.
    class HangingServer
    {
    public:
        HangingServer()
        {
            if (!EnsureSocketsInitialized())
            {
                return;
            }

            NativeSocket listener = ::socket(AF_INET, SOCK_STREAM, 0);
            if (listener == InvalidSocket)
            {
                return;
            }

            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            address.sin_port = 0;
            SocketLength addressLength = static_cast<SocketLength>(sizeof(address));
            if (::bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
                ::getsockname(listener, reinterpret_cast<sockaddr*>(&address), &addressLength) != 0 ||
                ::listen(listener, 8) != 0)
            {
                CloseSocket(listener);
                return;
            }

            m_listener = listener;
            m_port = ntohs(address.sin_port);
            m_acceptThread = std::thread{[this]() {
                for (;;)
                {
                    NativeSocket connection = ::accept(m_listener, nullptr, nullptr);
                    if (connection == InvalidSocket)
                    {
                        break; // listener closed during teardown
                    }
                    {
                        std::lock_guard<std::mutex> lock{m_mutex};
                        m_accepted.push_back(connection); // hold open, never respond
                    }

                    // Read the request headers so the test can tell the request is in flight.
                    constexpr int BufferSize = 512;
                    char buffer[BufferSize];
                    std::string received{};
                    while (received.find("\r\n\r\n") == std::string::npos)
                    {
                        const auto count = ::recv(connection, buffer, BufferSize, 0);
                        if (count <= 0)
                        {
                            break; // client gave up or teardown shut the connection down
                        }
                        received.append(buffer, static_cast<size_t>(count));
                    }
                    if (received.find("\r\n\r\n") != std::string::npos && !m_requestSignalled)
                    {
                        m_requestSignalled = true;
                        m_requestReceived.set_value();
                    }
                }
            }};
        }

        HangingServer(const HangingServer&) = delete;
        HangingServer& operator=(const HangingServer&) = delete;
        HangingServer(HangingServer&&) = delete;
        HangingServer& operator=(HangingServer&&) = delete;

        ~HangingServer()
        {
            if (m_listener != InvalidSocket)
            {
                // shutdown() (not just close()) so a thread blocked in accept() is woken: on Linux
                // close() in another thread does not interrupt the blocking accept().
                ShutdownSocket(m_listener);
                CloseSocket(m_listener);
            }
            {
                // Wake the accept thread if it is still reading a request.
                std::lock_guard<std::mutex> lock{m_mutex};
                for (NativeSocket connection : m_accepted)
                {
                    ShutdownSocket(connection);
                }
            }
            if (m_acceptThread.joinable())
            {
                m_acceptThread.join();
            }
            for (NativeSocket connection : m_accepted)
            {
                CloseSocket(connection);
            }
        }

        bool Valid() const
        {
            return m_listener != InvalidSocket;
        }

        std::string Url() const
        {
            return "http://127.0.0.1:" + std::to_string(m_port) + "/";
        }

        // True once the server has received a complete set of request headers.
        bool WaitForRequest(std::chrono::milliseconds timeout)
        {
            return m_requestReceivedFuture.wait_for(timeout) == std::future_status::ready;
        }

    private:
        NativeSocket m_listener{InvalidSocket};
        uint16_t m_port{0};
        std::mutex m_mutex{};
        std::vector<NativeSocket> m_accepted{};
        std::promise<void> m_requestReceived{};
        std::future<void> m_requestReceivedFuture{m_requestReceived.get_future()};
        bool m_requestSignalled{false};
        std::thread m_acceptThread{};
    };

    // A loopback HTTP server that accepts one connection, reads the request, and holds the response
    // until Respond() is called. This lets a test attach continuations and arrange references before
    // the request can complete, so completion happens on the backend's completion thread rather than
    // inline. Non-movable: the server thread captures `this`.
    class HoldingServer
    {
    public:
        HoldingServer()
        {
            if (!EnsureSocketsInitialized())
            {
                return;
            }

            NativeSocket listener = ::socket(AF_INET, SOCK_STREAM, 0);
            if (listener == InvalidSocket)
            {
                return;
            }

            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            address.sin_port = 0;
            SocketLength addressLength = static_cast<SocketLength>(sizeof(address));
            if (::bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
                ::getsockname(listener, reinterpret_cast<sockaddr*>(&address), &addressLength) != 0 ||
                ::listen(listener, 1) != 0)
            {
                CloseSocket(listener);
                return;
            }

            m_listener = listener;
            m_port = ntohs(address.sin_port);
            m_serverThread = std::thread{[this, respond = m_respond.get_future()]() mutable {
                NativeSocket connection = ::accept(m_listener, nullptr, nullptr);
                if (connection == InvalidSocket)
                {
                    return; // listener closed during teardown
                }

                {
                    std::lock_guard lock{m_mutex};
                    m_connection = connection;
                }

                std::string received{};
                char buffer[1024];
                while (received.find("\r\n\r\n") == std::string::npos)
                {
                    const auto count = ::recv(connection, buffer, static_cast<int>(sizeof(buffer)), 0);
                    if (count <= 0)
                    {
                        return;
                    }
                    received.append(buffer, static_cast<size_t>(count));
                }
                m_requestReceived.set_value();

                if (!respond.get())
                {
                    return;
                }

                const std::string response{"HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok"};
                ::send(connection, response.data(), static_cast<int>(response.size()), 0);
                ShutdownSocket(connection);
            }};
        }

        HoldingServer(const HoldingServer&) = delete;
        HoldingServer& operator=(const HoldingServer&) = delete;
        HoldingServer(HoldingServer&&) = delete;
        HoldingServer& operator=(HoldingServer&&) = delete;

        ~HoldingServer()
        {
            if (!m_responded)
            {
                m_respond.set_value(false);
            }
            if (m_listener != InvalidSocket)
            {
                ShutdownSocket(m_listener);
                CloseSocket(m_listener);
            }
            {
                std::lock_guard lock{m_mutex};
                if (m_connection != InvalidSocket)
                {
                    ShutdownSocket(m_connection);
                }
            }
            if (m_serverThread.joinable())
            {
                m_serverThread.join();
            }
            if (m_connection != InvalidSocket)
            {
                CloseSocket(m_connection);
            }
        }

        bool Valid() const
        {
            return m_listener != InvalidSocket;
        }

        std::string Url() const
        {
            return "http://127.0.0.1:" + std::to_string(m_port) + "/";
        }

        [[nodiscard]] bool WaitForRequest(std::chrono::seconds timeout)
        {
            return m_requestReceivedFuture.wait_for(timeout) == std::future_status::ready;
        }

        void Respond()
        {
            m_responded = true;
            m_respond.set_value(true);
        }

    private:
        NativeSocket m_listener{InvalidSocket};
        uint16_t m_port{0};
        std::mutex m_mutex{};
        NativeSocket m_connection{InvalidSocket};
        std::promise<void> m_requestReceived{};
        std::future<void> m_requestReceivedFuture{m_requestReceived.get_future()};
        std::promise<bool> m_respond{};
        bool m_responded{false};
        std::thread m_serverThread{};
    };

    // RAII temp file with a per-process-unique name, so parallel test runs sharing a temp
    // directory don't collide and no artifacts outlive the test. Pass nullptr contents
    // for a path that is guaranteed not to exist.
    class TempFile
    {
    public:
        TempFile(const char* tag, const char* contents)
            : m_path{std::filesystem::temp_directory_path() /
                  ("urllib_error_reporting_" + std::string{tag} + "_" + std::to_string(CurrentProcessId()) + ".tmp")}
        {
            std::error_code ignored{};
            std::filesystem::remove(m_path, ignored);
            if (contents != nullptr)
            {
                std::ofstream stream{m_path, std::ios::trunc};
                stream << contents;
            }
        }

        ~TempFile()
        {
            std::error_code ignored{};
            std::filesystem::remove(m_path, ignored);
        }

        std::string Url() const
        {
            // POSIX generic paths already start with '/' ("file:///tmp/x"); Windows drive
            // paths do not ("file:///C:/x" needs the third slash added explicitly).
            const std::string generic = m_path.generic_string();
            return (!generic.empty() && generic.front() == '/') ? "file://" + generic : "file:///" + generic;
        }

    private:
        std::filesystem::path m_path;
    };
}

TEST(UrlRequestErrorReporting, SuccessfulLocalFileReportsNoError)
{
    const TempFile file{"ok", "hello urllib"};

    UrlLib::UrlRequest request{};
    request.Open(UrlLib::UrlMethod::Get, file.Url());
    request.ResponseType(UrlLib::UrlResponseType::String);
    ASSERT_TRUE(SendAndWait(request));

    EXPECT_EQ(request.StatusCode(), UrlLib::UrlStatusCode::Ok);
    EXPECT_EQ(request.ResponseString(), "hello urllib");
    EXPECT_TRUE(request.ErrorString().empty()) << request.ErrorString();
    EXPECT_TRUE(request.ErrorSymbol().empty()) << request.ErrorSymbol();
    EXPECT_EQ(request.ErrorCode(), 0);
}

TEST(UrlRequestErrorReporting, SuccessfulResponseWithoutContentType)
{
    RespondingServer server{
        "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok"};
    ASSERT_TRUE(server.Valid());

    UrlLib::UrlRequest request{};
    request.Open(UrlLib::UrlMethod::Get, server.Url());
    request.ResponseType(UrlLib::UrlResponseType::String);
    ASSERT_TRUE(SendAndWait(request));

    EXPECT_EQ(request.StatusCode(), UrlLib::UrlStatusCode::Ok);
    EXPECT_EQ(request.ResponseString(), "ok");
    EXPECT_FALSE(request.GetResponseHeader("content-type").has_value());
}

// A connection that drops partway through the body is a network error, not a short success: the
// status line and headers have already arrived by then, so a backend has to discard them.
TEST(UrlRequestErrorReporting, TruncatedResponseReportsError)
{
#if defined(_WIN32)
    GTEST_SKIP() << "Windows.Web.Http doesn't report a body that is shorter than its Content-Length";
#else
    for (const auto responseType : {UrlLib::UrlResponseType::String, UrlLib::UrlResponseType::Buffer})
    {
        SCOPED_TRACE(responseType == UrlLib::UrlResponseType::String ? "String" : "Buffer");

        RespondingServer server{
            "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 1000\r\nConnection: close\r\n\r\npartial"};
        ASSERT_TRUE(server.Valid());

        UrlLib::UrlRequest request{};
        request.Open(UrlLib::UrlMethod::Get, server.Url());
        request.ResponseType(responseType);
        ASSERT_TRUE(SendAndWait(request));

        EXPECT_EQ(request.StatusCode(), UrlLib::UrlStatusCode::None);
    }
#endif
}

// An HTTP error status is a completed response, so it keeps its status and headers.
TEST(UrlRequestErrorReporting, HttpErrorStatusIsNotATransportError)
{
    RespondingServer server{
        "HTTP/1.1 404 Not Found\r\nx-test: kept\r\nContent-Length: 7\r\nConnection: close\r\n\r\nmissing"};
    ASSERT_TRUE(server.Valid());

    UrlLib::UrlRequest request{};
    request.Open(UrlLib::UrlMethod::Get, server.Url());
    request.ResponseType(UrlLib::UrlResponseType::String);
    ASSERT_TRUE(SendAndWait(request));

    EXPECT_EQ(static_cast<int>(request.StatusCode()), 404);
    EXPECT_TRUE(request.ErrorString().empty()) << request.ErrorString();
#if !defined(_WIN32)
    // The Windows backend returns before reading the headers of a non-2xx response.
    EXPECT_EQ(request.GetResponseHeader("x-test"), "kept");
#endif
}

TEST(UrlRequestErrorReporting, MissingLocalFileReportsError)
{
    const TempFile missing{"missing", nullptr};

    UrlLib::UrlRequest request{};
    request.Open(UrlLib::UrlMethod::Get, missing.Url());
    ASSERT_TRUE(SendAndWait(request));

    EXPECT_EQ(request.StatusCode(), UrlLib::UrlStatusCode::None);
    EXPECT_TRUE(request.ResponseString().empty());

    SKIP_WITHOUT_TRANSPORT_ERROR_DETAIL();
    EXPECT_FALSE(request.ErrorString().empty());
#if defined(__APPLE__)
    EXPECT_EQ(request.ErrorSymbol(), "NSURLErrorFileDoesNotExist") << request.ErrorString();
    EXPECT_EQ(request.ErrorCode(), -1100) << request.ErrorString();
#else
    EXPECT_EQ(request.ErrorSymbol(), "CURLE_FILE_COULDNT_READ_FILE") << request.ErrorString();
    EXPECT_EQ(request.ErrorCode(), 37) << request.ErrorString();
#endif
}

TEST(UrlRequestErrorReporting, ConnectionRefusedReportsError)
{
    const auto port = RefusingPort::Acquire();
    ASSERT_TRUE(port.has_value());

    UrlLib::UrlRequest request{};
    request.Open(UrlLib::UrlMethod::Get, port->Url());
    ASSERT_TRUE(SendAndWait(request));

    EXPECT_EQ(request.StatusCode(), UrlLib::UrlStatusCode::None);
    EXPECT_TRUE(request.ResponseString().empty());

    SKIP_WITHOUT_TRANSPORT_ERROR_DETAIL();
    EXPECT_FALSE(request.ErrorString().empty());
#if defined(__APPLE__)
    EXPECT_EQ(request.ErrorSymbol(), "NSURLErrorCannotConnectToHost") << request.ErrorString();
    EXPECT_EQ(request.ErrorCode(), -1004) << request.ErrorString();
#else
    EXPECT_EQ(request.ErrorSymbol(), "CURLE_COULDNT_CONNECT") << request.ErrorString();
    EXPECT_EQ(request.ErrorCode(), 7) << request.ErrorString();
    // libcurl's CURLOPT_ERRORBUFFER detail names the host it could not reach.
    EXPECT_NE(request.ErrorString().find("127.0.0.1"), std::string_view::npos) << request.ErrorString();
#endif
}

TEST(UrlRequestErrorReporting, DnsResolutionFailureReportsError)
{
    UrlLib::UrlRequest request{};
    request.Open(UrlLib::UrlMethod::Get, "http://urllib-error-reporting-test.invalid/");
    ASSERT_TRUE(SendAndWait(request));

    EXPECT_EQ(request.StatusCode(), UrlLib::UrlStatusCode::None);
    EXPECT_TRUE(request.ResponseString().empty());

    SKIP_WITHOUT_TRANSPORT_ERROR_DETAIL();
    EXPECT_FALSE(request.ErrorString().empty());
#if defined(__APPLE__)
    // Depending on resolver/network state this surfaces as CannotFindHost (-1003),
    // DNSLookupFailed (-1006), or NotConnectedToInternet (-1009); all are NSURL errors.
    EXPECT_EQ(request.ErrorString().substr(0, 6), "nsurl:") << request.ErrorString();
    EXPECT_NE(request.ErrorCode(), 0) << request.ErrorString();
#else
    // Normally CURLE_COULDNT_RESOLVE_HOST(6). Under a proxy this can surface as
    // CURLE_COULDNT_RESOLVE_PROXY(5), and a DNS-hijacking resolver that hands back an address
    // for an .invalid name can turn this into a later connect failure. Require a curl transport
    // error with a non-zero code rather than pinning the exact symbol; the exact symbols are
    // asserted by the ConnectionRefused and MissingLocalFile cases.
    EXPECT_EQ(request.ErrorString().substr(0, 5), "curl:") << request.ErrorString();
    EXPECT_NE(request.ErrorCode(), 0) << request.ErrorString();
#endif
}

TEST(UrlRequestErrorReporting, ErrorStringMatchesGreppableGrammar)
{
    SKIP_WITHOUT_TRANSPORT_ERROR_DETAIL();

    const auto port = RefusingPort::Acquire();
    ASSERT_TRUE(port.has_value());

    UrlLib::UrlRequest request{};
    request.Open(UrlLib::UrlMethod::Get, port->Url());
    ASSERT_TRUE(SendAndWait(request));

    // "<domain>:<symbol>(<code>): <detail>" with domain/symbol as stable ASCII tokens.
    const std::regex grammar{R"(^[A-Za-z0-9_.\-]+:[A-Za-z0-9_.\-]+\(-?[0-9]+\): .+)"};
    const std::string errorString{request.ErrorString()};
    EXPECT_TRUE(std::regex_search(errorString, grammar)) << errorString;
}

TEST(UrlRequestErrorReporting, ReopenClearsPriorError)
{
    const auto port = RefusingPort::Acquire();
    ASSERT_TRUE(port.has_value());

    UrlLib::UrlRequest request{};
    request.Open(UrlLib::UrlMethod::Get, port->Url());
    ASSERT_TRUE(SendAndWait(request));
    ASSERT_EQ(request.StatusCode(), UrlLib::UrlStatusCode::None);
    const bool priorErrorReported = !request.ErrorString().empty();

    const TempFile file{"reuse", "reused"};
    request.Open(UrlLib::UrlMethod::Get, file.Url());
    EXPECT_TRUE(request.ErrorString().empty()) << request.ErrorString();
    EXPECT_EQ(request.ErrorCode(), 0);

    request.ResponseType(UrlLib::UrlResponseType::String);
    ASSERT_TRUE(SendAndWait(request));
    EXPECT_EQ(request.StatusCode(), UrlLib::UrlStatusCode::Ok);
    EXPECT_EQ(request.ResponseString(), "reused");
    EXPECT_TRUE(request.ErrorString().empty()) << request.ErrorString();

    // The checks above only prove that Open clears the error if the failed request recorded one.
    SKIP_WITHOUT_TRANSPORT_ERROR_DETAIL();
    EXPECT_TRUE(priorErrorReported);
}

TEST(UrlRequestErrorReporting, AbortInterruptsInFlightRequest)
{
    HangingServer server{};
    ASSERT_TRUE(server.Valid());

    UrlLib::UrlRequest request{};
    request.Open(UrlLib::UrlMethod::Get, server.Url());

    auto done = std::make_shared<std::promise<void>>();
    auto future = done->get_future();
    request.SendAsync().then(arcana::inline_scheduler, arcana::cancellation::none(),
        [done](const arcana::expected<void, std::exception_ptr>&) {
            done->set_value();
        });

    // Abort only once the server holds the request and the request is still waiting for a
    // response, so an early connection failure can't pass as a successful abort. Without Abort()
    // being observed on this backend the request would block until the transport's own timeout.
    ASSERT_TRUE(server.WaitForRequest(std::chrono::seconds{15})) << "the request never reached the server";
    ASSERT_EQ(future.wait_for(std::chrono::seconds{0}), std::future_status::timeout)
        << "the request completed before Abort()";
    request.Abort();

    ASSERT_EQ(future.wait_for(std::chrono::seconds{15}), std::future_status::ready)
        << "Abort did not interrupt the in-flight request";

    EXPECT_EQ(request.StatusCode(), UrlLib::UrlStatusCode::None);
    EXPECT_TRUE(request.ResponseString().empty());

    // The Windows backend cancels the in-flight WinRT operation on Abort() but does not populate
    // the transport-error accessors.
    SKIP_WITHOUT_TRANSPORT_ERROR_DETAIL();
    EXPECT_FALSE(request.ErrorString().empty());
#if defined(__APPLE__)
    EXPECT_EQ(request.ErrorSymbol(), "NSURLErrorCancelled") << request.ErrorString();
    EXPECT_EQ(request.ErrorCode(), -999) << request.ErrorString();
#else
    // The guarantee under test is that Abort() interrupts the request promptly (the bounded wait
    // above) and records a curl transport error. Assert the "curl:" prefix rather than pinning the
    // exact CURLcode, which can vary with libcurl internals/timing.
    EXPECT_EQ(request.ErrorString().substr(0, 5), "curl:") << request.ErrorString();
#endif
}

TEST(UrlRequestLifetime, LastReferenceReleasedOnCompletionThread)
{
    // A completion handler can end up holding the last reference to a request, for example when
    // a runtime drops the continuation that would have handled the response at shutdown. Releasing
    // it there destroys the request on the backend's completion thread, which must not abort.
    HoldingServer server{};
    ASSERT_TRUE(server.Valid());

    auto request = std::make_unique<UrlLib::UrlRequest>();
    request->Open(UrlLib::UrlMethod::Get, server.Url());

    const auto testThread = std::this_thread::get_id();
    auto handlerThread = std::make_shared<std::promise<std::thread::id>>();
    auto future = handlerThread->get_future();
    request->SendAsync().then(arcana::inline_scheduler, arcana::cancellation::none(),
        [owner = std::make_shared<UrlLib::UrlRequest>(*request), handlerThread](const arcana::expected<void, std::exception_ptr>&) mutable {
            owner.reset();
            handlerThread->set_value(std::this_thread::get_id());
        });

    // The server holds the response, so the request cannot complete until the continuation is
    // attached and the test has dropped its own reference, leaving the handler's the last one.
    ASSERT_TRUE(server.WaitForRequest(std::chrono::seconds{15})) << "the request never reached the server";
    request.reset();
    server.Respond();

    ASSERT_EQ(future.wait_for(std::chrono::seconds{15}), std::future_status::ready)
        << "the request did not complete";
    EXPECT_NE(future.get(), testThread) << "the handler ran inline on the test thread";
}

TEST(UrlRequestErrorReporting, MissingAppResourceReportsError)
{
    UrlLib::UrlRequest request{};
    request.Open(UrlLib::UrlMethod::Get, "app:///urllib_error_reporting_missing.js");
    ASSERT_TRUE(SendAndWait(request));

    EXPECT_EQ(request.StatusCode(), UrlLib::UrlStatusCode::None);
    EXPECT_TRUE(request.ResponseString().empty());

    SKIP_WITHOUT_TRANSPORT_ERROR_DETAIL();
    EXPECT_FALSE(request.ErrorString().empty());
#if defined(__APPLE__)
    EXPECT_EQ(request.ErrorSymbol(), "AppResourceNotFound") << request.ErrorString();
    // A genuine failure that intentionally reports code 0, so consumers must key off
    // ErrorString()/ErrorSymbol() emptiness -- not ErrorCode() -- to detect failures.
    EXPECT_EQ(request.ErrorCode(), 0) << request.ErrorString();
    const std::string errorString{request.ErrorString()};
    EXPECT_NE(errorString.find("urllib:AppResourceNotFound(0): "), std::string::npos) << errorString;
    EXPECT_NE(errorString.find("app:///urllib_error_reporting_missing.js"), std::string::npos) << errorString;
#else
    // libcurl serves app:// as a file next to the executable.
    EXPECT_EQ(request.ErrorSymbol(), "CURLE_FILE_COULDNT_READ_FILE") << request.ErrorString();
    EXPECT_EQ(request.ErrorCode(), 37) << request.ErrorString();
#endif
}
