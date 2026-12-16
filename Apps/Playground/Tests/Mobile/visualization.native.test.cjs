const path = require("node:path");
const { createRequire } = require("node:module");
const { createTransport, resetScene } = require("./device-broker.cjs");

const root = path.resolve(process.env.BABYLON_JS_ROOT);
const sharedRequire = createRequire(path.join(root, "package.json"));
const { test, expect } = sharedRequire("@playwright/test");
const {
    evaluateInitEngineForVisualization,
    evaluatePrepareScene,
    registerVisualizationTests,
} = require(path.join(root, "packages", "tools", "tests", "test", "playwright", "visualizationPlaywright.utils.ts"));

const commandTimeout = 100_000;

function createNativeEngine({ useLargeWorldRendering }) {
    window.canvas = window;
    const engine = new BABYLON.NativeEngine({ useLargeWorldRendering });
    engine.getRenderingCanvas = () => window;
    engine.getInputElement = () => null;
    engine.enableOfflineSupport = false;
    engine.useReverseDepthBuffer = window.forceUseReverseDepthBuffer;
    engine.compatibilityMode = !window.forceUseNonCompatibilityMode;
    return engine;
}

function renderAndCapture({ renderCount }) {
    const { engine, scene } = window;
    if (!scene || !engine) {
        throw new Error("Cannot capture without a scene and engine");
    }
    if (!Number.isInteger(renderCount) || renderCount < 1) {
        throw new Error(`Invalid native render count: ${renderCount}`);
    }

    return new Promise((resolve, reject) => {
        BABYLON.SceneLoader.ShowLoadingScreen = false;
        scene.useConstantAnimationDeltaTime = true;
        scene.executeWhenReady(() => {
            if (scene.activeCamera?.useAutoRotationBehavior) {
                scene.activeCamera.useAutoRotationBehavior = false;
            }
            engine.runRenderLoop(() => {
                try {
                    if (renderCount <= 0) { return; }
                    window.onRenderCallback?.();
                    scene.render();
                    if (--renderCount === 0) {
                        // Queue the readback on the last rendered frame, before the next frame clears it.
                        TestUtils.getFrameBufferData(data => {
                            try {
                                globalThis.__babylonNativeScreenshot = {
                                    data,
                                    width: engine.getRenderWidth(),
                                    height: engine.getRenderHeight(),
                                };
                                resolve();
                            } catch (error) {
                                reject(error);
                            } finally {
                                engine.stopRenderLoop();
                            }
                        }, error => {
                            engine.stopRenderLoop();
                            reject(error);
                        });
                    }
                } catch (error) {
                    engine.stopRenderLoop();
                    reject(error);
                }
            });
        }, true);
    });
}

function createNativeVisualizationAdapter() {
    let lease;
    let consoleListener;

    function request(method, fields = []) {
        return lease.request(method, fields, commandTimeout);
    }

    async function evaluate(callback, args, setup) {
        // Only test functions travel as source. Scene arguments travel as JSON data.
        const parameters = args === undefined ? "undefined" : `JSON.parse(${JSON.stringify(JSON.stringify(args))})`;
        const source = `(async () => { const value = await (${callback})(${parameters}${setup ? `, (${setup})` : ""}); return JSON.stringify({ value }); })()`;
        const payload = await request("EVALUATE", [Buffer.from(source).toString("base64")]);
        return JSON.parse(payload.toString("utf8")).value;
    }

    // Acquiring in beforeEach makes a startup failure belong to one test.
    test.beforeEach(async () => {
        if (!lease) {
            lease = await createTransport((level, text) => consoleListener?.(`${level}: ${text}`), AbortSignal.timeout(30_000));
            await request("RESIZE", ["600", "400"]);
        }
    });
    test.afterEach(async ({}, testInfo) => {
        if (!lease) { return; }
        if (testInfo.status !== testInfo.expectedStatus) {
            // Playwright replaces this worker. The broker decides whether the app can be reused.
            const failedLease = lease;
            lease = undefined;
            failedLease.abort(new Error(`Native test failed: ${testInfo.title}`));
            try {
                await failedLease.close();
            } catch (error) {
                await testInfo.attach("native-cleanup-error", { body: String(error), contentType: "text/plain" });
            }
            return;
        }
        try {
            await evaluate(resetScene);
        } catch (error) {
            lease.abort(error);
            throw error;
        }
    });
    test.afterAll(async () => {
        await lease?.close();
    });

    return {
        onConsole(listener) {
            consoleListener = listener;
            return () => { consoleListener = undefined; };
        },
        async initializeEngine(options) {
            // Native has no half-range NDC depth: https://github.com/BabylonJS/BabylonNative/issues/2134
            test.skip(!!options.useNDCHalfZRange, "This test requires WebGL EXT_clip_control.");
            // The shared runner calls the factory without arguments, so bind the engine options here.
            const factory = `() => (${createNativeEngine})(${JSON.stringify({ useLargeWorldRendering: !!options.useLargeWorldRendering })})`;
            const result = await evaluate(evaluateInitEngineForVisualization, options, factory);
            return result.renderer;
        },
        async beforeScene(backgroundColor) {
            if (backgroundColor) {
                throw new Error("Native framebuffer screenshots do not support CSS canvasBackgroundColor.");
            }
        },
        // Native asset requests retry transient errors; don't re-run a partially constructed scene.
        prepareScene: options => evaluate(evaluatePrepareScene, { ...options, maxSnippetRetries: 0 }),
        render: options => evaluate(renderAndCapture, options),
        async expectScreenshot(name, options) {
            expect(await request("SCREENSHOT")).toMatchSnapshot(name, options);
        },
    };
}

registerVisualizationTests({ engineType: "native", createAdapter: createNativeVisualizationAdapter });
