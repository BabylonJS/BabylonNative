#include <gtest/gtest.h>
#include <napi/env.h>
#include <JavaScriptCore/JavaScript.h>
#include <cstdint>
#include <string>

namespace
{
    class JscNodeApi : public testing::Test
    {
    protected:
        JSGlobalContextRef context{};
        napi_env env{};

        virtual const char* BeforeAttach()
        {
            return "void 0";
        }

        void SetUp() override
        {
            context = JSGlobalContextCreate(nullptr);
            ASSERT_NE(context, nullptr);
            Eval(BeforeAttach());
            env = Napi::Attach(context);
        }

        void TearDown() override
        {
            if (env != nullptr)
            {
                Napi::Detach(env);
            }
            JSGlobalContextRelease(context);
        }

        napi_value Eval(const char* source)
        {
            JSStringRef script{JSStringCreateWithUTF8CString(source)};
            JSValueRef exception{};
            JSValueRef value{JSEvaluateScript(context, script, nullptr, nullptr, 1, &exception)};
            JSStringRelease(script);
            EXPECT_EQ(exception, nullptr) << source;
            return reinterpret_cast<napi_value>(const_cast<OpaqueJSValue*>(value));
        }

        bool HasTransfer()
        {
            return Napi::Value(env, Eval("typeof ArrayBuffer.prototype.transfer === 'function'")).ToBoolean();
        }

        std::string TakePendingErrorCode()
        {
            napi_value pending{};
            EXPECT_EQ(napi_get_and_clear_last_exception(env, &pending), napi_ok);
            napi_value code{};
            if (pending == nullptr || napi_get_named_property(env, pending, "code", &code) != napi_ok)
            {
                return {};
            }
            char buf[32]{};
            size_t written{};
            if (napi_get_value_string_utf8(env, code, buf, sizeof(buf), &written) != napi_ok)
            {
                return {};
            }
            return std::string{buf, written};
        }

        void ExpectDetachedMetadata(napi_value buffer)
        {
            bool detached{};
            ASSERT_EQ(napi_is_detached_arraybuffer(env, buffer, &detached), napi_ok);
            EXPECT_TRUE(detached);
            void* data{this};
            size_t length{99};
            ASSERT_EQ(napi_get_arraybuffer_info(env, buffer, &data, &length), napi_ok);
            EXPECT_EQ(data, nullptr);
            EXPECT_EQ(length, 0u);
            Napi::ArrayBuffer wrapper{env, buffer};
            EXPECT_EQ(wrapper.Data(), nullptr);
            EXPECT_EQ(wrapper.ByteLength(), 0u);
            EXPECT_TRUE(wrapper.IsDetached());
        }

        void ExpectEnotsupAndUsableBuffer(napi_value buffer, size_t expectedLength)
        {
            ASSERT_EQ(napi_detach_arraybuffer(env, buffer), napi_pending_exception);
            EXPECT_EQ(TakePendingErrorCode(), "ENOTSUP");

            bool detached{true};
            ASSERT_EQ(napi_is_detached_arraybuffer(env, buffer, &detached), napi_ok);
            EXPECT_FALSE(detached);

            void* data{};
            size_t length{};
            ASSERT_EQ(napi_get_arraybuffer_info(env, buffer, &data, &length), napi_ok);
            ASSERT_NE(data, nullptr);
            EXPECT_EQ(length, expectedLength);
            auto* bytes{static_cast<uint8_t*>(data)};
            for (size_t i = 0; i < expectedLength; ++i)
            {
                EXPECT_EQ(bytes[i], static_cast<uint8_t>(i + 1));
            }
            bytes[0] = 0x5A;
            EXPECT_TRUE(Napi::Value(env, Eval("view[0] === 0x5A && buffer.byteLength === view.byteLength")).ToBoolean());
        }
    };

    class JscNodeApiWithoutDetachedGetter : public JscNodeApi
    {
        const char* BeforeAttach() override
        {
            return "delete ArrayBuffer.prototype.detached";
        }
    };

    class JscNodeApiWithoutTransfer : public JscNodeApi
    {
        const char* BeforeAttach() override
        {
            return "delete ArrayBuffer.prototype.transfer";
        }
    };
}

