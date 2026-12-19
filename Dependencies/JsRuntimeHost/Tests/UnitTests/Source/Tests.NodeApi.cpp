#include <Babylon/AppRuntime.h>
#include <gtest/gtest.h>
#include <array>
#include <cstdint>
#include <future>
#include <napi/env.h>
#include <string>
#include <string_view>

TEST(NodeApi, TypeTags)
{
    Babylon::AppRuntime runtime{};
    std::promise<std::array<bool, 9>> result;
    runtime.Dispatch([&result](Napi::Env env) {
        const napi_type_tag tag{0x123456789abcdef0ULL, 0xfedcba9876543210ULL};
        const napi_type_tag other{0x123456789abcdef0ULL, 0xfedcba9876543211ULL};
        auto object{Napi::Object::New(env)};
        object.TypeTag(&tag);
        env.Global().Set("tagged", object);
        auto inherited{Napi::Eval(env, "Object.create(tagged)", "").As<Napi::Object>()};
        auto copy{Napi::Eval(env, "Object.defineProperties({}, Object.getOwnPropertyDescriptors(tagged))", "").As<Napi::Object>()};
        int data{42};
        auto external{Napi::External<int>::New(env, &data)};
        external.TypeTag(&other);
        bool duplicateRejected{};
        try
        {
            object.TypeTag(&other);
        }
        catch (const Napi::Error&)
        {
            duplicateRejected = true;
        }
        auto restore{Napi::Eval(env, R"(
            (() => {
                const {has, get, set} = WeakMap.prototype;
                WeakMap.prototype.has = WeakMap.prototype.get = WeakMap.prototype.set = () => { throw new Error("replaced"); };
                return () => Object.assign(WeakMap.prototype, {has, get, set});
            })()
        )",
            "")
                .As<Napi::Function>()};
        // If the methods were not captured, the replaced ones throw; report that as a
        // failure rather than leaving the promise unset.
        bool capturedMethods{};
        try
        {
            auto another{Napi::Object::New(env)};
            another.TypeTag(&tag);
            capturedMethods = another.CheckTypeTag(&tag);
        }
        catch (const Napi::Error&)
        {
        }
        restore.Call({});
        result.set_value({object.CheckTypeTag(&tag),
            !object.CheckTypeTag(&other),
            !inherited.CheckTypeTag(&tag),
            !copy.CheckTypeTag(&tag),
            Napi::Eval(env, "Reflect.ownKeys(tagged).length === 0", "").As<Napi::Boolean>().Value(),
            external.CheckTypeTag(&other),
            !external.CheckTypeTag(&tag),
            duplicateRejected,
            capturedMethods});
    });
    const auto passed{result.get_future().get()};
    for (bool check : passed)
    {
        EXPECT_TRUE(check);
    }
}

#if !defined(JSRUNTIMEHOST_NAPI_ENGINE_JSI)
// V8 applies ToObject to the target, so null and undefined throw a TypeError
// while any other primitive is tagged through an unreachable wrapper and never matches.
TEST(NodeApi, TypeTagsTreatPrimitivesLikeV8)
{
    const std::string_view engine{NAPI_JAVASCRIPT_ENGINE};
    if (engine == "Hermes")
    {
        GTEST_SKIP() << "Hermes's own napi_type_tag_object rejects primitives with napi_object_expected.";
    }

    Babylon::AppRuntime runtime{};
    std::promise<std::array<bool, 10>> result;
    runtime.Dispatch([&result](Napi::Env env) {
        napi_env nenv{env};
        const napi_type_tag tag{1, 2};
        const auto tagStatus = [&](napi_value value) { return napi_type_tag_object(nenv, value, &tag); };
        const auto checks = [&](napi_value value) {
            bool matched{true};
            return napi_check_object_type_tag(nenv, value, &tag, &matched) == napi_ok && !matched;
        };
        const auto throwsTypeError = [&](napi_status status) {
            napi_value exception{};
            napi_value typeError{};
            bool isTypeError{};
            return status == napi_pending_exception &&
                   napi_get_and_clear_last_exception(nenv, &exception) == napi_ok &&
                   napi_get_named_property(nenv, napi_value{env.Global()}, "TypeError", &typeError) == napi_ok &&
                   napi_instanceof(nenv, exception, typeError, &isTypeError) == napi_ok && isTypeError;
        };
        const auto rejects = [&](napi_value value) {
            bool matched{};
            const bool tagRejected{throwsTypeError(tagStatus(value))};
            return tagRejected && throwsTypeError(napi_check_object_type_tag(nenv, value, &tag, &matched));
        };
        napi_value number{Napi::Number::New(env, 1)};
        napi_value string{Napi::String::New(env, "s")};
        napi_value boolean{Napi::Boolean::New(env, true)};
        // Engines without BigInt (in-box Chakra, older JavaScriptCore) check a number instead.
        napi_value bigint{Napi::Eval(env, "typeof BigInt === 'function' ? BigInt(1) : 1", "")};
        result.set_value({tagStatus(number) == napi_ok, checks(number),
            tagStatus(string) == napi_ok, checks(string),
            tagStatus(boolean) == napi_ok, checks(boolean),
            tagStatus(bigint) == napi_ok, checks(bigint),
            rejects(env.Null()), rejects(env.Undefined())});
    });
    const auto passed{result.get_future().get()};
    for (bool check : passed)
    {
        EXPECT_TRUE(check);
    }
}
#endif

