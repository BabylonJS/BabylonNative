#include <gtest/gtest.h>
#ifdef HAS_NATIVE_OPTIMIZATIONS
#include <Babylon/AppRuntime.h>
#include <Babylon/Plugins/NativeOptimizations.h>
#include <napi/env.h>

#include <chrono>
#include <cstdlib>
#include <future>
#include <stdexcept>
#endif

TEST(NativeOptimizations, VertexTransformsAcceptArrayMatricesAndDefaultRanges)
{
#ifndef HAS_NATIVE_OPTIMIZATIONS
    GTEST_SKIP() << "NativeOptimizations is disabled";
#else
    std::promise<void> completed;
    auto completion = completed.get_future();
    Babylon::AppRuntime runtime{};
    runtime.Dispatch([&](Napi::Env env) {
        try
        {
            Babylon::Plugins::NativeOptimizations::Initialize(env);
            Napi::Eval(env, R"(
                (function () {
                    const values = [1, 2, 3, 0, 4, 5, 6, 0, 7, 8, 9, 0, 10, 11, 12, 1];
                    const transforms = [
                        ["_TransformVector3Coordinates", 3, [1, 2, 3], [40, 47, 54]],
                        ["_TransformVector3Normals", 3, [1, 2, 3], [30, 36, 42]],
                        ["_TransformVector4Normals", 4, [1, 2, 3, 4], [30, 36, 42, 4]],
                    ];
                    for (const matrix of [new Float32Array(values), values]) {
                        for (const [name, stride, input, expected] of transforms) {
                            for (const range of [[], [undefined, undefined], [0, stride]]) {
                                const data = new Float32Array(input);
                                _native[name](data, { _m: matrix }, ...range);
                                if (Array.from(data).join(",") !== expected.join(",")) {
                                    throw new Error(name + " produced " + Array.from(data).join(","));
                                }
                            }
                        }
                    }
                    for (const Type of [Uint16Array, Uint32Array, Int32Array]) {
                        const indices = new Type([0, 1, 2, 3, 4, 5]);
                        _native._FlipFaces(indices);
                        if (Array.from(indices).join(",") !== "0,2,1,3,5,4") {
                            throw new Error("_FlipFaces did not default to the whole array");
                        }
                    }
                })();
            )", "native-vertex-transforms.js");
            completed.set_value();
        }
        catch (const Napi::Error& error)
        {
            completed.set_exception(std::make_exception_ptr(std::runtime_error{Napi::GetErrorString(error)}));
        }
        catch (...)
        {
            completed.set_exception(std::current_exception());
        }
    });
    if (completion.wait_for(std::chrono::seconds{30}) != std::future_status::ready)
    {
        ADD_FAILURE() << "Timed out waiting for native vertex transforms";
        std::quick_exit(1);
    }
    EXPECT_NO_THROW(completion.get());
#endif
}

