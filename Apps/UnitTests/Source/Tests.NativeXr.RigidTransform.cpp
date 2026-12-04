#include <Babylon/AppRuntime.h>
#include "../../../Dependencies/xr/Include/XR.h"
#include "../../../Plugins/NativeXr/Source/XRRigidTransform.h"
#include <gtest/gtest.h>
#include <future>
#include <string>

namespace
{
    bool EvaluateTransform(const char* script)
    {
        Babylon::AppRuntime runtime;
        std::promise<bool> result;
        runtime.Dispatch([&](Napi::Env env) {
            try
            {
                Babylon::XRRigidTransform::Initialize(env);
                result.set_value(Napi::Eval(env, script, "rigid-transform.js").ToBoolean().Value());
            }
            catch (...)
            {
                result.set_exception(std::current_exception());
            }
        });
        return result.get_future().get();
    }
}

TEST(NativeXrRigidTransform, DefaultsMissingComponentsAndCopiesPosition)
{
    EXPECT_TRUE(EvaluateTransform(R"(
        const position = {z: -2};
        const t = new XRRigidTransform(position);
        position.z = 7;
        const id = new XRRigidTransform();
        t.position !== position && t.position.x === 0 && t.position.z === -2 && t.position.w === 1 &&
            t.orientation.w === 1 && t.matrix[14] === -2 && id.matrix[0] === 1 && id.matrix[15] === 1
    )"));
}

TEST(NativeXrRigidTransform, NormalizesOrientationBeforeBuildingMatrix)
{
    EXPECT_TRUE(EvaluateTransform(R"(
        const q = {z: 2, w: 0};
        const t = new XRRigidTransform(undefined, q);
        const pureX = x => new XRRigidTransform(null, {x, w: 0}).orientation.x;
        t.orientation !== q && q.z === 2 && t.orientation.z === 1 && t.position.x === 0 &&
            t.matrix[0] === -1 && t.matrix[5] === -1 && t.matrix[10] === 1 &&
            pureX(Number.MAX_VALUE) === 1 && pureX(Number.MIN_VALUE) === 1
    )"));
}

TEST(NativeXrRigidTransform, ReadsMembersOnceAndConvertsToNumber)
{
    EXPECT_TRUE(EvaluateTransform(R"(
        let reads = 0;
        const t = new XRRigidTransform({get x() { ++reads; return "3"; }});
        reads === 1 && t.position.x === 3
    )"));
}

// DOMPointInit members are unrestricted double (Geometry Interfaces), converted with ECMAScript ToNumber
// (Web IDL): valueOf is honored, and NaN converts, so the next member is still read before the
// constructor's finite check rejects it.
TEST(NativeXrRigidTransform, ConvertsMembersAsUnrestrictedDouble)
{
    EXPECT_TRUE(EvaluateTransform(R"(
        const reads = [];
        const t = new XRRigidTransform({x: {valueOf() { reads.push("x"); return 2; }}, get y() { reads.push("y"); return 0; }});
        let readAfterNaN = false;
        let nanError;
        try { new XRRigidTransform({x: NaN, get y() { readAfterNaN = true; return 0; }}); } catch (e) { nanError = e.name; }
        t.position.x === 2 && reads.join() === "x,y" && readAfterNaN && nanError === "TypeError"
    )"));
}

// ToNumber throws a TypeError for a BigInt, and a boxed BigInt reaches one through valueOf. The
// conversion throws before the next member is read.
TEST(NativeXrRigidTransform, RejectsBoxedBigIntMembers)
{
    if (!EvaluateTransform("typeof BigInt === 'function'"))
    {
        GTEST_SKIP() << "This engine has no BigInt.";
    }
#if defined(JSRUNTIMEHOST_NAPI_ENGINE_JSI)
    // V8JSI 0.64 reports an exception thrown by a function it calls as a new Error whose message is
    // V8's report of it, "Uncaught TypeError: ..." (V8Runtime::ReportException), so only the message
    // names the TypeError.
    constexpr const char* isTypeError{"caught instanceof Error && /\\bTypeError: /.test(caught.message)"};
#else
    constexpr const char* isTypeError{"caught instanceof TypeError"};
#endif
    const std::string script{std::string{R"(
        let readAfterBigInt = false;
        let caught;
        try { new XRRigidTransform({x: Object(BigInt(1)), get y() { readAfterBigInt = true; return 0; }}); } catch (e) { caught = e; }
        !readAfterBigInt && )"} + isTypeError};
    EXPECT_TRUE(EvaluateTransform(script.c_str()));
}

#if !defined(JSRUNTIMEHOST_NAPI_ENGINE_JSI)
// V8JSI 0.64 aborts the process when a BigInt primitive reaches native code (V8Runtime::createValue
// has no BigInt case), so this cannot run there.
TEST(NativeXrRigidTransform, RejectsBigIntMembers)
{
    if (!EvaluateTransform("typeof BigInt === 'function'"))
    {
        GTEST_SKIP() << "This engine has no BigInt.";
    }
    EXPECT_TRUE(EvaluateTransform(R"(
        let caught;
        try { new XRRigidTransform({}, {w: BigInt(1)}); } catch (e) { caught = e; }
        caught instanceof TypeError
    )"));
}

// V8JSI 0.64 aborts the process when a getter read from native code throws, so this cannot run there.
TEST(NativeXrRigidTransform, PreservesGetterExceptions)
{
    EXPECT_TRUE(EvaluateTransform(R"(
        const sentinel = new Error("application getter");
        let caught;
        try { new XRRigidTransform({get x() { throw sentinel; }}); } catch (e) { caught = e; }
        caught === sentinel
    )"));
}
#endif

TEST(NativeXrRigidTransform, RejectsInvalidPointsAndZeroQuaternion)
{
    EXPECT_TRUE(EvaluateTransform(R"(
        function errorName(...args) {
            try { new XRRigidTransform(...args); } catch (e) { return e.name; }
        }
        errorName({w: 0}) === "TypeError" && errorName({x: Infinity}) === "TypeError" &&
            errorName({}, {y: NaN}) === "TypeError" && errorName(42) === "TypeError" &&
            errorName(null, {w: 0}) === "InvalidStateError"
    )"));
}
