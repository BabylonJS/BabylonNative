const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");
const { randomUUID } = require("node:crypto");

function sessionFactory(options = {}) {
    const state = { stopped: 0, diagnostics: 0, diagnosticRequests: [], fonts: [], fontUrls: [], fontsReady: false };
    const factory = async ({ controller, signal }) => {
        signal.throwIfAborted();
        if (options.startupError) {
            throw new Error(options.startupError);
        }
        const cancellation = new AbortController();
        const id = randomUUID();
        const event = phase => {
            if (options.events) {
                fs.appendFileSync(options.events, JSON.stringify({ phase, id, worker: process.env.TEST_WORKER_INDEX }) + "\n");
            }
        };
        const context = vm.createContext({
            performance, TextEncoder, TextDecoder,
            setTimeout, clearTimeout, setImmediate, clearImmediate,
            __mobilePlaywrightUrl: `http://127.0.0.1:${controller.port}${controller.devicePath}`,
            __fixtureEngineCreated: engineOptions => { options.engineOptions?.push(JSON.parse(JSON.stringify(engineOptions ?? null))); },
            __fixtureFont: (name, asynchronous) => { state.fonts.push(name); if (asynchronous) { state.fontsReady = true; } },
            __fixtureFontUrl: url => { state.fontUrls.push(url); },
            console: { log() {}, warn() {}, error() {} },
            fetch: async (url, config = {}) => {
                if (url.startsWith("http://127.0.0.1:")) {
                    return fetch(url, { ...config, signal: cancellation.signal });
                }
                const title = url.split("/").at(-1);
                options.sceneNames?.push(title);
                return new Response(`function createScene() { return __fixtureScene(${JSON.stringify(title)}); }`);
            }
        });
        vm.runInContext(`
            class Engine {
                static scaling = 1;
                getRenderWidth() { return Math.floor(600 / Engine.scaling); }
                getRenderHeight() { return Math.floor(400 / Engine.scaling); }
                setHardwareScalingLevel(value) { Engine.scaling = value; }
                getCaps() { return {}; }
                createCanvas(width, height) { return { fixtureCanvas: true, width, height }; }
                dispose() { this.stopRenderLoop(); }
                runRenderLoop(callback) {
                    this.running = true;
                    const tick = () => {
                        if (!this.running) { return; }
                        callback();
                        if (this.running) { this.next = setImmediate(tick); }
                    };
                    this.next = setImmediate(tick);
                }
                stopRenderLoop() { this.running = false; clearImmediate(this.next); }
            }
            class NativeEngine extends Engine {
                constructor(options) { super(); __fixtureEngineCreated(options); }
            }
            globalThis._native = {Engine, Canvas: {
                loadTTF(name) { __fixtureFont(name); },
                loadTTFAsync(name) { return new Promise(resolve => setImmediate(() => { __fixtureFont(name, true); resolve(); })); }
            }};
            globalThis.BABYLON = {
                Engine: {Version: ${JSON.stringify(options.version || require(path.resolve(__dirname, "..", "..", "..", "..", "..", "package-lock.json")).packages["node_modules/babylonjs"].version)}},
                NativeEngine, Tools: {LoadFileAsync: async url => { __fixtureFontUrl(url); return new ArrayBuffer(8); }},
                SceneLoader: {OnPluginActivatedObservable: {clear() {}}},
                DracoDecoder: {}, MeshoptCompression: {Configuration: {}}, GLTFValidation: {},
                KhronosTextureContainer2: {}, BasisToolsOptions: {}, NodeMaterial: {}
            };
            globalThis.__fixtureScene = title => {
                if (title === "scaled") {
                    engine.setHardwareScalingLevel(1.5);
                    engine.clearColor = [255, 255, 255, 255];
                }
                return {
                    title, frames: 0, dispose() {}, render() { this.frames++; }, isReady() { return true; },
                    executeWhenReady(callback) { callback(); }
                };
            };
        `, context);
        context.TestUtils = {
            getGraphicsApiName: () => options.api || "OpenGL",
            setMSAASamples: samples => { state.msaaSamples = samples; },
            getFrameBufferData: (callback, errorCallback) => {
                if (context.scene.title === "readback-error") {
                    // Like TestUtils.cpp, an error with no error callback escapes the caller's promise.
                    setImmediate(() => errorCallback ? errorCallback(new Error("fixture readback failed")) : undefined);
                    return;
                }
                const fail = context.scene.title === "retry" && options.retryMarker && !fs.existsSync(options.retryMarker);
                if (fail) {
                    fs.writeFileSync(options.retryMarker, "failed first attempt");
                }
                const inheritedColor = context.scene.title === "pass" && context.engine.clearColor;
                const color = fail ? [255, 255, 255, 255] : inheritedColor || [1, 2, 3, 255];
                const data = new Uint8Array(context.engine.getRenderWidth() * context.engine.getRenderHeight() * 4);
                for (let i = 0; i < data.length; i += 4) {
                    data.set(color, i);
                }
                if (options.captures) {
                    const queuedOn = context.scene.frames;
                    setImmediate(() => setImmediate(() => {
                        options.captures.push({ queuedOn, rendered: context.scene.frames });
                        callback(data);
                    }));
                } else {
                    callback(data);
                }
            }
        };
        vm.runInContext(fs.readFileSync(path.resolve(__dirname, "..", "..", "..", "..", "Scripts", "mobilePlaywright.js"), "utf8"), context);
        state.context = context;
        const ready = await controller.ready(30_000);
        event("start");
        return {
            measurements: { sessionId: id, ready },
            async stop() {
                state.stopped++;
                cancellation.abort();
                context.engine?.stopRenderLoop();
                event("stop");
                if (options.cleanupError) {
                    throw new Error(options.cleanupError);
                }
            },
            async diagnostics(options) {
                state.diagnostics++;
                state.diagnosticRequests.push(options);
            }
        };
    };
    return { factory, state };
}

module.exports = { sessionFactory };
