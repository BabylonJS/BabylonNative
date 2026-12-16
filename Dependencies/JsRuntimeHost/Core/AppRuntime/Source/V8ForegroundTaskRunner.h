#pragma once

#include "DelayedTaskScheduler.h"
#include "V8Version.h"
#include <napi/env.h>

#include <functional>
#include <memory>

namespace Babylon::Internal
{
    class V8ForegroundTaskRunner final : public v8::TaskRunner
    {
    public:
        using DispatchFunction = std::function<void(std::shared_ptr<v8::Task>)>;
        using ScheduleFunction = std::function<DelayedTaskScheduler::Id(DelayedTaskScheduler::TimePoint, DelayedTaskScheduler::Callback)>;
        using CancelFunction = std::function<void(DelayedTaskScheduler::Id)>;

        V8ForegroundTaskRunner(DispatchFunction dispatch, ScheduleFunction schedule, CancelFunction cancel);
        ~V8ForegroundTaskRunner() override;

        static DelayedTaskScheduler::TimePoint GetScheduledTime(std::chrono::steady_clock::time_point now, double delayInSeconds);

        // After shutdown, even references retained by V8 discard new posts.
        void Shutdown();

#if JSRH_V8_AT_LEAST(12, 6)
        // V8 12.6 made these non-virtual wrappers of the Post*Impl methods below.
        void PostTask(std::unique_ptr<v8::Task> task);
        void PostNonNestableTask(std::unique_ptr<v8::Task> task);
        void PostDelayedTask(std::unique_ptr<v8::Task> task, double delayInSeconds);
        void PostNonNestableDelayedTask(std::unique_ptr<v8::Task> task, double delayInSeconds);
        void PostIdleTask(std::unique_ptr<v8::IdleTask>);
#else
        void PostTask(std::unique_ptr<v8::Task> task) override;
        void PostNonNestableTask(std::unique_ptr<v8::Task> task) override;
        void PostDelayedTask(std::unique_ptr<v8::Task> task, double delayInSeconds) override;
        void PostNonNestableDelayedTask(std::unique_ptr<v8::Task> task, double delayInSeconds) override;
        void PostIdleTask(std::unique_ptr<v8::IdleTask>) override;
#endif
        bool IdleTasksEnabled() override;
        bool NonNestableTasksEnabled() const override;
        bool NonNestableDelayedTasksEnabled() const override;

#if JSRH_V8_AT_LEAST(12, 4)
    protected:
        // V8 12.4 added these, taking the caller's location; from 12.6 V8 posts only through them.
        void PostTaskImpl(std::unique_ptr<v8::Task> task, const v8::SourceLocation&) override { PostTask(std::move(task)); }
        void PostNonNestableTaskImpl(std::unique_ptr<v8::Task> task, const v8::SourceLocation&) override { PostNonNestableTask(std::move(task)); }
        void PostDelayedTaskImpl(std::unique_ptr<v8::Task> task, double delayInSeconds, const v8::SourceLocation&) override { PostDelayedTask(std::move(task), delayInSeconds); }
        void PostNonNestableDelayedTaskImpl(std::unique_ptr<v8::Task> task, double delayInSeconds, const v8::SourceLocation&) override { PostNonNestableDelayedTask(std::move(task), delayInSeconds); }
        void PostIdleTaskImpl(std::unique_ptr<v8::IdleTask> task, const v8::SourceLocation&) override { PostIdleTask(std::move(task)); }
#endif

    private:
        struct State;
        std::shared_ptr<State> m_state;
    };
}
