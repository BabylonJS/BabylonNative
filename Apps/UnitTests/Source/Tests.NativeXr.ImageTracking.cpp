#include "../../../Plugins/NativeXr/Source/ImageTracking.h"
#include "../../../Dependencies/xr/Source/ARKit/ImageTrackingValidationState.h"

#include <Babylon/AppRuntime.h>
#include <gtest/gtest.h>
#include <napi/env.h>
#include <string>

#include <chrono>
#include <future>
#include <limits>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

#ifdef __APPLE__
#include "../../../Dependencies/xr/Source/ARKit/ImageTrackingData.h"
#endif

namespace
{
    template<typename Callback>
    void RunImageTest(Callback callback)
    {
        Babylon::AppRuntime runtime{};
        std::promise<void> completed;
        auto future{completed.get_future()};
        runtime.Dispatch([&](Napi::Env env) {
            try
            {
                callback(env);
                completed.set_value();
            }
            catch (...)
            {
                completed.set_exception(std::current_exception());
            }
        });
        future.get();
    }

    Napi::Object MakeRequest(Napi::Env env, Napi::Value data, uint32_t width = 2, uint32_t height = 2)
    {
        auto image{Napi::Object::New(env)};
        image.Set("data", data);
        image.Set("width", width);
        image.Set("height", height);
        image.Set("depth", 1);
        auto request{Napi::Object::New(env)};
        request.Set("image", image);
        request.Set("widthInMeters", 0.25);
        return request;
    }

    struct Settlement
    {
        bool completed{};
        bool escaped{};
        bool exceptionPending{};
        size_t requestCount{};
        std::string state{};
        std::string reasonType{};
        std::string reasonName{};
        std::string reasonMessage{};
        int32_t reasonMarker{};
    };

