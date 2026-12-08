#include "../../../Plugins/NativeXr/Source/XREnabledFeatures.h"
#include "../../../Plugins/NativeXr/Source/XRRequestedFeatures.h"

#include <Babylon/AppRuntime.h>
#include <gtest/gtest.h>
#include <napi/env.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <future>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    using Features = std::vector<std::string>;

    // What NativeXr passes as the on-demand features: served on every session (requestHitTestSource, createAnchor) or
    // turned on during it (trySetFeaturePointCloudEnabled, trySetMeshDetectorEnabled, updateWorldTrackingState).
    const Features OnDemandFeatures{"hit-test", "anchors", "bjsfeature-points", "mesh-detection", "plane-detection"};

    // An ARCore-like backend: no mesh detection.
    const Features SupportedWithoutMeshes{
        "viewer", "unbounded", "hit-test", "anchors", "plane-detection", "image-tracking", "bjsfeature-points"};

    // An ARKit-like backend on a device with scene reconstruction.
    const Features SupportedWithMeshes{
        "viewer", "unbounded", "hit-test", "anchors", "plane-detection", "image-tracking", "bjsfeature-points", "mesh-detection"};
}

TEST(NativeXrEnabledFeatures, ListsSupportedRequestedFeaturesInRequestOrder)
{
    const auto enabledFeatures = Babylon::Plugins::ResolveXREnabledFeatures(
        {"hit-test", "viewer"}, {"anchors", "unbounded"}, SupportedWithoutMeshes, {});

    EXPECT_EQ(enabledFeatures, (Features{"hit-test", "viewer", "anchors", "unbounded"}));
}

TEST(NativeXrEnabledFeatures, LeavesOutUnsupportedAndUnknownOptionalFeatures)
{
    const auto enabledFeatures = Babylon::Plugins::ResolveXREnabledFeatures(
        {}, {"local-floor", "hand-tracking", "not-a-feature", "image-tracking", "layers"}, SupportedWithoutMeshes, {});

    EXPECT_EQ(enabledFeatures, (Features{"image-tracking", "viewer"}));
}

TEST(NativeXrEnabledFeatures, LeavesOutUnsupportedAndUnknownRequiredFeatures)
{
    // Babylon.js requests features as required by default, so an unsupported required feature must not fail the
    // request; it is simply not enabled.
    const auto enabledFeatures = Babylon::Plugins::ResolveXREnabledFeatures(
        {"depth-sensing", "hit-test", "not-a-feature"}, {}, SupportedWithoutMeshes, {});

    EXPECT_EQ(enabledFeatures, (Features{"hit-test", "viewer"}));
}

TEST(NativeXrEnabledFeatures, DeduplicatesAcrossAndWithinLists)
{
    const auto enabledFeatures = Babylon::Plugins::ResolveXREnabledFeatures(
        {"anchors", "anchors", "depth-sensing"},
        {"anchors", "hit-test", "hit-test", "depth-sensing"},
        SupportedWithoutMeshes,
        {});

    EXPECT_EQ(enabledFeatures, (Features{"anchors", "hit-test", "viewer"}));
}

TEST(NativeXrEnabledFeatures, ListsSupportedOnDemandFeaturesWithoutARequest)
{
    // A session created without features still serves hit tests and anchors, so an application that starts using
    // them later finds them listed.
    const auto withoutMeshes = Babylon::Plugins::ResolveXREnabledFeatures({}, {}, SupportedWithoutMeshes, OnDemandFeatures);
    EXPECT_EQ(withoutMeshes, (Features{"viewer", "hit-test", "anchors", "bjsfeature-points", "plane-detection"}));

    const auto withMeshes = Babylon::Plugins::ResolveXREnabledFeatures({}, {"viewer"}, SupportedWithMeshes, OnDemandFeatures);
    EXPECT_EQ(withMeshes, (Features{"viewer", "hit-test", "anchors", "bjsfeature-points", "mesh-detection", "plane-detection"}));
}

