#include <Babylon/AppRuntime.h>
#include <gtest/gtest.h>
#include <napi/env.h>

#include <chrono>
#include <future>
#include <utility>

TEST(NodeApi, V8FinalizersRunBeforeShutdown)
{
    constexpr size_t count = 32;
    size_t finalized = 0;
    std::promise<size_t> observed;
    auto completed = observed.get_future();
    Babylon::AppRuntime runtime{};
    runtime.Dispatch([&](Napi::Env env) {
        {
            Napi::HandleScope scope{env};
            for (size_t i = 0; i < count; ++i)
            {
                Napi::External<size_t>::New(env, &finalized, [](Napi::Env, size_t* finalized) {
                    ++(*finalized);
                });
            }
        }
        Napi::GetContext(env)->GetIsolate()->LowMemoryNotification();
        // Collecting the externals posted a task that runs their finalizers ahead of this one.
        runtime.Dispatch([&](Napi::Env) {
            observed.set_value(finalized);
        });
    });
    ASSERT_EQ(completed.wait_for(std::chrono::seconds{30}), std::future_status::ready);
    EXPECT_EQ(completed.get(), count);
}

TEST(NodeApi, V8AttachRetainsStandaloneFinalizerBehavior)
{
    constexpr size_t count = 32;
    size_t finalized = 0;
    std::promise<std::pair<size_t, size_t>> observed;
    auto completed = observed.get_future();
    Babylon::AppRuntime runtime{};
    runtime.Dispatch([&](Napi::Env runtimeEnv) {
        Napi::Env (*attach)(v8::Local<v8::Context>) = &Napi::Attach;
        auto env = attach(Napi::GetContext(runtimeEnv));
        {
            Napi::HandleScope scope{env};
            for (size_t i = 0; i < count; ++i)
            {
                Napi::External<size_t>::New(env, &finalized, [](Napi::Env, size_t* finalized) {
                    ++(*finalized);
                });
            }
        }
        Napi::GetContext(env)->GetIsolate()->LowMemoryNotification();
        const auto beforeDetach = finalized;
        Napi::Detach(env);
        observed.set_value({beforeDetach, finalized});
    });
    ASSERT_EQ(completed.wait_for(std::chrono::seconds{30}), std::future_status::ready);
    const auto result = completed.get();
    EXPECT_EQ(result.first, 0u);
    EXPECT_EQ(result.second, count);
}

