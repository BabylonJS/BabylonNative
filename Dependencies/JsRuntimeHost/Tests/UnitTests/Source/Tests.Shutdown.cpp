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
#include <Babylon/JsRuntime.h>
#include <Babylon/JsRuntimeScheduler.h>
#include <Babylon/Polyfills/XMLHttpRequest.h>
#include <Babylon/ScriptLoader.h>
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>

#ifndef JSRUNTIMEHOST_JSRUNTIME_TEST_HOOKS
#error "Tests.Shutdown.cpp requires JSRUNTIMEHOST_JSRUNTIME_TEST_HOOKS"
#endif

namespace Babylon::Internal
{
    // Test-only hook defined in JsRuntime.cpp. It runs on the dropping thread after work
    // dispatched to a shut down runtime has been destroyed.
    void SetDroppedDispatchTestHook(std::function<void()> hook);
}

namespace Babylon::Polyfills::Internal
{
    // Test-only hook defined in XMLHttpRequest.cpp. It reports whether the anchor's
    // engine reference was released before its storage is deleted.
    void SetXMLHttpRequestAnchorReleaseTestHook(std::function<void(bool)> hook);
}

namespace
{
    using namespace std::chrono_literals;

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
            {
                // Wake a recv() or send() on the accepted connection; closing the listener doesn't.
                std::scoped_lock lock{m_clientMutex};
                m_stopping = true;
                if (m_client != InvalidSocket)
                {
                    ShutdownSocket(m_client);
                }
            }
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
            return m_requestReceived.wait_for(10s) == std::future_status::ready;
        }

        void Respond(std::string body)
        {
            std::call_once(m_respondOnce, [this, &body] { m_respond.set_value(std::move(body)); });
        }

        bool WaitForResponseSent()
        {
            return m_responseSent.wait_for(10s) == std::future_status::ready;
        }

    private:
        void Serve()
        {
            const NativeSocket client = ::accept(m_listener, nullptr, nullptr);
            if (client == InvalidSocket)
            {
                return;
            }
            {
                std::scoped_lock lock{m_clientMutex};
                if (m_stopping)
                {
                    CloseSocket(client);
                    return;
                }
                m_client = client;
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
            {
                std::scoped_lock lock{m_clientMutex};
                m_client = InvalidSocket;
            }
            ShutdownSocket(client);
            CloseSocket(client);
            m_responseSentPromise.set_value();
        }

        NativeSocket m_listener{InvalidSocket};
        std::mutex m_clientMutex{};
        NativeSocket m_client{InvalidSocket};
        bool m_stopping{};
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

    // Counts work dropped because its runtime was shut down. The count is updated after the
    // dropped work, including the request it holds, has been destroyed.
    class DroppedDispatchObserver final
    {
    public:
        DroppedDispatchObserver()
        {
            Babylon::Internal::SetDroppedDispatchTestHook([state = m_state] {
                {
                    std::scoped_lock lock{state->Mutex};
                    ++state->Count;
                }
                state->Changed.notify_all();
            });
        }

        ~DroppedDispatchObserver()
        {
            Babylon::Internal::SetDroppedDispatchTestHook({});
        }

        DroppedDispatchObserver(const DroppedDispatchObserver&) = delete;
        DroppedDispatchObserver& operator=(const DroppedDispatchObserver&) = delete;

        size_t Count() const
        {
            std::scoped_lock lock{m_state->Mutex};
            return m_state->Count;
        }

        bool WaitForCountAbove(size_t count) const
        {
            std::unique_lock lock{m_state->Mutex};
            return m_state->Changed.wait_for(lock, 10s, [this, count] { return m_state->Count > count; });
        }

    private:
        struct State
        {
            std::mutex Mutex{};
            std::condition_variable Changed{};
            size_t Count{};
        };
        std::shared_ptr<State> m_state{std::make_shared<State>()};
    };

    class AnchorReleaseObserver final
    {
    public:
        AnchorReleaseObserver()
        {
            Babylon::Polyfills::Internal::SetXMLHttpRequestAnchorReleaseTestHook([state = m_state](bool referenceEmpty) {
                {
                    std::scoped_lock lock{state->Mutex};
                    state->ReferenceEmpty = referenceEmpty;
                    state->Invoked = true;
                }
                state->Changed.notify_all();
            });
        }

        ~AnchorReleaseObserver()
        {
            Babylon::Polyfills::Internal::SetXMLHttpRequestAnchorReleaseTestHook({});
        }

        AnchorReleaseObserver(const AnchorReleaseObserver&) = delete;
        AnchorReleaseObserver& operator=(const AnchorReleaseObserver&) = delete;

        bool Wait(bool& referenceEmpty) const
        {
            std::unique_lock lock{m_state->Mutex};
            if (!m_state->Changed.wait_for(lock, 10s, [this] { return m_state->Invoked; }))
            {
                return false;
            }

            referenceEmpty = m_state->ReferenceEmpty;
            return true;
        }

    private:
        struct State
        {
            std::mutex Mutex{};
            std::condition_variable Changed{};
            bool Invoked{};
            bool ReferenceEmpty{};
        };
        std::shared_ptr<State> m_state{std::make_shared<State>()};
    };

    // Exits the process if a test doesn't finish in time, so a hang in runtime or server teardown
    // fails the run instead of stalling the job. Declare it first so it covers every destructor.
    class Watchdog final
    {
    public:
        Watchdog()
            : m_thread{[this] {
                std::unique_lock lock{m_mutex};
                if (!m_done.wait_for(lock, 60s, [this] { return m_finished; }))
                {
                    std::cerr << "Shutdown test did not finish within 60s; exiting instead of hanging." << std::endl;
                    std::quick_exit(EXIT_FAILURE);
                }
            }}
        {
        }

        ~Watchdog()
        {
            {
                std::scoped_lock lock{m_mutex};
                m_finished = true;
            }
            m_done.notify_all();
            m_thread.join();
        }

        Watchdog(const Watchdog&) = delete;
        Watchdog& operator=(const Watchdog&) = delete;

    private:
        std::mutex m_mutex{};
        std::condition_variable m_done{};
        bool m_finished{};
        std::thread m_thread;
    };
}

