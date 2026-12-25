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

TEST(NodeApi, V8WrapPreservesForeignEmbedderObjects)
{
    int foreign1Data{1};
    int foreign2Data{2};
    int foreign3Data{3};
    int typedArrayData{4};
    alignas(8) int foreign2Field0{10};
    alignas(8) int foreign2Field1{20};

    struct Result
    {
        napi_status unwrapForeign1Before{napi_ok};
        napi_status wrapForeign1{napi_generic_failure};
        napi_status duplicateWrapForeign1{napi_ok};
        napi_status unwrapForeign1{napi_generic_failure};
        void* foreign1Unwrapped{nullptr};
        bool foreign1FieldIntactWhileWrapped{false};
        napi_status removeWrapForeign1{napi_generic_failure};
        void* foreign1Removed{nullptr};
        napi_status unwrapForeign1After{napi_ok};
        bool foreign1FieldIntactAfterRemove{false};

        napi_status unwrapForeign2Before{napi_ok};
        napi_status wrapForeign2{napi_generic_failure};
        napi_status duplicateWrapForeign2{napi_ok};
        napi_status unwrapForeign2{napi_generic_failure};
        void* foreign2Unwrapped{nullptr};
        bool foreign2FieldsIntactWhileWrapped{false};
        napi_status removeWrapForeign2{napi_generic_failure};
        void* foreign2Removed{nullptr};
        napi_status unwrapForeign2After{napi_ok};
        bool foreign2FieldsIntactAfterRemove{false};

        napi_status unwrapForeign3Before{napi_ok};
        napi_status wrapForeign3{napi_generic_failure};
        napi_status unwrapForeign3{napi_generic_failure};
        void* foreign3Unwrapped{nullptr};
        bool foreign3FieldIntactWhileWrapped{false};
        napi_status removeWrapForeign3{napi_generic_failure};
        void* foreign3Removed{nullptr};
        napi_status unwrapForeign3After{napi_ok};
        bool foreign3FieldIntactAfterRemove{false};

        napi_status unwrapTypedArrayBefore{napi_ok};
        napi_status wrapTypedArray{napi_generic_failure};
        napi_status duplicateWrapTypedArray{napi_ok};
        napi_status unwrapTypedArray{napi_generic_failure};
        void* typedArrayUnwrapped{nullptr};
        bool typedArrayIntactWhileWrapped{false};
        napi_status removeWrapTypedArray{napi_generic_failure};
        void* typedArrayRemoved{nullptr};
        napi_status unwrapTypedArrayAfter{napi_ok};
        bool typedArrayIntactAfterRemove{false};
    };

    std::promise<Result> observed;
    auto completed = observed.get_future();
    Babylon::AppRuntime runtime{};
    runtime.Dispatch([&](Napi::Env env) {
        Result r{};
        napi_env nenv{env};
        {
            Napi::HandleScope scope{env};
            auto context = Napi::GetContext(env);
            auto isolate = context->GetIsolate();
            void* ignored{};

            // 1-internal-field embedder object holding a JS value in field 0.
            auto foreign1Tpl = v8::ObjectTemplate::New(isolate);
            foreign1Tpl->SetInternalFieldCount(1);
            auto foreign1 = foreign1Tpl->NewInstance(context).ToLocalChecked();
            auto foreign1Marker = v8::String::NewFromUtf8Literal(isolate, "foreign1");
            foreign1->SetInternalField(0, foreign1Marker);
            context->Global()->Set(context, v8::String::NewFromUtf8Literal(isolate, "__foreign1"), foreign1).Check();
            napi_value foreign1Value{env.Global().Get("__foreign1")};
            env.Global().Delete("__foreign1");

            r.unwrapForeign1Before = napi_unwrap(nenv, foreign1Value, &ignored);
            r.wrapForeign1 = napi_wrap(nenv, foreign1Value, &foreign1Data, nullptr, nullptr, nullptr);
            r.duplicateWrapForeign1 = napi_wrap(nenv, foreign1Value, &foreign1Data, nullptr, nullptr, nullptr);
            r.unwrapForeign1 = napi_unwrap(nenv, foreign1Value, &r.foreign1Unwrapped);
            r.foreign1FieldIntactWhileWrapped = foreign1->GetInternalField(0).As<v8::Value>()->StrictEquals(foreign1Marker);
            r.removeWrapForeign1 = napi_remove_wrap(nenv, foreign1Value, &r.foreign1Removed);
            r.unwrapForeign1After = napi_unwrap(nenv, foreign1Value, &ignored);
            r.foreign1FieldIntactAfterRemove = foreign1->GetInternalField(0).As<v8::Value>()->StrictEquals(foreign1Marker);

            // 2-internal-field embedder object holding aligned pointers in fields 0 and 1.
            auto foreign2Tpl = v8::ObjectTemplate::New(isolate);
            foreign2Tpl->SetInternalFieldCount(2);
            auto foreign2 = foreign2Tpl->NewInstance(context).ToLocalChecked();
            foreign2->SetAlignedPointerInInternalField(0, &foreign2Field0);
            foreign2->SetAlignedPointerInInternalField(1, &foreign2Field1);
            context->Global()->Set(context, v8::String::NewFromUtf8Literal(isolate, "__foreign2"), foreign2).Check();
            napi_value foreign2Value{env.Global().Get("__foreign2")};
            env.Global().Delete("__foreign2");

            r.unwrapForeign2Before = napi_unwrap(nenv, foreign2Value, &ignored);
            r.wrapForeign2 = napi_wrap(nenv, foreign2Value, &foreign2Data, nullptr, nullptr, nullptr);
            r.duplicateWrapForeign2 = napi_wrap(nenv, foreign2Value, &foreign2Data, nullptr, nullptr, nullptr);
            r.unwrapForeign2 = napi_unwrap(nenv, foreign2Value, &r.foreign2Unwrapped);
            r.foreign2FieldsIntactWhileWrapped =
                foreign2->GetAlignedPointerFromInternalField(0) == &foreign2Field0 &&
                foreign2->GetAlignedPointerFromInternalField(1) == &foreign2Field1;
            r.removeWrapForeign2 = napi_remove_wrap(nenv, foreign2Value, &r.foreign2Removed);
            r.unwrapForeign2After = napi_unwrap(nenv, foreign2Value, &ignored);
            r.foreign2FieldsIntactAfterRemove =
                foreign2->GetAlignedPointerFromInternalField(0) == &foreign2Field0 &&
                foreign2->GetAlignedPointerFromInternalField(1) == &foreign2Field1;

            // 3-internal-field embedder object holding JS values (must not be read as aligned pointers).
            auto foreign3Tpl = v8::ObjectTemplate::New(isolate);
            foreign3Tpl->SetInternalFieldCount(3);
            auto foreign3 = foreign3Tpl->NewInstance(context).ToLocalChecked();
            auto foreign3Marker = v8::String::NewFromUtf8Literal(isolate, "foreign3");
            foreign3->SetInternalField(1, foreign3Marker);
            context->Global()->Set(context, v8::String::NewFromUtf8Literal(isolate, "__foreign3"), foreign3).Check();
            napi_value foreign3Value{env.Global().Get("__foreign3")};
            env.Global().Delete("__foreign3");

            r.unwrapForeign3Before = napi_unwrap(nenv, foreign3Value, &ignored);
            r.wrapForeign3 = napi_wrap(nenv, foreign3Value, &foreign3Data, nullptr, nullptr, nullptr);
            r.unwrapForeign3 = napi_unwrap(nenv, foreign3Value, &r.foreign3Unwrapped);
            r.foreign3FieldIntactWhileWrapped = foreign3->GetInternalField(1).As<v8::Value>()->StrictEquals(foreign3Marker);
            r.removeWrapForeign3 = napi_remove_wrap(nenv, foreign3Value, &r.foreign3Removed);
            r.unwrapForeign3After = napi_unwrap(nenv, foreign3Value, &ignored);
            r.foreign3FieldIntactAfterRemove = foreign3->GetInternalField(1).As<v8::Value>()->StrictEquals(foreign3Marker);

            // Typed array (2 zeroed embedder fields).
            Napi::Value typedArray{Napi::Eval(env, "new Float32Array([1.5, 2.5, 3.5, 4.5])", "")};
            auto checkTypedArray = Napi::Eval(
                env,
                "(function (a) { return a instanceof Float32Array && a.length === 4 && a[0] === 1.5 && a[1] === 2.5 && a[2] === 3.5 && a[3] === 4.5; })",
                "")
                                       .As<Napi::Function>();
            napi_value typedArrayValue{typedArray};
            r.unwrapTypedArrayBefore = napi_unwrap(nenv, typedArrayValue, &ignored);
            r.wrapTypedArray = napi_wrap(nenv, typedArrayValue, &typedArrayData, nullptr, nullptr, nullptr);
            r.duplicateWrapTypedArray = napi_wrap(nenv, typedArrayValue, &typedArrayData, nullptr, nullptr, nullptr);
            r.unwrapTypedArray = napi_unwrap(nenv, typedArrayValue, &r.typedArrayUnwrapped);
            r.typedArrayIntactWhileWrapped = checkTypedArray.Call({typedArray}).As<Napi::Boolean>().Value();
            r.removeWrapTypedArray = napi_remove_wrap(nenv, typedArrayValue, &r.typedArrayRemoved);
            r.unwrapTypedArrayAfter = napi_unwrap(nenv, typedArrayValue, &ignored);
            r.typedArrayIntactAfterRemove = checkTypedArray.Call({typedArray}).As<Napi::Boolean>().Value();
        }
        observed.set_value(r);
    });

    ASSERT_EQ(completed.wait_for(std::chrono::seconds{30}), std::future_status::ready);
    const auto r = completed.get();

    EXPECT_EQ(r.unwrapForeign1Before, napi_invalid_arg);
    EXPECT_EQ(r.wrapForeign1, napi_ok);
    EXPECT_EQ(r.duplicateWrapForeign1, napi_invalid_arg);
    EXPECT_EQ(r.unwrapForeign1, napi_ok);
    EXPECT_EQ(r.foreign1Unwrapped, &foreign1Data);
    EXPECT_TRUE(r.foreign1FieldIntactWhileWrapped);
    EXPECT_EQ(r.removeWrapForeign1, napi_ok);
    EXPECT_EQ(r.foreign1Removed, &foreign1Data);
    EXPECT_EQ(r.unwrapForeign1After, napi_invalid_arg);
    EXPECT_TRUE(r.foreign1FieldIntactAfterRemove);

    EXPECT_EQ(r.unwrapForeign2Before, napi_invalid_arg);
    EXPECT_EQ(r.wrapForeign2, napi_ok);
    EXPECT_EQ(r.duplicateWrapForeign2, napi_invalid_arg);
    EXPECT_EQ(r.unwrapForeign2, napi_ok);
    EXPECT_EQ(r.foreign2Unwrapped, &foreign2Data);
    EXPECT_TRUE(r.foreign2FieldsIntactWhileWrapped);
    EXPECT_EQ(r.removeWrapForeign2, napi_ok);
    EXPECT_EQ(r.foreign2Removed, &foreign2Data);
    EXPECT_EQ(r.unwrapForeign2After, napi_invalid_arg);
    EXPECT_TRUE(r.foreign2FieldsIntactAfterRemove);

    EXPECT_EQ(r.unwrapForeign3Before, napi_invalid_arg);
    EXPECT_EQ(r.wrapForeign3, napi_ok);
    EXPECT_EQ(r.unwrapForeign3, napi_ok);
    EXPECT_EQ(r.foreign3Unwrapped, &foreign3Data);
    EXPECT_TRUE(r.foreign3FieldIntactWhileWrapped);
    EXPECT_EQ(r.removeWrapForeign3, napi_ok);
    EXPECT_EQ(r.foreign3Removed, &foreign3Data);
    EXPECT_EQ(r.unwrapForeign3After, napi_invalid_arg);
    EXPECT_TRUE(r.foreign3FieldIntactAfterRemove);

    EXPECT_EQ(r.unwrapTypedArrayBefore, napi_invalid_arg);
    EXPECT_EQ(r.wrapTypedArray, napi_ok);
    EXPECT_EQ(r.duplicateWrapTypedArray, napi_invalid_arg);
    EXPECT_EQ(r.unwrapTypedArray, napi_ok);
    EXPECT_EQ(r.typedArrayUnwrapped, &typedArrayData);
    EXPECT_TRUE(r.typedArrayIntactWhileWrapped);
    EXPECT_EQ(r.removeWrapTypedArray, napi_ok);
    EXPECT_EQ(r.typedArrayRemoved, &typedArrayData);
    EXPECT_EQ(r.unwrapTypedArrayAfter, napi_invalid_arg);
    EXPECT_TRUE(r.typedArrayIntactAfterRemove);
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