TEST(NativeOptimizations, VertexTransformsAndBoundsReadArgumentsBeforeBuffers)
{
#ifndef HAS_NATIVE_OPTIMIZATIONS
    GTEST_SKIP() << "NativeOptimizations is disabled";
#else
    std::promise<bool> completed;
    auto completion = completed.get_future();
    Babylon::AppRuntime runtime{};
    runtime.Dispatch([&](Napi::Env env) {
        try
        {
            Babylon::Plugins::NativeOptimizations::Initialize(env);
            const auto ran = Napi::Eval(env, R"(
                (function () {
                    // Reading a matrix or a bounds vector can run JS. A buffer that JS transfers there must not
                    // be read or written through a pointer taken before the read. Engines without
                    // ArrayBuffer.prototype.transfer skip this.
                    if (typeof ArrayBuffer.prototype.transfer !== "function") {
                        return false;
                    }
                    const identity = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];
                    for (const [name, input] of [
                        ["_TransformVector3Coordinates", [1, 2, 3]],
                        ["_TransformVector3Normals", [1, 2, 3]],
                        ["_TransformVector4Normals", [1, 2, 3, 4]],
                    ]) {
                        const target = new Float32Array(input);
                        let moved;
                        const matrix = identity.slice();
                        matrix[12] = 10;
                        Object.defineProperty(matrix, 0, {
                            get() {
                                moved = target.buffer.transfer();
                                return 1;
                            }
                        });
                        try {
                            _native[name](target, { _m: matrix });
                        } catch (error) {
                            // Some engines reject the transferred buffer instead of treating it as empty.
                        }
                        if (Array.from(new Float32Array(moved)).join(",") !== input.join(",")) {
                            throw new Error(name + " wrote to a transferred buffer: " + Array.from(new Float32Array(moved)).join(","));
                        }
                    }
                    for (const [name, args] of [
                        ["extractMinAndMax", [0, 1, 3]],
                        ["extractMinAndMaxIndexed", [new Uint16Array([0]), 0, 1]],
                    ]) {
                        const positions = new Float32Array([1, 2, 3]);
                        const min = {
                            get _x() {
                                new Float32Array(positions.buffer.transfer()).fill(100);
                                return Infinity;
                            },
                            set _x(value) {},
                            _y: Infinity,
                            _z: Infinity,
                        };
                        const max = { _x: -Infinity, _y: -Infinity, _z: -Infinity };
                        try {
                            _native[name](positions, ...args, min, max);
                        } catch (error) {
                            // Some engines reject the transferred buffer instead of treating it as empty.
                        }
                        if (max._x === 100 || max._y === 100 || max._z === 100) {
                            throw new Error(name + " read from a transferred buffer");
                        }
                    }
                    return true;
                })();
            )",
                "native-transferred-buffers.js");
            completed.set_value(ran.ToBoolean().Value());
        }
        catch (const Napi::Error& error)
        {
            completed.set_exception(std::make_exception_ptr(std::runtime_error{Napi::GetErrorString(error)}));
        }
        catch (...)
        {
            completed.set_exception(std::current_exception());
        }
    });
    if (completion.wait_for(std::chrono::seconds{30}) != std::future_status::ready)
    {
        // AppRuntime teardown joins the worker; returning would hang if that worker is stuck.
        ADD_FAILURE() << "Timed out waiting for NativeOptimizations transferred buffer regression";
        std::quick_exit(1);
    }
    bool ran{};
    ASSERT_NO_THROW(ran = completion.get());
    if (!ran)
    {
        GTEST_SKIP() << "ArrayBuffer.prototype.transfer is not available on this engine";
    }
#endif
}

TEST(NativeOptimizations, VertexTransformsAndBoundsRejectRangesOutsideTheArray)
{
#ifndef HAS_NATIVE_OPTIMIZATIONS
    GTEST_SKIP() << "NativeOptimizations is disabled";
#else
    std::promise<void> completed;
    auto completion = completed.get_future();
    Babylon::AppRuntime runtime{};
    runtime.Dispatch([&](Napi::Env env) {
        try
        {
            Babylon::Plugins::NativeOptimizations::Initialize(env);
            Napi::Eval(env, R"(
                (function () {
                    const expectRangeError = (label, call) => {
                        try {
                            call();
                        } catch (error) {
                            if (error instanceof RangeError) {
                                return;
                            }
                            throw new Error(label + " threw " + error);
                        }
                        throw new Error(label + " did not throw");
                    };
                    const matrix = { _m: [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1] };
                    const vector = () => ({ _x: Infinity, _y: Infinity, _z: Infinity });
                    expectRangeError("_TransformVector3Coordinates", () => _native._TransformVector3Coordinates(new Float32Array(3), matrix, 0, 6));
                    expectRangeError("_TransformVector3Normals", () => _native._TransformVector3Normals(new Float32Array(3), matrix, 3, 3));
                    expectRangeError("_TransformVector4Normals", () => _native._TransformVector4Normals(new Float32Array(4), matrix, 0, 5));
                    expectRangeError("extractMinAndMax", () => _native.extractMinAndMax(new Float32Array(3), 0, 2, 3, vector(), vector()));
                    expectRangeError("extractMinAndMax start", () => _native.extractMinAndMax(new Float32Array(3), 1, 1, 3, vector(), vector()));
                    expectRangeError("extractMinAndMaxIndexed index range", () => _native.extractMinAndMaxIndexed(new Float32Array(3), new Uint16Array([0]), 0, 2, vector(), vector()));
                    expectRangeError("extractMinAndMaxIndexed vertex", () => _native.extractMinAndMaxIndexed(new Float32Array(3), new Uint32Array([1]), 0, 1, vector(), vector()));
                    expectRangeError("extractMinAndMaxIndexed negative vertex", () => _native.extractMinAndMaxIndexed(new Float32Array(3), new Int32Array([-1]), 0, 1, vector(), vector()));

                    // A range that ends exactly at the end of the array is still accepted.
                    const min = vector();
                    const max = { _x: -Infinity, _y: -Infinity, _z: -Infinity };
                    _native.extractMinAndMaxIndexed(new Float32Array([1, 2, 3, 4, 5, 6]), new Int32Array([1]), 0, 1, min, max);
                    if (min._x !== 4 || max._z !== 6) {
                        throw new Error("extractMinAndMaxIndexed rejected the last vertex");
                    }
                    const data = new Float32Array([1, 2, 3, 4]);
                    _native._TransformVector4Normals(data, matrix, 0, 4);
                    if (Array.from(data).join(",") !== "1,2,3,4") {
                        throw new Error("_TransformVector4Normals rejected a whole vector");
                    }
                })();
            )",
                "native-out-of-range.js");
            completed.set_value();
        }
        catch (const Napi::Error& error)
        {
            completed.set_exception(std::make_exception_ptr(std::runtime_error{Napi::GetErrorString(error)}));
        }
        catch (...)
        {
            completed.set_exception(std::current_exception());
        }
    });
    if (completion.wait_for(std::chrono::seconds{30}) != std::future_status::ready)
    {
        ADD_FAILURE() << "Timed out waiting for NativeOptimizations range checks";
        std::quick_exit(1);
    }
    EXPECT_NO_THROW(completion.get());