TEST(NodeApi, ObjectDeleteReturnsResultAndRemovesProperty)
{
    Babylon::AppRuntime runtime{};
    std::promise<std::array<bool, 10>> result;

    runtime.Dispatch([&result](Napi::Env env) {
        std::array<bool, 10> passed{};
        try
        {
            constexpr const char* ObjectScript = R"(
                (() => {
                    const object = { byCString: 1, byString: 2 };
                    Object.defineProperty(object, "fixed", { value: 4, configurable: false });
                    return object;
                })()
            )";
            auto object = Napi::Eval(env, ObjectScript, "").As<Napi::Object>();
            auto array = Napi::Array::New(env, 1);
            array.Set(uint32_t{0}, 42);

            passed[0] = object.Delete("byCString");
            passed[1] = !object.Has("byCString");
            passed[2] = object.Delete(std::string{"byString"});
            passed[3] = !object.Has("byString");
            passed[4] = object.Delete("missing");
            passed[5] = !object.Has("missing");
            passed[6] = !object.Delete("fixed");
            passed[7] = object.Has("fixed");
            passed[8] = array.Delete(uint32_t{0});
            passed[9] = array.Get(uint32_t{0}).IsUndefined();
        }
        catch (...)
        {
        }
        result.set_value(passed);
    });

    const auto passed{result.get_future().get()};
    EXPECT_TRUE(passed[0]);
    EXPECT_TRUE(passed[1]);
    EXPECT_TRUE(passed[2]);
    EXPECT_TRUE(passed[3]);
    EXPECT_TRUE(passed[4]);
    EXPECT_TRUE(passed[5]);
    EXPECT_TRUE(passed[6]);
    EXPECT_TRUE(passed[7]);
    EXPECT_TRUE(passed[8]);
    EXPECT_TRUE(passed[9]);
}

#if defined(JSRUNTIMEHOST_NAPI_ENGINE_JSI)
TEST(NodeApi, ThrownHostErrorClearsPendingException)
{
    Babylon::AppRuntime runtime{};
    std::promise<std::array<bool, 3>> result;

    runtime.Dispatch([&result](Napi::Env env) {
        env.Global().Set("throwFromVoid", Napi::Function::New(env, [](const Napi::CallbackInfo& info) {
            napi_env rawEnv{info.Env()};
            Napi::Error{rawEnv, facebook::jsi::Value{rawEnv->rt, static_cast<const facebook::jsi::Value&>(info[1])}}.ThrowAsJavaScriptException();
            throw Napi::Error{rawEnv, facebook::jsi::Value{rawEnv->rt, static_cast<const facebook::jsi::Value&>(info[0])}};
        }));
        env.Global().Set("throwFromValue", Napi::Function::New(env, [](const Napi::CallbackInfo& info) -> Napi::Value {
            napi_env rawEnv{info.Env()};
            Napi::Error{rawEnv, facebook::jsi::Value{rawEnv->rt, static_cast<const facebook::jsi::Value&>(info[1])}}.ThrowAsJavaScriptException();
            throw Napi::Error{rawEnv, facebook::jsi::Value{rawEnv->rt, static_cast<const facebook::jsi::Value&>(info[0])}};
        }));
        env.Global().Set("nextCallback", Napi::Function::New(env, [](const Napi::CallbackInfo&) {}));

        std::array<bool, 3> passed{true, true, true};
        for (const char* callback : {"throwFromVoid", "throwFromValue"})
        {
            env.Global().Set("throwingCallback", env.Global().Get(callback));
            for (bool sameError : {true, false})
            {
                env.Global().Set("sameError", sameError);
                const bool originalErrorCaught = Napi::Eval(env, R"(
                    (() => {
                        const thrown = new TypeError("thrown");
                        const pending = sameError ? thrown : new RangeError("pending");
                        try {
                            throwingCallback(thrown, pending);
                        } catch (error) {
                            return error === thrown;
                        }
                        return false;
                    })()
                )",
                    "")
                                                     .As<Napi::Boolean>()
                                                     .Value();
                const bool exceptionCleared{!env.IsExceptionPending()};
                const bool nextCallbackSucceeded = Napi::Eval(env, R"(
                    (() => {
                        try {
                            return nextCallback() === undefined;
                        } catch (error) {
                            return false;
                        }
                    })()
                )",
                    "")
                                                       .As<Napi::Boolean>()
                                                       .Value();
                passed[0] = passed[0] && originalErrorCaught;
                passed[1] = passed[1] && exceptionCleared;
                passed[2] = passed[2] && nextCallbackSucceeded;
            }
        }
        result.set_value(passed);
    });

    const auto passed{result.get_future().get()};
    EXPECT_TRUE(passed[0]) << "The JavaScript catch must receive the thrown error object";
    EXPECT_TRUE(passed[1]) << "The caught host error must not remain pending";
    EXPECT_TRUE(passed[2]) << "The next host callback must return without throwing";
}
#endif

