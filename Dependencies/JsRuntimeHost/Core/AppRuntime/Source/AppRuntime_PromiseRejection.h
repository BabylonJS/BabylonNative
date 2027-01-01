#pragma once

#include "AppRuntime.h"

#include <algorithm>
#include <functional>
#include <utility>
#include <vector>

namespace Babylon::Internal
{
    // Holds promises that were rejected without a handler until a later dispatch, then reports the
    // ones that still have none. Script can attach a handler to a rejected promise before the turn
    // ends (`const p = Promise.reject(e); p.catch(f)`), so a rejection isn't unhandled right away.
    //
    // Engine code calls Add and Remove from the engine's own hook. Reporting from a dispatch keeps
    // the host handler, which may run script or throw, out of the engine's callback.
    //
    // RejectionT keeps the promise and the reason alive, and provides both as a napi_value that is
    // valid while the RejectionT exists and a handle scope is open:
    //   napi_value Promise() const;
    //   napi_value Reason() const;
    template<typename RejectionT>
    class PromiseRejectionTracker final
    {
    public:
        using ReportT = std::function<void(Napi::Value promise, Napi::Value reason)>;

        PromiseRejectionTracker(AppRuntime& runtime, ReportT report)
            : m_runtime{runtime}
            , m_report{std::move(report)}
        {
        }

        PromiseRejectionTracker(const PromiseRejectionTracker&) = delete;
        PromiseRejectionTracker& operator=(const PromiseRejectionTracker&) = delete;

        void Add(RejectionT rejection)
        {
            m_rejections.push_back(std::move(rejection));

            if (!m_reportScheduled)
            {
                m_reportScheduled = true;
                m_runtime.Dispatch([this](Napi::Env env) { Report(env); });
            }
        }

        // Called when a handler is attached to an already rejected promise.
        template<typename PredicateT>
        void Remove(PredicateT isPromise)
        {
            m_rejections.erase(
                std::remove_if(m_rejections.begin(), m_rejections.end(), std::move(isPromise)),
                m_rejections.end());
        }

    private:
        void Report(Napi::Env env)
        {
            m_reportScheduled = false;

            // The host handler can run script that rejects more promises, which calls Add.
            const std::vector<RejectionT> rejections{std::exchange(m_rejections, {})};
            for (const RejectionT& rejection : rejections)
            {
                Napi::HandleScope scope{env};
                m_report({env, rejection.Promise()}, {env, rejection.Reason()});
            }
        }

        AppRuntime& m_runtime;
        ReportT m_report;
        std::vector<RejectionT> m_rejections{};
        bool m_reportScheduled{};
    };
}
