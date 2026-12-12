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
    void RunWebGPUTestWithPreInit(const char* preInitScript, const char* script)
    {
        std::promise<std::string> completed;
        auto future = completed.get_future();
        Babylon::AppRuntime runtime{};
        runtime.Dispatch([&](Napi::Env env) {
            try
            {
                if (preInitScript != nullptr)
                {
                    env.RunScript(preInitScript);
                }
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

    void RunWebGPUTest(const char* script)
    {
        RunWebGPUTestWithPreInit(nullptr, script);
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

// DOM Standard (Document.createElement / Document.createElementNS) & Page Visibility
// WPT dom/nodes/Document-createElementNS.html, dom/nodes/Document-createElement.html,
// page-visibility/idlharness.window.html
TEST(NativeWebGPU, DocumentCreateElementNSAndVisibilityConformance)
{
    RunWebGPUTest(R"JS(
        "use strict";
        const XHTML_NS = "http://www.w3.org/1999/xhtml";
        const XML_NS = "http://www.w3.org/XML/1998/namespace";
        const XMLNS_NS = "http://www.w3.org/2000/xmlns/";
        const SVG_NS = "http://www.w3.org/2000/svg";

        // Page Visibility state defaults on active native surface when neither property exists.
        if (document.hidden !== false) {
            throw new Error("Expected document.hidden === false, got " + document.hidden);
        }
        if (document.visibilityState !== "visible") {
            throw new Error("Expected document.visibilityState === 'visible', got " + document.visibilityState);
        }

        // createElement() in an HTML document ASCII-lowercases localName.
        const upperCanvas = document.createElement("CANVAS");
        if (upperCanvas.tagName !== "CANVAS" || upperCanvas.localName !== "canvas" ||
            upperCanvas.prefix !== null || upperCanvas.namespaceURI !== XHTML_NS ||
            !upperCanvas.getContext("2d")) {
            throw new Error("Expected document.createElement('CANVAS') to return an HTML canvas");
        }

        // createElementNS() is case-sensitive and requires the XHTML namespace for HTML elements.
        const nsCanvas = document.createElementNS(XHTML_NS, "canvas");
        if (nsCanvas.tagName !== "CANVAS" || nsCanvas.localName !== "canvas" ||
            nsCanvas.prefix !== null || nsCanvas.namespaceURI !== XHTML_NS ||
            !nsCanvas.getContext("2d")) {
            throw new Error("Expected document.createElementNS(XHTML_NS, 'canvas') to return an HTML canvas");
        }
        const nsImg = document.createElementNS(XHTML_NS, "img");
        if (!nsImg || typeof nsImg !== "object" ||
            nsImg.tagName !== "IMG" || nsImg.localName !== "img" ||
            nsImg.prefix !== null || nsImg.namespaceURI !== XHTML_NS) {
            throw new Error("Expected document.createElementNS(XHTML_NS, 'img') to return an Image with HTML metadata");
        }

        // Prefixed qualified names preserve prefix and qualified tagName/nodeName.
        const prefixed = document.createElementNS("urn:test", "p:thing");
        if (prefixed.prefix !== "p" || prefixed.localName !== "thing" ||
            prefixed.tagName !== "p:thing" || prefixed.nodeName !== "p:thing" ||
            prefixed.namespaceURI !== "urn:test") {
            throw new Error("Expected prefixed createElementNS to preserve prefix and qualified tagName");
        }
        const prefixedHtmlCanvas = document.createElementNS(XHTML_NS, "p:canvas");
        if (prefixedHtmlCanvas.prefix !== "p" || prefixedHtmlCanvas.localName !== "canvas" ||
            prefixedHtmlCanvas.tagName !== "P:CANVAS" || prefixedHtmlCanvas.namespaceURI !== XHTML_NS) {
            throw new Error("Expected prefixed XHTML canvas to preserve uppercase qualified tagName");
        }

        // Uppercase or non-XHTML namespace must NOT create an HTML canvas.
        const wrongCase = document.createElementNS(XHTML_NS, "CANVAS");
        if (wrongCase.getContext("2d") !== null || wrongCase.getContext("webgpu") !== null ||
            wrongCase.localName !== "CANVAS" || wrongCase.tagName !== "CANVAS") {
            throw new Error("Expected createElementNS(XHTML_NS, 'CANVAS') to be case-sensitive");
        }
        const svgCanvas = document.createElementNS(SVG_NS, "canvas");
        if (svgCanvas.getContext("2d") !== null || svgCanvas.getContext("webgpu") !== null ||
            svgCanvas.namespaceURI !== SVG_NS) {
            throw new Error("Expected createElementNS(SVG_NS, 'canvas') not to create an HTML canvas");
        }
        const nullNsCanvas = document.createElementNS(null, "canvas");
        if (nullNsCanvas.getContext("2d") !== null || nullNsCanvas.getContext("webgpu") !== null ||
            nullNsCanvas.namespaceURI !== null) {
            throw new Error("Expected createElementNS(null, 'canvas') not to create an HTML canvas");
        }

        // WHATWG DOM valid element local name allows characters like '=' after a leading ASCII letter,
        // and validate-and-extract splits qualifiedName only at the first colon.
        const eqEl = document.createElement("a=b");
        if (eqEl.localName !== "a=b" || eqEl.tagName !== "A=B" ||
            eqEl.prefix !== null || eqEl.namespaceURI !== XHTML_NS) {
            throw new Error("Expected document.createElement('a=b') to succeed per WHATWG DOM valid element local name");
        }
        const multiColon = document.createElementNS("urn:test", "a:b:c");
        if (multiColon.prefix !== "a" || multiColon.localName !== "b:c" ||
            multiColon.tagName !== "a:b:c" || multiColon.nodeName !== "a:b:c" ||
            multiColon.namespaceURI !== "urn:test") {
            throw new Error("Expected createElementNS('urn:test', 'a:b:c') to split at the first colon");
        }

        // Error handling per WHATWG DOM validate-and-extract before factory dispatch.
        let threwArgs = false;
        try { document.createElementNS(XHTML_NS); } catch (e) { threwArgs = e instanceof TypeError; }
        if (!threwArgs) {
            throw new Error("Expected TypeError when createElementNS is called with fewer than 2 arguments");
        }
        for (const badName of ["", "bad name", "1invalid", "a/b", "a>b", ":foo", "foo:", "a:1"]) {
            let threwInvalidChar = false;
            try {
                document.createElementNS(XHTML_NS, badName);
            } catch (e) {
                threwInvalidChar = e && e.name === "InvalidCharacterError";
            }
            if (!threwInvalidChar) {
                throw new Error("Expected InvalidCharacterError for qualifiedName: " + JSON.stringify(badName));
            }
        }
        for (const badLocalName of ["", "bad name", "1invalid", "a/b", "a>b"]) {
            let threwInvalidChar = false;
            try {
                document.createElement(badLocalName);
            } catch (e) {
                threwInvalidChar = e && e.name === "InvalidCharacterError";
            }
            if (!threwInvalidChar) {
                throw new Error("Expected InvalidCharacterError for createElement localName: " + JSON.stringify(badLocalName));
            }
        }
        for (const [ns, qname] of [
            [null, "svg:rect"],
            [XHTML_NS, "xml:canvas"],
            [XHTML_NS, "xmlns"],
            [XHTML_NS, "xmlns:a"],
            [XMLNS_NS, "canvas"],
        ]) {
            let threwNs = false;
            try {
                document.createElementNS(ns, qname);
            } catch (e) {
                threwNs = e && e.name === "NamespaceError";
            }
            if (!threwNs) {
                throw new Error("Expected NamespaceError for (" + ns + ", " + qname + ")");
            }
        }
        // Valid xml/xmlns namespace bindings succeed.
        const xmlEl = document.createElementNS(XML_NS, "xml:lang");
        if (xmlEl.prefix !== "xml" || xmlEl.localName !== "lang" || xmlEl.namespaceURI !== XML_NS) {
            throw new Error("Expected valid xml: prefix with XML namespace to succeed");
        }
    )JS");

    // Partial host document: derive missing visibilityState from hidden: true.
    RunWebGPUTestWithPreInit(
        "globalThis.document = { hidden: true };",
        R"JS(
            "use strict";
            if (document.hidden !== true || document.visibilityState !== "hidden") {
                throw new Error("Expected visibilityState='hidden' derived from host hidden=true, got " +
                    document.hidden + "/" + document.visibilityState);
            }
        )JS");

    // Partial host document: derive missing hidden from visibilityState: "hidden".
    RunWebGPUTestWithPreInit(
        "globalThis.document = { visibilityState: 'hidden' };",
        R"JS(
            "use strict";
            if (document.hidden !== true || document.visibilityState !== "hidden") {
                throw new Error("Expected hidden=true derived from host visibilityState='hidden', got " +
                    document.hidden + "/" + document.visibilityState);
            }
        )JS");
}

// WebGPU §4.2 WGSLLanguageFeatures (readonly setlike<DOMString>) / WebGPU CTS webgpu:idl
TEST(NativeWebGPU, WgslLanguageFeaturesIsIterableSetLike)
{
    RunWebGPUTest(R"JS(
        "use strict";
        const features = navigator.gpu.wgslLanguageFeatures;
        if (!features || typeof features.has !== "function" ||
            typeof features.forEach !== "function" ||
            typeof features.keys !== "function" ||
            typeof features.values !== "function" ||
            typeof features.entries !== "function" ||
            typeof features[Symbol.iterator] !== "function" ||
            typeof features.size !== "number") {
            throw new Error("Expected navigator.gpu.wgslLanguageFeatures to implement readonly setlike<DOMString>");
        }
        // Must be read-only: no mutating Set methods and frozen view.
        if ("add" in features || "delete" in features || "clear" in features) {
            throw new Error("Expected navigator.gpu.wgslLanguageFeatures to omit mutating Set methods");
        }
        let threwOnMutate = false;
        try {
            features.size = 0;
        } catch (e) {
            threwOnMutate = e instanceof TypeError;
        }
        if (!threwOnMutate) {
            throw new Error("Expected mutating wgslLanguageFeatures.size to throw TypeError in strict mode");
        }
        // Dawn unconditionally supports standard WGSL language features such as
        // readonly_and_readwrite_storage_textures; verify non-empty reported capabilities.
        if (features.size === 0 || !features.has("readonly_and_readwrite_storage_textures")) {
            throw new Error("Expected Dawn to report readonly_and_readwrite_storage_textures in wgslLanguageFeatures");
        }
        const spread = [...features];
        if (spread.length !== features.size) {
            throw new Error("Expected spread length to match wgslLanguageFeatures.size");
        }
        for (const name of spread) {
            if (typeof name !== "string" || !features.has(name)) {
                throw new Error("Invalid wgslLanguageFeatures entry: " + name);
            }
        }
        let seen = 0;
        features.forEach((value, key, collection) => {
            if (value !== key || !features.has(value) || collection !== features) {
                throw new Error("Inconsistent wgslLanguageFeatures.forEach entry");
            }
            ++seen;
        });
        if (seen !== features.size) {
            throw new Error("wgslLanguageFeatures.forEach count mismatch");
        }
        if (features.has("not-a-real-wgsl-language-feature")) {
            throw new Error("Unexpected unknown WGSL language feature reported as supported");
        }
    )JS");
}