// The V8JSI Node-API shim does not implement napi_create_dataview /
// napi_get_dataview_info (its DataView::New throws "TODO"), so this native test
// only builds on the Chakra, V8, and JavaScriptCore backends. The size_t-width
// guard is required because the overflow scenario below needs a 64-bit size_t.
#if (SIZE_MAX > 0xFFFFFFFFu) && !defined(JSRUNTIMEHOST_NAPI_ENGINE_JSI)
TEST(NodeApi, CreateDataViewRejectsOverflowingRange)
{
    // Regression: napi_create_dataview must reject a (byte_offset, byte_length)
    // pair whose sum overflows size_t. The pre-fix code performed an unchecked
    // `byte_offset + byte_length > bufferLength` comparison; with the inputs
    // below the 64-bit sum wraps to 8 and slips past it. It then truncated the
    // values to 32-bit (offset -> 0, length -> 8) and created a valid 8-byte
    // DataView, but stored the ORIGINAL 64-bit offset/length in DataViewInfo,
    // which napi_get_dataview_info hands back alongside the small real buffer --
    // an out-of-bounds access primitive. This path is not reachable from JS
    // `new DataView`, so it is covered natively here. The scenario requires a
    // 64-bit size_t (where the 32-bit truncation diverged from the stored value),
    // hence the size_t-width guard.
    Babylon::AppRuntime runtime{};

    std::promise<bool> overflowSafe;
    std::promise<bool> validAccepted;

    runtime.Dispatch([&overflowSafe, &validAccepted](Napi::Env env) {
        napi_env nenv{env};

        Napi::ArrayBuffer arrayBuffer{Napi::ArrayBuffer::New(env, 16)};
        napi_value arrayBufferValue{arrayBuffer};

        // Low 32 bits are individually valid for the 16-byte buffer (offset 0,
        // length 8), but the full 64-bit values are enormous and their sum wraps
        // around size_t to 8.
        const size_t hugeOffset{0xFFFFFFFF00000000ull};
        const size_t hugeLength{0x0000000100000008ull};

        napi_value result{nullptr};
        napi_status status{napi_create_dataview(nenv, hugeLength, arrayBufferValue, hugeOffset, &result)};

        bool safe;
        if (status != napi_ok || result == nullptr)
        {
            // Fixed path: the out-of-range request is rejected outright.
            safe = true;
        }
        else
        {
            // If creation unexpectedly succeeds, the reported extents must still
            // lie within the 16-byte backing buffer (i.e. not the raw 64-bit
            // inputs). The pre-fix code reported the huge stored values here.
            size_t reportedLength{0};
            size_t reportedOffset{0};
            void* data{nullptr};
            napi_get_dataview_info(nenv, result, &reportedLength, &data, nullptr, &reportedOffset);
            safe = reportedOffset <= 16 && reportedLength <= 16 && reportedOffset + reportedLength <= 16;
        }

        // Clear any pending range error so it doesn't surface as an unhandled error.
        napi_value pendingException{nullptr};
        napi_get_and_clear_last_exception(nenv, &pendingException);
        overflowSafe.set_value(safe);

        // A legitimate offset/length pair must still succeed.
        napi_value validResult{nullptr};
        napi_status validStatus{napi_create_dataview(nenv, 8, arrayBufferValue, 4, &validResult)};
        validAccepted.set_value(validStatus == napi_ok && validResult != nullptr);
    });

    EXPECT_TRUE(overflowSafe.get_future().get());
    EXPECT_TRUE(validAccepted.get_future().get());
}
#endif

// The V8JSI Node-API shim does not expose napi_get_value_string_utf16, so this
// native test only builds on the Chakra, V8, and JavaScriptCore backends.
#if !defined(JSRUNTIMEHOST_NAPI_ENGINE_JSI)
TEST(NodeApi, GetValueStringUtf16HandlesZeroBufsize)
{
    // Regression: napi_get_value_string_utf16 with a non-null buffer and
    // bufsize == 0 must not evaluate bufsize - 1. On the Chakra backend the
    // pre-fix code forwarded bufsize - 1 (== SIZE_MAX) to JsCopyStringUtf16 as
    // the destination capacity, copying the entire JS string into the
    // zero-length buffer, and then stored the terminator at buf[bufsize - 1]
    // (== buf[SIZE_MAX]). The call must instead write nothing and report zero.
    Babylon::AppRuntime runtime{};

    std::promise<bool> zeroSafe;
    std::promise<bool> normalWorks;

    runtime.Dispatch([&zeroSafe, &normalWorks](Napi::Env env) {
        napi_env nenv{env};

        napi_value strValue{Napi::String::New(env, "hello world")};

        // Sentinel-filled buffer. With bufsize == 0 nothing may be written, so
        // every element must survive unchanged (a SIZE_MAX-capacity copy would
        // clobber it / overflow).
        char16_t guard[8];
        for (auto& c : guard)
        {
            c = static_cast<char16_t>(0x7FFF);
        }

        size_t copied{0xDEAD};
        napi_status status{napi_get_value_string_utf16(nenv, strValue, guard, 0, &copied)};

        bool safe{status == napi_ok && copied == 0};
        for (auto c : guard)
        {
            safe = safe && (c == static_cast<char16_t>(0x7FFF));
        }
        zeroSafe.set_value(safe);

        // A sufficiently-sized buffer must still copy and null-terminate.
        char16_t buf[32];
        size_t copied2{0};
        napi_status status2{napi_get_value_string_utf16(nenv, strValue, buf, 32, &copied2)};
        normalWorks.set_value(status2 == napi_ok && copied2 == 11 && buf[copied2] == 0);
    });

    EXPECT_TRUE(zeroSafe.get_future().get());
    EXPECT_TRUE(normalWorks.get_future().get());
}