    // Runs callback(env) through RejectOnException with a real promise, as requestSession() does, and
    // reports whether anything escaped synchronously and how the promise settled.
    template<typename Callback>
    Settlement Settle(Callback callback)
    {
        auto settlement{std::make_shared<Settlement>()};
        auto settled{std::make_shared<std::promise<void>>()};
        auto future{settled->get_future()};
        Babylon::AppRuntime runtime{};
        runtime.Dispatch([settlement, settled, &callback](Napi::Env env) {
            try
            {
                auto deferred{Napi::Promise::Deferred::New(env)};
                try
                {
                    settlement->completed = Babylon::Plugins::RejectOnException(deferred, [&] {
                        settlement->requestCount = callback(env);
                    });
                }
                catch (...)
                {
                    settlement->escaped = true;
                }
                settlement->exceptionPending = env.IsExceptionPending();
                if (settlement->exceptionPending)
                {
                    env.GetAndClearPendingException();
                }

                auto report{Napi::Function::New(env, [settlement, settled](const Napi::CallbackInfo& info) {
                    settlement->state = info[0].As<Napi::String>().Utf8Value();
                    settlement->reasonType = info[1].As<Napi::String>().Utf8Value();
                    settlement->reasonName = info[2].As<Napi::String>().Utf8Value();
                    settlement->reasonMessage = info[3].As<Napi::String>().Utf8Value();
                    settlement->reasonMarker = info[4].As<Napi::Number>().Int32Value();
                    settled->set_value();
                })};
                auto observe{Napi::Eval(env, R"((function (promise, report) {
                    promise.then(function () {
                        report("resolved", "", "", "", 0);
                    }, function (reason) {
                        var isObject = typeof reason === "object" && reason !== null;
                        report("rejected", typeof reason, isObject ? String(reason.name) : "",
                            isObject ? String(reason.message) : "", isObject && reason.marker ? reason.marker : 0);
                    });
                }))",
                    "observe.js")
                        .As<Napi::Function>()};
                if (settlement->completed)
                {
                    deferred.Resolve(env.Undefined());
                }
                observe.Call({deferred.Promise(), report});
            }
            catch (...)
            {
                settled->set_exception(std::current_exception());
            }
        });
        if (future.wait_for(std::chrono::seconds{60}) != std::future_status::ready)
        {
            throw std::runtime_error{"The requestSession() promise never settled."};
        }
        future.get();
        return *settlement;
    }

    // members is the body of an options object literal; the same input is tried with image tracking
    // requested as a required and as an optional feature.
    std::vector<Settlement> SettleOptions(const std::string& members)
    {
        std::vector<Settlement> settlements{};
        for (const char* features : {"requiredFeatures", "optionalFeatures"})
        {
            const std::string source{"({ " + std::string{features} + ": ['image-tracking'], " + members + " })"};
            settlements.push_back(Settle([&source](Napi::Env env) {
                return Babylon::Plugins::CreateImageTrackingRequests(Napi::Eval(env, source.c_str(), "options.js")).size();
            }));
        }
        return settlements;
    }

    void ExpectRejected(const std::string& members, const char* expectedName = nullptr, int32_t expectedMarker = 0)
    {
        for (const auto& settlement : SettleOptions(members))
        {
            EXPECT_FALSE(settlement.escaped) << members;
            EXPECT_FALSE(settlement.completed) << members;
            EXPECT_FALSE(settlement.exceptionPending) << members;
            EXPECT_EQ(settlement.state, "rejected") << members;
            EXPECT_EQ(settlement.reasonType, "object") << members;
            if (expectedName != nullptr)
            {
                EXPECT_EQ(settlement.reasonName, expectedName) << members;
            }
            EXPECT_EQ(settlement.reasonMarker, expectedMarker) << members;
        }
    }

    // An entry of trackedImages; each argument is a JavaScript expression or accessor definition.
    std::string TrackedImage(const std::string& image, const std::string& widthInMeters = "widthInMeters: 0.25")
    {
        return "trackedImages: [{ " + image + ", " + widthInMeters + " }]";
    }

    std::string Image(const std::string& data = "data: new Uint8Array(16)", const std::string& width = "width: 2")
    {
        return "image: { " + data + ", " + width + ", height: 2, depth: 1 }";
    }

    constexpr const char* THROW_MARKED{"{ var error = new RangeError('getter'); error.marker = 7; throw error; }"};
}

TEST(NativeXrImageTracking, SnapshotOwnsOnlyTheTypedArrayView)
{
    xr::System::Session::ImageTrackingRequest snapshot;
    RunImageTest([&](Napi::Env env) {
        auto bytes{Napi::Uint8Array::New(env, 24)};
        for (size_t i = 0; i < bytes.ElementLength(); ++i)
        {
            bytes[i] = static_cast<uint8_t>(i);
        }
        auto view{Napi::Uint8Array::New(env, 16, bytes.ArrayBuffer(), 4)};
        snapshot = Babylon::Plugins::CreateImageTrackingRequest(MakeRequest(env, view));
        bytes[size_t{4}] = 255;
        EXPECT_EQ(snapshot.stride, 8u);
        EXPECT_EQ(snapshot.measuredWidthInMeters, 0.25f);
    });

    // The JS runtime and its buffers are gone; the request must still own its snapshot.
    ASSERT_EQ(snapshot.data->size(), 16u);
    for (size_t i = 0; i < snapshot.data->size(); ++i)
    {
        EXPECT_EQ((*snapshot.data)[i], i + 4);
    }
    auto copied{snapshot};
    snapshot = {};
    EXPECT_EQ(copied.data->front(), 4u);
}

TEST(NativeXrImageTracking, AcceptsSupportedByteLayouts)
{
    RunImageTest([](Napi::Env env) {
        for (const size_t pixelStride : {1, 2, 3, 4, 6, 8})
        {
            auto request{MakeRequest(env, Napi::Uint8Array::New(env, 4 * pixelStride))};
            EXPECT_EQ(Babylon::Plugins::CreateImageTrackingRequest(request).stride, 2 * pixelStride);
        }
        auto clamped{Napi::Uint8Array::New(env, 16, napi_uint8_clamped_array)};
        EXPECT_EQ(Babylon::Plugins::CreateImageTrackingRequest(MakeRequest(env, clamped)).data->size(), 16u);
    });
}

