#ifdef _WIN32
#include <WinSock2.h>
#include <WS2tcpip.h>
#endif

#include <Babylon/AppRuntime.h>
#include <gtest/gtest.h>
#include <Babylon/ScriptLoader.h>
#include <Babylon/Polyfills/AbortController.h>
#include <Babylon/Polyfills/Console.h>
#include <Babylon/Polyfills/Performance.h>
#include <Babylon/Polyfills/Scheduling.h>
#include <Babylon/Polyfills/URL.h>
#include <Babylon/Polyfills/WebSocket.h>
#include <Babylon/Polyfills/XMLHttpRequest.h>
#include <Babylon/Polyfills/Fetch.h>
#include <Babylon/Polyfills/Blob.h>
#include <Babylon/Polyfills/File.h>
#include <Babylon/Polyfills/TextDecoder.h>
#include <Babylon/Polyfills/TextEncoder.h>
#include <UrlLib/TestSupport/LoopbackHttpServer.h>
#include <cstdint>
#include <future>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

#include "TestWebSocketServer.h"

namespace
{
    const char* EnumToString(Babylon::Polyfills::Console::LogLevel logLevel)
    {
        switch (logLevel)
        {
            case Babylon::Polyfills::Console::LogLevel::Log:
                return "log";
            case Babylon::Polyfills::Console::LogLevel::Warn:
                return "warn";
            case Babylon::Polyfills::Console::LogLevel::Error:
                return "error";
        }

        return "unknown";
    }

#ifdef _WIN32
    class Utf8BomHttpServer final
    {
    public:
        Utf8BomHttpServer()
        {
            WSADATA winsockData{};
            if (WSAStartup(MAKEWORD(2, 2), &winsockData) != 0)
            {
                throw std::runtime_error{"WSAStartup failed"};
            }
            m_winsockStarted = true;

            m_socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (m_socket == INVALID_SOCKET)
            {
                Cleanup();
                throw std::runtime_error{"socket failed"};
            }

            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            address.sin_port = 0;
            if (bind(m_socket, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR ||
                listen(m_socket, 1) == SOCKET_ERROR)
            {
                Cleanup();
                throw std::runtime_error{"Failed to listen on loopback"};
            }

            int addressSize = sizeof(address);
            if (getsockname(m_socket, reinterpret_cast<sockaddr*>(&address), &addressSize) == SOCKET_ERROR)
            {
                Cleanup();
                throw std::runtime_error{"getsockname failed"};
            }

            m_url = "http://127.0.0.1:" + std::to_string(ntohs(address.sin_port)) + "/";
            m_thread = std::thread{[this] { Serve(); }};
        }

        ~Utf8BomHttpServer()
        {
            Cleanup();
        }

        Utf8BomHttpServer(const Utf8BomHttpServer&) = delete;
        Utf8BomHttpServer& operator=(const Utf8BomHttpServer&) = delete;

        const std::string& Url() const
        {
            return m_url;
        }

    private:
        static void SendAll(SOCKET socket, const char* data, size_t size)
        {
            while (size > 0)
            {
                const int sent = send(socket, data, static_cast<int>(size), 0);
                if (sent == SOCKET_ERROR)
                {
                    return;
                }
                data += sent;
                size -= static_cast<size_t>(sent);
            }
        }

        void Serve()
        {
            const SOCKET client = accept(m_socket, nullptr, nullptr);
            if (client == INVALID_SOCKET)
            {
                return;
            }

            char request[1024];
            recv(client, request, sizeof(request), 0);

            constexpr char body[] = "\xEF\xBB\xBF\xEF\xBB\xBF" "bom text";
            const std::string headers =
                "HTTP/1.1 200 OK\r\n"
                "Content-Type: text/plain; charset=utf-8\r\n"
                "Content-Length: " + std::to_string(sizeof(body) - 1) + "\r\n"
                "Connection: close\r\n\r\n";
            SendAll(client, headers.data(), headers.size());
            SendAll(client, body, sizeof(body) - 1);
            shutdown(client, SD_BOTH);
            closesocket(client);
        }

        void Cleanup()
        {
            if (m_socket != INVALID_SOCKET)
            {
                shutdown(m_socket, SD_BOTH);
                closesocket(m_socket);
                m_socket = INVALID_SOCKET;
            }
            if (m_thread.joinable())
            {
                m_thread.join();
            }
            if (m_winsockStarted)
            {
                WSACleanup();
                m_winsockStarted = false;
            }
        }

        SOCKET m_socket{INVALID_SOCKET};
        bool m_winsockStarted{};
        std::string m_url{};
        std::thread m_thread{};
    };
#endif
}

TEST(JavaScript, All)
{
    // Change this to true to wait for the JavaScript debugger to attach (only applies to V8)
    constexpr const bool waitForDebugger = false;

    // The XMLHttpRequest and fetch tests request their resources from this server instead of a
    // public host. It is declared first so that it outlives the runtime.
    UrlLib::TestSupport::LoopbackHttpServer httpServer{};
    ASSERT_TRUE(httpServer.Valid());
    const std::string loopbackHttpOrigin{httpServer.Origin()};
    const std::string loopbackClosedPortOrigin{UrlLib::TestSupport::LoopbackHttpServer::ClosedPortOrigin()};
    ASSERT_FALSE(loopbackClosedPortOrigin.empty());

    std::promise<int32_t> exitCodePromise;

    Babylon::AppRuntime::Options options{};

    options.UnhandledExceptionHandler = [&exitCodePromise](const Napi::Error& error) {
        std::cerr << "[Uncaught Error] " << Napi::GetErrorString(error) << std::endl;
        std::cerr.flush();

        exitCodePromise.set_value(-1);
    };

    if (waitForDebugger)
    {
        std::cout << "Waiting for debugger..." << std::endl;
        options.WaitForDebugger = true;
    }

    TestWebSocketServer webSocketServer{};
    const std::string webSocketTestUrl{webSocketServer.Url()};
    Babylon::AppRuntime runtime{options};

#ifdef _WIN32
    Utf8BomHttpServer utf8BomHttpServer{};
    const std::string utf8BomHttpUrl{utf8BomHttpServer.Url()};
#else
    const std::string utf8BomHttpUrl{};
#endif

    runtime.Dispatch([&exitCodePromise, loopbackHttpOrigin, loopbackClosedPortOrigin, utf8BomHttpUrl, webSocketTestUrl](Napi::Env env) mutable {
        Babylon::Polyfills::Console::Initialize(env, [env](const char* message, Babylon::Polyfills::Console::LogLevel logLevel) {
            std::cout << "[" << EnumToString(logLevel) << "] " << message;
            if (logLevel == Babylon::Polyfills::Console::LogLevel::Error)
            {
                std::string stack = Babylon::Polyfills::Console::CaptureCurrentJsStack(env);
                if (!stack.empty())
                {
                    std::cout << std::endl << stack;
                }
            }
            std::cout << std::endl;
            std::cout.flush();
        });

        Babylon::Polyfills::AbortController::Initialize(env);
        Babylon::Polyfills::Performance::Initialize(env);
        Babylon::Polyfills::Scheduling::Initialize(env);
        Babylon::Polyfills::URL::Initialize(env);
        Babylon::Polyfills::WebSocket::Initialize(env);
        Babylon::Polyfills::XMLHttpRequest::Initialize(env);
        Babylon::Polyfills::Fetch::Initialize(env);
        Babylon::Polyfills::Blob::Initialize(env);
        Babylon::Polyfills::File::Initialize(env);
        Babylon::Polyfills::TextDecoder::Initialize(env);
        Babylon::Polyfills::TextEncoder::Initialize(env);

        auto setExitCodeCallback = Napi::Function::New(
            env, [&exitCodePromise](const Napi::CallbackInfo& info) {
                Napi::Env env = info.Env();
                exitCodePromise.set_value(info[0].As<Napi::Number>().Int32Value());
            },
            "setExitCode");
        env.Global().Set("setExitCode", setExitCodeCallback);

        env.Global().Set("throwPendingAfterCallback", Napi::Function::New(env, [](const Napi::CallbackInfo& info) {
            info[0].As<Napi::Function>().Call({});
            Napi::TypeError::New(info.Env(), "pending exception after callback").ThrowAsJavaScriptException();
        }));

        env.Global().Set("hostPlatform", Napi::Value::From(env, JSRUNTIMEHOST_PLATFORM));
        env.Global().Set("hostEngine", Napi::Value::From(env, NAPI_JAVASCRIPT_ENGINE));
        env.Global().Set("loopbackHttpOrigin", Napi::Value::From(env, loopbackHttpOrigin));
        env.Global().Set("loopbackClosedPortOrigin", Napi::Value::From(env, loopbackClosedPortOrigin));
        env.Global().Set("utf8BomHttpUrl", Napi::Value::From(env, utf8BomHttpUrl));
        env.Global().Set("webSocketTestUrl", Napi::Value::From(env, webSocketTestUrl));

        auto getPropertyNamesCallback = Napi::Function::New(
            env, [](const Napi::CallbackInfo& info) -> Napi::Value {
                return info[0].As<Napi::Object>().GetPropertyNames();
            },
            "napiGetPropertyNames");
        env.Global().Set("napiGetPropertyNames", getPropertyNamesCallback);

#ifndef JSRUNTIMEHOST_NAPI_ENGINE_JSI
        auto getPropertyNamesRawCallback = Napi::Function::New(
            env, [](const Napi::CallbackInfo& info) -> Napi::Value {
                napi_env rawEnv{info.Env()};
                napi_value result{};
                const napi_status status{napi_get_property_names(rawEnv, info[0], &result)};
                if (status != napi_ok)
                {
                    bool isExceptionPending{};
                    if (napi_is_exception_pending(rawEnv, &isExceptionPending) == napi_ok && isExceptionPending)
                    {
                        napi_value error{};
                        if (napi_get_and_clear_last_exception(rawEnv, &error) == napi_ok)
                        {
                            throw Napi::Error{info.Env(), error};
                        }
                    }

                    throw Napi::Error::New(info.Env(), "napi_get_property_names failed with status " + std::to_string(status));
                }

                return Napi::Value{rawEnv, result};
            },
            "napiGetPropertyNamesRaw");
        env.Global().Set("napiGetPropertyNamesRaw", getPropertyNamesRawCallback);
#endif
    });

    Babylon::ScriptLoader loader{runtime};
    loader.Eval("location = { href: '' };", ""); // Required for Mocha.js as we do not have a location
    loader.LoadScript("app:///Assets/tests.js");

    auto exitCode{exitCodePromise.get_future().get()};

    EXPECT_EQ(exitCode, 0);
}
