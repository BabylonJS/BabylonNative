#include "TestWebSocketServer.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <vector>

#if defined(_WIN32)
#include <WinSock2.h>
#include <WS2tcpip.h>
#else
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace
{
#if defined(_WIN32)
    using NativeSocket = SOCKET;
    using SocketLength = int;
    constexpr NativeSocket InvalidSocket{INVALID_SOCKET};
    constexpr int SendFlags{};
    constexpr int SelectSocketCount(NativeSocket)
    {
        return 0;
    }

    void CloseSocket(NativeSocket socket)
    {
        closesocket(socket);
    }

    void ShutdownSocket(NativeSocket socket)
    {
        shutdown(socket, SD_BOTH);
    }
#else
    using NativeSocket = int;
    using SocketLength = socklen_t;
    constexpr NativeSocket InvalidSocket{-1};
#if defined(MSG_NOSIGNAL)
    constexpr int SendFlags{MSG_NOSIGNAL};
#else
    constexpr int SendFlags{};
#endif
    constexpr int SelectSocketCount(NativeSocket socket)
    {
        return socket + 1;
    }

    void CloseSocket(NativeSocket socket)
    {
        close(socket);
    }

    void ShutdownSocket(NativeSocket socket)
    {
        shutdown(socket, SHUT_RDWR);
    }
#endif

    uint32_t RotateLeft(uint32_t value, uint32_t count)
    {
        return (value << count) | (value >> (32 - count));
    }

    std::array<uint8_t, 20> Sha1(std::string_view input)
    {
        const uint64_t bitLength{static_cast<uint64_t>(input.size()) * 8};
        std::vector<uint8_t> data{input.begin(), input.end()};
        data.push_back(0x80);
        while ((data.size() % 64) != 56)
        {
            data.push_back(0);
        }
        for (int shift = 56; shift >= 0; shift -= 8)
        {
            data.push_back(static_cast<uint8_t>(bitLength >> shift));
        }

        uint32_t h0{0x67452301};
        uint32_t h1{0xEFCDAB89};
        uint32_t h2{0x98BADCFE};
        uint32_t h3{0x10325476};
        uint32_t h4{0xC3D2E1F0};
        for (size_t offset{}; offset < data.size(); offset += 64)
        {
            std::array<uint32_t, 80> words{};
            for (size_t i{}; i < 16; ++i)
            {
                const size_t index{offset + i * 4};
                words[i] =
                    static_cast<uint32_t>(data[index]) << 24 |
                    static_cast<uint32_t>(data[index + 1]) << 16 |
                    static_cast<uint32_t>(data[index + 2]) << 8 |
                    static_cast<uint32_t>(data[index + 3]);
            }
            for (size_t i{16}; i < words.size(); ++i)
            {
                words[i] = RotateLeft(words[i - 3] ^ words[i - 8] ^ words[i - 14] ^ words[i - 16], 1);
            }

            uint32_t a{h0};
            uint32_t b{h1};
            uint32_t c{h2};
            uint32_t d{h3};
            uint32_t e{h4};
            for (size_t i{}; i < words.size(); ++i)
            {
                uint32_t function{};
                uint32_t constant{};
                if (i < 20)
                {
                    function = (b & c) | ((~b) & d);
                    constant = 0x5A827999;
                }
                else if (i < 40)
                {
                    function = b ^ c ^ d;
                    constant = 0x6ED9EBA1;
                }
                else if (i < 60)
                {
                    function = (b & c) | (b & d) | (c & d);
                    constant = 0x8F1BBCDC;
                }
                else
                {
                    function = b ^ c ^ d;
                    constant = 0xCA62C1D6;
                }
                const uint32_t temporary{RotateLeft(a, 5) + function + e + constant + words[i]};
                e = d;
                d = c;
                c = RotateLeft(b, 30);
                b = a;
                a = temporary;
            }
            h0 += a;
            h1 += b;
            h2 += c;
            h3 += d;
            h4 += e;
        }

        std::array<uint8_t, 20> digest{};
        const std::array<uint32_t, 5> hashes{h0, h1, h2, h3, h4};
        for (size_t i{}; i < hashes.size(); ++i)
        {
            digest[i * 4] = static_cast<uint8_t>(hashes[i] >> 24);
            digest[i * 4 + 1] = static_cast<uint8_t>(hashes[i] >> 16);
            digest[i * 4 + 2] = static_cast<uint8_t>(hashes[i] >> 8);
            digest[i * 4 + 3] = static_cast<uint8_t>(hashes[i]);
        }
        return digest;
    }

    std::string Base64(const uint8_t* data, size_t size)
    {
        static constexpr char Alphabet[]{"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"};
        std::string result{};
        result.reserve(((size + 2) / 3) * 4);
        for (size_t offset{}; offset < size; offset += 3)
        {
            const uint32_t value{
                static_cast<uint32_t>(data[offset]) << 16 |
                (offset + 1 < size ? static_cast<uint32_t>(data[offset + 1]) << 8 : 0) |
                (offset + 2 < size ? static_cast<uint32_t>(data[offset + 2]) : 0)};
            result.push_back(Alphabet[(value >> 18) & 0x3F]);
            result.push_back(Alphabet[(value >> 12) & 0x3F]);
            result.push_back(offset + 1 < size ? Alphabet[(value >> 6) & 0x3F] : '=');
            result.push_back(offset + 2 < size ? Alphabet[value & 0x3F] : '=');
        }
        return result;
    }

    bool SendAll(NativeSocket socket, const uint8_t* data, size_t size)
    {
        while (size > 0)
        {
            const auto sent{send(socket, reinterpret_cast<const char*>(data), static_cast<int>((std::min)(size, static_cast<size_t>((std::numeric_limits<int>::max)()))), SendFlags)};
            if (sent <= 0)
            {
                return false;
            }
            data += sent;
            size -= static_cast<size_t>(sent);
        }
        return true;
    }

    bool SendAll(NativeSocket socket, std::string_view data)
    {
        return SendAll(socket, reinterpret_cast<const uint8_t*>(data.data()), data.size());
    }

    bool ReceiveExact(NativeSocket socket, uint8_t* data, size_t size)
    {
        while (size > 0)
        {
            const auto received{recv(socket, reinterpret_cast<char*>(data), static_cast<int>((std::min)(size, static_cast<size_t>((std::numeric_limits<int>::max)()))), 0)};
            if (received <= 0)
            {
                return false;
            }
            data += received;
            size -= static_cast<size_t>(received);
        }
        return true;
    }

    std::string HeaderValue(const std::string& request, std::string_view header)
    {
        std::string lowercaseRequest{request};
        std::transform(lowercaseRequest.begin(), lowercaseRequest.end(), lowercaseRequest.begin(), [](unsigned char character) {
            return static_cast<char>(std::tolower(character));
        });
        std::string lowercaseHeader{header};
        std::transform(lowercaseHeader.begin(), lowercaseHeader.end(), lowercaseHeader.begin(), [](unsigned char character) {
            return static_cast<char>(std::tolower(character));
        });
        const std::string prefix{"\r\n" + lowercaseHeader + ":"};
        const size_t start{lowercaseRequest.find(prefix)};
        if (start == std::string::npos)
        {
            return {};
        }
        const size_t valueStart{start + prefix.size()};
        const size_t end{request.find("\r\n", valueStart)};
        const size_t first{request.find_first_not_of(" \t", valueStart)};
        if (first == std::string::npos || first >= end)
        {
            return {};
        }
        return request.substr(first, end - first);
    }

    std::string RequestPath(const std::string& request)
    {
        const size_t firstSpace{request.find(' ')};
        const size_t secondSpace{request.find(' ', firstSpace + 1)};
        if (firstSpace == std::string::npos || secondSpace == std::string::npos)
        {
            return {};
        }
        return request.substr(firstSpace + 1, secondSpace - firstSpace - 1);
    }

    bool HasCompleteRequestHeaders(std::string_view request)
    {
        return request.find("\r\n\r\n") != std::string_view::npos;
    }

    bool IsSupportedFrameHeader(uint8_t firstByte, uint8_t secondByte)
    {
        const uint8_t opcode{static_cast<uint8_t>(firstByte & 0x0F)};
        const bool isControlFrame{opcode >= 0x8};
        const uint8_t payloadSize{static_cast<uint8_t>(secondByte & 0x7F)};
        return (firstByte & 0x80) != 0 &&
               (firstByte & 0x70) == 0 &&
               (secondByte & 0x80) != 0 &&
               (!isControlFrame || payloadSize <= 125) &&
               (opcode == 0x1 || opcode == 0x8 || opcode == 0x9 || opcode == 0xA);
    }

    bool SendFrame(NativeSocket socket, uint8_t opcode, std::string_view payload)
    {
        std::vector<uint8_t> frame{};
        frame.reserve(payload.size() + 10);
        frame.push_back(static_cast<uint8_t>(0x80 | opcode));
        if (payload.size() <= 125)
        {
            frame.push_back(static_cast<uint8_t>(payload.size()));
        }
        else if (payload.size() <= (std::numeric_limits<uint16_t>::max)())
        {
            frame.push_back(126);
            frame.push_back(static_cast<uint8_t>(payload.size() >> 8));
            frame.push_back(static_cast<uint8_t>(payload.size()));
        }
        else
        {
            frame.push_back(127);
            for (int shift = 56; shift >= 0; shift -= 8)
            {
                frame.push_back(static_cast<uint8_t>(static_cast<uint64_t>(payload.size()) >> shift));
            }
        }
        frame.insert(frame.end(), payload.begin(), payload.end());
        return SendAll(socket, frame.data(), frame.size());
    }
}