TEST(NativeXrEnabledFeatures, ListsImageTrackingOnlyWhenRequested)
{
    // The images to track are given when the session is created, so image tracking cannot start later.
    const auto notRequested = Babylon::Plugins::ResolveXREnabledFeatures({}, {}, SupportedWithoutMeshes, OnDemandFeatures);
    EXPECT_EQ(std::count(notRequested.begin(), notRequested.end(), "image-tracking"), 0);

    const auto requested = Babylon::Plugins::ResolveXREnabledFeatures({}, {"image-tracking"}, SupportedWithoutMeshes, OnDemandFeatures);
    EXPECT_EQ(requested, (Features{"image-tracking", "viewer", "hit-test", "anchors", "bjsfeature-points", "plane-detection"}));
}

TEST(NativeXrEnabledFeatures, LeavesOutUnsupportedOnDemandFeaturesEvenWhenRequired)
{
    const auto withoutMeshes = Babylon::Plugins::ResolveXREnabledFeatures({"mesh-detection"}, {}, SupportedWithoutMeshes, OnDemandFeatures);
    EXPECT_EQ(withoutMeshes, (Features{"viewer", "hit-test", "anchors", "bjsfeature-points", "plane-detection"}));

    // A backend without hit testing or anchors lists neither, requested or not.
    const auto viewerOnly = Babylon::Plugins::ResolveXREnabledFeatures({"anchors"}, {"hit-test"}, {"viewer", "plane-detection"}, OnDemandFeatures);
    EXPECT_EQ(viewerOnly, (Features{"viewer", "plane-detection"}));

    const auto noViewer = Babylon::Plugins::ResolveXREnabledFeatures({"viewer"}, {}, {"plane-detection"}, OnDemandFeatures);
    EXPECT_EQ(noViewer, (Features{"plane-detection"}));
}

TEST(NativeXrEnabledFeatures, ListsRequestedOnDemandFeaturesOnce)
{
    const auto enabledFeatures = Babylon::Plugins::ResolveXREnabledFeatures(
        {"plane-detection", "anchors"}, {"mesh-detection", "bjsfeature-points", "hit-test"}, SupportedWithMeshes, OnDemandFeatures);

    EXPECT_EQ(enabledFeatures, (Features{"plane-detection", "anchors", "mesh-detection", "bjsfeature-points", "hit-test", "viewer"}));
}

TEST(NativeXrEnabledFeatures, UnsupportedSessionTypeListsNothing)
{
    // Backends report no features for session types they don't implement.
    const auto enabledFeatures = Babylon::Plugins::ResolveXREnabledFeatures(
        {"viewer"}, {"hit-test", "plane-detection"}, {}, OnDemandFeatures);

    EXPECT_TRUE(enabledFeatures.empty());
}