TEST(NativeXrImageTracking, RejectsInvalidDimensionsAndPhysicalWidth)
{
    RunImageTest([](Napi::Env env) {
        for (const char* dimension : {"width", "height", "depth"})
        {
            for (const double value : {0.0, -1.0, 0.5, 2147483648.0, 4294967297.0,
                     std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()})
            {
                auto request{MakeRequest(env, Napi::Uint8Array::New(env, 16))};
                request.Get("image").As<Napi::Object>().Set(dimension, value);
                EXPECT_THROW(Babylon::Plugins::CreateImageTrackingRequest(request), Napi::Error);
            }
        }
        for (const double value : {-1.0, std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()})
        {
            auto request{MakeRequest(env, Napi::Uint8Array::New(env, 16))};
            request.Set("widthInMeters", value);
            EXPECT_THROW(Babylon::Plugins::CreateImageTrackingRequest(request), Napi::Error);
        }
        // widthInMeters is a WebIDL float: non-finite is a TypeError, negative a RangeError.
        const auto errorName = [&env](double value) {
            auto invalid{MakeRequest(env, Napi::Uint8Array::New(env, 16))};
            invalid.Set("widthInMeters", value);
            try
            {
                Babylon::Plugins::CreateImageTrackingRequest(invalid);
            }
            catch (const Napi::Error& error)
            {
                return error.Value().Get("name").ToString().Utf8Value();
            }
            return std::string{};
        };
        EXPECT_EQ(errorName(std::numeric_limits<double>::quiet_NaN()), "TypeError");
        EXPECT_EQ(errorName(std::numeric_limits<double>::infinity()), "TypeError");
        EXPECT_EQ(errorName(-1.0), "RangeError");
        auto request{MakeRequest(env, Napi::Uint8Array::New(env, 16))};
        request.Set("widthInMeters", 0);
        EXPECT_EQ(Babylon::Plugins::CreateImageTrackingRequest(request).measuredWidthInMeters, 0);
    });
}

TEST(NativeXrImageTracking, RejectsUnsupportedPixelStorage)
{
    RunImageTest([](Napi::Env env) {
        for (const size_t size : {0, 3, 6, 20, 28})
        {
            EXPECT_THROW(Babylon::Plugins::CreateImageTrackingRequest(MakeRequest(env, Napi::Uint8Array::New(env, size))), Napi::Error);
        }
        EXPECT_THROW(Babylon::Plugins::CreateImageTrackingRequest(MakeRequest(env, Napi::Uint16Array::New(env, 8))), Napi::Error);
        EXPECT_THROW(Babylon::Plugins::CreateImageTrackingRequest(MakeRequest(env, Napi::ArrayBuffer::New(env, 16))), Napi::Error);
        auto request{MakeRequest(env, Napi::Uint8Array::New(env, 16))};
        request.Get("image").As<Napi::Object>().Set("depth", 2);
        EXPECT_THROW(Babylon::Plugins::CreateImageTrackingRequest(request), Napi::Error);
    });
}

