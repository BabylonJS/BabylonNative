#include <gtest/gtest.h>

#include <Babylon/Embedding/Runtime.h>
#include <Babylon/Embedding/View.h>
#include <Babylon/Graphics/Device.h>

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <exception>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

extern Babylon::Graphics::Configuration g_deviceConfig;

namespace
{
    using namespace std::chrono_literals;

    constexpr auto LifecycleTimeout = 30s;

    class TestTimeout
    {
    public:
        explicit TestTimeout(const char* testName)
            : m_thread{[this, testName] {
                std::unique_lock lock{m_mutex};
                if (!m_condition.wait_for(lock, LifecycleTimeout, [this] { return m_finished; }))
                {
                    std::cerr << testName << " exceeded the 30 second lifecycle timeout." << std::endl;
                    std::quick_exit(1);
                }
            }}
        {
        }

        ~TestTimeout()
        {
            {
                std::lock_guard lock{m_mutex};
                m_finished = true;
            }
            m_condition.notify_one();
            m_thread.join();
        }

        TestTimeout(const TestTimeout&) = delete;
        TestTimeout& operator=(const TestTimeout&) = delete;

    private:
        std::mutex m_mutex;
        std::condition_variable m_condition;
        bool m_finished{};
        std::thread m_thread;
    };

    struct LogState
    {
        std::mutex Mutex;
        std::vector<std::string> FatalMessages;
    };

    Babylon::Embedding::RuntimeOptions MakeRuntimeOptions(const std::shared_ptr<LogState>& logState)
    {
        Babylon::Embedding::RuntimeOptions options{};
        options.enableDebugTrace = true;
        options.log = [logState](Babylon::Embedding::LogLevel level, std::string_view message) {
            if (level == Babylon::Embedding::LogLevel::Fatal)
            {
                std::lock_guard lock{logState->Mutex};
                logState->FatalMessages.emplace_back(message);
            }
        };
        return options;
    }

    void ExpectNoFatalMessages(const std::shared_ptr<LogState>& logState)
    {
        std::lock_guard lock{logState->Mutex};
        EXPECT_TRUE(logState->FatalMessages.empty())
            << (logState->FatalMessages.empty() ? "" : logState->FatalMessages.front());
    }
}

TEST(EmbeddingLifecycle, AttachDetachResizeRenderSuspendResumeAndQueuedHostCalls)
{
    TestTimeout timeout{"EmbeddingLifecycle.AttachDetachResizeRenderSuspendResumeAndQueuedHostCalls"};
    auto logState = std::make_shared<LogState>();
    auto runtime = std::make_unique<Babylon::Embedding::Runtime>(MakeRuntimeOptions(logState));

    auto queuedResult = std::make_shared<std::promise<int>>();
    auto queuedFuture = queuedResult->get_future();
    runtime->Eval("globalThis.embeddingLifecycleValue = 41;", "embedding-lifecycle.js");
    runtime->RunOnJsThread(
        [queuedResult](Napi::Env env) {
            try
            {
                queuedResult->set_value(
                    env.Global().Get("embeddingLifecycleValue").As<Napi::Number>().Int32Value() + 1);
            }
            catch (...)
            {
                queuedResult->set_exception(std::current_exception());
            }
        },
        true);

    runtime->Suspend();
    EXPECT_TRUE(runtime->IsSuspended());

    auto view = std::make_unique<Babylon::Embedding::View>(*runtime, g_deviceConfig.Window);
    view->Resize(64, 48, Babylon::Embedding::CoordinateUnits::Logical);
    view->RenderFrame();
    EXPECT_EQ(queuedFuture.wait_for(100ms), std::future_status::timeout);

    runtime->Resume();
    ASSERT_FALSE(runtime->IsSuspended());
    ASSERT_EQ(queuedFuture.wait_for(LifecycleTimeout), std::future_status::ready);
    EXPECT_EQ(queuedFuture.get(), 42);

    auto immediateCall = std::make_shared<std::promise<void>>();
    auto immediateFuture = immediateCall->get_future();
    runtime->RunOnJsThread([immediateCall](Napi::Env) { immediateCall->set_value(); });
    ASSERT_EQ(immediateFuture.wait_for(LifecycleTimeout), std::future_status::ready);

    view->RenderFrame();
    view->Resize(80, 60, Babylon::Embedding::CoordinateUnits::Logical);
    view->RenderFrame();

    runtime->Suspend();
    runtime->Suspend();
    EXPECT_TRUE(runtime->IsSuspended());
    view->RenderFrame();
    runtime->Resume();
    EXPECT_TRUE(runtime->IsSuspended());
    view->RenderFrame();
    runtime->Resume();
    EXPECT_FALSE(runtime->IsSuspended());
    view->RenderFrame();

    const auto attachSecondView = [&] {
        Babylon::Embedding::View secondView{*runtime, g_deviceConfig.Window};
    };
    EXPECT_THROW(attachSecondView(), std::runtime_error);

    view.reset();
    view = std::make_unique<Babylon::Embedding::View>(*runtime, g_deviceConfig.Window);
    view->Resize(96, 72, Babylon::Embedding::CoordinateUnits::Logical);
    view->RenderFrame();
    view.reset();
    runtime.reset();

    ExpectNoFatalMessages(logState);
}

TEST(EmbeddingLifecycle, ViewOutlivesOuterRuntime)
{
    TestTimeout timeout{"EmbeddingLifecycle.ViewOutlivesOuterRuntime"};
    auto logState = std::make_shared<LogState>();
    auto runtime = std::make_unique<Babylon::Embedding::Runtime>(MakeRuntimeOptions(logState));

    auto initialized = std::make_shared<std::promise<void>>();
    auto initializedFuture = initialized->get_future();
    runtime->RunOnJsThread([initialized](Napi::Env) { initialized->set_value(); });

    auto view = std::make_unique<Babylon::Embedding::View>(*runtime, g_deviceConfig.Window);
    view->Resize(64, 48, Babylon::Embedding::CoordinateUnits::Logical);
    ASSERT_EQ(initializedFuture.wait_for(LifecycleTimeout), std::future_status::ready);

    runtime.reset();

    view->RenderFrame();
    view->Resize(80, 60, Babylon::Embedding::CoordinateUnits::Logical);
    view->RenderFrame();
    view.reset();

    ExpectNoFatalMessages(logState);
}
