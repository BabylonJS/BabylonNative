#include <gtest/gtest.h>

#include <Babylon/AppRuntime.h>
#include <Babylon/Graphics/Device.h>
#include <Babylon/Plugins/NativeWebGPU.h>

#include <chrono>
#include <future>
#include <string>

extern Babylon::Graphics::Configuration g_deviceConfig;

namespace
{
    void RunWebGPUTest(const char* script)
    {
        Babylon::AppRuntime runtime{};
        std::promise<std::string> completed;
        auto future = completed.get_future();
        runtime.Dispatch([&](Napi::Env env) {
            try
            {
                Babylon::Plugins::NativeWebGPU::Initialize(env, g_deviceConfig.Window, 16, 16);
                env.Global().Set("_testDone", Napi::Function::New(env, [&](const Napi::CallbackInfo& info) {
                    completed.set_value(info[0].ToString().Utf8Value());
                }));
                env.RunScript(std::string{"(async function() {"} + script +
                    "})().then(function() {_testDone('');}, function(e) {_testDone(String(e.stack || e));});");
            }
            catch (const std::exception& ex)
            {
                completed.set_value(ex.what());
            }
        });
        const auto status = future.wait_for(std::chrono::seconds{60});
        EXPECT_EQ(status, std::future_status::ready);
        const auto error = status == std::future_status::ready ? future.get() : "WebGPU test timed out";
        std::promise<void> disposed;
        runtime.Dispatch([&](Napi::Env env) {
            Babylon::Plugins::NativeWebGPU::Deinitialize(env);
            disposed.set_value();
        });
        disposed.get_future().get();
        EXPECT_EQ(error, "");
    }
}

TEST(NativeWebGPU, CanvasReadbackPreservesStateAcrossRuntimeLifetimes)
{
    for (int lifetime = 0; lifetime < 2; ++lifetime)
    {
        RunWebGPUTest(R"JS(
            const canvas = new _native.Canvas();
            canvas.width = 32;
            canvas.height = 16;
            const ctx = canvas.getContext("2d");
            ctx.translate(10, 0);
            ctx.fillStyle = "red";
            ctx.save();
            ctx.translate(8, 0);
            ctx.fillStyle = "blue";
            ctx.getImageData(0, 0, 32, 16);
            ctx.fillRect(0, 0, 4, 4);
            ctx.restore();
            ctx.fillRect(0, 8, 4, 4);
            const pixels = ctx.getImageData(0, 0, 32, 16).data;
            function check(x, y, r, g, b, a) {
                const i = (y * 32 + x) * 4;
                const expected = [r, g, b, a];
                for (let c = 0; c < 4; ++c) {
                    if (pixels[i + c] !== expected[c]) {
                        throw new Error("Wrong pixel at " + x + "," + y + ": " +
                            Array.from(pixels.slice(i, i + 4)));
                    }
                }
            }
            check(19, 1, 0, 0, 255, 255);
            check(11, 9, 255, 0, 0, 255);
            check(1, 1, 0, 0, 0, 0);
            ctx.dispose();
            canvas.dispose();
            if (TestUtils.getUncapturedErrorCount()) throw new Error("Canvas GPU error");
        )JS");
    }
}

TEST(NativeWebGPU, ExternalImagePacksRedAndRgChannels)
{
    RunWebGPUTest(R"JS(
        const device = await (await navigator.gpu.requestAdapter()).requestDevice();
        const source = {width: 2, height: 2, __pixels: new Uint8Array([
            11, 21, 31, 255, 41, 51, 61, 255,
            71, 81, 91, 255, 101, 111, 121, 255
        ])};
        for (const channels of [1, 2]) {
            for (const flipY of [false, true]) {
                const texture = device.createTexture({
                    size: [2, 2], format: channels === 1 ? "r8unorm" : "rg8unorm",
                    usage: GPUTextureUsage.COPY_DST | GPUTextureUsage.COPY_SRC
                });
                device.queue.copyExternalImageToTexture({source, flipY}, {texture}, [2, 2]);
                const buffer = device.createBuffer({size: 512, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ});
                const encoder = device.createCommandEncoder();
                encoder.copyTextureToBuffer({texture}, {buffer, bytesPerRow: 256}, [2, 2]);
                device.queue.submit([encoder.finish()]);
                await buffer.mapAsync(GPUMapMode.READ);
                const data = new Uint8Array(buffer.getMappedRange());
                for (let y = 0; y < 2; ++y) {
                    for (let x = 0; x < 2; ++x) {
                        for (let c = 0; c < channels; ++c) {
                            const expected = source.__pixels[((flipY ? 1 - y : y) * 2 + x) * 4 + c];
                            if (data[y * 256 + x * channels + c] !== expected) {
                                throw new Error("Incorrect packed channel for " + channels + " channels");
                            }
                        }
                    }
                }
                buffer.unmap();
                buffer.destroy();
                texture.destroy();
            }
        }
        if (TestUtils.getUncapturedErrorCount()) throw new Error("Image upload GPU error");
    )JS");
}