TEST(Shutdown, ScriptLoaderCompletionAfterRuntimeDestroyedIsDropped)
{
    Watchdog watchdog{};
    DroppedDispatchObserver dropped{};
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

    const size_t droppedBeforeResponse = dropped.Count();
    server.Respond("var loaded = true;");
    ASSERT_TRUE(server.WaitForResponseSent());
    EXPECT_TRUE(dropped.WaitForCountAbove(droppedBeforeResponse)) << "the script load completion was not dropped";
}

TEST(Shutdown, XMLHttpRequestCompletionAfterRuntimeDestroyedIsDropped)
{
    Watchdog watchdog{};
    DroppedDispatchObserver dropped{};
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

    const size_t droppedBeforeResponse = dropped.Count();
    server.Respond("data");
    ASSERT_TRUE(server.WaitForResponseSent());
    EXPECT_TRUE(dropped.WaitForCountAbove(droppedBeforeResponse)) << "the XMLHttpRequest completion was not dropped";
}

TEST(Shutdown, XMLHttpRequestCompletionReleasesAnchor)
{
    Watchdog watchdog{};
    AnchorReleaseObserver anchorRelease{};
    HeldResponseServer server{};
    Babylon::AppRuntime runtime{};
    runtime.Dispatch([url = server.Url() + "data"](Napi::Env env) {
        Babylon::Polyfills::XMLHttpRequest::Initialize(env);
        env.Global().Set("requestUrl", Napi::String::New(env, url));
        Napi::Eval(env, "var request = new XMLHttpRequest(); request.open('GET', requestUrl); request.send();", "xhr.js");
    });
    ASSERT_TRUE(server.WaitForRequest());

    server.Respond("data");
    ASSERT_TRUE(server.WaitForResponseSent());

    bool referenceEmpty{};
    ASSERT_TRUE(anchorRelease.Wait(referenceEmpty)) << "the XMLHttpRequest anchor was not released";
    EXPECT_TRUE(referenceEmpty) << "the completed request retained its engine handle";
}

TEST(Shutdown, JsRuntimeSchedulerDropRetainsOnlyJavaScriptState)
{
    Watchdog watchdog{};
    DroppedDispatchObserver dropped{};
    std::optional<Babylon::JsRuntimeScheduler> scheduler{};
    std::promise<void> schedulerCreated{};
    auto schedulerCreatedFuture = schedulerCreated.get_future();
    {
        Babylon::AppRuntime runtime{};
        runtime.Dispatch([&](Napi::Env env) {
            scheduler.emplace(Babylon::JsRuntime::GetFromJavaScript(env));
            schedulerCreated.set_value();
        });
        ASSERT_EQ(schedulerCreatedFuture.wait_for(10s), std::future_status::ready);
    }

    struct TrackedState final
    {
        std::shared_ptr<std::atomic_bool> Destroyed;

        explicit TrackedState(std::shared_ptr<std::atomic_bool> destroyed)
            : Destroyed{std::move(destroyed)}
        {
        }

        ~TrackedState()
        {
            Destroyed->store(true);
        }
    };

    auto javascriptStateDestroyed = std::make_shared<std::atomic_bool>(false);
    auto nativeStateDestroyed = std::make_shared<std::atomic_bool>(false);
    auto javascriptState = std::make_unique<TrackedState>(javascriptStateDestroyed);
    auto* javascriptStatePtr = javascriptState.get();
    auto nativeState = std::make_unique<TrackedState>(nativeStateDestroyed);

    const size_t droppedBeforeDispatch = dropped.Count();
    scheduler->DispatchWithJavaScriptState(
        std::move(javascriptState),
        [nativeState{std::move(nativeState)}](TrackedState&) {});

    ASSERT_TRUE(dropped.WaitForCountAbove(droppedBeforeDispatch));
    EXPECT_TRUE(nativeStateDestroyed->load()) << "native captures were retained after dispatch was dropped";
    EXPECT_FALSE(javascriptStateDestroyed->load()) << "JavaScript state was released after runtime shutdown";

    delete javascriptStatePtr;
    EXPECT_TRUE(javascriptStateDestroyed->load());
}