TEST(NodeApi, GetValueStringUtf16CopiesAndTruncates)
{
    Babylon::AppRuntime runtime{};
    std::promise<bool> copiedCorrectly;

    runtime.Dispatch([&copiedCorrectly](Napi::Env env) {
        napi_env nenv{env};
        const char16_t input[]{u'a', static_cast<char16_t>(0xD800), u'b'};
        napi_value value{};
        if (napi_create_string_utf16(nenv, input, 3, &value) != napi_ok)
        {
            copiedCorrectly.set_value(false);
            return;
        }

        size_t length{};
        char16_t truncated[2]{u'?', u'?'};
        size_t truncatedLength{};
        char16_t complete[4]{};
        size_t completeLength{};
        const bool correct =
            napi_get_value_string_utf16(nenv, value, nullptr, 0, &length) == napi_ok && length == 3 &&
            napi_get_value_string_utf16(nenv, value, truncated, 2, &truncatedLength) == napi_ok &&
            truncatedLength == 1 && truncated[0] == u'a' && truncated[1] == u'\0' &&
            napi_get_value_string_utf16(nenv, value, complete, 4, &completeLength) == napi_ok &&
            completeLength == 3 && complete[0] == u'a' && complete[1] == input[1] &&
            complete[2] == u'b' && complete[3] == u'\0';
        copiedCorrectly.set_value(correct);
    });

    EXPECT_TRUE(copiedCorrectly.get_future().get());
}

// Closes an escapable handle scope however the test leaves it. Without this, a
// failing assertion returns with the scope still open, the enclosing
// Napi::HandleScope then fails to close, and Napi::Error::Fatal throws out of its
// implicitly-noexcept destructor -- so the process terminates with no FAILED line
// instead of reporting the assertion.
class ScopedEscapableHandleScope
{
public:
    ScopedEscapableHandleScope(napi_env env, napi_escapable_handle_scope scope)
        : m_env{env}
        , m_scope{scope}
    {
    }

    ~ScopedEscapableHandleScope()
    {
        Close();
    }

    ScopedEscapableHandleScope(const ScopedEscapableHandleScope&) = delete;
    ScopedEscapableHandleScope& operator=(const ScopedEscapableHandleScope&) = delete;

    napi_status Close()
    {
        if (m_scope == nullptr)
        {
            return napi_ok;
        }

        const napi_escapable_handle_scope scope{m_scope};
        m_scope = nullptr;
        return napi_close_escapable_handle_scope(m_env, scope);
    }

private:
    napi_env m_env;
    napi_escapable_handle_scope m_scope;
};

// Regression: a handle returned by napi_escape_handle must stay alive after its
// escapable scope is closed. The escaped handle is stored in the parent scope, so
// closing the scope must not free it along with the scope's own handles. This is the
// contract Napi::ObjectReference::Get relies on, which in turn is what
// Napi::Error::Message and Napi::Error::what use, so getting it wrong turns any
// report of a native error message into a use-after-free.
TEST(NodeApi, EscapedHandleOutlivesItsScope)
{
    Babylon::AppRuntime runtime{};

    std::promise<bool> escapedValueIsIntact;

    runtime.Dispatch([&escapedValueIsIntact](Napi::Env env) mutable {
        napi_env nenv{env};

        // Assertions stay on the test thread: the dispatched lambda reports through the
        // promise and returns early on failure so the waiter can never deadlock.
        napi_escapable_handle_scope scope{};
        if (napi_open_escapable_handle_scope(nenv, &scope) != napi_ok)
        {
            escapedValueIsIntact.set_value(false);
            return;
        }
        ScopedEscapableHandleScope scopeGuard{nenv, scope};

        napi_value inner{};
        if (napi_create_string_utf8(nenv, "escape me", NAPI_AUTO_LENGTH, &inner) != napi_ok)
        {
            escapedValueIsIntact.set_value(false);
            return;
        }

        napi_value escaped{};
        if (napi_escape_handle(nenv, scope, inner, &escaped) != napi_ok)
        {
            escapedValueIsIntact.set_value(false);
            return;
        }

        if (scopeGuard.Close() != napi_ok)
        {
            escapedValueIsIntact.set_value(false);
            return;
        }

        // Allocate through the parent scope so a dangling escaped handle is likely to
        // have been reused by the time it is read back.
        for (int i = 0; i < 32; ++i)
        {
            napi_value filler{};
            napi_create_string_utf8(nenv, "filler filler filler", NAPI_AUTO_LENGTH, &filler);
        }

        char buffer[32]{};
        size_t copied{0};
        const napi_status status{napi_get_value_string_utf8(nenv, escaped, buffer, sizeof(buffer), &copied)};
        escapedValueIsIntact.set_value(status == napi_ok && copied == 9 && std::string{buffer} == "escape me");
    });

    EXPECT_TRUE(escapedValueIsIntact.get_future().get());
}