TEST(NativeWebGPU, RenderAndComputePassQueriesAreForwarded)
{
    RunWebGPUTest(R"JS(
        const device = await (await navigator.gpu.requestAdapter()).requestDevice();
        const timestamps = device.features.has("timestamp-query")
            ? device.createQuerySet({type: "timestamp", count: 4}) : null;
        const occlusion = device.createQuerySet({type: "occlusion", count: 1});
        const texture = device.createTexture({
            size: [4, 4], format: "rgba8unorm", usage: GPUTextureUsage.RENDER_ATTACHMENT
        });
        const encoder = device.createCommandEncoder();
        for (let i = 0; i < 2; ++i) {
            const writes = timestamps ? {querySet: timestamps} : undefined;
            if (writes) writes[i ? "endOfPassWriteIndex" : "beginningOfPassWriteIndex"] = i;
            encoder.beginComputePass({timestampWrites: writes}).end();
            if (writes) {
                delete writes[i ? "endOfPassWriteIndex" : "beginningOfPassWriteIndex"];
                writes[i ? "beginningOfPassWriteIndex" : "endOfPassWriteIndex"] = i + 2;
            }
            const pass = encoder.beginRenderPass({
                colorAttachments: [{view: texture.createView(), loadOp: "clear", storeOp: "store"}],
                occlusionQuerySet: occlusion,
                timestampWrites: writes
            });
            pass.beginOcclusionQuery(0);
            pass.endOcclusionQuery();
            pass.end();
        }
        const buffer = device.createBuffer({size: 512, usage: GPUBufferUsage.QUERY_RESOLVE | GPUBufferUsage.COPY_SRC});
        encoder.resolveQuerySet(occlusion, 0, 1, buffer, 0);
        if (timestamps) encoder.resolveQuerySet(timestamps, 0, 4, buffer, 256);
        const readback = device.createBuffer({size: 512, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST});
        encoder.copyBufferToBuffer(buffer, 0, readback, 0, 512);
        device.queue.submit([encoder.finish()]);
        await readback.mapAsync(GPUMapMode.READ);
        if (timestamps) {
            const data = new Uint32Array(readback.getMappedRange());
            for (let i = 0; i < 4; ++i) {
                if (!data[64 + i * 2] && !data[65 + i * 2]) {
                    throw new Error("Missing timestamp for query " + i);
                }
            }
        }
        readback.unmap();
        readback.destroy();
        if (TestUtils.getUncapturedErrorCount()) throw new Error("Pass query GPU error");
        buffer.destroy();
        texture.destroy();
        occlusion.destroy();
        if (timestamps) timestamps.destroy();
    )JS");
}

TEST(NativeWebGPU, UncapturedGpuErrorsAreCounted)
{
    RunWebGPUTest(R"JS(
        const device = await (await navigator.gpu.requestAdapter()).requestDevice();
        const before = TestUtils.getUncapturedErrorCount();
        const encoder = device.createCommandEncoder();
        encoder.beginRenderPass({colorAttachments: []}).end();
        device.queue.submit([encoder.finish()]);
        await device.queue.onSubmittedWorkDone();
        if (TestUtils.getUncapturedErrorCount() <= before) {
            throw new Error("Uncaptured validation errors were not observable");
        }
    )JS");
}