TEST(NativeXrImageTracking, ValidSessionOptionsDoNotReject)
{
    for (const auto& settlement : SettleOptions(TrackedImage(Image())))
    {
        EXPECT_FALSE(settlement.escaped);
        EXPECT_TRUE(settlement.completed);
        EXPECT_FALSE(settlement.exceptionPending);
        EXPECT_EQ(settlement.requestCount, 1u);
        EXPECT_EQ(settlement.state, "resolved");
    }
    for (const char* members : {"trackedImages: []", "trackedImages: undefined", "depthSensing: {}"})
    {
        for (const auto& settlement : SettleOptions(members))
        {
            EXPECT_TRUE(settlement.completed) << members;
            EXPECT_EQ(settlement.requestCount, 0u) << members;
            EXPECT_EQ(settlement.state, "resolved") << members;
        }
    }
    for (const char* options : {"undefined", "null"})
    {
        const auto settlement{Settle([options](Napi::Env env) {
            return Babylon::Plugins::CreateImageTrackingRequests(Napi::Eval(env, options, "options.js")).size();
        })};
        EXPECT_TRUE(settlement.completed) << options;
        EXPECT_EQ(settlement.state, "resolved") << options;
    }
}

TEST(NativeXrImageTracking, ThrowingGettersRejectWithTheThrownValue)
{
    const std::string thrower{THROW_MARKED};
    ExpectRejected("get trackedImages() " + thrower, "RangeError", 7);
    ExpectRejected("trackedImages: [{ get image() " + thrower + ", widthInMeters: 0.25 }]", "RangeError", 7);
    ExpectRejected(TrackedImage(Image("get data() " + thrower)), "RangeError", 7);
    ExpectRejected(TrackedImage(Image("data: new Uint8Array(16)", "get width() " + thrower)), "RangeError", 7);
    ExpectRejected(TrackedImage(Image(), "get widthInMeters() " + thrower), "RangeError", 7);
    // The conversion calls back into JavaScript too.
    ExpectRejected(TrackedImage(Image(), "widthInMeters: { valueOf: function () " + thrower + " }"), "RangeError", 7);
    ExpectRejected(TrackedImage(Image("data: new Uint8Array(16)", "width: { valueOf: function () " + thrower + " }")), "RangeError", 7);
    // An accessor on the sequence itself.
    ExpectRejected("trackedImages: (function () { var images = []; Object.defineProperty(images, 0, { get: function () " +
                       thrower + " }); return images; })()",
        "RangeError", 7);

    // A thrown primitive is the rejection reason as it is, not an Error made from it.
    for (const char* members : {"get trackedImages() { throw 5; }", "trackedImages: [{ get image() { throw 5; }, widthInMeters: 0.25 }]"})
    {
        for (const auto& settlement : SettleOptions(members))
        {
            EXPECT_FALSE(settlement.escaped) << members;
            EXPECT_FALSE(settlement.completed) << members;
            EXPECT_FALSE(settlement.exceptionPending) << members;
            EXPECT_EQ(settlement.state, "rejected") << members;
            EXPECT_EQ(settlement.reasonType, "number") << members;
        }
    }
}

TEST(NativeXrImageTracking, FailedConversionsRejectInsteadOfThrowing)
{
    // A Symbol cannot be converted to a number: the engine raises the TypeError, not this plugin.
    ExpectRejected(TrackedImage(Image(), "widthInMeters: Symbol()"), "TypeError");
    ExpectRejected(TrackedImage(Image("data: new Uint8Array(16)", "width: Symbol()")), "TypeError");
    ExpectRejected(TrackedImage(Image(), "widthInMeters: 'wide'"), "TypeError");
    // ToNumber() of a BigInt is a TypeError as well, where the engine has BigInt.
    ExpectRejected(TrackedImage(Image(), "widthInMeters: typeof BigInt === 'function' ? BigInt(1) : Symbol()"), "TypeError");
}