TEST(NativeXrEnabledFeatures, ReadsFeatureSequencesThroughTheJavaScriptIterator)
{
    std::promise<void> completed;
    std::atomic<bool> settled{false};
    auto completion = completed.get_future();
    Babylon::AppRuntime runtime{};
    runtime.Dispatch([&](Napi::Env env) {
        try
        {
            env.Global().Set("readFeatures", Napi::Function::New(env, [](const Napi::CallbackInfo& info) -> Napi::Value {
                const auto features = Babylon::Plugins::GetRequestedFeatures(info[0].As<Napi::Object>(), "optionalFeatures");
                auto result = Napi::Array::New(info.Env(), features.size());
                for (uint32_t i = 0; i < features.size(); ++i)
                {
                    result.Set(i, Napi::String::New(info.Env(), features[i]));
                }
                return result;
            }));
#if defined(BABYLON_NATIVE_NAPI_ENGINE_JSI)
            env.Global().Set("preservesReentrantErrorIdentity", Napi::Boolean::New(env, false));
#else
            env.Global().Set("preservesReentrantErrorIdentity", Napi::Boolean::New(env, true));
#endif
            Napi::Eval(env, R"(
                (function () {
                    function expectFeatures(init, expected) {
                        if (JSON.stringify(readFeatures(init)) !== JSON.stringify(expected)) {
                            throw new Error("Unexpected feature list");
                        }
                    }
                    expectFeatures({}, []);
                    expectFeatures({ optionalFeatures: ["viewer", "image-tracking"] }, ["viewer", "image-tracking"]);
                    expectFeatures({ optionalFeatures: new Set(["image-tracking", "viewer"]) }, ["image-tracking", "viewer"]);
                    const array = ["ignored"];
                    array[Symbol.iterator] = function* () {
                        yield { toString() { return "viewer"; } };
                        yield 7;
                    };
                    expectFeatures({ optionalFeatures: array }, ["viewer", "7"]);
                    for (const optionalFeatures of [null, "viewer", { 0: "viewer", length: 1 },
                        { [Symbol.iterator]: 1 }, { [Symbol.iterator]() { return 1; } },
                        { [Symbol.iterator]() { return { next() { return 1; } }; } }, [Symbol("viewer")]]) {
                        let error;
                        try { readFeatures({ optionalFeatures }); } catch (caught) { error = caught; }
                        if (!(error instanceof TypeError) || !error.message.includes("optionalFeatures")) {
                            throw new Error("Expected a feature-list TypeError");
                        }
                    }
                    const sentinel = new Error("broken iterator");
                    let error;
                    try {
                        readFeatures({ optionalFeatures: { get [Symbol.iterator]() { throw sentinel; } } });
                    } catch (caught) { error = caught; }
                    if (preservesReentrantErrorIdentity) {
                        if (error !== sentinel) { throw new Error("Lost the original iterator error"); }
                    } else if (!(error instanceof Error) || error instanceof TypeError || !error.message.includes("broken iterator")) {
                        // ReactNative.V8Jsi's V8Runtime::ReportException constructs a fresh jsi::JSError(rt, message)
                        // instead of forwarding try_catch->Exception(), so object identity cannot cross its JSI call
                        // boundary; verify the getter error still propagated instead of being turned into a TypeError.
                        throw new Error("Lost the iterator error on JSI: " + String(error));
                    }

                    // Verify throwing getters on optionalFeatures, next, done, value, and throwing toString() propagate.
                    const throwingCases = [
                        ["optionalFeatures getter", { get optionalFeatures() { throw new Error("boom optionalFeatures"); } }, "boom optionalFeatures"],
                        ["next getter", { optionalFeatures: { [Symbol.iterator]() { return { get next() { throw new Error("boom next"); } }; } } }, "boom next"],
                        ["done getter", { optionalFeatures: { [Symbol.iterator]() { return { next() { return { get done() { throw new Error("boom done"); } }; } }; } } }, "boom done"],
                        ["value getter", { optionalFeatures: { [Symbol.iterator]() { return { next() { return { done: false, get value() { throw new Error("boom value"); } }; } }; } } }, "boom value"],
                        ["element toString", { optionalFeatures: [{ toString() { throw new Error("boom toString"); } }] }, "boom toString"],
                    ];
                    for (const [label, init, expectedMessage] of throwingCases) {
                        let caught;
                        try {
                            readFeatures(init);
                        } catch (err) {
                            caught = err;
                        }
                        if (!(caught instanceof Error) || caught instanceof TypeError || !caught.message.includes(expectedMessage)) {
                            throw new Error("Expected " + label + " error (" + expectedMessage + "), got: " + String(caught));
                        }
                    }
                })();
            )",
                "native-xr-feature-sequences.js");
            completed.set_value();
        }
        catch (const Napi::Error& error)
        {
            if (!settled.exchange(true))
            {
                completed.set_exception(std::make_exception_ptr(std::runtime_error{std::string{error.what()} + "\n" + Napi::GetErrorString(error)}));
            }
        }
        catch (...)
        {
            if (!settled.exchange(true))
            {
                completed.set_exception(std::current_exception());
            }
        }
    });
    if (completion.wait_for(std::chrono::seconds{30}) != std::future_status::ready)
    {
        ADD_FAILURE() << "Timed out waiting for the XRSessionInit parser";
        std::quick_exit(1);
    }
    EXPECT_NO_THROW(completion.get());
}

