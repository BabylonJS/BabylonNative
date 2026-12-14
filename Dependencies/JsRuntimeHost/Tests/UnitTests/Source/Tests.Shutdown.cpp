#if defined(_WIN32)
#include <WinSock2.h>
#include <WS2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <Babylon/AppRuntime.h>
#include <Babylon/Polyfills/XMLHttpRequest.h>
#include <Babylon/ScriptLoader.h>
#include <gtest/gtest.h>

#include <chrono>
#include <cstring>
#include <future>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>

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

    void ShutdownSocket(NativeSocket socket)
    {
        ::shutdown(socket, SD_BOTH);
    }

    bool EnsureSocketsInitialized()
    {
        static const bool initialized = [] {
            WSADATA data{};
            return ::WSAStartup(MAKEWORD(2, 2), &data) == 0;
        }();
        return initialized;
    }
#else
    using NativeSocket = int;
    using SocketLength = socklen_t;
    constexpr NativeSocket InvalidSocket = -1;

    void CloseSocket(NativeSocket socket)
    {
        ::close(socket);
    }

    void ShutdownSocket(NativeSocket socket)
    {
        ::shutdown(socket, SHUT_RDWR);
    }

    bool EnsureSocketsInitialized()
    {
        return true;
    }
#endif

    // Sending to a client that already closed must not raise SIGPIPE.
#if defined(MSG_NOSIGNAL)
    constexpr int SendFlags = MSG_NOSIGNAL;
#else
    constexpr int SendFlags = 0;
#endif

    // Loopback HTTP server that accepts one request and holds the response until Respond() is
    // called, so a test can destroy the runtime while the request is still in flight.
    class HeldResponseServer final
    {
    public:
        HeldResponseServer()
        {
            if (!EnsureSocketsInitialized())
            {
                throw std::runtime_error{"Failed to initialize sockets"};
            }

            m_listener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (m_listener == InvalidSocket)
            {
                throw std::runtime_error{"Failed to create socket"};
            }

            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            address.sin_port = 0;
            SocketLength addressSize = sizeof(address);
            if (::bind(m_listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
                ::listen(m_listener, 1) != 0 ||
                ::getsockname(m_listener, reinterpret_cast<sockaddr*>(&address), &addressSize) != 0)
            {
                CloseSocket(m_listener);
                throw std::runtime_error{"Failed to listen on loopback"};
            }

            m_url = "http://127.0.0.1:" + std::to_string(ntohs(address.sin_port)) + "/";
            m_thread = std::thread{[this] { Serve(); }};
        }

        ~HeldResponseServer()
        {
            Respond({});
            // shutdown() wakes accept() on POSIX; closing the socket wakes it on Windows.
            ShutdownSocket(m_listener);
            CloseSocket(m_listener);
            m_thread.join();
        }

        HeldResponseServer(const HeldResponseServer&) = delete;
        HeldResponseServer& operator=(const HeldResponseServer&) = delete;

        const std::string& Url() const
        {
            return m_url;
        }

        bool WaitForRequest()
        {
            return m_requestReceived.wait_for(std::chrono::seconds{10}) == std::future_status::ready;
        }

        void Respond(std::string body)
        {
            std::call_once(m_respondOnce, [this, &body] { m_respond.set_value(std::move(body)); });
        }

        bool WaitForResponseSent()
        {
            return m_responseSent.wait_for(std::chrono::seconds{10}) == std::future_status::ready;
        }

    private:
        void Serve()
        {
            const NativeSocket client = ::accept(m_listener, nullptr, nullptr);
            if (client == InvalidSocket)
            {
                return;
            }
#if defined(SO_NOSIGPIPE)
            const int noSigPipe = 1;
            ::setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &noSigPipe, sizeof(noSigPipe));
#endif

            std::string request{};
            char buffer[1024];
            while (request.find("\r\n\r\n") == std::string::npos)
            {
                const auto received = ::recv(client, buffer, static_cast<int>(sizeof(buffer)), 0);
                if (received <= 0)
                {
                    break;
                }
                request.append(buffer, static_cast<size_t>(received));
            }
            m_requestReceivedPromise.set_value();

            const std::string body = m_respondFuture.get();
            const std::string response =
                "HTTP/1.1 200 OK\r\n"
                "Content-Type: text/plain\r\n"
                "Content-Length: " +
                std::to_string(body.size()) + "\r\n"
                                              "Connection: close\r\n\r\n" +
                body;
            size_t offset = 0;
            while (offset < response.size())
            {
                const auto sent = ::send(client, response.data() + offset, static_cast<int>(response.size() - offset), SendFlags);
                if (sent <= 0)
                {
                    break;
                }
                offset += static_cast<size_t>(sent);
            }
            ShutdownSocket(client);
            CloseSocket(client);
            m_responseSentPromise.set_value();
        }

        NativeSocket m_listener{InvalidSocket};
        std::string m_url{};
        std::promise<void> m_requestReceivedPromise{};
        std::future<void> m_requestReceived{m_requestReceivedPromise.get_future()};
        std::once_flag m_respondOnce{};
        std::promise<std::string> m_respond{};
        std::future<std::string> m_respondFuture{m_respond.get_future()};
        std::promise<void> m_responseSentPromise{};
        std::future<void> m_responseSent{m_responseSentPromise.get_future()};
        std::thread m_thread{};
    };

    // The completion is delivered on a transport thread shortly after the response is sent and has
    // no observable effect once the runtime is gone, so give it time to run before the test ends.
    void WaitForTransportCompletion()
    {
        std::this_thread::sleep_for(std::chrono::milliseconds{500});
    }
}

TEST(Shutdown, ScriptLoaderCompletionAfterRuntimeDestroyedIsDropped)
{
    HeldResponseServer server{};

    // Construct the runtime in local storage and clear it after destruction, so a completion that
    // still reaches the destroyed runtime dereferences null instead of silently reusing stale memory.
    alignas(Babylon::AppRuntime) unsigned char runtimeStorage[sizeof(Babylon::AppRuntime)];
    auto* runtime = new (runtimeStorage) Babylon::AppRuntime{};
    bool requestReceived{};
    {
        Babylon::ScriptLoader loader{*runtime};
        loader.LoadScript(server.Url() + "script.js");
        requestReceived = server.WaitForRequest();
    }
    runtime->~AppRuntime();
    std::memset(runtimeStorage, 0, sizeof(runtimeStorage));
    ASSERT_TRUE(requestReceived);

    server.Respond("var loaded = true;");
    ASSERT_TRUE(server.WaitForResponseSent());
    WaitForTransportCompletion();
}

TEST(Shutdown, XMLHttpRequestCompletionAfterRuntimeDestroyedIsDropped)
{
    HeldResponseServer server{};
    {
        Babylon::AppRuntime runtime{};
        runtime.Dispatch([url = server.Url() + "data"](Napi::Env env) {
            Babylon::Polyfills::XMLHttpRequest::Initialize(env);
            env.Global().Set("requestUrl", Napi::String::New(env, url));
            Napi::Eval(env, "var request = new XMLHttpRequest(); request.open('GET', requestUrl); request.send();", "xhr.js");
        });
        ASSERT_TRUE(server.WaitForRequest());
    }

    server.Respond("data");
    ASSERT_TRUE(server.WaitForResponseSent());
    WaitForTransportCompletion();
}