TEST(NodeApi, V8WrapSupportsPlainObjectsAndClassInstances)
{
    int plainData{1};
    int classData{2};
    struct FinalizeState
    {
        size_t count{0};
        void* data{nullptr};
    };
    FinalizeState plainFinalized{};

    struct Result
    {
        napi_status unwrapUnwrappedPlain{napi_ok};
        napi_status wrapPlain{napi_generic_failure};
        napi_status duplicateWrapPlain{napi_ok};
        napi_status unwrapPlain{napi_generic_failure};
        void* plainUnwrapped{nullptr};
        napi_status removeWrapPlain{napi_generic_failure};
        void* plainRemoved{nullptr};
        napi_status unwrapRemovedPlain{napi_ok};
        napi_status wrapFinalizedPlain{napi_generic_failure};

        napi_status unwrapUnwrappedClass{napi_ok};
        napi_status wrapClass{napi_generic_failure};
        napi_status duplicateWrapClass{napi_ok};
        napi_status unwrapClass{napi_generic_failure};
        void* classUnwrapped{nullptr};
        napi_status removeWrapClass{napi_generic_failure};
        void* classRemoved{nullptr};
        napi_status unwrapRemovedClass{napi_ok};

        size_t plainFinalizedCount{0};
        void* plainFinalizedData{nullptr};
    };

    std::promise<Result> observed;
    auto completed = observed.get_future();
    Babylon::AppRuntime runtime{};
    runtime.Dispatch([&](Napi::Env env) {
        Result r{};
        napi_env nenv{env};
        {
            Napi::HandleScope scope{env};

            napi_value plain{};
            if (napi_create_object(nenv, &plain) == napi_ok)
            {
                void* ignored{};
                r.unwrapUnwrappedPlain = napi_unwrap(nenv, plain, &ignored);
                r.wrapPlain = napi_wrap(nenv, plain, &plainData, nullptr, nullptr, nullptr);
                r.duplicateWrapPlain = napi_wrap(nenv, plain, &plainData, nullptr, nullptr, nullptr);
                r.unwrapPlain = napi_unwrap(nenv, plain, &r.plainUnwrapped);
                r.removeWrapPlain = napi_remove_wrap(nenv, plain, &r.plainRemoved);
                r.unwrapRemovedPlain = napi_unwrap(nenv, plain, &ignored);
            }

            napi_value finalizedPlain{};
            if (napi_create_object(nenv, &finalizedPlain) == napi_ok)
            {
                r.wrapFinalizedPlain = napi_wrap(
                    nenv,
                    finalizedPlain,
                    &plainData,
                    [](napi_env, void* data, void* hint) {
                        auto* state = static_cast<FinalizeState*>(hint);
                        state->data = data;
                        ++state->count;
                    },
                    &plainFinalized,
                    nullptr);
            }

            napi_value ctor{};
            if (napi_define_class(
                    nenv,
                    "Wrapped",
                    NAPI_AUTO_LENGTH,
                    [](napi_env cbEnv, napi_callback_info info) -> napi_value {
                        napi_value thisArg{};
                        napi_get_cb_info(cbEnv, info, nullptr, nullptr, &thisArg, nullptr);
                        return thisArg;
                    },
                    nullptr,
                    0,
                    nullptr,
                    &ctor) == napi_ok)
            {
                napi_value instance{};
                if (napi_new_instance(nenv, ctor, 0, nullptr, &instance) == napi_ok)
                {
                    void* ignored{};
                    r.unwrapUnwrappedClass = napi_unwrap(nenv, instance, &ignored);
                    r.wrapClass = napi_wrap(nenv, instance, &classData, nullptr, nullptr, nullptr);
                    r.duplicateWrapClass = napi_wrap(nenv, instance, &classData, nullptr, nullptr, nullptr);
                    r.unwrapClass = napi_unwrap(nenv, instance, &r.classUnwrapped);
                    r.removeWrapClass = napi_remove_wrap(nenv, instance, &r.classRemoved);
                    r.unwrapRemovedClass = napi_unwrap(nenv, instance, &ignored);
                }
            }
        }

        Napi::GetContext(env)->GetIsolate()->LowMemoryNotification();
        runtime.Dispatch([&, r](Napi::Env) mutable {
            r.plainFinalizedCount = plainFinalized.count;
            r.plainFinalizedData = plainFinalized.data;
            observed.set_value(r);
        });
    });

    ASSERT_EQ(completed.wait_for(std::chrono::seconds{30}), std::future_status::ready);
    const auto r = completed.get();
    EXPECT_EQ(r.unwrapUnwrappedPlain, napi_invalid_arg);
    EXPECT_EQ(r.wrapPlain, napi_ok);
    EXPECT_EQ(r.duplicateWrapPlain, napi_invalid_arg);
    EXPECT_EQ(r.unwrapPlain, napi_ok);
    EXPECT_EQ(r.plainUnwrapped, &plainData);
    EXPECT_EQ(r.removeWrapPlain, napi_ok);
    EXPECT_EQ(r.plainRemoved, &plainData);
    EXPECT_EQ(r.unwrapRemovedPlain, napi_invalid_arg);
    EXPECT_EQ(r.wrapFinalizedPlain, napi_ok);
    EXPECT_EQ(r.plainFinalizedCount, 1u);
    EXPECT_EQ(r.plainFinalizedData, &plainData);

    EXPECT_EQ(r.unwrapUnwrappedClass, napi_invalid_arg);
    EXPECT_EQ(r.wrapClass, napi_ok);
    EXPECT_EQ(r.duplicateWrapClass, napi_invalid_arg);
    EXPECT_EQ(r.unwrapClass, napi_ok);
    EXPECT_EQ(r.classUnwrapped, &classData);
    EXPECT_EQ(r.removeWrapClass, napi_ok);
    EXPECT_EQ(r.classRemoved, &classData);
    EXPECT_EQ(r.unwrapRemovedClass, napi_invalid_arg);
}