#endif
}

TEST(NativeOptimizations, SplatSortingAcceptsTypedAndNumberArrayMatrices)
{
#ifndef HAS_NATIVE_OPTIMIZATIONS
    GTEST_SKIP() << "NativeOptimizations is disabled";
#else
    std::promise<void> completed;
    auto completion = completed.get_future();
    Babylon::AppRuntime runtime{};
    runtime.Dispatch([&](Napi::Env env) {
        try
        {
            Babylon::Plugins::NativeOptimizations::Initialize(env);
            Napi::Eval(env, R"(
                (function() {
                    const positions = new Float32Array([
                         1, 0,  0, 1,
                         0, 1,  0, 1,
                         0, 0,  1, 1,
                         1, 1,  1, 1,
                        -1, 0, -1, 1
                    ]);
                    for (const typed of [true, false]) {
                        const matrix = typed ? new Float32Array(16) : new Array(16).fill(0);
                        matrix[2] = 2;
                        matrix[6] = -3;
                        matrix[10] = 5;
                        const modelView = { _m: matrix };
                        for (const rightHanded of [false, true]) {
                            const indices = new Float32Array(5);
                            _native.sortSplats(modelView, positions, indices, rightHanded);
                            // Distinct depths [2, -3, 5, 4, -7] give an algorithm-independent ordering.
                            const expected = rightHanded ? [4, 1, 0, 3, 2] : [2, 3, 0, 1, 4];
                            for (let index = 0; index < indices.length; ++index) {
                                if (indices[index] !== expected[index]) {
                                    throw new Error("Unexpected splat order for typed=" + typed +
                                        ", rightHanded=" + rightHanded + ", index=" + index);
                                }
                            }
                            // Babylon.js pads the index buffer to a multiple of 16; padding must
                            // point one past the last splat rather than read past the positions.
                            const padded = new Float32Array(16).fill(-1);
                            _native.sortSplats(modelView, positions, padded, rightHanded);
                            for (let index = 0; index < padded.length; ++index) {
                                const want = index < expected.length ? expected[index] : expected.length;
                                if (padded[index] !== want) {
                                    throw new Error("Unexpected padded splat index for typed=" + typed +
                                        ", rightHanded=" + rightHanded + ", index=" + index + ": " + padded[index]);
                                }
                            }
                            const single = new Float32Array([99]);
                            _native.sortSplats(modelView, positions.subarray(0, 4), single, rightHanded);
                            if (single[0] !== 0) {
                                throw new Error("Unexpected single-splat index");
                            }
                            _native.sortSplats(modelView, new Float32Array(0), new Float32Array(0), rightHanded);
                        }
                    }
                    function expectMatrixError(matrix, message) {
                        let error;
                        try {
                            _native.sortSplats({ _m: matrix }, positions, new Float32Array(5), false);
                        } catch (caught) {
                            error = caught;
                        }
                        // JSI wraps exceptions thrown from host functions with this prefix.
                        if (!(error instanceof Error) ||
                            (error.message !== message && error.message !== "Exception in HostFunction: " + message)) {
                            throw new Error("Invalid matrix must report: " + message +
                                "; received: " + String(error));
                        }
                    }
                    for (const matrix of [undefined, null, {}, 42, new Uint8Array(16), new Float64Array(16)]) {
                        expectMatrixError(matrix, "sortSplats requires modelView._m to be a Float32Array or Array.");
                    }
                    for (const component of [2, 6, 10]) {
                        const matrix = new Array(16).fill(0);
                        delete matrix[component];
                        expectMatrixError(matrix, "sortSplats requires modelView._m[2], [6], [10] to be numbers.");
                        for (const value of [undefined, null, "2", false, {}]) {
                            matrix[component] = value;
                            expectMatrixError(matrix, "sortSplats requires modelView._m[2], [6], [10] to be numbers.");
                        }
                    }
                    // The sort is stable (equal depths keep their index order) and orders depths on
                    // both sides of zero: depth = 10000 +/- 3z gives [-5000, 10003 x3, 25000].
                    {
                        const stablePositions = new Float32Array([
                            0, 0,     1, 1,
                            0, 0,     1, 1,
                            0, 0, -5000, 1,
                            0, 0,     1, 1,
                            0, 0,  5000, 1
                        ]);
                        const matrix = new Float32Array(16);
                        matrix[10] = 3;
                        for (const rightHanded of [false, true]) {
                            const indices = new Float32Array(5);
                            _native.sortSplats({ _m: matrix }, stablePositions, indices, rightHanded);
                            const expected = rightHanded ? [2, 0, 1, 3, 4] : [4, 0, 1, 3, 2];
                            for (let index = 0; index < indices.length; ++index) {
                                if (indices[index] !== expected[index]) {
                                    throw new Error("Unstable or misordered splat sort for rightHanded=" + rightHanded +
                                        ": " + Array.from(indices).join(","));
                                }
                            }
                        }
                    }
                    function expectBufferError(positionsArgument, indicesArgument) {
                        const message = "sortSplats requires positions and indices to be Float32Arrays.";
                        let error;
                        try {
                            _native.sortSplats({ _m: new Float32Array(16) }, positionsArgument, indicesArgument, false);
                        } catch (caught) {
                            error = caught;
                        }
                        if (!(error instanceof Error) ||
                            (error.message !== message && error.message !== "Exception in HostFunction: " + message)) {
                            throw new Error("Invalid buffers must report: " + message + "; received: " + String(error));
                        }
                    }
                    for (const invalid of [undefined, null, {}, [0, 0, 0, 1], new Float64Array(4), new Uint32Array(4)]) {
                        expectBufferError(invalid, new Float32Array(1));
                        expectBufferError(new Float32Array(4), invalid);
                    }
                    // Reading modelView._m can run JS. A buffer that JS detaches there must not be written through
                    // a pointer taken before the read. Engines without ArrayBuffer.prototype.transfer skip this.
                    if (typeof ArrayBuffer.prototype.transfer === "function") {
                        const target = new Float32Array(5).fill(-1);
                        let moved;
                        const matrix = new Array(16).fill(0);
                        Object.defineProperty(matrix, 2, {
                            get() {
                                moved = target.buffer.transfer();
                                return 2;
                            }
                        });
                        try {
                            _native.sortSplats({ _m: matrix }, positions, target, false);
                        } catch (error) {
                            // Some engines reject the detached buffer instead of treating it as empty.
                        }
                        if (Array.from(new Float32Array(moved)).join(",") !== "-1,-1,-1,-1,-1") {
                            throw new Error("sortSplats wrote to a detached buffer: " + Array.from(new Float32Array(moved)).join(","));
                        }
                    }
                })();
            )", "native-splat-matrix-storage.js");
            completed.set_value();
        }
        catch (const Napi::Error& error)
        {
            completed.set_exception(std::make_exception_ptr(std::runtime_error{Napi::GetErrorString(error)}));
        }
        catch (...)
        {
            completed.set_exception(std::current_exception());
        }
    });
    if (completion.wait_for(std::chrono::seconds{30}) != std::future_status::ready)
    {
        // AppRuntime teardown joins the worker; returning would hang if that worker is stuck.
        ADD_FAILURE() << "Timed out waiting for NativeOptimizations matrix storage regression";
        std::quick_exit(1);
    }
    EXPECT_NO_THROW(completion.get());
#endif
}