// HTML Standard (ImageBitmap / HTMLCanvasElement / OffscreenCanvas / HTMLImageElement prototypes,
// ImageBitmap.close(), createImageBitmap flipY/ImageData, ownerDocument/defaultView, CSSOM matchMedia)
// WPT html/canvas/element/manual/imagebitmap/ & css/cssom-view/matchMedia.html
TEST(NativeWebGPU, ExternalImageAndCanvasPrototypesImageBitmapCloseAndWindowHooks)
{
    RunWebGPUTest(R"JS(
        "use strict";
        // Prototype / instanceof checks required by WebGPU engines (e.g. PlayCanvas WebgpuTexture.isExternalImage).
        const renderCanvas = document.getElementById("renderCanvas");
        const createdCanvas = document.createElement("canvas");
        const offscreen = new OffscreenCanvas(4, 4);
        const img = new Image();

        if (typeof HTMLCanvasElement !== "function" || !(renderCanvas instanceof HTMLCanvasElement) || !(createdCanvas instanceof HTMLCanvasElement)) {
            throw new Error("Expected HTML canvases to be instances of HTMLCanvasElement");
        }
        if (!(offscreen instanceof OffscreenCanvas) || (offscreen instanceof HTMLCanvasElement)) {
            throw new Error("Expected OffscreenCanvas instance to inherit from OffscreenCanvas.prototype only");
        }
        if (!(img instanceof Image) || !(img instanceof HTMLImageElement)) {
            throw new Error("Expected new Image() to be instanceof Image and HTMLImageElement");
        }
        if (renderCanvas.ownerDocument !== document || createdCanvas.ownerDocument !== document) {
            throw new Error("Expected canvas.ownerDocument === document");
        }
        if (document.defaultView !== globalThis || typeof document.baseURI !== "string" || document.baseURI.length === 0) {
            throw new Error("Expected document.defaultView === globalThis and non-empty document.baseURI");
        }

        // CSSOM View matchMedia shim.
        const mql = matchMedia("(dynamic-range: high)");
        if (!mql || mql.media !== "(dynamic-range: high)" || mql.matches !== false ||
            typeof mql.addEventListener !== "function" || typeof mql.removeEventListener !== "function") {
            throw new Error("Unexpected matchMedia() result");
        }

        // ImageBitmap constructor is non-constructible directly per HTML §8.8.
        let threwCtor = false;
        try {
            new ImageBitmap();
        } catch (e) {
            threwCtor = e instanceof TypeError;
        }
        if (!threwCtor) {
            throw new Error("Expected direct new ImageBitmap() to throw TypeError");
        }

        // createImageBitmap from ImageData with flipY, upload to WebGPU, then close() releases pixels.
        const imageData = {
            width: 1,
            height: 2,
            data: new Uint8ClampedArray([
                255, 0, 0, 255,   // top row: red
                0, 255, 0, 255,   // bottom row: green
            ]),
        };
        const bmp = await createImageBitmap(imageData, { imageOrientation: "flipY" });
        if (!(bmp instanceof ImageBitmap) || bmp.width !== 1 || bmp.height !== 2) {
            throw new Error("Expected createImageBitmap(ImageData) to resolve to an ImageBitmap instance");
        }
        const flippedBytes = new Uint8Array(bmp.__pixels);
        if (flippedBytes[0] !== 0 || flippedBytes[1] !== 255 || flippedBytes[4] !== 255 || flippedBytes[5] !== 0) {
            throw new Error("Expected imageOrientation: 'flipY' to flip top and bottom rows");
        }

        const device = await (await navigator.gpu.requestAdapter()).requestDevice();
        const tex = device.createTexture({
            size: [1, 2, 1],
            format: "rgba8unorm",
            usage: GPUTextureUsage.COPY_DST | GPUTextureUsage.RENDER_ATTACHMENT,
        });
        device.queue.copyExternalImageToTexture({ source: bmp }, { texture: tex }, [1, 2, 1]);

        // close() must zero dimensions and drop __pixels, and subsequent use must throw InvalidStateError.
        bmp.close();
        if (bmp.width !== 0 || bmp.height !== 0 || bmp.__pixels !== null) {
            throw new Error("Expected ImageBitmap.close() to release __pixels and reset dimensions to 0");
        }
        let threwCopyClosed = false;
        try {
            device.queue.copyExternalImageToTexture({ source: bmp }, { texture: tex }, [1, 2, 1]);
        } catch (e) {
            threwCopyClosed = e && e.name === "InvalidStateError";
        }
        if (!threwCopyClosed) {
            throw new Error("Expected copyExternalImageToTexture with a closed ImageBitmap to throw InvalidStateError");
        }
        let threwCreateFromClosed = false;
        try {
            await createImageBitmap(bmp);
        } catch (e) {
            threwCreateFromClosed = e && e.name === "InvalidStateError";
        }
        if (!threwCreateFromClosed) {
            throw new Error("Expected createImageBitmap(closedBitmap) to reject with InvalidStateError");
        }
        tex.destroy();
    )JS");
}