TEST(NativeXrImageTracking, MalformedTrackedImagesReject)
{
    for (const char* trackedImages : {"null", "5", "'images'", "Symbol()", "{ length: 1 }", "new Uint8Array(1)"})
    {
        ExpectRejected(std::string{"trackedImages: "} + trackedImages, "TypeError");
    }
    for (const char* entry : {"undefined", "null", "5", "Symbol()", "{}", "{ image: 5, widthInMeters: 0.25 }",
             "{ image: null, widthInMeters: 0.25 }", "{ image: Symbol(), widthInMeters: 0.25 }"})
    {
        ExpectRejected(std::string{"trackedImages: ["} + entry + "]", "TypeError");
    }
    for (const char* data : {"undefined", "Symbol()", "[0, 0, 0, 0]", "new ArrayBuffer(16)"})
    {
        ExpectRejected(TrackedImage(Image(std::string{"data: "} + data)), "TypeError");
    }
    // Too short for the stated dimensions, and empty.
    ExpectRejected(TrackedImage(Image("data: new Uint8Array(3)")), "RangeError");
    ExpectRejected(TrackedImage(Image("data: new Uint8Array(0)")), "RangeError");
    // A valid entry does not excuse a later invalid one.
    ExpectRejected("trackedImages: [{ " + Image() + ", widthInMeters: 0.25 }, 5]", "TypeError");

    const auto settlement{Settle([](Napi::Env env) {
        return Babylon::Plugins::CreateImageTrackingRequests(Napi::Number::New(env, 5)).size();
    })};
    EXPECT_FALSE(settlement.escaped);
    EXPECT_EQ(settlement.state, "rejected");
    EXPECT_EQ(settlement.reasonName, "TypeError");
}

TEST(NativeXrImageTracking, PixelBufferDetachedDuringValidationRejects)
{
    // The width getter runs after the data check and detaches the buffer, where the engine can.
    const std::string width{"get width() { if (this.data.buffer.transfer) { this.data.buffer.transfer(); return 2; } "
                            "throw new RangeError('detach unavailable'); }"};
    for (const auto& settlement : SettleOptions(TrackedImage(Image("data: new Uint8Array(16)", width))))
    {
        EXPECT_FALSE(settlement.escaped);
        EXPECT_FALSE(settlement.completed);
        EXPECT_FALSE(settlement.exceptionPending);
        EXPECT_EQ(settlement.state, "rejected");
        EXPECT_EQ(settlement.reasonType, "object");
    }
}

TEST(NativeXrImageTracking, PixelBufferDetachedBeforeTheRequestRejects)
{
    // A detached buffer holds no bytes. Where the engine cannot detach, an empty array stands in.
    const std::string data{"data: (function () { var bytes = new Uint8Array(16); if (bytes.buffer.transfer) { bytes.buffer.transfer(); "
                           "return bytes; } return new Uint8Array(0); })()"};
    ExpectRejected(TrackedImage(Image(data)), "RangeError");
}