class TestWebSocketServer::Impl final
{
public:
    Impl()
    {
#if defined(_WIN32)
        WSADATA winsockData{};
        if (WSAStartup(MAKEWORD(2, 2), &winsockData) != 0)
        {
            throw std::runtime_error{"WSAStartup failed"};
        }
        m_winsockStarted = true;
#endif

        m_listenSocket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (m_listenSocket == InvalidSocket)
        {
            Cleanup();
            throw std::runtime_error{"Failed to create WebSocket test socket"};
        }

        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = 0;
        if (bind(m_listenSocket, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
            listen(m_listenSocket, 8) != 0)
        {
            Cleanup();
            throw std::runtime_error{"Failed to listen for WebSocket tests"};
        }

        SocketLength addressSize{static_cast<SocketLength>(sizeof(address))};
        if (getsockname(m_listenSocket, reinterpret_cast<sockaddr*>(&address), &addressSize) != 0)
        {
            Cleanup();
            throw std::runtime_error{"Failed to read WebSocket test port"};
        }

        m_url = "ws://127.0.0.1:" + std::to_string(ntohs(address.sin_port));
        m_acceptThread = std::thread{[this] {
            AcceptConnections();
        }};
    }

    ~Impl()
    {
        Cleanup();
    }

    const std::string& Url() const
    {
        return m_url;
    }

private:
    void Cleanup()
    {
        m_stopping = true;
        if (m_acceptThread.joinable())
        {
            m_acceptThread.join();
        }
        if (m_listenSocket != InvalidSocket)
        {
            ShutdownSocket(m_listenSocket);
            CloseSocket(m_listenSocket);
            m_listenSocket = InvalidSocket;
        }
        {
            std::lock_guard lock{m_clientsMutex};
            for (NativeSocket client : m_clients)
            {
                ShutdownSocket(client);
            }
        }
        for (auto& worker : m_workers)
        {
            if (worker.joinable())
            {
                worker.join();
            }
        }
#if defined(_WIN32)
        if (m_winsockStarted)
        {
            WSACleanup();
            m_winsockStarted = false;
        }
#endif
    }

    void AcceptConnections()
    {
        while (!m_stopping)
        {
            fd_set readSet{};
            FD_ZERO(&readSet);
            FD_SET(m_listenSocket, &readSet);
            timeval timeout{};
            timeout.tv_usec = 100000;
            const int selected{select(SelectSocketCount(m_listenSocket), &readSet, nullptr, nullptr, &timeout)};
            if (selected < 0)
            {
                return;
            }
            if (selected == 0 || m_stopping)
            {
                continue;
            }
            const NativeSocket client{accept(m_listenSocket, nullptr, nullptr)};
            if (client == InvalidSocket)
            {
                return;
            }
#if defined(__APPLE__)
            const int noSignal{1};
            setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &noSignal, sizeof(noSignal));
#endif
            {
                std::lock_guard lock{m_clientsMutex};
                m_clients.insert(client);
            }
            m_workers.emplace_back([this, client] {
                ServeClient(client);
                {
                    std::lock_guard lock{m_clientsMutex};
                    m_clients.erase(client);
                }
                ShutdownSocket(client);
                CloseSocket(client);
            });
        }
    }

