#include <gtest/gtest.h>
#include <napi/env.h>
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wshorten-64-to-32"
#endif
#include <quickjs.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
#include <cstdint>

TEST(NodeApi, QuickJsExternalArrayBufferDetachFinalizesOnce)
{
    JSRuntime* runtime{JS_NewRuntime()};
    ASSERT_NE(runtime, nullptr);
    JSContext* context{JS_NewContext(runtime)};
    ASSERT_NE(context, nullptr);

    int finalizeCount{0};
    auto* storage{new uint8_t[16]{}};
    for (uint8_t i = 0; i < 16; ++i)
    {
        storage[i] = static_cast<uint8_t>(i + 1);
    }

    {
        Napi::Env env{Napi::Attach(context)};
        napi_env rawEnv{env};
        {
            Napi::HandleScope scope{env};
            napi_value buffer{};
            ASSERT_EQ(
                napi_create_external_arraybuffer(
                    rawEnv,
                    storage,
                    16,
                    [](napi_env, void* data, void* hint) {
                        ++(*static_cast<int*>(hint));
                        delete[] static_cast<uint8_t*>(data);
                    },
                    &finalizeCount,
                    &buffer),
                napi_ok);

            bool detached{true};
            ASSERT_EQ(napi_is_detached_arraybuffer(rawEnv, buffer, &detached), napi_ok);
            EXPECT_FALSE(detached);

            ASSERT_EQ(napi_detach_arraybuffer(rawEnv, buffer), napi_ok);
            ASSERT_EQ(napi_is_detached_arraybuffer(rawEnv, buffer, &detached), napi_ok);
            EXPECT_TRUE(detached);

            // Querying a detached buffer must return (nullptr, 0) without leaving
            // QuickJS's JS_GetArrayBuffer TypeError pending in the context.
            void* data{storage};
            size_t length{99};
            ASSERT_EQ(napi_get_arraybuffer_info(rawEnv, buffer, &data, &length), napi_ok);
            EXPECT_EQ(data, nullptr);
            EXPECT_EQ(length, 0u);
            bool pending{true};
            ASSERT_EQ(napi_is_exception_pending(rawEnv, &pending), napi_ok);
            EXPECT_FALSE(pending);
        }
        Napi::Detach(env);
    }

    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    EXPECT_EQ(finalizeCount, 1);
}

TEST(NodeApi, QuickJsNullExternalAndImmutableArrayBuffers)
{
    JSRuntime* runtime{JS_NewRuntime()};
    ASSERT_NE(runtime, nullptr);
    JSContext* context{JS_NewContext(runtime)};
    ASSERT_NE(context, nullptr);

    {
        Napi::Env env{Napi::Attach(context)};
        napi_env rawEnv{env};
        {
            Napi::HandleScope scope{env};

            // Null backing store with non-zero length is invalid.
            napi_value invalid{};
            EXPECT_EQ(napi_create_external_arraybuffer(rawEnv, nullptr, 16, nullptr, nullptr, &invalid), napi_invalid_arg);

            // Null backing store with zero length starts detached.
            napi_value nullBuffer{};
            ASSERT_EQ(napi_create_external_arraybuffer(rawEnv, nullptr, 0, nullptr, nullptr, &nullBuffer), napi_ok);
            bool detached{};
            ASSERT_EQ(napi_is_detached_arraybuffer(rawEnv, nullBuffer, &detached), napi_ok);
            EXPECT_TRUE(detached);

            // Immutable ArrayBuffers cannot be detached.
            napi_value immutable{};
            ASSERT_EQ(napi_create_arraybuffer(rawEnv, 8, nullptr, &immutable), napi_ok);
            ASSERT_EQ(JS_SetImmutableArrayBuffer(*reinterpret_cast<JSValue*>(immutable), true), 0);
            EXPECT_EQ(napi_detach_arraybuffer(rawEnv, immutable), napi_detachable_arraybuffer_expected);
            detached = true;
            ASSERT_EQ(napi_is_detached_arraybuffer(rawEnv, immutable, &detached), napi_ok);
            EXPECT_FALSE(detached);
        }
        Napi::Detach(env);
    }

    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
}