TEST(NativeXrEnabledFeatures, RejectsRequestSessionPromiseWhenFeatureAccessorsOrToStringThrow)
{
    std::promise<void> completed;
    std::atomic<bool> settled{false};
    auto completion = completed.get_future();
    Babylon::AppRuntime runtime{};
    runtime.Dispatch([&](Napi::Env env) {
        try
        {
            const auto toJsArray = [](Napi::Env e, const std::vector<std::string>& items) {
                auto arr = Napi::Array::New(e, items.size());
                for (uint32_t i = 0; i < items.size(); ++i)
                {
                    arr.Set(i, Napi::String::New(e, items[i]));
                }
                return arr;
            };
            env.Global().Set("requestSession", Napi::Function::New(env, [toJsArray](const Napi::CallbackInfo& info) -> Napi::Value {
                auto deferred{Napi::Promise::Deferred::New(info.Env())};
                Babylon::Plugins::XRRequestedSessionFeatures requested{};
                if (!Babylon::Plugins::TryParseRequestedFeaturesForSession(info.Env(), info[1], deferred, requested))
                {
                    return deferred.Promise();
                }
                auto result = Napi::Object::New(info.Env());
                result.Set("optionalFeatures", toJsArray(info.Env(), requested.OptionalFeatures));
                result.Set("requiredFeatures", toJsArray(info.Env(), requested.RequiredFeatures));
                deferred.Resolve(result);
                return deferred.Promise();
            }));
            env.Global().Set("__completeTest", Napi::Function::New(env, [&completed, &settled](const Napi::CallbackInfo& info) -> Napi::Value {
                if (!settled.exchange(true))
                {
                    if (info.Length() > 0 && !info[0].IsUndefined() && !info[0].IsNull())
                    {
                        completed.set_exception(std::make_exception_ptr(std::runtime_error{info[0].ToString().Utf8Value()}));
                    }
                    else
                    {
                        completed.set_value();
                    }
                }
                return info.Env().Undefined();
            }));
            Napi::Eval(env, R"(
                (function () {
                    function expectRejection(label, init, checkError) {
                        let promise;
                        try {
                            promise = requestSession("immersive-ar", init);
                        } catch (syncError) {
                            return Promise.reject(new Error(label + " threw synchronously instead of rejecting: " + String(syncError)));
                        }
                        if (!promise || typeof promise.then !== "function") {
                            return Promise.reject(new Error(label + " did not return a Promise"));
                        }
                        return promise.then(
                            () => { throw new Error(label + " unexpectedly resolved"); },
                            (reason) => { checkError(reason); }
                        );
                    }

                    const checks = [
                        requestSession("immersive-ar", {
                            optionalFeatures: ["viewer", 7, { toString() { return "anchors"; } }],
                            requiredFeatures: new Set(["hit-test"]),
                        }).then((res) => {
                            if (JSON.stringify(res.optionalFeatures) !== '["viewer","7","anchors"]' ||
                                JSON.stringify(res.requiredFeatures) !== '["hit-test"]') {
                                throw new Error("Unexpected resolved features: " + JSON.stringify(res));
                            }
                        }),
                        expectRejection("non-object init", 42, (err) => {
                            if (!(err instanceof TypeError)) { throw new Error("Expected TypeError for non-object init, got: " + String(err)); }
                        }),
                        expectRejection("optionalFeatures getter", {
                            get optionalFeatures() { throw new Error("reject optionalFeatures"); },
                        }, (err) => {
                            if (!(err instanceof Error) || err instanceof TypeError || !err.message.includes("reject optionalFeatures")) {
                                throw new Error("Unexpected optionalFeatures rejection: " + String(err));
                            }
                        }),
                        expectRejection("requiredFeatures getter", {
                            get requiredFeatures() { throw new Error("reject requiredFeatures"); },
                        }, (err) => {
                            if (!(err instanceof Error) || err instanceof TypeError || !err.message.includes("reject requiredFeatures")) {
                                throw new Error("Unexpected requiredFeatures rejection: " + String(err));
                            }
                        }),
                        expectRejection("Symbol.iterator getter", {
                            optionalFeatures: { get [Symbol.iterator]() { throw new Error("reject iterator"); } },
                        }, (err) => {
                            if (!(err instanceof Error) || err instanceof TypeError || !err.message.includes("reject iterator")) {
                                throw new Error("Unexpected iterator rejection: " + String(err));
                            }
                        }),
                        expectRejection("next getter", {
                            optionalFeatures: { [Symbol.iterator]() { return { get next() { throw new Error("reject next"); } }; } },
                        }, (err) => {
                            if (!(err instanceof Error) || err instanceof TypeError || !err.message.includes("reject next")) {
                                throw new Error("Unexpected next rejection: " + String(err));
                            }
                        }),
                        expectRejection("done getter", {
                            optionalFeatures: { [Symbol.iterator]() { return { next() { return { get done() { throw new Error("reject done"); } }; } }; } },
                        }, (err) => {
                            if (!(err instanceof Error) || err instanceof TypeError || !err.message.includes("reject done")) {
                                throw new Error("Unexpected done rejection: " + String(err));
                            }
                        }),
                        expectRejection("value getter", {
                            optionalFeatures: { [Symbol.iterator]() { return { next() { return { done: false, get value() { throw new Error("reject value"); } }; } }; } },
                        }, (err) => {
                            if (!(err instanceof Error) || err instanceof TypeError || !err.message.includes("reject value")) {
                                throw new Error("Unexpected value rejection: " + String(err));
                            }
                        }),
                        expectRejection("element toString", {
                            optionalFeatures: [{ toString() { throw new Error("reject toString"); } }],
                        }, (err) => {
                            if (!(err instanceof Error) || err instanceof TypeError || !err.message.includes("reject toString")) {
                                throw new Error("Unexpected toString rejection: " + String(err));
                            }
                        }),
                        expectRejection("element Symbol.toPrimitive", {
                            optionalFeatures: [{ [Symbol.toPrimitive]() { throw new Error("reject toPrimitive"); } }],
                        }, (err) => {
                            if (!(err instanceof Error) || err instanceof TypeError || !err.message.includes("reject toPrimitive")) {
                                throw new Error("Unexpected toPrimitive rejection: " + String(err));
                            }
                        }),
                        expectRejection("Symbol element", {
                            optionalFeatures: [Symbol("viewer")],
                        }, (err) => {
                            if (!(err instanceof TypeError)) { throw new Error("Expected TypeError for Symbol element, got: " + String(err)); }
                        }),
                    ];

                    Promise.all(checks).then(
                        () => __completeTest(null),
                        (err) => __completeTest(err && err.stack ? String(err.stack) : String(err))
                    );
                })();
            )",
                "native-xr-request-session-rejection.js");
        }
        catch (const Napi::Error& error)
        {
            if (!settled.exchange(true))
            {
                completed.set_exception(std::make_exception_ptr(std::runtime_error{std::string{error.what()} + "\n" + Napi::GetErrorString(error)}));
            }
        }
        catch (...)
        {
            if (!settled.exchange(true))
            {
                completed.set_exception(std::current_exception());
            }
        }
    });
    if (completion.wait_for(std::chrono::seconds{30}) != std::future_status::ready)
    {
        ADD_FAILURE() << "Timed out waiting for requestSession rejection tests";
        std::quick_exit(1);
    }
    EXPECT_NO_THROW(completion.get());
}