// Regression: two escapable scopes open at once, both escaping before either closes,
// then closed innermost first. An implementation that stores an escaped handle by
// inserting it into the middle of the handle stack shifts every entry above it,
// silently invalidating the start index the still-open inner scope was handed. Closing
// the inner scope then keeps the wrong slot and frees the inner escaped handle,
// reintroducing the dangling napi_value this fix is about.
//
// Engines differ on whether the outer scope may escape while an inner one is open, so
// the test only requires that of the engines that allow it.
TEST(NodeApi, NestedEscapableScopesBothEscape)
{
    Babylon::AppRuntime runtime{};

    std::promise<bool> bothValuesIntact;

    runtime.Dispatch([&bothValuesIntact](Napi::Env env) mutable {
        napi_env nenv{env};

        const auto fail = [&bothValuesIntact]() { bothValuesIntact.set_value(false); };

        napi_escapable_handle_scope outerScope{};
        if (napi_open_escapable_handle_scope(nenv, &outerScope) != napi_ok)
        {
            return fail();
        }
        ScopedEscapableHandleScope outerGuard{nenv, outerScope};

        // Give the outer scope handles of its own, so the inner scope starts at a
        // different index and the shifting bug is observable.
        for (int i = 0; i < 4; ++i)
        {
            napi_value outerFiller{};
            if (napi_create_string_utf8(nenv, "outer filler", NAPI_AUTO_LENGTH, &outerFiller) != napi_ok)
            {
                return fail();
            }
        }

        napi_value outerSource{};
        if (napi_create_string_utf8(nenv, "outer value", NAPI_AUTO_LENGTH, &outerSource) != napi_ok)
        {
            return fail();
        }

        napi_escapable_handle_scope innerScope{};
        if (napi_open_escapable_handle_scope(nenv, &innerScope) != napi_ok)
        {
            return fail();
        }
        ScopedEscapableHandleScope innerGuard{nenv, innerScope};

        napi_value innerSource{};
        if (napi_create_string_utf8(nenv, "inner value", NAPI_AUTO_LENGTH, &innerSource) != napi_ok)
        {
            return fail();
        }

        // Inner escapes first, then the still-open outer scope escapes.
        napi_value innerEscaped{};
        if (napi_escape_handle(nenv, innerScope, innerSource, &innerEscaped) != napi_ok)
        {
            return fail();
        }

        // Hermes only permits escaping from the innermost open scope and reports
        // napi_handle_scope_mismatch here. That is a legitimate refusal rather than a
        // failure, so record whether the engine allows this and keep checking the part
        // that applies either way.
        napi_value outerEscaped{};
        const napi_status outerEscapeStatus{napi_escape_handle(nenv, outerScope, outerSource, &outerEscaped)};
        const bool outerEscapeSupported{outerEscapeStatus == napi_ok};
        if (!outerEscapeSupported && outerEscapeStatus != napi_handle_scope_mismatch)
        {
            return fail();
        }

        // Close innermost first, as the scopes must be.
        if (innerGuard.Close() != napi_ok)
        {
            return fail();
        }

        // The inner escaped handle now belongs to the outer scope and must still read
        // back while that scope is open. Churn allocations first: a wrongly freed handle
        // only reads back wrong once its block has been reused, so allocate enough to
        // make that near certain rather than a matter of luck.
        for (int i = 0; i < 512; ++i)
        {
            napi_value filler{};
            napi_create_string_utf8(nenv, "filler filler filler", NAPI_AUTO_LENGTH, &filler);
        }

        char innerBuffer[32]{};
        size_t innerCopied{0};
        if (napi_get_value_string_utf8(nenv, innerEscaped, innerBuffer, sizeof(innerBuffer), &innerCopied) != napi_ok ||
            std::string{innerBuffer} != "inner value")
        {
            return fail();
        }

        if (outerGuard.Close() != napi_ok)
        {
            return fail();
        }

        for (int i = 0; i < 512; ++i)
        {
            napi_value filler{};
            napi_create_string_utf8(nenv, "filler filler filler", NAPI_AUTO_LENGTH, &filler);
        }

        if (!outerEscapeSupported)
        {
            // Nothing escaped from the outer scope, so the inner check above is the whole
            // result on this engine.
            bothValuesIntact.set_value(true);
            return;
        }

        char outerBuffer[32]{};
        size_t outerCopied{0};
        const napi_status status{napi_get_value_string_utf8(nenv, outerEscaped, outerBuffer, sizeof(outerBuffer), &outerCopied)};
        bothValuesIntact.set_value(status == napi_ok && std::string{outerBuffer} == "outer value");
    });

    EXPECT_TRUE(bothValuesIntact.get_future().get());
}

// Node-API permits at most one escape per escapable scope. The second call must be
// rejected with napi_escape_called_twice, and must leave the first escaped handle
// untouched rather than replacing or freeing it.
TEST(NodeApi, SecondEscapeIsRejected)
{
    Babylon::AppRuntime runtime{};

    std::promise<bool> secondEscapeRejected;
    std::promise<bool> firstValueIntact;

    runtime.Dispatch([&secondEscapeRejected, &firstValueIntact](Napi::Env env) mutable {
        napi_env nenv{env};

        const auto fail = [&secondEscapeRejected, &firstValueIntact]() {
            secondEscapeRejected.set_value(false);
            firstValueIntact.set_value(false);
        };

        napi_escapable_handle_scope scope{};
        if (napi_open_escapable_handle_scope(nenv, &scope) != napi_ok)
        {
            return fail();
        }
        ScopedEscapableHandleScope scopeGuard{nenv, scope};

        napi_value first{};
        napi_value second{};
        if (napi_create_string_utf8(nenv, "first", NAPI_AUTO_LENGTH, &first) != napi_ok ||
            napi_create_string_utf8(nenv, "second", NAPI_AUTO_LENGTH, &second) != napi_ok)
        {
            return fail();
        }

        napi_value firstEscaped{};
        if (napi_escape_handle(nenv, scope, first, &firstEscaped) != napi_ok)
        {
            return fail();
        }

        napi_value secondEscaped{};
        secondEscapeRejected.set_value(
            napi_escape_handle(nenv, scope, second, &secondEscaped) == napi_escape_called_twice);

        if (scopeGuard.Close() != napi_ok)
        {
            firstValueIntact.set_value(false);
            return;
        }

        for (int i = 0; i < 32; ++i)
        {
            napi_value filler{};
            napi_create_string_utf8(nenv, "filler filler filler", NAPI_AUTO_LENGTH, &filler);
        }

        char buffer[32]{};
        size_t copied{0};
        const napi_status status{napi_get_value_string_utf8(nenv, firstEscaped, buffer, sizeof(buffer), &copied)};
        firstValueIntact.set_value(status == napi_ok && std::string{buffer} == "first");
    });

    EXPECT_TRUE(secondEscapeRejected.get_future().get());
    EXPECT_TRUE(firstValueIntact.get_future().get());
}