TEST(NodeApi, V8ExternalArrayBufferHandlesNullStorage)
{
    int sentinel{};
    struct FinalizeState
    {
        size_t count{0};
        void* data{nullptr};
    };
    FinalizeState finalized{0, &sentinel};

    struct Result
    {
        napi_status nonZeroNullStatus{napi_ok};
        napi_status zeroNullStatus{napi_generic_failure};
        napi_status isArrayBufferStatus{napi_generic_failure};
        bool isArrayBuffer{false};
        napi_status infoStatus{napi_generic_failure};
        size_t byteLength{99};
        bool detachedInJs{false};
        size_t finalizedCount{0};
        void* finalizedData{nullptr};
    };

    std::promise<Result> observed;
    auto completed = observed.get_future();
    Babylon::AppRuntime runtime{};
    runtime.Dispatch([&](Napi::Env env) {
        Result r{};
        r.finalizedData = &sentinel;
        napi_env nenv{env};
        {
            Napi::HandleScope scope{env};

            napi_value invalid{};
            r.nonZeroNullStatus = napi_create_external_arraybuffer(nenv, nullptr, 1, nullptr, nullptr, &invalid);

            napi_value buffer{};
            r.zeroNullStatus = napi_create_external_arraybuffer(
                nenv,
                nullptr,
                0,
                [](napi_env, void* data, void* hint) {
                    auto* state = static_cast<FinalizeState*>(hint);
                    state->data = data;
                    ++state->count;
                },
                &finalized,
                &buffer);
            if (r.zeroNullStatus == napi_ok)
            {
                r.isArrayBufferStatus = napi_is_arraybuffer(nenv, buffer, &r.isArrayBuffer);
                r.infoStatus = napi_get_arraybuffer_info(nenv, buffer, nullptr, &r.byteLength);
                auto checkDetached = Napi::Eval(
                    env,
                    "(function (b) { if (!(b instanceof ArrayBuffer) || b.byteLength !== 0) { return false; } try { new Uint8Array(b); return false; } catch (e) { return e instanceof TypeError; } })",
                    "")
                                         .As<Napi::Function>();
                r.detachedInJs = checkDetached.Call({buffer}).As<Napi::Boolean>().Value();
            }
        }

        Napi::GetContext(env)->GetIsolate()->LowMemoryNotification();
        runtime.Dispatch([&, r](Napi::Env) mutable {
            r.finalizedCount = finalized.count;
            r.finalizedData = finalized.data;
            observed.set_value(r);
        });
    });

    ASSERT_EQ(completed.wait_for(std::chrono::seconds{30}), std::future_status::ready);
    const auto r = completed.get();
    EXPECT_EQ(r.nonZeroNullStatus, napi_invalid_arg);
    EXPECT_EQ(r.zeroNullStatus, napi_ok);
    EXPECT_EQ(r.isArrayBufferStatus, napi_ok);
    EXPECT_TRUE(r.isArrayBuffer);
    EXPECT_EQ(r.infoStatus, napi_ok);
    EXPECT_EQ(r.byteLength, 0u);
    EXPECT_TRUE(r.detachedInJs);
    EXPECT_EQ(r.finalizedCount, 1u);
    EXPECT_EQ(r.finalizedData, nullptr);
}
