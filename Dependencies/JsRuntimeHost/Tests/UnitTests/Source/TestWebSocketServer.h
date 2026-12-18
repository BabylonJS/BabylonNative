#pragma once

#include <memory>
#include <string>

class TestWebSocketServer final
{
public:
    TestWebSocketServer();
    ~TestWebSocketServer();

    TestWebSocketServer(const TestWebSocketServer&) = delete;
    TestWebSocketServer& operator=(const TestWebSocketServer&) = delete;

    const std::string& Url() const;

private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
};