// Regression: two escapable scopes opened with no handle allocated between them.
// An implementation whose opaque token is derived from a position in the handle
// stack hands both scopes the same token, so the second scope to escape is refused
// with napi_escape_called_twice despite never having escaped. Deriving the token
// from a counter instead keeps the two apart.
TEST(NodeApi, AdjacentEscapableScopesEscapeIndependently)
{
    Babylon::AppRuntime runtime{};

    std::promise<bool> bothEscapesAccepted;

    runtime.Dispatch([&bothEscapesAccepted](Napi::Env env) mutable {
        napi_env nenv{env};

        const auto fail = [&bothEscapesAccepted]() { bothEscapesAccepted.set_value(false); };

        napi_escapable_handle_scope outerScope{};
        if (napi_open_escapable_handle_scope(nenv, &outerScope) != napi_ok)
        {
            return fail();
        }
        ScopedEscapableHandleScope outerGuard{nenv, outerScope};

        // Deliberately allocate nothing here: this is what makes the two scopes share a
        // position in the handle stack.
        napi_escapable_handle_scope innerScope{};
        if (napi_open_escapable_handle_scope(nenv, &innerScope) != napi_ok)
        {
            return fail();
        }
        ScopedEscapableHandleScope innerGuard{nenv, innerScope};

        napi_value innerSource{};
        if (napi_create_string_utf8(nenv, "inner value", NAPI_AUTO_LENGTH, &innerSource) != napi_ok)
        {
            return fail();
        }

        napi_value innerEscaped{};
        if (napi_escape_handle(nenv, innerScope, innerSource, &innerEscaped) != napi_ok)
        {
            return fail();
        }

        napi_value outerSource{};
        if (napi_create_string_utf8(nenv, "outer value", NAPI_AUTO_LENGTH, &outerSource) != napi_ok)
        {
            return fail();
        }

        // The outer scope has not escaped yet, so this must not be refused.
        napi_value outerEscaped{};
        const napi_status outerEscapeStatus{napi_escape_handle(nenv, outerScope, outerSource, &outerEscaped)};
        if (outerEscapeStatus == napi_handle_scope_mismatch)
        {
            // Engines that only allow escaping from the innermost open scope cannot
            // exercise this case at all; the inner escape above is the whole result.
            bothEscapesAccepted.set_value(true);
            return;
        }
        if (outerEscapeStatus != napi_ok)
        {
            return fail();
        }

        if (innerGuard.Close() != napi_ok || outerGuard.Close() != napi_ok)
        {
            return fail();
        }

        bothEscapesAccepted.set_value(true);
    });

    EXPECT_TRUE(bothEscapesAccepted.get_future().get());
}

#endif

#if !defined(JSRUNTIMEHOST_NAPI_ENGINE_JSI)
TEST(NodeApi, GetPropertyNamesReportsLastErrorConsistently)
{
    const std::string_view engine{NAPI_JAVASCRIPT_ENGINE};
    if (engine != "Chakra" && engine != "QuickJS" && engine != "JavaScriptCore")
    {
        GTEST_SKIP() << engine << " supplies its own napi_get_property_names.";
    }

    Babylon::AppRuntime runtime{};
    std::promise<bool> nullConsistent;
    std::promise<bool> undefinedConsistent;
    std::promise<bool> successClears;

    runtime.Dispatch([&nullConsistent, &undefinedConsistent, &successClears](Napi::Env env) {
        napi_env nenv{env};
        const auto check = [nenv](napi_value value) {
            napi_value names{nullptr};
            const napi_status status{napi_get_property_names(nenv, value, &names)};
            const napi_extended_error_info* info{nullptr};
            napi_get_last_error_info(nenv, &info);
            return status == napi_object_expected && info != nullptr && info->error_code == status;
        };

        nullConsistent.set_value(check(napi_value{env.Null()}));
        undefinedConsistent.set_value(check(napi_value{env.Undefined()}));

        napi_value names{nullptr};
        const napi_status status{napi_get_property_names(nenv, napi_value{Napi::Object::New(env)}, &names)};
        const napi_extended_error_info* info{nullptr};
        napi_get_last_error_info(nenv, &info);
        successClears.set_value(status == napi_ok && info != nullptr && info->error_code == napi_ok);
    });

    EXPECT_TRUE(nullConsistent.get_future().get());
    EXPECT_TRUE(undefinedConsistent.get_future().get());
    EXPECT_TRUE(successClears.get_future().get());
}
#endif

