#include <Babylon/AppRuntime.h>
#include <gtest/gtest.h>
#include <napi/env.h>

#include <chrono>
#include <future>
#include <memory>
#include <string>
#include <thread>

namespace
{
    void ExpectTrueInRuntime(const char* script)
    {
        // Run the full AppRuntime lifecycle on a separate thread so a stalled evaluation
        // cannot block the gtest thread in AppRuntime::~AppRuntime() when the timeout fires.
        auto completed = std::make_shared<std::promise<std::string>>();
        auto ready = completed->get_future();
        std::string scriptCopy{script};

        std::thread testThread{[completed, scriptText = std::move(scriptCopy)]() {
            std::string error;
            try
            {
                Babylon::AppRuntime runtime{};
                std::promise<std::string> evalResult;
                auto evalFuture = evalResult.get_future();
                runtime.Dispatch([&](Napi::Env env) {
                    try
                    {
                        evalResult.set_value(
                            Napi::Eval(env, scriptText.c_str(), "date-time-format.js").As<Napi::Boolean>().Value()
                                ? ""
                                : "predicate returned false");
                    }
                    catch (const std::exception& ex)
                    {
                        evalResult.set_value(ex.what());
                    }
                });
                error = evalFuture.get();
            }
            catch (const std::exception& ex)
            {
                error = ex.what();
            }
            completed->set_value(std::move(error));
        }};

        if (ready.wait_for(std::chrono::seconds{10}) != std::future_status::ready)
        {
            testThread.detach();
            FAIL() << "Timed out waiting for Intl script evaluation and AppRuntime teardown within 10 seconds.";
        }

        testThread.join();
        EXPECT_EQ(ready.get(), "");
    }
}

TEST(Intl, DateOnlyOptionsHonorTimeZoneAcrossMidnight)
{
    ExpectTrueInRuntime(R"js((() => {
        const instant = new Date("2024-01-16T00:05:00Z");
        const check = (timeZone, expectedDay, expectedWeekday) => {
            const options = { weekday: "short", year: "numeric", month: "long", day: "numeric", timeZone };
            const formatter = new Intl.DateTimeFormat("en-US", options);
            const parts = formatter.formatToParts(instant);
            return instant.toLocaleString("en-US", options) === formatter.format(instant) &&
                parts.some(p => p.type === "day" && p.value === expectedDay) &&
                parts.some(p => p.type === "weekday" && p.value === expectedWeekday) &&
                !parts.some(p => ["hour", "minute", "second", "timeZoneName"].includes(p.type));
        };
        return check("UTC", "16", "Tue") && check("America/Los_Angeles", "15", "Mon");
    })())js");
}

TEST(Intl, DateLocaleStringRejectsUnknownTimeZone)
{
    ExpectTrueInRuntime(R"js((() => {
        try { new Date(0).toLocaleString("en-US", { timeZone: "Not/A_Zone" }); }
        catch (error) { return error instanceof RangeError; }
        return false;
    })())js");
}