TEST(NativeXrImageTracking, TypedArrayPropertiesAreNeverRead)
{
    // WebIDL reads a buffer source from its internal slots. An own property that shadows a
    // %TypedArray%.prototype accessor is not consulted, whether it throws or lies.
    const std::string thrower{THROW_MARKED};
    const auto shadowed = [](const std::string& descriptors) {
        return "data: Object.defineProperties(new Uint8Array(16), { " + descriptors + " })";
    };
    std::vector<std::string> shadows{};
    std::string everyAccessor{};
    for (const char* name : {"length", "byteOffset", "byteLength", "buffer", "constructor", "BYTES_PER_ELEMENT"})
    {
        const std::string accessor{std::string{name} + ": { get: function () " + thrower + " }"};
        shadows.push_back(accessor);
        everyAccessor += accessor + ", ";
    }
    shadows.push_back(everyAccessor + "[Symbol.toStringTag]: { get: function () " + thrower + " }");
    shadows.push_back("length: { value: 4294967295 }, byteOffset: { value: 4294967295 }, byteLength: { value: 4294967295 }, "
                      "buffer: { value: new ArrayBuffer(1) }, constructor: { value: Float64Array }");
    shadows.push_back("buffer: { value: null }, constructor: { value: { name: 5 } }");
    for (const auto& shadow : shadows)
    {
        for (const auto& settlement : SettleOptions(TrackedImage(Image(shadowed(shadow)))))
        {
            EXPECT_FALSE(settlement.escaped) << shadow;
            EXPECT_TRUE(settlement.completed) << shadow;
            EXPECT_FALSE(settlement.exceptionPending) << shadow;
            EXPECT_EQ(settlement.requestCount, 1u) << shadow;
            EXPECT_EQ(settlement.state, "resolved") << shadow;
        }
    }
    // A subclass instance, and an array whose prototype was replaced, are still typed arrays.
    for (const char* data : {"data: new (function () { class Pixels extends Uint8Array {} return Pixels; }())(16)",
             "data: Object.setPrototypeOf(new Uint8Array(16), null)",
             "data: Object.setPrototypeOf(new Uint8Array(16), { get length() { throw 5; }, get buffer() { throw 5; } })"})
    {
        for (const auto& settlement : SettleOptions(TrackedImage(Image(data))))
        {
            EXPECT_TRUE(settlement.completed) << data;
            EXPECT_EQ(settlement.requestCount, 1u) << data;
            EXPECT_EQ(settlement.state, "resolved") << data;
        }
    }

    // The snapshot is the view the array really has, not the one its properties describe.
    xr::System::Session::ImageTrackingRequest snapshot;
    RunImageTest([&](Napi::Env env) {
        const auto request{Napi::Eval(env, R"((function () {
            var bytes = new Uint8Array(24);
            for (var i = 0; i < bytes.length; i++) { bytes[i] = i; }
            var view = new Uint8Array(bytes.buffer, 4, 16);
            Object.defineProperties(view, {
                length: { value: 24 }, byteLength: { value: 24 }, byteOffset: { value: 0 },
                buffer: { value: new Uint8Array(24).buffer }
            });
            return { image: { data: view, width: 2, height: 2, depth: 1 }, widthInMeters: 0.25 };
        })())",
            "request.js")};
        snapshot = Babylon::Plugins::CreateImageTrackingRequest(request);
    });
    ASSERT_EQ(snapshot.data->size(), 16u);
    EXPECT_EQ(snapshot.stride, 8u);
    for (size_t i = 0; i < snapshot.data->size(); ++i)
    {
        EXPECT_EQ((*snapshot.data)[i], i + 4);
    }
}

TEST(NativeXrImageTracking, ReplacedTypedArrayGettersCannotMoveTheCopyOutsideTheBuffer)
{
    // The page replaces %TypedArray%.prototype getters before requestSession(), so a reader made
    // then captures the replacements. Node-API reads the view from the array's slots and never calls
    // them. JSI has to call them, and each view they report here lies outside the 16-byte buffer or
    // is not a view of an ArrayBuffer, so the request is rejected before anything is copied.
    const auto replaced = [](const char* name, const char* value) {
        return "trackedImages: (function () { Object.defineProperty(Object.getPrototypeOf(Uint8Array.prototype), '" + std::string{name} +
               "', { get: function () { return " + value + "; } }); return [{ image: { data: new Uint8Array(16), width: 2, height: 2, depth: 1 }, "
                                                           "widthInMeters: 0.25 }]; })()";
    };
    const struct
    {
        std::string members;
        const char* jsiError;
    } cases[]{
        {replaced("byteLength", "1 << 30"), "RangeError"},
        {replaced("byteLength", "17"), "RangeError"},
        {replaced("byteOffset", "8"), "RangeError"},
        {replaced("byteOffset", "4096"), "RangeError"},
        {replaced("byteOffset", "-1"), "RangeError"},
        {replaced("byteOffset", "0.5"), "RangeError"},
        {replaced("byteLength", "'16'"), "RangeError"},
        {replaced("byteLength", "typeof BigInt === 'function' ? BigInt(16) : '16'"), "RangeError"},
        {replaced("buffer", "new Uint8Array(16)"), "TypeError"},
        {replaced("buffer", "null"), "TypeError"},
    };
    for (const auto& testCase : cases)
    {
#if defined(JSRUNTIMEHOST_NAPI_ENGINE_JSI)
        ExpectRejected(testCase.members, testCase.jsiError);
#else
        for (const auto& settlement : SettleOptions(testCase.members))
        {
            EXPECT_TRUE(settlement.completed) << testCase.members;
            EXPECT_EQ(settlement.requestCount, 1u) << testCase.members;
            EXPECT_EQ(settlement.state, "resolved") << testCase.members;
        }
#endif
    }

    // A subarray whose replaced byteLength reaches past its buffer: JSI rejects it, and Node-API
    // copies exactly the 16 bytes the array views.
    std::shared_ptr<const std::vector<uint8_t>> pixels;
    RunImageTest([&](Napi::Env env) {
        const auto request{Napi::Eval(env, R"((function () {
            var bytes = new Uint8Array(24);
            for (var i = 0; i < bytes.length; i++) { bytes[i] = i; }
            var view = new Uint8Array(bytes.buffer, 4, 16);
            Object.defineProperty(Object.getPrototypeOf(Uint8Array.prototype), 'byteLength', { get: function () { return 21; } });
            return { image: { data: view, width: 2, height: 2, depth: 1 }, widthInMeters: 0.25 };
        })())",
            "request.js")};