namespace
{
    // Evaluates script with toNumber() bound to Napi::Value::ToNumber. The script returns the checks that failed.
    std::string EvaluateToNumberChecks(const char* script)
    {
        Babylon::AppRuntime runtime{};
        std::promise<std::string> failures;

        runtime.Dispatch([&failures, script](Napi::Env env) {
            env.Global().Set("toNumber", Napi::Function::New(env, [](const Napi::CallbackInfo& info) -> Napi::Value {
                return info[0].ToNumber();
            }));
            try
            {
                failures.set_value(Napi::Eval(env, (std::string{R"(
                    const failures = [];
                    const check = (name, actual, expected) => {
                        if (!Object.is(actual, expected)) failures.push(name + ": " + actual);
                    };
                    const throws = (name, expected, value) => {
                        try { toNumber(value); failures.push(name + ": no exception"); }
                        catch (e) { if (!expected(e)) failures.push(name + ": " + e); }
                    };
                    const isTypeError = (e) => e instanceof TypeError;
                )"} + script + "\nfailures.join('; ');")
                                                       .c_str(),
                    "")
                        .As<Napi::String>()
                        .Utf8Value());
            }
            catch (const std::exception& e)
            {
                failures.set_value(e.what());
            }
        });

        return failures.get_future().get();
    }
}

// ECMAScript ToNumber (ECMA-262 7.1.4) of a primitive, ported from test262
// test/language/expressions/unary-plus/{S9.3_A1_T2,S9.3_A2_T2,S9.3_A3_T2,S9.3_A4.2_T2,11.4.6-2-1,S11.4.6_A3_T3}.js.
// Web IDL unrestricted double keeps NaN and the infinities (WPT css/geometry/DOMPoint-002.html).
TEST(NodeApi, ToNumberConvertsPrimitives)
{
    EXPECT_EQ(EvaluateToNumberChecks(R"(
        check("undefined", toNumber(undefined), NaN);
        check("null", toNumber(null), 0);
        check("false", toNumber(false), 0);
        check("true", toNumber(true), 1);
        for (const n of [NaN, 0, -0, Infinity, -Infinity, Number.MAX_VALUE, Number.MIN_VALUE, -1.3]) check(String(n), toNumber(n), n);
        check("1/-0", 1 / toNumber(-0), -Infinity);
        check('""', toNumber(""), 0);
        check('"1"', toNumber("1"), 1);
        check('"-Infinity"', toNumber("-Infinity"), -Infinity);
        check('"x"', toNumber("x"), NaN);
        check('"INFINITY"', toNumber("INFINITY"), NaN);
    )"),
        "");
}

// ToPrimitive with hint number, ported from test262 test/language/expressions/unary-plus/{S11.4.6_A2.2_T1,
// S11.4.6_A3_T1,S11.4.6_A3_T2,S11.4.6_A3_T5}.js and test/built-ins/isNaN/{toprimitive-valid-result,
// toprimitive-result-is-object-throws,return-abrupt-from-tonumber-number}.js.
TEST(NodeApi, ToNumberConvertsObjectsWithHintNumber)
{
    EXPECT_EQ(EvaluateToNumberChecks(R"(
        const calls = [];
        check("valueOf first", toNumber({valueOf() { calls.push("valueOf"); return 1; }, toString() { calls.push("toString"); return 0; }}), 1);
        check("toString after an object", toNumber({valueOf() { calls.push("valueOf"); return {}; }, toString() { calls.push("toString"); return "2"; }}), 2);
        check("calls", calls.join(), "valueOf,valueOf,toString");
        check("{}", toNumber({}), NaN);
        check("Number object", toNumber(new Number(-1.1)), -1.1);
        check("Boolean object", toNumber(new Boolean(true)), 1);
        const hints = [];
        check("Symbol.toPrimitive", toNumber({[Symbol.toPrimitive](hint) { hints.push(hint); return 42; }}), 42);
        check("hint", hints.join(), "number");
        throws("Symbol.toPrimitive returns an object", isTypeError, {[Symbol.toPrimitive]() { return [42]; }});
        const thrown = new RangeError("thrown by valueOf");
        throws("valueOf throws", (e) => e === thrown, {valueOf() { throw thrown; }});
    )"),
        "");
}

// ToNumber throws a TypeError for a Symbol or a BigInt, including one that ToPrimitive returns. Ported from
// test262 test/built-ins/isNaN/{return-abrupt-from-tonumber-number-symbol,toprimitive-result-is-symbol-throws}.js
// and test/language/expressions/unary-plus/bigint-throws.js. Number() converts a BigInt instead
// (test/built-ins/Number/bigint-conversion.js), so it cannot stand in for ToNumber.
TEST(NodeApi, ToNumberThrowsTypeErrorForSymbolAndBigInt)
{
    EXPECT_EQ(EvaluateToNumberChecks(R"(
        throws("Symbol", isTypeError, Symbol(1));
        throws("Symbol.toPrimitive returns a Symbol", isTypeError, {[Symbol.toPrimitive]() { return Symbol.toPrimitive; }});
        if (typeof BigInt === "function") {
            for (const n of ["0", "1", "-1", "1000000000000000"]) throws("BigInt " + n, isTypeError, BigInt(n));
            throws("boxed BigInt", isTypeError, Object(BigInt(1)));
            throws("valueOf returns a BigInt", isTypeError, {valueOf() { return BigInt(1); }});
        }
    )"),
        "");
}

// The JSI backend is excluded: its Node-API shim and the C++ ObjectWrap::Unwrap
// adapter it uses are outside this fix and are not covered by this test.
#if !defined(JSRUNTIMEHOST_NAPI_ENGINE_JSI)
namespace
{
    int g_wrappedNative{};