TEST_F(JscNodeApiWithoutTransfer, DetachThrowsEnotsupAndLeavesBufferUsable)
{
    auto buffer{Eval(R"JS(
        var buffer = new ArrayBuffer(16);
        var view = new Uint8Array(buffer);
        for (var i = 0; i < view.length; ++i) view[i] = i + 1;
        buffer;
    )JS")};

    ExpectEnotsupAndUsableBuffer(buffer, 16u);

    Napi::ArrayBuffer wrapper{env, buffer};
    std::string cppErrorCode;
    try
    {
        wrapper.Detach();
    }
    catch (const Napi::Error& error)
    {
        cppErrorCode = error.Get("code").As<Napi::String>().Utf8Value();
    }
    EXPECT_EQ(cppErrorCode, "ENOTSUP");
    EXPECT_FALSE(wrapper.IsDetached());
    EXPECT_EQ(wrapper.ByteLength(), 16u);
    EXPECT_NE(wrapper.Data(), nullptr);

    // Non-ArrayBuffers still report napi_arraybuffer_expected even without transfer().
    EXPECT_EQ(napi_detach_arraybuffer(env, Eval("({})")), napi_arraybuffer_expected);
    EXPECT_EQ(napi_detach_arraybuffer(env, Eval("42")), napi_arraybuffer_expected);
}

TEST_F(JscNodeApi, DetachIgnoresPatchedIntrinsicsAndNormalizesMetadata)
{
    const bool hasTransfer{HasTransfer()};
    auto buffer{Eval(R"JS(
        var buffer = new ArrayBuffer(32);
        var view = new Uint8Array(buffer);
        for (var i = 0; i < view.length; ++i) view[i] = i + 1;
        ArrayBuffer.prototype.transfer = function () { throw new Error('patched transfer'); };
        ArrayBuffer.prototype.slice = function () { throw new Error('patched slice'); };
        Object.defineProperty(ArrayBuffer.prototype, 'detached', {get: function () { return true; }, configurable: true});
        Object.defineProperty(buffer, 'detached', {value: true, configurable: true});
        buffer.transfer = function () { throw new Error('own transfer'); };
        buffer;
    )JS")};
    // Reading metadata without requesting a byte pointer must not pin the buffer.
    bool detached{true};
    ASSERT_EQ(napi_is_detached_arraybuffer(env, buffer, &detached), napi_ok);
    EXPECT_FALSE(detached);
    size_t length{};
    ASSERT_EQ(napi_get_arraybuffer_info(env, buffer, nullptr, &length), napi_ok);
    EXPECT_EQ(length, 32u);

    const Napi::ArrayBuffer wrapper{env, buffer};
    EXPECT_EQ(wrapper.ByteLength(), 32u);

    if (hasTransfer)
    {
        ASSERT_EQ(napi_detach_arraybuffer(env, buffer), napi_ok);
        ExpectDetachedMetadata(buffer);
        // The pre-existing wrapper must refresh its cached metadata after detach.
        EXPECT_EQ(wrapper.ByteLength(), 0u);
        EXPECT_EQ(wrapper.Data(), nullptr);
        // Detaching an already-detached buffer is idempotent.
        EXPECT_EQ(napi_detach_arraybuffer(env, buffer), napi_ok);
        ExpectDetachedMetadata(buffer);
    }
    else
    {
        ExpectEnotsupAndUsableBuffer(buffer, 32u);
    }
}

TEST_F(JscNodeApiWithoutDetachedGetter, SliceFallbackIgnoresPatchedMethods)
{
    const bool hasTransfer{HasTransfer()};
    auto buffer{Eval(R"JS(
        var buffer = new ArrayBuffer(32);
        var view = new Uint8Array(buffer);
        for (var i = 0; i < view.length; ++i) view[i] = i + 1;
        ArrayBuffer.prototype.slice = function () { throw new Error('patched slice'); };
        buffer.slice = ArrayBuffer.prototype.slice;
        buffer;
    )JS")};
    bool detached{true};
    ASSERT_EQ(napi_is_detached_arraybuffer(env, buffer, &detached), napi_ok);
    EXPECT_FALSE(detached);
    if (hasTransfer)
    {
        ASSERT_EQ(napi_detach_arraybuffer(env, buffer), napi_ok);
        ExpectDetachedMetadata(buffer);
    }
    else
    {
        ExpectEnotsupAndUsableBuffer(buffer, 32u);
    }
    const auto empty{Eval("new ArrayBuffer(0)")};
    ASSERT_EQ(napi_is_detached_arraybuffer(env, empty, &detached), napi_ok);
    EXPECT_FALSE(detached);
}

TEST_F(JscNodeApi, NonArrayBuffersAreNotDetachedAndRejectedByDetach)
{
    for (const char* source : {"undefined", "null", "2", "'foo'", "({})", "new Uint8Array(10)"})
    {
        const auto value{Eval(source)};
        bool detached{true};
        ASSERT_EQ(napi_is_detached_arraybuffer(env, value, &detached), napi_ok) << source;
        EXPECT_FALSE(detached) << source;
        EXPECT_EQ(napi_detach_arraybuffer(env, value), napi_arraybuffer_expected) << source;
        const napi_extended_error_info* info{};
        ASSERT_EQ(napi_get_last_error_info(env, &info), napi_ok) << source;
        ASSERT_NE(info, nullptr) << source;
        EXPECT_EQ(info->error_code, napi_arraybuffer_expected) << source;
        EXPECT_NE(info->error_message, nullptr) << source;
    }
}

TEST_F(JscNodeApi, DetachNeverReportsSuccessForPinnedBuffer)
{
    const bool hasTransfer{HasTransfer()};
    auto buffer{Eval(R"JS(
        var buffer = new ArrayBuffer(32);
        var view = new Uint8Array(buffer);
        for (var i = 0; i < view.length; ++i) view[i] = i + 1;
        buffer;
    )JS")};
    void* data{};
    ASSERT_EQ(napi_get_arraybuffer_info(env, buffer, &data, nullptr), napi_ok);
    ASSERT_NE(data, nullptr);
    if (!hasTransfer)
    {
        ExpectEnotsupAndUsableBuffer(buffer, 32u);
        return;
    }
    const auto status{napi_detach_arraybuffer(env, buffer)};
    if (status == napi_pending_exception)
    {
        napi_value exception{};
        ASSERT_EQ(napi_get_and_clear_last_exception(env, &exception), napi_ok);
    }
    bool detached{};
    ASSERT_EQ(napi_is_detached_arraybuffer(env, buffer, &detached), napi_ok);
    if (status == napi_ok)
    {
        EXPECT_TRUE(detached);
        ExpectDetachedMetadata(buffer);
    }
    else
    {
        EXPECT_TRUE(status == napi_pending_exception || status == napi_detachable_arraybuffer_expected);
        EXPECT_FALSE(detached);
    }
}

TEST(NodeApi, ReferenceSentinelCanFinalizeAfterDetach)
{
    JSGlobalContextRef context{JSGlobalContextCreate(nullptr)};
    ASSERT_NE(context, nullptr);
    Napi::Env env{Napi::Attach(context)};
    napi_env rawEnv{env};
    napi_value object{};
    napi_value global{};
    napi_ref ref{};
    const bool created{
        napi_create_object(rawEnv, &object) == napi_ok &&
        napi_get_global(rawEnv, &global) == napi_ok &&
        napi_set_named_property(rawEnv, global, "retained", object) == napi_ok &&
        napi_create_reference(rawEnv, object, 1, &ref) == napi_ok};
    EXPECT_TRUE(created);
    if (ref != nullptr)
    {
        EXPECT_EQ(napi_delete_reference(rawEnv, ref), napi_ok);
    }
    Napi::Detach(env);

    JSStringRef name{JSStringCreateWithUTF8CString("retained")};
    EXPECT_TRUE(JSObjectDeleteProperty(context, JSContextGetGlobalObject(context), name, nullptr));
    JSStringRelease(name);
    JSGarbageCollect(context);
    JSGarbageCollect(context);
    JSGlobalContextRelease(context);
}