#if defined(JSRUNTIMEHOST_NAPI_ENGINE_JSI)
        EXPECT_THROW(Babylon::Plugins::CreateImageTrackingRequest(request), Napi::Error);
#else
        pixels = Babylon::Plugins::CreateImageTrackingRequest(request).data;
#endif
    });
#if !defined(JSRUNTIMEHOST_NAPI_ENGINE_JSI)
    ASSERT_TRUE(pixels);
    ASSERT_EQ(pixels->size(), 16u);
    for (size_t i = 0; i < pixels->size(); ++i)
    {
        EXPECT_EQ((*pixels)[i], i + 4);
    }
#endif
}

TEST(NativeXrImageTracking, ObjectsPosingAsTypedArraysReject)
{
    const std::string thrower{THROW_MARKED};
    for (const std::string data : {
             // A Proxy has no typed array slots, whatever its target is and whatever its traps answer.
             std::string{"new Proxy(new Uint8Array(16), {})"},
             "new Proxy(new Uint8Array(16), { get: function () " + thrower + " })",
             "new Proxy(new Uint8Array(16), { get: function () " + thrower + ", getPrototypeOf: function () " + thrower +
                 ", getOwnPropertyDescriptor: function () " + thrower + ", has: function () " + thrower + " })",
             // Objects that only look like one to a check made through properties.
             std::string{"{ constructor: Uint8Array, length: 16, byteOffset: 0, byteLength: 16, buffer: new ArrayBuffer(16) }"},
             std::string{"{ constructor: { name: 'Uint8Array' }, length: 16, byteOffset: 0, buffer: new ArrayBuffer(16) }"},
             std::string{"Object.create(Uint8Array.prototype)"},
             std::string{"Object.create(new Uint8Array(16))"},
             "{ get constructor() " + thrower + " }",
             std::string{"new DataView(new ArrayBuffer(16))"},
             // A buffer source must not be shared unless the interface allows it.
             std::string{"typeof SharedArrayBuffer === 'function' ? new Uint8Array(new SharedArrayBuffer(16)) : null"}})
    {
        ExpectRejected(TrackedImage(Image("data: " + data)), "TypeError");
    }
}