    void ServeClient(NativeSocket client)
    {
        std::string request{};
        std::array<char, 1024> buffer{};
        while (request.find("\r\n\r\n") == std::string::npos && request.size() < 16 * 1024)
        {
            const auto received{recv(client, buffer.data(), static_cast<int>(buffer.size()), 0)};
            if (received <= 0)
            {
                return;
            }
            request.append(buffer.data(), static_cast<size_t>(received));
        }
        if (!HasCompleteRequestHeaders(request))
        {
            return;
        }

        const std::string path{RequestPath(request)};
        const std::string key{HeaderValue(request, "Sec-WebSocket-Key")};
        if (key.empty())
        {
            return;
        }
        const auto digest{Sha1(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11")};
        const std::string accept{Base64(digest.data(), digest.size())};
        const std::string response{
            "HTTP/1.1 101 Switching Protocols\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            "Sec-WebSocket-Accept: " +
            accept + "\r\n\r\n"};
        if (!SendAll(client, response) || path != "/echo")
        {
            return;
        }

        while (!m_stopping)
        {
            std::array<uint8_t, 2> header{};
            if (!ReceiveExact(client, header.data(), header.size()))
            {
                return;
            }
            const uint8_t opcode{static_cast<uint8_t>(header[0] & 0x0F)};
            if (!IsSupportedFrameHeader(header[0], header[1]))
            {
                const std::array<char, 2> protocolError{
                    static_cast<char>(1002 >> 8),
                    static_cast<char>(1002 & 0xFF)};
                SendFrame(client, 0x8, std::string_view{protocolError.data(), protocolError.size()});
                return;
            }
            uint64_t payloadSize{static_cast<uint64_t>(header[1] & 0x7F)};
            if (payloadSize == 126)
            {
                std::array<uint8_t, 2> sizeBytes{};
                if (!ReceiveExact(client, sizeBytes.data(), sizeBytes.size()))
                {
                    return;
                }
                payloadSize = static_cast<uint64_t>(sizeBytes[0]) << 8 | sizeBytes[1];
            }
            else if (payloadSize == 127)
            {
                std::array<uint8_t, 8> sizeBytes{};
                if (!ReceiveExact(client, sizeBytes.data(), sizeBytes.size()))
                {
                    return;
                }
                payloadSize = 0;
                for (uint8_t byte : sizeBytes)
                {
                    payloadSize = payloadSize << 8 | byte;
                }
            }
            if (payloadSize > 1024 * 1024)
            {
                return;
            }

            std::array<uint8_t, 4> mask{};
            if (!ReceiveExact(client, mask.data(), mask.size()))
            {
                return;
            }
            std::string payload(static_cast<size_t>(payloadSize), '\0');
            if (!ReceiveExact(client, reinterpret_cast<uint8_t*>(payload.data()), payload.size()))
            {
                return;
            }
            for (size_t i{}; i < payload.size(); ++i)
            {
                payload[i] = static_cast<char>(static_cast<uint8_t>(payload[i]) ^ mask[i % mask.size()]);
            }

            if (opcode == 0x8)
            {
                if (payload.empty())
                {
                    payload.push_back(static_cast<char>(1000 >> 8));
                    payload.push_back(static_cast<char>(1000 & 0xFF));
                }
                SendFrame(client, 0x8, payload);
                return;
            }
            if (opcode == 0x9)
            {
                if (!SendFrame(client, 0xA, payload))
                {
                    return;
                }
                continue;
            }
            if (opcode == 0xA)
            {
                continue;
            }
            if (opcode != 0x1 || !SendFrame(client, 0x1, payload))
            {
                return;
            }
        }
    }

    NativeSocket m_listenSocket{InvalidSocket};
    std::string m_url{};
    std::atomic<bool> m_stopping{};
    std::thread m_acceptThread{};
    std::vector<std::thread> m_workers{};
    std::mutex m_clientsMutex{};
    std::unordered_set<NativeSocket> m_clients{};
#if defined(_WIN32)
    bool m_winsockStarted{};
#endif
};

TestWebSocketServer::TestWebSocketServer()
    : m_impl{std::make_unique<Impl>()}
{
}

TestWebSocketServer::~TestWebSocketServer() = default;

const std::string& TestWebSocketServer::Url() const
{
    return m_impl->Url();
}

TEST(TestWebSocketServerProtocol, ValidatesRequestAndFrameHeaders)
{
    EXPECT_FALSE(HasCompleteRequestHeaders("GET /echo HTTP/1.1\r\nHost: localhost\r\n"));
    EXPECT_TRUE(HasCompleteRequestHeaders("GET /echo HTTP/1.1\r\nHost: localhost\r\n\r\n"));

    EXPECT_TRUE(IsSupportedFrameHeader(0x81, 0x80));
    EXPECT_TRUE(IsSupportedFrameHeader(0x89, 0x80 | 125));
    EXPECT_TRUE(IsSupportedFrameHeader(0x8A, 0x80));
    EXPECT_FALSE(IsSupportedFrameHeader(0x01, 0x80));
    EXPECT_FALSE(IsSupportedFrameHeader(0xC1, 0x80));
    EXPECT_FALSE(IsSupportedFrameHeader(0x89, 0x80 | 126));
    EXPECT_FALSE(IsSupportedFrameHeader(0x80, 0x80));
}