    napi_value WrappedClassConstructor(napi_env env, napi_callback_info info)
    {
        napi_value thisArg{nullptr};
        napi_get_cb_info(env, info, nullptr, nullptr, &thisArg, nullptr);
        napi_wrap(env, thisArg, &g_wrappedNative, nullptr, nullptr, nullptr);
        return thisArg;
    }
}

TEST(NodeApi, UnwrapRejectsObjectsThatWereNeverWrapped)
{
    // Regression: napi_unwrap must return napi_invalid_arg for an object that
    // was never wrapped, as in Node.js. The V8 port read the wrap slot of any
    // object without checking it had one, and the QuickJS and JavaScriptCore
    // ports returned the native pointer of a wrapped object found on the
    // prototype chain.
    Babylon::AppRuntime runtime{};
    std::promise<std::string> failures;

    runtime.Dispatch([&failures](Napi::Env env) {
        napi_env nenv{env};
        std::string failed;
        const auto expect = [&failed](bool condition, const char* what) {
            if (!condition)
            {
                failed += what;
                failed += "; ";
            }
        };

        napi_value wrappedClass{nullptr};
        napi_define_class(nenv, "Wrapped", NAPI_AUTO_LENGTH, WrappedClassConstructor, nullptr, 0, nullptr, &wrappedClass);
        env.Global().Set("Wrapped", Napi::Value{env, wrappedClass});

        const auto unwrap = [nenv](Napi::Value value, void** result) {
            *result = nullptr;
            return napi_unwrap(nenv, napi_value{value}, result);
        };
        void* data{nullptr};

        const Napi::Value instance{Napi::Eval(env, "new Wrapped()", "")};
        expect(unwrap(instance, &data) == napi_ok && data == &g_wrappedNative, "instance unwraps to its native pointer");

        expect(unwrap(Napi::Object::New(env), &data) == napi_invalid_arg, "plain object is rejected");
        expect(unwrap(Napi::Eval(env, "Object.create(Wrapped.prototype)", ""), &data) == napi_invalid_arg,
            "object created from the class prototype is rejected");
        expect(unwrap(Napi::Eval(env, "Object.create(new Wrapped())", ""), &data) == napi_invalid_arg,
            "object inheriting from an instance is rejected");
        expect(unwrap(Napi::Eval(env, "new Float32Array(4)", ""), &data) == napi_invalid_arg, "typed array is rejected");

        int otherNative{};
        expect(napi_wrap(nenv, napi_value{instance}, &otherNative, nullptr, nullptr, nullptr) == napi_invalid_arg,
            "second wrap of an instance is rejected");

        void* removed{nullptr};
        expect(napi_remove_wrap(nenv, napi_value{instance}, &removed) == napi_ok && removed == &g_wrappedNative,
            "remove_wrap returns the native pointer");
        expect(unwrap(instance, &data) == napi_invalid_arg, "instance is rejected after remove_wrap");

        // Wrapping arbitrary objects is not supported by the V8 port, which only
        // has a wrap slot on napi_define_class instances. Every other engine
        // must support it, and only the wrapped object itself may unwrap.
        const bool isV8{std::string_view{NAPI_JAVASCRIPT_ENGINE} == "V8"};
        Napi::Object plain{Napi::Object::New(env)};
        const napi_status plainWrap{napi_wrap(nenv, napi_value{plain}, &otherNative, nullptr, nullptr, nullptr)};
        if (isV8)
        {
            expect(plainWrap == napi_invalid_arg, "V8 rejects wrapping a plain object");
            // A typed array has internal fields but no wrap slot; wrapping it
            // must not overwrite them.
            expect(napi_wrap(nenv, napi_value{Napi::Eval(env, "new Float32Array(4)", "")}, &otherNative, nullptr, nullptr, nullptr) ==
                       napi_invalid_arg,
                "V8 rejects wrapping a typed array");
        }
        else
        {
            expect(plainWrap == napi_ok, "plain object can be wrapped");
            expect(unwrap(plain, &data) == napi_ok && data == &otherNative, "wrapped plain object unwraps");
            env.Global().Set("wrappedPlain", plain);
            expect(unwrap(Napi::Eval(env, "Object.create(wrappedPlain)", ""), &data) == napi_invalid_arg,
                "object inheriting from a wrapped plain object is rejected");
            expect(napi_remove_wrap(nenv, napi_value{plain}, &removed) == napi_ok && removed == &otherNative,
                "remove_wrap on a wrapped plain object returns the native pointer");
            expect(unwrap(plain, &data) == napi_invalid_arg, "plain object is rejected after remove_wrap");
        }

        const Napi::Value subclassInstance{Napi::Eval(env, "new (class extends Wrapped {})()", "")};
        expect(unwrap(subclassInstance, &data) == napi_ok && data == &g_wrappedNative,
            "instance of a JavaScript subclass unwraps to its native pointer");

        failures.set_value(failed);
    });

    EXPECT_EQ(failures.get_future().get(), "");
}
#endif