TEST(NativeXrImageTracking, NativeAndPendingExceptionsReject)
{
    auto settlement{Settle([](Napi::Env) -> size_t { throw std::runtime_error{"native failure"}; })};
    EXPECT_FALSE(settlement.escaped);
    EXPECT_FALSE(settlement.completed);
    EXPECT_FALSE(settlement.exceptionPending);
    EXPECT_EQ(settlement.state, "rejected");
    EXPECT_EQ(settlement.reasonName, "Error");
    EXPECT_EQ(settlement.reasonMessage, "native failure");

    // An exception left pending without a C++ throw must not surface as a synchronous throw either.
    settlement = Settle([](Napi::Env env) -> size_t {
        Napi::TypeError::New(env, "left pending").ThrowAsJavaScriptException();
        return 0;
    });
    EXPECT_FALSE(settlement.escaped);
    EXPECT_FALSE(settlement.completed);
    EXPECT_FALSE(settlement.exceptionPending);
    EXPECT_EQ(settlement.state, "rejected");
    EXPECT_EQ(settlement.reasonName, "TypeError");
    EXPECT_EQ(settlement.reasonMessage, "left pending");
}

TEST(NativeXrImageTracking, PublishesScoresOnlyAfterAllValidationsIncludingUntrackable)
{
    auto state{std::make_shared<xr::ImageTrackingValidationState>()};
    state->Scores.resize(2);
    std::vector<arcana::task_completion_source<int, std::exception_ptr>> completions(2);
    std::vector<arcana::task<int, std::exception_ptr>> tasks;
    for (auto& completion : completions)
    {
        tasks.emplace_back(completion.as_task());
    }
    arcana::when_all(gsl::make_span(tasks)).then(arcana::inline_scheduler, arcana::cancellation::none(), [state](std::vector<int>) { state->Complete([] {}); });

    std::thread first{[state, completion{completions[0]}]() mutable {
        state->Scores[0] = xr::ImageTrackingScore::UNTRACKABLE;
        completion.complete(-1);
    }};
    first.join();
    EXPECT_EQ(state->GetScores(), nullptr);
    std::thread second{[state, completion{completions[1]}]() mutable {
        state->Scores[1] = xr::ImageTrackingScore::UNTRACKABLE;
        completion.complete(-1);
    }};
    second.join();
    ASSERT_NE(state->GetScores(), nullptr);
    EXPECT_EQ(*state->GetScores(), (std::vector<xr::ImageTrackingScore>(2, xr::ImageTrackingScore::UNTRACKABLE)));
}

TEST(NativeXrImageTracking, LateCompletionCannotConfigureEndedOrReplacedSession)
{
    auto state{std::make_shared<xr::ImageTrackingValidationState>()};
    std::weak_ptr<xr::ImageTrackingValidationState> oldState{state};
    arcana::task_completion_source<int, std::exception_ptr> completion;
    bool applied{};
    completion.as_task().then(arcana::inline_scheduler, arcana::cancellation::none(),
        [state, &applied](int) { state->Complete([&] { applied = true; }); });
    state->Deactivate();
    state = std::make_shared<xr::ImageTrackingValidationState>();
    EXPECT_FALSE(oldState.expired());
    completion.complete(0);
    EXPECT_FALSE(applied);
    EXPECT_EQ(state->GetScores(), nullptr);
    EXPECT_TRUE(oldState.expired());
}

#ifdef __APPLE__
TEST(NativeXrImageTracking, CoreGraphicsRetainsPixelsUntilProviderRelease)
{
    auto pixels{std::make_shared<const std::vector<uint8_t>>(std::initializer_list<uint8_t>{1, 2, 3, 4})};
    std::weak_ptr<const std::vector<uint8_t>> weakPixels{pixels};
    auto provider{xr::CreateImageTrackingDataProvider(pixels)};
    ASSERT_NE(provider, nullptr);
    pixels.reset();
    EXPECT_FALSE(weakPixels.expired());
    const auto data{CGDataProviderCopyData(provider)};
    ASSERT_NE(data, nullptr);
    EXPECT_EQ(CFDataGetLength(data), 4);
    EXPECT_EQ(CFDataGetBytePtr(data)[3], 4);
    CFRelease(data);
    CGDataProviderRelease(provider);
    EXPECT_TRUE(weakPixels.expired());
}
#endif