TEST(NativeOptimizations, SplatIndexSortingHonorsIntervalsAndParts)
{
#ifndef HAS_NATIVE_OPTIMIZATIONS
    GTEST_SKIP() << "NativeOptimizations is disabled";
#else
    std::promise<void> completed;
    auto completion = completed.get_future();
    Babylon::AppRuntime runtime{};
    runtime.Dispatch([&](Napi::Env env) {
        try
        {
            Babylon::Plugins::NativeOptimizations::Initialize(env);
            Napi::Eval(env, R"(
                (function() {
                    const positions = new Float32Array([
                        0, 0, 1, 1,
                        0, 0, 3, 1,
                        0, 0, 2, 1,
                        0, 0, 4, 1
                    ]);
                    const vertexCount = 4;
                    function matrix(typed, entries) {
                        const m = typed ? new Float32Array(16) : new Array(16).fill(0);
                        for (const [index, value] of entries) {
                            m[index] = value;
                        }
                        return { _m: m };
                    }
                    const identity = [[0, 1], [5, 1], [10, 1], [15, 1]];
                    function sort(view, worlds, indexCount, intervals, partIndices, rightHanded, sourcePositions) {
                        const indices = new Float32Array(indexCount).fill(-1);
                        const result = _native.sortSplatIndices(
                            view, worlds, sourcePositions || positions, indices, vertexCount, intervals, partIndices, !!rightHanded);
                        return { result, indices: Array.from(indices).join(",") };
                    }
                    function expectSort(label, actual, result, indices) {
                        if (actual.result !== result || actual.indices !== indices) {
                            throw new Error(label + " returned " + actual.result + " with " + actual.indices);
                        }
                    }
                    for (const typed of [true, false]) {
                        const view = matrix(typed, identity);
                        const world = matrix(typed, identity);
                        // The second part moves its splats 10 units farther away.
                        const farWorld = matrix(typed, [...identity, [14, 10]]);
                        expectSort("whole mesh", sort(view, [world], 6, null, null), true, "3,1,2,0,4,4");
                        expectSort("one interval", sort(view, [world], 4, new Uint32Array([1, 2]), null), true, "1,2,4,4");
                        expectSort("two intervals", sort(view, [world], 4, new Uint32Array([0, 1, 2, 2]), undefined), true, "3,2,0,4");
                        expectSort("empty part indices", sort(view, [world], 4, null, new Uint8Array(0)), true, "3,1,2,0");
                        expectSort("parts", sort(view, [world, farWorld], 4, null, new Uint8Array([1, 0, 0, 0])), true, "0,3,1,2");
                        // A part index without a world matrix leaves the previous order untouched.
                        expectSort("stale part", sort(view, [world, farWorld], 4, null, new Uint8Array([0, 2, 0, 0])), false, "-1,-1,-1,-1");

                        // With projectionPlaneTilt=0.1, clip w puts the nearer splat first. View-space z does not.
                        const tiltedPositions = new Float32Array([
                            0, -0.1, 5, 1,
                            0,  0.1, 4.99, 1,
                            0,    0, 1, 1,
                            0,    0, 2, 1
                        ]);
                        const fartherClipW = tiltedPositions[2] + 0.1 * tiltedPositions[1];
                        const nearerClipW = tiltedPositions[6] + 0.1 * tiltedPositions[5];
                        if (!(fartherClipW < nearerClipW)) {
                            throw new Error("Tilted projection must reverse clip-w and view-depth order");
                        }
                        expectSort("tilted perspective", sort(view, [world], 4, null, null, false, tiltedPositions), true, "0,1,3,2");

                        // Reversed-depth orthographic projection is deliberately absent from the sort input.
                        const rightHandedPositions = new Float32Array([
                            0, 0, -5, 1,
                            0, 0, -4, 1,
                            0, 0, -2, 1,
                            0, 0, -1, 1
                        ]);
                        expectSort("right-handed reverse-depth orthographic",
                            sort(view, [world], 4, null, null, true, rightHandedPositions), true, "0,1,2,3");
                    }
                    // Splats at equal depth keep their order in intervals (a stable sort), and -0 and +0
                    // count as the same depth.
                    {
                        const view = matrix(true, identity);
                        const world = matrix(true, identity);
                        const flat = new Float32Array([
                            1, 0, 2, 1,
                            2, 0, 2, 1,
                            3, 0, 2, 1,
                            4, 0, 2, 1
                        ]);
                        expectSort("equal depths", sort(view, [world], 4, null, null, false, flat), true, "0,1,2,3");
                        expectSort("equal depths, reordered intervals",
                            sort(view, [world], 5, new Uint32Array([2, 2, 0, 2]), null, false, flat), true, "2,3,0,1,4");
                        // Right-handed negates the coefficients, so z = +0 gives distance -0 and z = -0 gives +0.
                        const signedZeros = new Float32Array([
                            1, 1,  0, 1,
                            1, 1, -0, 1,
                            1, 1,  0, 1,
                            1, 1, -0, 1
                        ]);
                        expectSort("signed zero depths", sort(view, [world], 4, null, null, true, signedZeros), true, "0,1,2,3");
                    }
                    // Many splats with heavily repeated depths, against a stable sort in JS. Integer positions and
                    // matrices keep every product and sum exact in float32, so the reference order is exact.
                    {
                        let seed = 0x2545f491;
                        function random(range) {
                            seed ^= seed << 13;
                            seed ^= seed >>> 17;
                            seed ^= seed << 5;
                            return (seed >>> 0) % range;
                        }
                        const count = 1024;
                        const randomPositions = new Float32Array(count * 4);
                        const randomParts = new Uint8Array(count);
                        for (let index = 0; index < count; ++index) {
                            randomPositions[4 * index + 0] = random(9) - 4;
                            randomPositions[4 * index + 1] = random(9) - 4;
                            randomPositions[4 * index + 2] = random(17) - 8;
                            randomPositions[4 * index + 3] = 1;
                            randomParts[index] = random(2);
                        }
                        const view = [1, 0, 1, 0, 0, 1, -2, 0, 0, 0, 3, 0, 0, 0, 5, 1];
                        const worlds = [
                            [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1],
                            [2, 0, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 3, -1, 7, 1]
                        ];
                        const coefficients = worlds.map((world) =>
                            [0, 1, 2, 3].map((row) => [0, 1, 2, 3].reduce((sum, k) => sum + world[row * 4 + k] * view[k * 4 + 2], 0)));
                        const intervalCases = [null, new Uint32Array([300, 200, 0, 100, 700, 324])];
                        for (const typed of [true, false]) {
                            const asMatrix = (m) => ({ _m: typed ? new Float32Array(m) : m.slice() });
                            for (const intervals of intervalCases) {
                                for (const parts of [null, randomParts]) {
                                    for (const rightHanded of [false, true]) {
                                        const active = [];
                                        const pairs = intervals ? Array.from(intervals) : [0, count];
                                        for (let word = 0; word < pairs.length; word += 2) {
                                            for (let index = pairs[word]; index < pairs[word] + pairs[word + 1]; ++index) {
                                                active.push(index);
                                            }
                                        }
                                        const sign = rightHanded ? -1 : 1;
                                        const key = (index) => {
                                            const c = coefficients[parts ? parts[index] : 0];
                                            const p = randomPositions.subarray(4 * index, 4 * index + 3);
                                            return -sign * (c[0] * p[0] + c[1] * p[1] + c[2] * p[2] + c[3]);
                                        };
                                        // Equal keys compare by their place in the input: Array.prototype.sort is not
                                        // stable in every engine (Chakra), so the reference must not rely on it.
                                        const keys = new Float64Array(count);
                                        const places = new Int32Array(count);
                                        active.forEach((index, place) => {
                                            keys[index] = key(index);
                                            places[index] = place;
                                        });
                                        const expected = active.slice().sort((a, b) => keys[a] - keys[b] || places[a] - places[b]);
                                        const indexCount = active.length + 7;
                                        while (expected.length < indexCount) {
                                            expected.push(count);
                                        }
                                        const indices = new Float32Array(indexCount);
                                        const result = _native.sortSplatIndices(asMatrix(view),
                                            parts ? worlds.map(asMatrix) : [asMatrix(worlds[0])],
                                            randomPositions, indices, count, intervals, parts, rightHanded);
                                        if (result !== true || Array.from(indices).join(",") !== expected.join(",")) {
                                            const first = expected.findIndex((value, index) => indices[index] !== value);
                                            throw new Error("Random sort differs from a stable sort for typed=" + typed +
                                                ", intervals=" + !!intervals + ", parts=" + !!parts + ", rightHanded=" + rightHanded +
                                                " at " + first + ": " + indices[first] + " instead of " + expected[first]);
                                        }
                                    }
                                }
                            }
                        }
                    }
                    function expectError(args, message) {
                        let error;
                        try {
                            _native.sortSplatIndices(...args);
                        } catch (caught) {
                            error = caught;
                        }
                        // JSI wraps exceptions thrown from host functions with this prefix.
                        if (!(error instanceof Error) ||
                            (error.message !== message && error.message !== "Exception in HostFunction: " + message)) {
                            throw new Error("Expected: " + message + "; received: " + String(error));
                        }
                    }
                    const view = matrix(true, identity);
                    const world = matrix(true, identity);
                    expectError([view, [], positions, new Float32Array(4), vertexCount, null, null, false],
                        "sortSplatIndices requires at least one world matrix.");
                    expectError([view, [world], positions, new Float32Array(4), 5, null, null, false],
                        "sortSplatIndices requires 4 position floats per splat.");
                    expectError([view, [world], positions, new Float32Array(4), vertexCount, new Uint32Array([3, 2]), null, false],
                        "sortSplatIndices requires intervals within vertexCount.");
                    expectError([view, [world], positions, new Float32Array(4), vertexCount, new Uint32Array([0, 2, 2]), null, false],
                        "sortSplatIndices requires intervals to hold [start, count] pairs.");
                    expectError([view, [world], positions, new Float32Array(3), vertexCount, null, null, false],
                        "sortSplatIndices requires indices to hold every active splat.");
                    expectError([view, [world], positions, new Float32Array(4), vertexCount, [0, 4], null, false],
                        "sortSplatIndices requires intervals to be a Uint32Array or null and partIndices to be a Uint8Array or null.");
                    // Reading a matrix can run JS. A buffer that JS detaches there must not be written through a
                    // pointer taken before the read. Engines without ArrayBuffer.prototype.transfer skip this.
                    if (typeof ArrayBuffer.prototype.transfer === "function") {
                        const target = new Float32Array(4).fill(-1);
                        let moved;
                        const world = {
                            get _m() {
                                moved = target.buffer.transfer();
                                return new Float32Array([1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]);
                            }
                        };
                        try {
                            _native.sortSplatIndices(matrix(true, identity), [world], positions, target, vertexCount, null, null, false);
                        } catch (error) {
                            // The detached buffer has no room for the splats, or the engine rejects it.
                        }
                        if (Array.from(new Float32Array(moved)).join(",") !== "-1,-1,-1,-1") {
                            throw new Error("sortSplatIndices wrote to a detached buffer: " + Array.from(new Float32Array(moved)).join(","));
                        }
                    }
                })();
            )", "native-splat-index-sorting.js");
            completed.set_value();
        }
        catch (const Napi::Error& error)
        {
            completed.set_exception(std::make_exception_ptr(std::runtime_error{Napi::GetErrorString(error)}));
        }
        catch (...)
        {
            completed.set_exception(std::current_exception());
        }
    });
    if (completion.wait_for(std::chrono::seconds{30}) != std::future_status::ready)
    {
        // AppRuntime teardown joins the worker; returning would hang if that worker is stuck.
        ADD_FAILURE() << "Timed out waiting for NativeOptimizations splat index sorting";
        std::quick_exit(1);
    }
    EXPECT_NO_THROW(completion.get());
#endif
}
