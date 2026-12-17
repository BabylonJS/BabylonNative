// Non-enumerable ES2019 polyfills for Chakra.
(function () {
    function define(proto, name, fn) {
        if (!proto[name]) {
            Object.defineProperty(proto, name, { value: fn, writable: true, configurable: true, enumerable: false });
        }
    }
    define(String.prototype, "trimStart", function () { return this.replace(/^[\s\uFEFF\xA0]+/, ""); });
    define(String.prototype, "trimEnd", function () { return this.replace(/[\s\uFEFF\xA0]+$/, ""); });
    define(Array.prototype, "flat", function (depth) {
        var d = depth === undefined ? 1 : Math.floor(depth);
        if (isNaN(d) || d < 1) { return Array.prototype.slice.call(this); }
        return Array.prototype.reduce.call(this, function (acc, cur) {
            if (Array.isArray(cur)) {
                const values = cur.flat(d - 1);
                for (let i = 0; i < values.length; ++i) {
                    acc.push(values[i]);
                }
            } else {
                acc.push(cur);
            }
            return acc;
        }, []);
    });
    define(Array.prototype, "flatMap", function (cb, thisArg) {
        return Array.prototype.map.call(this, cb, thisArg).flat();
    });
    define(Object, "fromEntries", function (entries) {
        const obj = {};
        for (const entry of entries) {
            obj[entry[0]] = entry[1];
        }
        return obj;
    });
})();

(function () {
    let currentScene;
    let config;
    const opts = (typeof _playgroundOptions === "object" && _playgroundOptions) ? _playgroundOptions : {};
    const justOnce = !!opts.runOnce;
    const saveResult = (typeof opts.saveResults === "boolean") ? opts.saveResults : true;
    const testWidth = 600;
    const testHeight = 400;
    // Browser visualization tests create their engine with antialias=false.
    if (TestUtils.getGraphicsApiName() !== "WebGPU") {
        TestUtils.setMSAASamples(0);
    }
    const generateReferences = !!opts.generateReferences;
    const breakOnFail = !!opts.breakOnFail;
    const stopOnFirstFailure = !!opts.stopOnFirstFailure;
    const listTests = !!opts.listTests;
    const includeExcluded = !!opts.includeExcluded;
    const validationProfile = (typeof opts.validationProfile === "string") ? opts.validationProfile : "";
    const resourceReportName = (typeof opts.resourceReport === "string") ? opts.resourceReport : "";
    const testFilters = Array.isArray(opts.testFilters) ? opts.testFilters.map(s => String(s).toLowerCase()) : [];
    const testIndices = Array.isArray(opts.testIndices) ? opts.testIndices.map(n => +n) : [];
    // One-based capture frame; extend rendering to let RenderDoc finalize.
    const cliCaptureFrame = (typeof opts.captureFrame === "number" && opts.captureFrame > 0) ? (opts.captureFrame | 0) : 0;
    // Frames after the trigger to let RenderDoc finalize the .rdc.
    const POST_CAPTURE_FRAMES = 5;
    // Workarounds for bugs in the examples, not in Babylon Native. A test opts in
    // by listing IDs in its config.json "workarounds" array, so that list is also
    // the list of examples to fix.
    const WORKAROUNDS = {
        // Example renders before its utility scenes, GUI images, sprites, or material effects are ready.
        "wait-for-readiness": "wait for utility scenes, GUI textures, sprites, and material effects before rendering",
        // Example reads the browser-only global `name` (window.name).
        "undeclared-name": "declare `name` for the example code",
        // Example captures effect-layer output before its render targets were submitted once.
        "prime-effect-layers": "render one extra frame before capture when effect layers exist",
        // Example starts an async model or node material load in createScene without awaiting it.
        "wait-for-import": "wait for loader promises started by createScene before rendering",
        // Example clears opaque but writes alpha < 1 that the browser would composite.
        "opaque-clear-alpha": "skip canvas-background compositing when the scene clears opaque",
        // Babylon.js material readiness checks area-light LTC data only once AREALIGHTUSED is in
        // the defines; a cached effect can make the first check pass, so whenReadyAsync resolves
        // before the LTC download and area-lit surfaces render black.
        "wait-for-area-light-ltc": "wait for area-light LTC textures before rendering",
        // The Babylon.js glTF TransmissionHelper classifies a new mesh two SetImmediate (1 ms timer)
        // ticks after it is added, and scene.isReady() does not wait for it. When the timers fire
        // after the first frame, the opaque render target misses the mesh and refraction shows only
        // the background.
        "wait-for-transmission-helper": "wait for the glTF transmission helper to classify every mesh before rendering",
        // Example relies on XMLHttpRequest events the native polyfill does not raise.
        "xhr-events": "raise XMLHttpRequest load events, and report URL-open failures as asynchronous error/loadend events",
        // Example loads an ES module (e.g. the SPZ decoder) through Tools.LoadScript's module path;
        // the native script host has no ES module loader.
        "es-module-import": "evaluate default imports of single-export ES modules for Tools.LoadScript module loads",
        // Example reaches code that uses the browser/worker global `self` (e.g. GUI InputText
        // focus registers clipboard listeners on self); the native host does not define it.
        "global-self": "define the global self as window while the test runs",
        // Example builds HTML controls next to the canvas; the native host has no DOM.
        "dom-controls": "give the example inert HTML elements and a canvas parent element while the test runs",
        // Example loads Basis textures; the Basis transcoder runs in a Web Worker created from a
        // Blob URL, and the native host has no Worker.
        "basis-worker": "run Blob URL worker scripts (the Basis transcoder) in-process while the test runs",
    };
    let appliedWorkarounds = [];
    const resourceRecords = [];
    let resourceEnvironmentStats = null;
    let resourceProfileUnavailableReason = "";
    let resourceLastObservedFrameNum = null;
    let resourceMissingSnapshotCount = 0;

    const RESOURCE_METRICS = [
        "numDynamicIndexBuffers",
        "numDynamicVertexBuffers",
        "numFrameBuffers",
        "numIndexBuffers",
        "numOcclusionQueries",
        "numPrograms",
        "numShaders",
        "numTextures",
        "numUniforms",
        "numVertexBuffers",
        "numVertexLayouts",
        "textureMemoryUsed",
        "renderTargetMemoryUsed",
        "transientVertexBufferUsed",
        "transientIndexBufferUsed",
        "gpuMemoryUsed"
    ];

    function hasWorkaround(test, id) {
        return !!test && Array.isArray(test.workarounds) && test.workarounds.indexOf(id) !== -1;
    }

    // Logged only when the workaround changed what the runner did for the test.
    function noteWorkaround(test, id) {
        if (appliedWorkarounds.indexOf(id) !== -1) {
            return;
        }
        appliedWorkarounds.push(id);
        console.log("Workaround '" + id + "' applied for '" + ((test && test.title) || "(unnamed)") + "'");
    }

    function validateWorkarounds(tests) {
        const errors = [];
        for (let i = 0; i < tests.length; ++i) {
            const ids = tests[i].workarounds;
            if (ids === undefined) {
                continue;
            }
            if (!Array.isArray(ids)) {
                errors.push("test " + i + " '" + (tests[i].title || "") + "': workarounds must be an array");
                continue;
            }
            for (let j = 0; j < ids.length; ++j) {
                if (!Object.prototype.hasOwnProperty.call(WORKAROUNDS, ids[j])) {
                    errors.push("test " + i + " '" + (tests[i].title || "") + "': unknown workaround '" + ids[j] + "'");
                }
            }
        }
        return errors;
    }

    // wait-for-readiness limits.
    const MAX_CONVERGENCE_TICKS = 240;
    // --test-timeout overrides both scene-creation and readiness timeouts.
    const testTimeoutMs = (typeof opts.testTimeoutMs === "number" && opts.testTimeoutMs > 0) ? opts.testTimeoutMs : 0;
    const CREATE_SCENE_TIMEOUT_MS = testTimeoutMs || 10 * 60 * 1000;
    // The Win32 sanitizer job needs ~9.5 min for EXR Loader alone (ASAN-instrumented EXR decode), so keep a wide margin.
    const INITIAL_READINESS_TIMEOUT_MS = testTimeoutMs || 20 * 60 * 1000;
    const READINESS_RECONCILE_INTERVAL_MS = 100;
    // The LTC data is a network download, so bound the wait in time rather than render-loop ticks.
    const AREA_LIGHT_LTC_TIMEOUT_MS = 60 * 1000;
    // Transmission-helper classification runs on timers, so bound the wait in time as well.
    const TRANSMISSION_HELPER_TIMEOUT_MS = 60 * 1000;
    const utilityLayerOwners = new WeakMap();
    const dracoDecoderConfiguration = Object.assign({}, BABYLON.DracoDecoder.DefaultConfiguration);
    const dracoEncoderConfiguration = Object.assign({}, BABYLON.DracoEncoder.DefaultConfiguration);
    const dracoDefaultNumWorkers = BABYLON.DracoCompression.DefaultNumWorkers;
    const dracoDecoderModule = globalThis.DracoDecoderModule;
    const dracoEncoderModule = globalThis.DracoEncoderModule;

    // Used by wait-for-readiness. UtilityLayerRenderer exposes both sides of the association,
    // but its utility scene can have no active camera when the layer is created before the main camera.
    const updateUtilityLayerCamera = BABYLON.UtilityLayerRenderer.prototype._updateCamera;
    BABYLON.UtilityLayerRenderer.prototype._updateCamera = function () {
        const result = updateUtilityLayerCamera.apply(this, arguments);
        utilityLayerOwners.set(this.utilityLayerScene, this.originalScene);
        return result;
    };
    let havokInitializationPromise;

    function initializeHavokAsync() {
        if (typeof HK !== "undefined") {
            return Promise.resolve();
        }

        if (!havokInitializationPromise) {
            havokInitializationPromise = Promise.all([
                BABYLON.Tools.LoadFileAsync("app:///Scripts/HavokPhysics_umd.js", false),
                BABYLON.Tools.LoadFileAsync("app:///Scripts/HavokPhysics.wasm", true)
            ]).then(function (sources) {
                (0, eval)(sources[0]);
                if (typeof HavokPhysics !== "function") {
                    throw new Error("HavokPhysics_umd.js did not register HavokPhysics");
                }
                const wasmBinary = new Uint8Array(sources[1]);
                // Async WebAssembly.instantiate never settles on JavaScriptCore; instantiate synchronously.
                return HavokPhysics({
                    wasmBinary: wasmBinary,
                    instantiateWasm: function (imports, successCallback) {
                        const module = new WebAssembly.Module(wasmBinary);
                        const instance = new WebAssembly.Instance(module, imports);
                        Promise.resolve().then(function () {
                            successCallback(instance, module);
                        });
                        return {};
                    }
                });
            }).then(function (instance) {
                globalThis.HK = instance;
            });
        }

        return havokInitializationPromise;
    }

    function shouldRunTest(test, index) {
        if (testIndices.length > 0 && testIndices.indexOf(index) === -1) {
            return false;
        }
        if (testFilters.length > 0) {
            const title = (test.title || "").toLowerCase();
            for (let i = 0; i < testFilters.length; ++i) {
                if (title.indexOf(testFilters[i]) !== -1) {
                    return true;
                }
            }
            return false;
        }
        return true;
    }

    // undeclared-name: browsers resolve a bare `name` to window.name (""). A direct eval
    // here sees this local, without a real global (which breaks the UMD bundles) or
    // rewriting the example text (which would shift line numbers and "use strict").
    function evalWithName(code) {
        // eslint-disable-next-line no-unused-vars
        var name = "";
        return eval(code);
    }

    function evalExample(test, code) {
        if (hasWorkaround(test, "undeclared-name")) {
            noteWorkaround(test, "undeclared-name");
            return evalWithName(code);
        }
        return eval(code);
    }

    // es-module-import: Babylon.js loads some decoders (SPZ, Manifold, recast) by passing inline
    // module source such as `import X from 'url'; const returnedValue = await X();` to
    // Tools.LoadScript with useModule. Browsers run it as <script type="module">; the native
    // script host has no module loader. Handle only that shape: each import must be a default
    // import of a module whose sole export is a trailing `export default name` (Emscripten
    // EXPORT_ES6 output). Anything else is rejected rather than misread. Dynamic import()
    // expressions (e.g. Emscripten's Node-only `await import('module')` branch) are left as-is:
    // they are valid in classic scripts and only fail if actually reached.
    let restoreEsModuleImport = null;
    function installEsModuleImport(test) {
        if (restoreEsModuleImport) {
            return;
        }
        const originalLoadScript = BABYLON.Tools.LoadScript;
        const moduleSyntax = /^[ \t]*(?:import|export)(?=[\s{*'"])/m;

        function loadDefaultExportAsync(url) {
            return BABYLON.Tools.LoadFileAsync(url, false).then(function (text) {
                const match = /\bexport[ \t]+default[ \t]+([A-Za-z_$][\w$]*)[ \t]*;?\s*$/.exec(text);
                const head = match ? text.slice(0, match.index).replace(/\bimport\.meta\.url\b/g, JSON.stringify(url)) : "";
                if (!match || moduleSyntax.test(head) || /\bimport\s*\./.test(head)) {
                    throw new Error("es-module-import: '" + url + "' is not a single default-export module");
                }
                return Function(head + "\nreturn " + match[1] + ";")();
            });
        }

        function evaluateModuleSourceAsync(source) {
            const names = [];
            const urls = [];
            const body = source.replace(/^[ \t]*import[ \t]+([A-Za-z_$][\w$]*)[ \t]+from[ \t]*(['"])([^'"\n]+)\2[ \t]*;?/gm, function (_, name, quote, url) {
                names.push(name);
                urls.push(url);
                return "";
            });
            if (moduleSyntax.test(body)) {
                return Promise.reject(new Error("es-module-import: unsupported module syntax"));
            }
            return Promise.all(urls.map(loadDefaultExportAsync)).then(function (values) {
                const AsyncFunction = Object.getPrototypeOf(async function () { }).constructor;
                return new AsyncFunction(...names, body)(...values);
            });
        }

        BABYLON.Tools.LoadScript = function (scriptUrl, onSuccess, onError, scriptId, useModule) {
            if (!useModule) {
                return originalLoadScript.apply(this, arguments);
            }
            noteWorkaround(test, "es-module-import");
            evaluateModuleSourceAsync(scriptUrl).then(function () {
                if (onSuccess) {
                    onSuccess();
                }
            }, function (e) {
                if (onError) {
                    onError("LoadScript Error", e);
                }
            });
        };
        restoreEsModuleImport = function () {
            BABYLON.Tools.LoadScript = originalLoadScript;
            restoreEsModuleImport = null;
        };
    }

    // global-self: browsers and workers define `self`; the native host does not, so code
    // such as AdvancedDynamicTexture.registerClipboardEvents throws a ReferenceError. Point
    // self at the polyfilled window (which has add/removeEventListener) for the test only.
    let restoreGlobalSelf = null;
    function installGlobalSelf(test) {
        if (restoreGlobalSelf || typeof globalThis.self !== "undefined") {
            return;
        }
        Object.defineProperty(globalThis, "self", { value: window, configurable: true, writable: true });
        noteWorkaround(test, "global-self");
        // GUI disposal does not unregister clipboard listeners (only InputText blur does), so
        // drop the ones added during the test to avoid retaining its disposed GUI.
        const clipboardEvents = ["copy", "cut", "paste"];
        const existing = new Map(clipboardEvents.map((type) => [type, (domListeners.get(type) || []).slice()]));
        restoreGlobalSelf = function () {
            for (const type of clipboardEvents) {
                const list = domListeners.get(type);
                if (list) {
                    const keep = existing.get(type);
                    domListeners.set(type, list.filter((listener) => keep.includes(listener)));
                }
            }
            delete globalThis.self;
            restoreGlobalSelf = null;
        };
    }

    // dom-controls: examples that build HTML control panels need document.getElementById,
    // elements from document.createElement, and canvas.parentElement to attach them to. Give
    // them inert elements; nothing is displayed and their controls keep their default values.
    let restoreDomControls = null;
    function createInertElement(tagName) {
        return {
            tagName: String(tagName).toUpperCase(),
            style: {},
            children: [],
            parentElement: null,
            appendChild: function (child) {
                this.children.push(child);
                child.parentElement = this;
                return child;
            },
            remove: function () {
                if (this.parentElement) {
                    const siblings = this.parentElement.children;
                    siblings.splice(siblings.indexOf(this), 1);
                    this.parentElement = null;
                }
            },
            addEventListener: function () { },
            removeEventListener: function () { },
            setAttribute: function () { },
        };
    }
    function installDomControls(test) {
        if (restoreDomControls) {
            return;
        }
        const createElement = document.createElement;
        const getElementById = document.getElementById;
        document.createElement = function (type) {
            return type === "canvas" ? createElement.call(this, type) : createInertElement(type);
        };
        document.getElementById = function () {
            return null;
        };
        canvas.parentElement = createInertElement("div");
        noteWorkaround(test, "dom-controls");
        restoreDomControls = function () {
            document.createElement = createElement;
            if (getElementById === undefined) {
                delete document.getElementById;
            } else {
                document.getElementById = getElementById;
            }
            delete canvas.parentElement;
            restoreDomControls = null;
        };
    }

    // basis-worker: Babylon.js creates the Basis transcoder worker from a Blob URL holding its
    // worker script, then sends an init message naming the transcoder script to importScripts.
    // The native host has no Worker. Record the text of string-only Blobs, and give Worker an
    // in-process stand-in that loads the transcoder itself and evaluates it in the same function
    // scope as the worker script. The init message is then delivered without its URL, so the
    // worker script never calls importScripts. Messages are delivered asynchronously in both
    // directions. Transfer lists are ignored, because sender and receiver share one heap.
    // Babylon.js caches the worker at module level, so an instance created here outlives the test.
    let restoreBasisWorker = null;
    function installBasisWorker(test) {
        if (restoreBasisWorker || typeof globalThis.Worker !== "undefined") {
            return;
        }
        const OriginalBlob = globalThis.Blob;
        const OriginalURL = globalThis.URL;
        const blobSources = new WeakMap();
        const urlSources = new Map();

        globalThis.Blob = new Proxy(OriginalBlob, {
            construct: function (target, args) {
                const blob = Reflect.construct(target, args);
                const parts = args[0];
                if (Array.isArray(parts) && parts.every((part) => typeof part === "string")) {
                    blobSources.set(blob, parts.join(""));
                }
                return blob;
            },
        });
        // The native URL.createObjectURL is read-only and non-configurable, so shadow it in a subclass.
        globalThis.URL = class extends OriginalURL {
            static createObjectURL(blob) {
                const url = OriginalURL.createObjectURL(blob);
                if (blobSources.has(blob)) {
                    urlSources.set(url, blobSources.get(blob));
                }
                return url;
            }
        };

        // The asynchronous WebAssembly.compile and WebAssembly.instantiate never settle on the
        // JavaScriptCore host (the synchronous constructors work), so the transcoder module would
        // never initialize. Give the worker scope a WebAssembly whose async entry points compile
        // synchronously and return settled promises.
        const NativeWebAssembly = globalThis.WebAssembly;
        const syncWebAssembly = NativeWebAssembly && Object.create(NativeWebAssembly, {
            compile: {
                value: function (bytes) {
                    return new Promise(function (resolve) {
                        resolve(new NativeWebAssembly.Module(bytes));
                    });
                },
            },
            instantiate: {
                value: function (source, imports) {
                    return new Promise(function (resolve) {
                        if (source instanceof NativeWebAssembly.Module) {
                            resolve(new NativeWebAssembly.Instance(source, imports));
                        } else {
                            const module = new NativeWebAssembly.Module(source);
                            resolve({ module: module, instance: new NativeWebAssembly.Instance(module, imports) });
                        }
                    });
                },
            },
            compileStreaming: { value: undefined },
            instantiateStreaming: { value: undefined },
        });

        class InProcessWorker {
            constructor(url) {
                const source = urlSources.get(String(url));
                if (source === undefined) {
                    throw new Error("basis-worker: '" + url + "' is not a recorded Blob URL worker script");
                }
                noteWorkaround(test, "basis-worker");
                this._source = source;
                this._listeners = [];
                this._handler = null;
                this._terminated = false;
                this.onmessage = null;
            }

            addEventListener(type, listener) {
                if (type === "message" && this._listeners.indexOf(listener) === -1) {
                    this._listeners.push(listener);
                }
            }

            removeEventListener(type, listener) {
                const index = this._listeners.indexOf(listener);
                if (type === "message" && index !== -1) {
                    this._listeners.splice(index, 1);
                }
            }

            terminate() {
                this._terminated = true;
                this._listeners = [];
            }

            postMessage(data) {
                if (!this._handler) {
                    this._handler = this._startAsync(data);
                }
                const worker = this;
                this._handler.then(function (handler) {
                    if (worker._terminated) {
                        return;
                    }
                    if (data && data.action === "init") {
                        data = Object.assign({}, data, { url: undefined });
                    }
                    handler({ data: data });
                }).catch(function (e) {
                    worker._dispatch({ action: "error", error: e });
                });
            }

            _dispatch(data) {
                const worker = this;
                setTimeout(function () {
                    if (worker._terminated) {
                        return;
                    }
                    const event = { data: data, target: worker };
                    for (const listener of worker._listeners.slice()) {
                        listener.call(worker, event);
                    }
                    if (typeof worker.onmessage === "function") {
                        worker.onmessage(event);
                    }
                }, 0);
            }

            _startAsync(firstMessage) {
                const worker = this;
                const scriptUrl = firstMessage && firstMessage.action === "init" ? firstMessage.url : undefined;
                const scriptText = scriptUrl ? BABYLON.Tools.LoadFileAsync(scriptUrl, false) : Promise.resolve("");
                return scriptText.then(function (text) {
                    const run = Function("postMessage", "WebAssembly", text + "\nvar onmessage;\n" + worker._source + "\nreturn onmessage;");
                    const handler = run(function (message) {
                        worker._dispatch(message);
                    }, syncWebAssembly);
                    if (typeof handler !== "function") {
                        throw new Error("basis-worker: the worker script did not set onmessage");
                    }
                    return handler;
                });
            }
        }

        Object.defineProperty(globalThis, "Worker", { value: InProcessWorker, configurable: true, writable: true });
        restoreBasisWorker = function () {
            globalThis.Blob = OriginalBlob;
            globalThis.URL = OriginalURL;
            delete globalThis.Worker;
            restoreBasisWorker = null;
        };
    }

    // xhr-events: the native XMLHttpRequest raises only readystatechange, error and loadend,
    // raises error for any non-2xx status, and its open() throws for URLs it cannot open.
    // Browsers raise load before loadend for every completed response, raise error only for
    // transport failures, and report open failures asynchronously as a DONE request with
    // status 0. Native methods are read-only, so each new instance is patched with own properties.
    let restoreXhrEvents = null;
    function installXhrEvents(test) {
        if (restoreXhrEvents) {
            return;
        }
        const restores = [];
        const reported = [];
        // Babylon.js prefers _native.XMLHttpRequest over the global one when it exists.
        const globalObject = typeof globalThis !== "undefined" ? globalThis : Function("return this")();
        [typeof _native !== "undefined" ? _native : undefined, globalObject].forEach(function (holder) {
            const Original = holder && holder.XMLHttpRequest;
            // JavaScriptCore reports native N-API constructors as typeof "object".
            if (!Original || (typeof Original !== "function" && typeof Original !== "object")) {
                return;
            }
            const Patched = function XMLHttpRequest() {
                const xhr = new Original();
                patchXhrInstance(test, xhr, reported);
                return xhr;
            };
            Patched.prototype = Original.prototype;
            ["UNSENT", "OPENED", "HEADERS_RECEIVED", "LOADING", "DONE"].forEach(function (name) {
                if (name in Original) {
                    Patched[name] = Original[name];
                }
            });
            try {
                holder.XMLHttpRequest = Patched;
            } catch (e) {
                // Leave the original in place; the test still runs, without the workaround.
            }
            if (holder.XMLHttpRequest !== Patched) {
                console.warn("xhr-events: unable to replace XMLHttpRequest");
                return;
            }
            restores.push(function () {
                holder.XMLHttpRequest = Original;
            });
        });
        restoreXhrEvents = function () {
            restores.forEach(function (restore) {
                restore();
            });
            restoreXhrEvents = null;
        };
    }

    // The native polyfill's open() throws a plain Error with no type or code, so the
    // URL-open failure can only be told apart by its message ("Unknown error opening URL"
    // and similar UrlLib messages all contain this text). Keep the match in one place.
    const URL_OPEN_ERROR_TEXT = "Error opening URL";
    function isUrlOpenError(e) {
        return String((e && e.message) || e).toLowerCase().indexOf(URL_OPEN_ERROR_TEXT.toLowerCase()) !== -1;
    }

    function patchXhrInstance(test, xhr, reported) {
        const original = {
            open: xhr.open,
            send: xhr.send,
            abort: xhr.abort,
            addEventListener: xhr.addEventListener,
            removeEventListener: xhr.removeEventListener,
        };
        const listeners = { readystatechange: [], load: [], error: [], loadend: [] };
        // Handlers assigned through the onload / onerror / onloadend / onreadystatechange properties.
        const handlers = { readystatechange: null, load: null, error: null, loadend: null };
        let openError = null;
        let failing = false;
        // Bumped by open() and abort() so a deferred failure never reports into a newer request.
        let generation = 0;

        function define(name, value) {
            Object.defineProperty(xhr, name, { value: value, configurable: true, writable: true });
        }
        function dispatch(type) {
            const event = { type: type, target: xhr, currentTarget: xhr };
            const targets = listeners[type].slice();
            if (handlers[type]) {
                targets.push(handlers[type]);
            }
            targets.forEach(function (listener) {
                try {
                    // Like the DOM, accept functions and objects with a handleEvent method.
                    if (typeof listener === "function") {
                        listener.call(xhr, event);
                    } else if (listener && typeof listener.handleEvent === "function") {
                        listener.handleEvent(event);
                    }
                } catch (e) {
                    console.error(e);
                }
            });
        }
        function hasListeners(type) {
            return listeners[type].length > 0 || !!handlers[type];
        }

        // All four events are dispatched from JavaScript. The native object clears its handlers
        // after every request, so these bridges are attached again by each send(). Native raises
        // error for any non-2xx status; browsers raise error only for transport failures
        // (status 0) and load for every completed response.
        const bridges = {
            readystatechange: function () {
                dispatch("readystatechange");
            },
            loadend: function () {
                if (xhr.status === 0) {
                    dispatch("error");
                } else {
                    if (hasListeners("load")) {
                        noteWorkaround(test, "xhr-events");
                    }
                    dispatch("load");
                }
                dispatch("loadend");
            },
        };
        function detachBridges() {
            Object.keys(bridges).forEach(function (type) {
                original.removeEventListener.call(xhr, type, bridges[type]);
            });
        }
        function attachBridges() {
            detachBridges();
            Object.keys(bridges).forEach(function (type) {
                original.addEventListener.call(xhr, type, bridges[type]);
            });
        }
        function clearFailure() {
            generation++;
            openError = null;
            failing = false;
            delete xhr.readyState;
            delete xhr.status;
        }

        Object.keys(handlers).forEach(function (type) {
            Object.defineProperty(xhr, "on" + type, {
                configurable: true,
                get: function () {
                    return handlers[type];
                },
                set: function (value) {
                    handlers[type] = typeof value === "function" ? value : null;
                },
            });
        });
        define("addEventListener", function (type, listener) {
            const list = listeners[type];
            if (!list) {
                return original.addEventListener.apply(xhr, arguments);
            }
            if (list.indexOf(listener) === -1) {
                list.push(listener);
            }
        });
        define("removeEventListener", function (type, listener) {
            const list = listeners[type];
            if (!list) {
                return original.removeEventListener.apply(xhr, arguments);
            }
            if (list.indexOf(listener) !== -1) {
                list.splice(list.indexOf(listener), 1);
            }
        });
        define("open", function () {
            clearFailure();
            detachBridges();
            try {
                original.open.apply(xhr, arguments);
            } catch (e) {
                // Only URL-open failures are deferred; other errors still throw at the call site.
                if (!isUrlOpenError(e)) {
                    throw e;
                }
                openError = e;
                failing = true;
                return;
            }
            dispatch("readystatechange");
        });
        define("abort", function () {
            const pending = failing;
            clearFailure();
            if (!pending) {
                return original.abort.apply(xhr, arguments);
            }
        });
        define("send", function () {
            if (!openError) {
                attachBridges();
                return original.send.apply(xhr, arguments);
            }
            noteWorkaround(test, "xhr-events");
            const message = String(openError.message || openError);
            if (reported.indexOf(message) === -1) {
                reported.push(message);
                console.log("xhr-events: reporting '" + message + "' as a failed request");
            }
            openError = null;
            const scheduled = generation;
            setTimeout(function () {
                if (scheduled !== generation) {
                    return;
                }
                failing = false;
                define("readyState", 4);
                define("status", 0);
                dispatch("readystatechange");
                dispatch("error");
                dispatch("loadend");
            }, 0);
        });
    }

    // wait-for-import: while a tracker is active, loader promises are recorded so the
    // runner can wait for loads the example did not await.
    let importTracker = null;
    function wrapImportFunction(owner, name) {
        const original = owner && owner[name];
        if (typeof original !== "function") {
            return;
        }
        owner[name] = function () {
            const promise = original.apply(this, arguments);
            if (importTracker && promise && typeof promise.then === "function") {
                const entry = { settled: false };
                entry.promise = promise.then(
                    function () { entry.settled = true; },
                    function (error) { entry.settled = true; throw error; });
                // Keep abandoned trackers quiet; waitForTrackedImports still sees the rejection.
                entry.promise.catch(function () { });
                importTracker.push(entry);
            }
            return promise;
        };
    }
    ["ImportMeshAsync", "AppendSceneAsync", "LoadAssetContainerAsync"].forEach(function (name) {
        wrapImportFunction(BABYLON, name);
    });
    ["ImportMeshAsync", "AppendAsync", "LoadAssetContainerAsync"].forEach(function (name) {
        wrapImportFunction(BABYLON.SceneLoader, name);
    });
    // Scene readiness doesn't track node material JSON loads. The instance loadAsync calls an
    // internal parse function, so it needs its own wrapper besides the static ones.
    if (BABYLON.NodeMaterial) {
        wrapImportFunction(BABYLON.NodeMaterial.prototype, "loadAsync");
        ["ParseFromFileAsync", "ParseFromSnippetAsync"].forEach(function (name) {
            wrapImportFunction(BABYLON.NodeMaterial, name);
        });
    }

    function waitForTrackedImports(test, scene) {
        const tracked = importTracker || [];
        importTracker = null;
        if (tracked.some(function (entry) { return !entry.settled; })) {
            noteWorkaround(test, "wait-for-import");
        }
        return Promise.all(tracked.map(function (entry) { return entry.promise; }))
            .then(function () { return scene; });
    }

    function failTest(done) {
        if (breakOnFail) {
            // eslint-disable-next-line no-debugger
            debugger;
        }
        done(false);
    }

    // The browser harness creates and disposes an engine for every test; this runner reuses one.
    // Release what the test left on the reused engine and globals so it cannot change later tests.
    function releaseTestState() {
        // Clearing the texture cache prevents later tests from reusing textures this test loaded.
        // Keep the engine's own placeholder textures; the engine still references them.
        const engineTextures = [engine._emptyTexture, engine._emptyCubeTexture, engine._emptyTexture3D, engine._emptyTexture2DArray];
        const cachedTextures = engine.getLoadedTexturesCache().slice();
        for (let i = cachedTextures.length - 1; i >= 0; --i) {
            if (engineTextures.indexOf(cachedTextures[i]) === -1) {
                engine._releaseTexture(cachedTextures[i]);
            }
        }

        // Each scene must load matching Draco JS/WASM modules, not reuse another scene's factory.
        BABYLON.DracoCompression.ResetDefault();
        BABYLON.DracoDecoder.ResetDefault();
        BABYLON.DracoEncoder.ResetDefault();
        BABYLON.DracoCompression.DefaultNumWorkers = dracoDefaultNumWorkers;
        BABYLON.DracoDecoder.DefaultConfiguration = Object.assign({}, dracoDecoderConfiguration);
        BABYLON.DracoEncoder.DefaultConfiguration = Object.assign({}, dracoEncoderConfiguration);
        globalThis.DracoDecoderModule = dracoDecoderModule;
        globalThis.DracoEncoderModule = dracoEncoderModule;
    }

    // Reset the reused engine between tests.
    function cleanupAfterTest(test) {
        if (restoreXhrEvents) {
            restoreXhrEvents();
        }
        if (restoreEsModuleImport) {
            restoreEsModuleImport();
        }
        if (restoreGlobalSelf) {
            restoreGlobalSelf();
        }
        if (restoreDomControls) {
            restoreDomControls();
        }
        if (restoreBasisWorker) {
            restoreBasisWorker();
        }

        if (currentScene) {
            try { currentScene.dispose(); } catch (e) { console.error(e); }
            currentScene = null;
        }

        if (!engine) {
            return;
        }

        // Async loads may leave additional scenes registered on the engine, including when a
        // failed test never assigned currentScene, so dispose them for every test.
        const strayScenes = engine.scenes.slice();
        for (let i = 0; i < strayScenes.length; ++i) {
            try { strayScenes[i].dispose(); } catch (e) { console.error(e); }
        }

        releaseTestState();

        engine.setHardwareScalingLevel(1);

        // Restore the StencilState defaults; tests that set the stencil function, mask, or
        // operations directly on the engine would otherwise leak them into later tests.
        engine.setStencilBuffer(false);
        engine.setStencilMask(0xFF);
        engine.setStencilFunction(BABYLON.Constants.ALWAYS);
        engine.setStencilFunctionReference(1);
        engine.setStencilFunctionMask(0xFF);
        engine.setStencilOperationFail(BABYLON.Constants.KEEP);
        engine.setStencilOperationDepthFail(BABYLON.Constants.KEEP);
        engine.setStencilOperationPass(BABYLON.Constants.REPLACE);
        engine.disableScissor();
        engine.useReverseDepthBuffer = false;
        engine.setDepthFunctionToLessOrEqual();

        // This is necessary because of https://github.com/BabylonJS/Babylon.js/pull/15217 so that each test starts fresh.
        engine.releaseEffects();

        // Global loader observers outlive scenes and can leak settings into later tests.
        BABYLON.SceneLoader.OnPluginActivatedObservable.clear();
    }

    let uncapturedErrorsAtTestStart = 0;
    function getUncapturedErrorCount() {
        return TestUtils.getUncapturedErrorCount ? TestUtils.getUncapturedErrorCount() : 0;
    }

    // Every completion path must stop rendering and clean up exactly once.
    function makeTestDone(outerDone, test, index) {
        let finished = false;
        let resourceStartFrameNum = null;
        let resourceFrameSubmitted = false;
        const done = function (status) {
            if (finished) {
                return;
            }
            finished = true;
            try {
                if (engine) {
                    engine.stopRenderLoop();
                }
            } catch (e) {
                console.error(e);
            }
            cleanupAfterTest(test);
            if (getUncapturedErrorCount() > uncapturedErrorsAtTestStart) {
                console.error("Test '" + test.title + "' failed (uncaptured GPU errors)");
                status = false;
            }
            recordResourceSnapshot(index, test, status, resourceStartFrameNum, resourceFrameSubmitted);
            outerDone(status);
        };
        done.markResourceFrameSubmitted = function () {
            resourceFrameSubmitted = true;
        };
        done.setResourceStartFrameNumber = function (frameNumber) {
            resourceStartFrameNum = frameNumber;
        };
        return done;
    }

    function resourceFrameNumber(stats) {
        const value = stats && stats.submittedFrameNum;
        return typeof value === "number" && isFinite(value) && value >= 0 && Math.floor(value) === value
            ? value
            : null;
    }

    function resourceStartFrameNumber() {
        if (!resourceReportName || resourceProfileUnavailableReason) {
            return null;
        }
        try {
            const stats = TestUtils.getBgfxStats();
            const frameNumber = resourceFrameNumber(stats);
            if (frameNumber !== null) {
                resourceLastObservedFrameNum = frameNumber;
                return frameNumber;
            }
            return resourceLastObservedFrameNum;
        } catch (error) {
            resourceProfileUnavailableReason = "Unable to read the starting bgfx statistics snapshot: " + (error.stack || error);
            console.warn("Resource profile: " + resourceProfileUnavailableReason);
            return null;
        }
    }

    function recordMissingResourceSnapshot(index, test, status, reason) {
        resourceMissingSnapshotCount++;
        resourceRecords.push({
            index: index,
            title: test.title || "",
            referenceImage: test.referenceImage || "",
            status: status ? "passed" : "failed",
            resources: null,
            reason: reason
        });
    }

    function recordResourceSnapshot(index, test, status, resourceStartFrameNum, resourceFrameSubmitted) {
        if (!resourceReportName || resourceProfileUnavailableReason) {
            return;
        }
        if (!resourceFrameSubmitted) {
            recordMissingResourceSnapshot(index, test, status, "the test completed before its render loop submitted a frame");
            return;
        }
        if (resourceStartFrameNum === null) {
            recordMissingResourceSnapshot(index, test, status, "no completed bgfx frame was available before the test rendered");
            return;
        }
        try {
            const stats = TestUtils.getBgfxStats();
            if (!stats || stats.ready === false) {
                recordMissingResourceSnapshot(
                    index,
                    test,
                    status,
                    "bgfx statistics were not ready after the test's final completed frame");
                return;
            }
            const submittedFrameNum = resourceFrameNumber(stats);
            if (submittedFrameNum === null) {
                recordMissingResourceSnapshot(index, test, status, "the bgfx snapshot has no valid submitted frame number");
                return;
            }
            if (submittedFrameNum <= resourceStartFrameNum) {
                recordMissingResourceSnapshot(index, test, status, "the test completed without a newer completed bgfx frame");
                return;
            }
            resourceLastObservedFrameNum = submittedFrameNum;
            if (!resourceEnvironmentStats) {
                resourceEnvironmentStats = stats;
            }
            const resources = {};
            for (let metricIndex = 0; metricIndex < RESOURCE_METRICS.length; ++metricIndex) {
                const name = RESOURCE_METRICS[metricIndex];
                const value = stats[name];
                if (typeof value === "number" || typeof value === "string") {
                    resources[name] = value;
                }
            }
            resourceRecords.push({
                index: index,
                title: test.title || "",
                referenceImage: test.referenceImage || "",
                status: status ? "passed" : "failed",
                submittedFrameNum: submittedFrameNum,
                resources: resources
            });
        } catch (error) {
            resourceProfileUnavailableReason = "Unable to read bgfx statistics: " + (error.stack || error);
            console.warn("Resource profile: " + resourceProfileUnavailableReason);
        }
    }

    function resolveResourceReportPath(path) {
        if (/^(?:[A-Za-z]:[\\/]|\/|\\\\)/.test(path)) {
            return path;
        }
        return TestUtils.getOutputDirectory() + "/" + path;
    }

    function writeResourceReport() {
        if (!resourceReportName) {
            return;
        }
        if (typeof TestUtils.writeTextFile !== "function") {
            console.warn("Resource profile: TestUtils.writeTextFile is unavailable.");
            return;
        }
        const stats = resourceEnvironmentStats || {};
        const report = {
            schemaVersion: 1,
            reportType: "validation-resources",
            generatedAtUtc: new Date().toISOString(),
            revision: opts.resourceRevision || "unknown",
            environment: {
                os: TestUtils.getPlatformName() === "Unix" ? "Linux" : TestUtils.getPlatformName(),
                graphicsApi: TestUtils.getGraphicsApiName(),
                jsEngine: TestUtils.getJavaScriptEngineName(),
                configuration: opts.resourceConfiguration || "unknown",
                renderer: stats.renderer || "unknown",
                vendorId: typeof stats.vendorId === "number" ? stats.vendorId : null,
                deviceId: typeof stats.deviceId === "number" ? stats.deviceId : null
            },
            settings: {
                validationProfile: validationProfile,
                testFilters: testFilters,
                testIndices: testIndices,
                includeExcluded: includeExcluded,
                runOnce: justOnce,
                stopOnFirstFailure: stopOnFirstFailure,
                captureFrame: cliCaptureFrame
            },
            notes: [
                "Advisory only: resource changes do not affect validation pass/fail.",
                "Each entry is the latest completed bgfx snapshot before that test is disposed.",
                "Compare reports collected with the same backend, JavaScript engine, configuration, test selection, and test order."
            ],
            unavailableReason: resourceProfileUnavailableReason || null,
            tests: resourceRecords
        };
        try {
            if (resourceMissingSnapshotCount > 0) {
                console.warn(
                    "Resource profile: " + resourceMissingSnapshotCount +
                    " test(s) have no attributed bgfx snapshot; see the report reasons.");
            }
            const reportPath = resolveResourceReportPath(resourceReportName);
            TestUtils.writeTextFile(reportPath, JSON.stringify(report, null, 2) + "\n");
            console.log("Resource profile: " + reportPath + " (" + resourceRecords.length + " tests)");
        } catch (error) {
            console.warn("Resource profile write failed: " + (error.stack || error));
        }
    }

    function logFailureDiagnostics(test) {
        const outDir = TestUtils.getOutputDirectory();
        if (test.referenceImage) {
            console.log(`  Rendered result: ${outDir}/Results/${test.referenceImage}`);
            console.log(`  Diff overlay:    ${outDir}/Errors/${test.referenceImage}`);
        }
        if (test.playgroundId) {
            console.log(`  Note: this test loads playgroundId ${test.playgroundId} from the snippet server and pulls GUI/assets/fonts over the network, so async asset/font-load timing is one possible cause of a pixel diff.`);
        }
        console.log("  Re-run in isolation; a stable pixel-difference count on repeat runs is a reason to compare the saved result/diff images (not proof timing is ruled out):");
        console.log(`    Playground --headless --once --test "${test.title || ""}" app:///Scripts/validation_native.js`);
    }

    // Per-run counters surfaced as a final summary line on exit.
    let ranCount = 0;
    let passedCount = 0;
    let failedCount = 0;
    let skippedCount = 0;
    let missingRefCount = 0;
    const failedTitles = [];
    // Native cancels framebuffer readbacks once the graphics device is lost. Later tests
    // cannot render or validate, and some wait forever, so the run stops instead.
    let readbackCanceled = false;

    // BABYLON classes exposing a static ForceGLSL, discovered lazily once.
    let forceGlslOwners;

    // Babylon.js's visualization config writes engine flags as true, 1 or "true".
    function isConfigFlagSet(value) {
        return value === true || value === 1 || value === "true";
    }

    function getExclusionReason(t) {
        if (t.onlyVisual) {
            return "onlyVisual";
        }
        if (t.excludeFromAutomaticTesting) {
            return "excludeFromAutomaticTesting" + (t.reason ? ": " + t.reason : "");
        }
        const graphicsApi = TestUtils.getGraphicsApiName();
        if (t.excludedGraphicsApis && t.excludedGraphicsApis.includes(graphicsApi)) {
            return "excludedGraphicsApis: " + graphicsApi;
        }
        if (validationProfile && t.excludedValidationProfiles && t.excludedValidationProfiles.includes(validationProfile)) {
            return "excludedValidationProfiles: " + validationProfile;
        }
        const javaScriptEngine = TestUtils.getJavaScriptEngineName();
        if (t.excludedJavaScriptEngines && t.excludedJavaScriptEngines.includes(javaScriptEngine)) {
            return "excludedJavaScriptEngines: " + javaScriptEngine;
        }
        // Entries are a platform ("Unix") or a platform/engine pair ("Android/JavaScriptCore").
        const platform = TestUtils.getPlatformName();
        const platformEngine = platform + "/" + javaScriptEngine;
        if (t.excludedPlatforms && t.excludedPlatforms.includes(platform)) {
            return "excludedPlatforms: " + platform;
        }
        if (t.excludedPlatforms && t.excludedPlatforms.includes(platformEngine)) {
            return "excludedPlatforms: " + platformEngine;
        }
        // requiredNativeCaps are NativeEngine (bgfx) caps; NativeWebGPU has no _native.Engine.
        if (t.requiredNativeCaps && !isDawn) {
            const missingCaps = t.requiredNativeCaps.filter((cap) => !_native.Engine[cap]);
            if (missingCaps.length > 0) {
                return "requiredNativeCaps: " + missingCaps.join(", ") + " not supported";
            }
        }
        return null;
    }

    function getSkipReason(t) {
        if (includeExcluded) {
            return null;
        }
        return getExclusionReason(t);
    }

    function logRunSummary() {
        console.log("Run complete. ran=" + ranCount +
            " passed=" + passedCount +
            " failed=" + failedCount +
            " missingRef=" + missingRefCount +
            " skipped=" + skippedCount);
        if (failedTitles.length > 0) {
            console.log("Failed tests (" + failedTitles.length + "):");
            for (let n = 0; n < failedTitles.length; n++) {
                console.log("  - " + failedTitles[n]);
            }
        }
    }

    function finishValidation(exitCode) {
        logRunSummary();
        writeResourceReport();
        if (engine) {
            engine.dispose();
        }
        TestUtils.exit(exitCode);
    }

    const isDawn = TestUtils.getGraphicsApiName() === "WebGPU";
    let engine;
    let useHighPrecisionMatrices = false;

    function createEngine(useLargeWorldRendering) {
        const nativeEngine = isDawn ? globalThis._playgroundWebGPUEngine : new BABYLON.NativeEngine({
            useLargeWorldRendering,
            useHighPrecisionMatrix: useHighPrecisionMatrices
        });
        if (!nativeEngine) {
            throw new Error("Playground WebGPU bootstrap did not create an engine");
        }
        if (isDawn && !!nativeEngine.getCreationOptions().useLargeWorldRendering !== useLargeWorldRendering) {
            throw new Error("The Playground WebGPU bootstrap does not support changing large-world rendering between tests");
        }
        const caps = nativeEngine.getCaps();
        caps.parallelShaderCompile = undefined;
        // Reference images come from browsers reporting 16384. GPUParticleSystem draws
        // maxTextureSize * 8 Math.random() values for its random textures, so a larger limit
        // (Vulkan reports up to 32768) changes both the GPU noise and the seeded random stream.
        const referenceMaxTextureSize = 16384;
        caps.maxTextureSize = Math.min(caps.maxTextureSize, referenceMaxTextureSize);
        if (!isDawn) {
            nativeEngine.getRenderingCanvas = function () { return window; };
            nativeEngine.getInputElement = function () { return 0; };
        }
        if (BABYLON.SceneLoader) {
            BABYLON.SceneLoader.ShowLoadingScreen = false;
        }
        nativeEngine.displayLoadingUI = function () { };
        nativeEngine.hideLoadingUI = function () { };
        if (!window.screen) {
            window.screen = {
                width: nativeEngine.getRenderWidth(),
                height: nativeEngine.getRenderHeight(),
                availWidth: nativeEngine.getRenderWidth(),
                availHeight: nativeEngine.getRenderHeight(),
                colorDepth: 24,
                pixelDepth: 24,
                orientation: { angle: 0, type: "landscape-primary" }
            };
        }
        return nativeEngine;
    }

    // Retry network failures, transient server errors, and rate limits for all scene assets.
    BABYLON.Tools.DefaultRetryStrategy = function (url, request, retryIndex) {
        const maxRetries = 5;
        if (retryIndex >= maxRetries) {
            return -1;
        }
        if (url.indexOf("file:") !== -1) {
            return -1;
        }
        if (request.status === 0 ||
            request.status === 429 ||
            (request.status >= 500 && request.status < 600)) {
            return Math.pow(2, retryIndex) * 500;
        }
        return -1;
    };

    // Preserve the window/canvas identity used by input handling.
    if (!window.style) {
        window.style = {};
    }
    if (typeof window.focus !== "function") {
        window.focus = function () { };
    }
    if (typeof window.blur !== "function") {
        window.blur = function () { };
    }
    // Dispatch through InputManager's picking paths; simulatePointer* bypasses skipPointer*Picking.
    const POINTER_INPUT_MOVE = 12;
    const domListeners = new Map();
    window.addEventListener = function (type, listener) {
        if (typeof listener !== "function") {
            return;
        }
        if (!domListeners.has(type)) {
            domListeners.set(type, []);
        }
        domListeners.get(type).push(listener);
    };
    window.removeEventListener = function (type, listener) {
        const list = domListeners.get(type);
        if (list) {
            const at = list.indexOf(listener);
            if (at !== -1) {
                list.splice(at, 1);
            }
        }
    };
    window.dispatchEvent = function (evt) {
        if (!evt) {
            return true;
        }

        if (evt.target === null || evt.target === undefined) {
            evt.target = window;
        }

        const list = domListeners.get(evt.type);
        if (list) {
            for (const listener of list.slice()) {
                listener.call(window, evt);
            }
        }

        const inputManager = currentScene && currentScene._inputManager;
        if (inputManager) {
            if (evt.button === undefined) {
                evt.button = 0;
            }
            switch (evt.type) {
                case "pointermove":
                    evt.inputIndex = POINTER_INPUT_MOVE;
                    inputManager._onPointerMove(evt);
                    break;
                case "pointerdown":
                    evt.inputIndex = evt.button + 2;
                    inputManager._onPointerDown(evt);
                    break;
                case "pointerup":
                    evt.inputIndex = evt.button + 2;
                    inputManager._onPointerUp(evt);
                    break;
                case "keydown":
                    inputManager._onKeyDown(evt);
                    break;
                case "keyup":
                    inputManager._onKeyUp(evt);
                    break;
            }
        }

        return !evt.defaultPrevented;
    };

    const canvas = window;
    globalThis.canvas = canvas;

    // Random replacement. Deterministic so reference images are reproducible.
    // Reinstalled per-test (see runTest) because some playgrounds overwrite
    // Math.random with their own closure -- e.g. "Selection outline layer with
    // instances" (#UR9706#0) does `window.Math.random = ... window.seed ...`,
    // leaving a global RNG that the harness's `seed = 1` reset can no longer
    // touch. Left in place, every later test (notably GPU particle systems,
    // whose random textures are filled from Math.random) gets shifted random
    // values and drifts across the pixel-diff threshold.
    let seed = 1;
    function seededRandom() {
        const x = Math.sin(seed++) * 10000;
        return x - Math.floor(x);
    }
    Math.random = seededRandom;

    function compare(test, renderData, referenceImage, threshold, errorRatio) {
        const referenceData = TestUtils.getImageData(referenceImage);
        if (referenceData.length != renderData.length) {
            throw new Error(`Reference data length (${referenceData.length}) must match render data length (${renderData.length})`);
        }

        const size = renderData.length;
        let differencesCount = 0;

        for (let index = 0; index < size; index += 4) {
            if (Math.abs(renderData[index] - referenceData[index]) < threshold &&
                Math.abs(renderData[index + 1] - referenceData[index + 1]) < threshold &&
                Math.abs(renderData[index + 2] - referenceData[index + 2]) < threshold) {
                continue;
            }

            if (differencesCount === 0) {
                const pixel = index / 4;
                const width = Math.round(getScreenshotSize().width);
                console.log(`First pixel off at ${index} (pixel ${pixel} @ x=${pixel % width}, y=${Math.floor(pixel / width)}): Value: (${renderData[index]}, ${renderData[index + 1]}, ${renderData[index + 2]}) - Expected: (${referenceData[index]}, ${referenceData[index + 1]}, ${referenceData[index + 2]}) `);
            }

            referenceData[index] = 255;
            referenceData[index + 1] *= 0.5;
            referenceData[index + 2] *= 0.5;
            differencesCount++;
        }

        if (differencesCount) {
            const pixelCount = size / 4;
            const diffRatio = (differencesCount * 100) / pixelCount;
            console.log(`Pixel difference: ${differencesCount} / ${pixelCount} pixels (${diffRatio.toFixed(3)}%, per-channel threshold ${threshold}); allowed errorRatio ${errorRatio}%.`);
        } else {
            console.log("No pixel difference!");
        }

        const error = (differencesCount * 100) / (size / 4) > errorRatio;

        const { width, height } = getScreenshotSize();

        if (error) {
            TestUtils.writePNG(referenceData, width, height, TestUtils.getOutputDirectory() + "/Errors/" + test.referenceImage);
        }
        if (saveResult || error) {
            TestUtils.writePNG(renderData, width, height, TestUtils.getOutputDirectory() + "/Results/" + test.referenceImage);
        }
        return error;
    }

    function saveRenderedResult(test, renderData) {
        const { width, height } = getScreenshotSize();
        TestUtils.writePNG(renderData, width, height, TestUtils.getOutputDirectory() + "/Results/" + test.referenceImage);
        return false; // no error
    }

    // Match browser screenshots: composite over the CSS canvas background, then the white page.
    const CANVAS_BACKGROUND = [173, 255, 47];

    function compositeOverCanvasBackground(data, canvasBackgroundColor) {
        let background = CANVAS_BACKGROUND;
        if (canvasBackgroundColor) {
            const rgba = _native.Canvas.parseColor(canvasBackgroundColor);
            const alpha = (rgba >>> 24) / 255;
            background = [rgba & 255, (rgba >>> 8) & 255, (rgba >>> 16) & 255]
                .map(channel => channel * alpha + 255 * (1 - alpha));
        }
        for (let index = 0; index < data.length; index += 4) {
            const alpha = data[index + 3];
            if (alpha === 255) {
                continue;
            }
            // WebGL canvases default to premultipliedAlpha, so the browser composites
            // the raw color over the background as premultiplied (source-over).
            const dst = 1 - alpha / 255;
            data[index] = Math.min(255, Math.round(data[index] + background[0] * dst));
            data[index + 1] = Math.min(255, Math.round(data[index + 1] + background[1] * dst));
            data[index + 2] = Math.min(255, Math.round(data[index + 2] + background[2] * dst));
            data[index + 3] = 255;
        }
        return data;
    }

    function hasTranslucentPixel(data) {
        for (let index = 3; index < data.length; index += 4) {
            if (data[index] !== 255) {
                return true;
            }
        }
        return false;
    }

    // Browser screenshots capture the canvas at its CSS size. For 2x supersampling, its downscale
    // matches a 2x2 box filter; higher factors use different sampling and must keep the old path.
    function getSupersampleFactor() {
        const level = engine.getHardwareScalingLevel();
        return level === 0.5 ? 2 : 1;
    }

    function getScreenshotSize() {
        if (getSupersampleFactor() > 1) {
            return { width: testWidth, height: testHeight };
        }
        return {
            width: testWidth / engine.getHardwareScalingLevel(),
            height: testHeight / engine.getHardwareScalingLevel(),
        };
    }

    function downsampleSupersampled(data) {
        const factor = getSupersampleFactor();
        if (factor === 1) {
            return data;
        }
        const srcWidth = testWidth * factor;
        const expectedLength = srcWidth * testHeight * factor * 4;
        if (data.length !== expectedLength) {
            // getScreenshotSize() already reports the downsampled size, so a mismatch can't be compared or saved.
            throw new Error(`Supersampled readback has ${data.length} bytes, expected ${expectedLength} (${srcWidth}x${testHeight * factor} RGBA)`);
        }
        const result = new Uint8Array(testWidth * testHeight * 4);
        const samples = factor * factor;
        for (let y = 0; y < testHeight; ++y) {
            for (let x = 0; x < testWidth; ++x) {
                const dst = (y * testWidth + x) * 4;
                for (let c = 0; c < 4; ++c) {
                    let sum = 0;
                    for (let sy = 0; sy < factor; ++sy) {
                        let src = ((y * factor + sy) * srcWidth + x * factor) * 4 + c;
                        for (let sx = 0; sx < factor; ++sx, src += 4) {
                            sum += data[src];
                        }
                    }
                    result[dst + c] = Math.round(sum / samples);
                }
            }
        }
        return result;
    }

    function evaluateScreenshot(test, screenshot, referenceImage, done, compareFunction) {
        let testRes = true;

        // Readback is premultiplied, so averaging before compositing matches the browser.
        try {
            screenshot = downsampleSupersampled(screenshot);
        } catch (e) {
            console.error("Test '" + (test.title || "(unnamed)") + "': " + e.message);
            failTest(done);
            return;
        }

        // opaque-clear-alpha: the browser always composites; skip it when the scene clears opaque
        // (FrameGraph may copy transparent attachments regardless of scene.clearColor).
        const opaqueClear = !test.canvasBackgroundColor && currentScene && !currentScene.frameGraph &&
            !(currentScene.clearColor && currentScene.clearColor.a < 1);
        if (opaqueClear && hasWorkaround(test, "opaque-clear-alpha")) {
            if (hasTranslucentPixel(screenshot)) {
                noteWorkaround(test, "opaque-clear-alpha");
            }
        } else {
            compositeOverCanvasBackground(screenshot, test.canvasBackgroundColor);
        }

        if (!test.onlyVisual) {

            // Historical baseline; lower per-test exceptions as rendering fixes reach this target.
            const defaultErrorRatio = 2.5;

            if (compareFunction(test, screenshot, referenceImage, test.threshold || 25, test.errorRatio || defaultErrorRatio)) {
                testRes = false;
                console.log("Test '" + (test.title || "(unnamed)") + "' failed (pixel comparison)");
                logFailureDiagnostics(test);
            } else if (getUncapturedErrorCount() > uncapturedErrorsAtTestStart) {
                testRes = false;
            } else {
                testRes = true;
                console.log("Test '" + (test.title || "(unnamed)") + "' validated");
            }
        }

        // Inter-test cleanup + once-only guard live in makeTestDone (see runTest).
        done(testRes);
    }

    function evaluate(test, referenceImage, done, compareFunction) {
        TestUtils.getFrameBufferData(function (screenshot) {
            evaluateScreenshot(test, screenshot, referenceImage, done, compareFunction);
        }, function (error) {
            console.error(error);
            failTest(done);
        });
    }

    function areSceneResourcesReady(scene) {
        const guiReady = scene.textures.every(function (texture) {
            return typeof texture.guiIsReady !== "function" || texture.guiIsReady();
        });
        const spritesReady = !scene.spritesEnabled || !scene.spriteManagers || scene.spriteManagers.every(function (manager) {
            return manager.isReady();
        });
        return guiReady && spritesReady;
    }

    function isSceneConverged(scene) {
        const engine = scene.getEngine();
        const previousRenderPassId = engine.currentRenderPassId;
        try {
            if (!scene.isReady()) {
                return false;
            }
            if (!areSceneResourcesReady(scene)) {
                return false;
            }

            // Hot-swapping materials may report ready while their replacement effect is
            // still compiling. Inspect the camera's draw wrappers, not an unused pass.
            const cameraRenderPassId = scene.activeCamera && scene.activeCamera.renderPassId;
            engine.currentRenderPassId = cameraRenderPassId === null || cameraRenderPassId === undefined
                ? previousRenderPassId
                : cameraRenderPassId;
            for (let i = 0; i < scene.meshes.length; i++) {
                const mesh = scene.meshes[i];
                if (!mesh.isEnabled() || !mesh.subMeshes || mesh.subMeshes.length === 0) {
                    continue;
                }
                for (let j = 0; j < mesh.subMeshes.length; j++) {
                    const subMesh = mesh.subMeshes[j];
                    const defines = subMesh.materialDefines;
                    if (defines && defines.isDirty) {
                        return false;
                    }
                    const effect = subMesh.effect;
                    if (effect && !effect.isReady()) {
                        return false;
                    }
                }
            }
        } finally {
            engine.currentRenderPassId = previousRenderPassId;
        }
        return true;
    }

    // Used by wait-for-transmission-helper. The helper puts every mesh that has a material in its
    // opaque or transparent cache once classified; the opaque cache is the opaque render target's
    // render list.
    function areTransmissionMeshesClassified(scene) {
        const helper = scene._transmissionHelper;
        if (!helper || !helper._opaqueMeshesCache || !helper._transparentMeshesCache) {
            return true;
        }
        for (let i = 0; i < scene.meshes.length; i++) {
            const mesh = scene.meshes[i];
            if (mesh.material &&
                helper._opaqueMeshesCache.indexOf(mesh) === -1 &&
                helper._transparentMeshesCache.indexOf(mesh) === -1) {
                return false;
            }
        }
        return true;
    }

    function getConvergenceScenes(scene) {
        const scenes = [scene];
        const virtualScenes = scene.getEngine()._virtualScenes;
        for (let i = 0; i < virtualScenes.length; i++) {
            const virtualScene = virtualScenes[i];
            const utilityLayerOwner = utilityLayerOwners.get(virtualScene);
            // Non-utility virtual scenes can still be associated through a shared camera.
            const sharesCamera = utilityLayerOwner === undefined &&
                virtualScene.activeCamera &&
                virtualScene.activeCamera.getScene() === scene;
            if (virtualScene !== scene && (utilityLayerOwner === scene || sharesCamera)) {
                scenes.push(virtualScene);
            }
        }
        return scenes;
    }

    function processCurrentScene(test, renderImage, done, compareFunction) {
        currentScene.useConstantAnimationDeltaTime = true;
        // Capture options must not shift the pixel-comparison frame.
        const compareFrame = test.renderCount || 1;
        // CLI capture overrides the legacy per-test capture flag.
        const captureFrame = cliCaptureFrame > 0
            ? cliCaptureFrame
            : (test.capture ? compareFrame : 0);
        // Allow RenderDoc to finalize after the capture frame.
        const stopFrame = captureFrame > 0
            ? Math.max(compareFrame, captureFrame + POST_CAPTURE_FRAMES)
            : compareFrame;

        let frameIndex = 0;
        let stopped = false;
        let pendingScreenshot = null;
        let evaluated = false;
        let convergenceTicks = 0;
        let readinessScenes = [];
        let readyScenes = [];
        let readinessReconcileTimer = null;
        let readinessTimeoutTimer = null;
        let waitingForReadiness = true;
        const waitForReadiness = hasWorkaround(test, "wait-for-readiness");
        // Without wait-for-readiness, match the browser: main-scene executeWhenReady only.
        const getReadinessScenes = waitForReadiness
            ? getConvergenceScenes
            : function (scene) { return [scene]; };
        const primeEffectLayers = hasWorkaround(test, "prime-effect-layers");
        const waitForAreaLightLtc = hasWorkaround(test, "wait-for-area-light-ltc");
        let areaLightLtcWaitStart = 0;
        const waitForTransmissionHelper = hasWorkaround(test, "wait-for-transmission-helper");
        let transmissionHelperWaitStart = 0;
        // Effect-layer RTTs need one submitted frame before composition, even with renderCount=1.
        let effectLayerPrimed = false;

        const runEvaluation = function (screenshot) {
            if (evaluated) {
                return;
            }
            evaluated = true;
            evaluateScreenshot(test, screenshot, renderImage, done, compareFunction);
        };

        const stopReadinessWait = function () {
            waitingForReadiness = false;
            if (readinessReconcileTimer !== null) {
                clearTimeout(readinessReconcileTimer);
                readinessReconcileTimer = null;
            }
            if (readinessTimeoutTimer !== null) {
                clearTimeout(readinessTimeoutTimer);
                readinessTimeoutTimer = null;
            }
            readinessScenes.length = 0;
            readyScenes.length = 0;
        };

        const failInitialReadiness = function () {
            if (stopped) {
                return;
            }
            stopped = true;
            evaluated = true;
            stopReadinessWait();
            console.error("Scene '" + (test.title || "?") + "' did not become ready within " +
                (INITIAL_READINESS_TIMEOUT_MS / 1000) + "s.");
            failTest(done);
        };

        const startRendering = function () {
            if (stopped) {
                return;
            }
            stopReadinessWait();
            if (currentScene.activeCamera && currentScene.activeCamera.useAutoRotationBehavior) {
                currentScene.activeCamera.useAutoRotationBehavior = false;
            }
            engine.runRenderLoop(function () {
                try {
                    if (stopped) {
                        return;
                    }
                    // Recompute because utility layers can be attached or disposed while
                    // convergence is pending, updating the engine's virtual-scene list.
                    const convergenceScenes = waitForReadiness ? getConvergenceScenes(currentScene) : [];
                    if (!convergenceScenes.every(isSceneConverged)) {
                        noteWorkaround(test, "wait-for-readiness");
                        if (convergenceTicks >= MAX_CONVERGENCE_TICKS) {
                            stopped = true;
                            evaluated = true;
                            console.error("Scene '" + (test.title || "?") + "' did not converge within " +
                                MAX_CONVERGENCE_TICKS + " render-loop ticks (scene, material, or GUI readiness).");
                            failTest(done);
                            return;
                        }
                        convergenceTicks++;
                        // Refresh material readiness without rendering extra animation/particle frames.
                        for (let i = 0; i < convergenceScenes.length; i++) {
                            convergenceScenes[i].incrementRenderId();
                        }
                        return;
                    }

                    const ltcTextures = currentScene._ltcTextures;
                    if (waitForAreaLightLtc && frameIndex === 0 && ltcTextures &&
                        !(ltcTextures.LTC1.isReady() && ltcTextures.LTC2.isReady())) {
                        if (!areaLightLtcWaitStart) {
                            areaLightLtcWaitStart = Date.now();
                            noteWorkaround(test, "wait-for-area-light-ltc");
                        }
                        if (Date.now() - areaLightLtcWaitStart >= AREA_LIGHT_LTC_TIMEOUT_MS) {
                            stopped = true;
                            evaluated = true;
                            console.error("Scene '" + (test.title || "?") + "' area-light LTC textures did not become ready within " +
                                AREA_LIGHT_LTC_TIMEOUT_MS + " ms.");
                            failTest(done);
                            return;
                        }
                        return;
                    }

                    if (waitForTransmissionHelper && frameIndex === 0 && !areTransmissionMeshesClassified(currentScene)) {
                        if (!transmissionHelperWaitStart) {
                            transmissionHelperWaitStart = Date.now();
                            noteWorkaround(test, "wait-for-transmission-helper");
                        }
                        if (Date.now() - transmissionHelperWaitStart >= TRANSMISSION_HELPER_TIMEOUT_MS) {
                            stopped = true;
                            evaluated = true;
                            console.error("Scene '" + (test.title || "?") + "' transmission helper did not classify all meshes within " +
                                TRANSMISSION_HELPER_TIMEOUT_MS + " ms.");
                            failTest(done);
                            return;
                        }
                        return;
                    }

                    if (primeEffectLayers && !effectLayerPrimed && currentScene.effectLayers && currentScene.effectLayers.length > 0) {
                        effectLayerPrimed = true;
                        noteWorkaround(test, "prime-effect-layers");
                        currentScene.render();
                        done.markResourceFrameSubmitted();
                        return;
                    }

                    frameIndex++;

                    if (captureFrame > 0 && frameIndex === captureFrame && TestUtils.captureNextFrame) {
                        TestUtils.captureNextFrame();
                    }

                    currentScene.render();
                    done.markResourceFrameSubmitted();

                    if (frameIndex === compareFrame) {
                        // Queue the framebuffer readback. The callback runs
                        // asynchronously; safe to dispose the scene from it
                        // but only after stopRenderLoop() has been called.
                        TestUtils.getFrameBufferData(function (data) {
                            if (stopped) {
                                runEvaluation(data);
                            } else {
                                pendingScreenshot = data;
                            }
                        }, function (error) {
                            evaluated = true;
                            stopped = true;
                            pendingScreenshot = null;
                            if (/cancel|lost/i.test(String(error && error.message))) {
                                readbackCanceled = true;
                            }
                            console.error(error);
                            failTest(done);
                        });
                    }

                    if (frameIndex >= stopFrame && !stopped) {
                        stopped = true;
                        engine.stopRenderLoop();
                        if (pendingScreenshot !== null) {
                            // Defer dispose to next tick so it runs outside
                            // this runRenderLoop iteration.
                            const data = pendingScreenshot;
                            pendingScreenshot = null;
                            setTimeout(function () { runEvaluation(data); }, 0);
                        }
                    }
                }
                catch (e) {
                    stopped = true;
                    evaluated = true;
                    console.error(e);
                    failTest(done);
                }
            });
        };

        // Resource loading belongs to the initial readiness budget, including
        // utility-scene models/textures; it must not consume convergence ticks.
        const reconcileReadinessScenes = function () {
            if (stopped || !waitingForReadiness) {
                return;
            }
            try {
                if (readinessReconcileTimer !== null) {
                    clearTimeout(readinessReconcileTimer);
                    readinessReconcileTimer = null;
                }

                const scenes = getReadinessScenes(currentScene);
                const newScenes = [];
                for (let i = 0; i < scenes.length; i++) {
                    if (readinessScenes.indexOf(scenes[i]) === -1) {
                        newScenes.push(scenes[i]);
                    }
                }
                const retainedReadyScenes = [];
                for (let i = 0; i < readyScenes.length; i++) {
                    if (scenes.indexOf(readyScenes[i]) !== -1) {
                        retainedReadyScenes.push(readyScenes[i]);
                    }
                }
                readinessScenes = scenes;
                readyScenes = retainedReadyScenes;

                for (let i = 0; i < newScenes.length; i++) {
                    const scene = newScenes[i];
                    if (engine.isWebGPU && BABYLON.DynamicTexture) {
                        for (let j = 0; j < scene.textures.length; j++) {
                            const texture = scene.textures[j];
                            // WebGPU canvas textures need an actual initial upload before
                            // material readiness can succeed and start GUI rendering.
                            if (texture instanceof BABYLON.DynamicTexture && !texture.isReady()) {
                                texture.update();
                            }
                        }
                    }
                    // Scene.executeWhenReady drops its callbacks on timeout or disposal.
                    // Keep a runner-owned deadline and reconcile virtual-scene membership
                    // independently so removed scenes cannot strand this wait.
                    scene.onReadyTimeoutDuration = INITIAL_READINESS_TIMEOUT_MS;
                    scene.onReadyTimeoutObservable.addOnce(function () {
                        if (!waitingForReadiness || readinessScenes.indexOf(scene) === -1) {
                            return;
                        }
                        reconcileReadinessScenes();
                        if (waitingForReadiness &&
                            readinessScenes.indexOf(scene) !== -1 &&
                            readyScenes.indexOf(scene) === -1) {
                            failInitialReadiness();
                        }
                    });
                    scene.executeWhenReady(function () {
                        if (!waitingForReadiness || readinessScenes.indexOf(scene) === -1) {
                            return;
                        }
                        if (readyScenes.indexOf(scene) === -1) {
                            readyScenes.push(scene);
                        }
                        reconcileReadinessScenes();
                    }, true);
                    if (!waitingForReadiness) {
                        return;
                    }
                }

                let allReady = readinessScenes.length > 0;
                for (let i = 0; i < readinessScenes.length; i++) {
                    // GUI images and packed sprite metadata are not included in Scene.executeWhenReady.
                    if (readyScenes.indexOf(readinessScenes[i]) === -1 ||
                        (waitForReadiness && !areSceneResourcesReady(readinessScenes[i]))) {
                        allReady = false;
                        break;
                    }
                }
                if (!allReady && readyScenes.indexOf(currentScene) !== -1) {
                    // The browser would have started rendering here.
                    noteWorkaround(test, "wait-for-readiness");
                }
                if (allReady) {
                    startRendering();
                } else if (readinessReconcileTimer === null) {
                    readinessReconcileTimer = setTimeout(function () {
                        readinessReconcileTimer = null;
                        reconcileReadinessScenes();
                    }, READINESS_RECONCILE_INTERVAL_MS);
                }
            }
            catch (e) {
                stopped = true;
                evaluated = true;
                stopReadinessWait();
                console.error(e);
                failTest(done);
            }
        };

        readinessTimeoutTimer = setTimeout(failInitialReadiness, INITIAL_READINESS_TIMEOUT_MS);
        reconcileReadinessScenes();
        return function () {
            stopped = true;
            evaluated = true;
            pendingScreenshot = null;
            stopReadinessWait();
        };
    }

    function loadPlayground(test, done, referenceImage, compareFunction) {
        const outerDone = done;
        const testEngine = engine;
        let finished = false;
        let shaderFailure;
        let failureTimeoutId;
        let rejectSceneCreation;
        let stopSceneProcessing;
        const effectErrorObserver = testEngine.onEffectErrorObservable.add(function (event) {
            if (finished || shaderFailure || event.effect.isDisposed || !event.effect.allFallbacksProcessed() || event.effect.isReady()) {
                return;
            }
            shaderFailure = new Error("Shader compilation failed for '" + test.title + "': " + event.errors);
            console.error(shaderFailure.message);
            // Scene/effect disposal must run outside the compiler's notification stack.
            failureTimeoutId = setTimeout(function () {
                if (rejectSceneCreation) {
                    rejectSceneCreation(shaderFailure);
                } else {
                    failTest(done);
                }
            }, 0);
        });
        done = function (status) {
            if (finished) {
                return;
            }
            finished = true;
            testEngine.onEffectErrorObservable.remove(effectErrorObserver);
            clearTimeout(failureTimeoutId);
            if (stopSceneProcessing) {
                stopSceneProcessing();
            }
            outerDone(shaderFailure ? false : status);
        };
        done.markResourceFrameSubmitted = outerDone.markResourceFrameSubmitted;

        if (test.sceneFolder) {
            BABYLON.SceneLoader.Load(config.root + test.sceneFolder, test.sceneFilename, engine, function (newScene) {
                if (finished) {
                    if (!newScene.isDisposed) {
                        newScene.dispose();
                    }
                    return;
                }
                currentScene = newScene;
                stopSceneProcessing = processCurrentScene(test, referenceImage, done, compareFunction);
            },
                null,
                function (loadedScene, msg) {
                    console.error(msg);
                    failTest(done);
                });
        }
        else if (test.playgroundId) {
            if (test.playgroundId[0] !== "#" || test.playgroundId.indexOf("#", 1) === -1) {
                test.playgroundId += "#0";
            }

            const snippetUrl = "https://snippet.babylonjs.com";
            const pgRoot = "https://playground.babylonjs.com";

            const loadPG = function () {
                const url = snippetUrl + test.playgroundId.replace(/#/g, "/");
                BABYLON.Tools.LoadFile(
                    url,
                    function (responseText) {
                        if (finished) {
                            return;
                        }
                        try {
                            const snippet = JSON.parse(responseText);
                            let code = JSON.parse(snippet.jsonPayload).code.toString();

                            // Check if this is a v2 manifest and extract the entry file's code
                            // TODO: Handle multi-file playgrounds
                            try {
                                const manifestPayload = JSON.parse(code);
                                if (manifestPayload.v === 2) {
                                    code = manifestPayload.files[manifestPayload.entry]
                                        .replace(/export +default +/g, "")
                                        .replace(/export +/g, "");
                                }
                            } catch (e) {
                                // Not a manifest, proceed as usual
                            }

                            code = code
                                .replace(/"\/textures\//g, '"' + pgRoot + "/textures/")
                                .replace(/'\/textures\//g, "'" + pgRoot + "/textures/")
                                .replace(/"textures\//g, '"' + pgRoot + "/textures/")
                                .replace(/'textures\//g, "'" + pgRoot + "/textures/")
                                .replace(/\/scenes\//g, pgRoot + "/scenes/")
                                .replace(/"scenes\//g, '"' + pgRoot + "/scenes/")
                                .replace(/'scenes\//g, "'" + pgRoot + "/scenes/")
                                .replace(/"\.\.\/\.\.https/g, '"' + "https")
                                .replace("http://", "https://");

                            if (test.replace) {
                                const split = test.replace.split(",");
                                for (let i = 0; i < split.length; i += 2) {
                                    const source = split[i].trim();
                                    const destination = split[i + 1].trim();
                                    code = code.replace(source, destination);
                                }
                            }

                            const pgCode = code + "\r\ncreateScene(engine)";
                            // Leave the native XHR callback stack before constructing deep scenes.
                            setTimeout(async function () {
                                if (finished) {
                                    return;
                                }
                                try {
                                    if (test.requiresHavok) {
                                        await initializeHavokAsync();
                                        if (finished) {
                                            return;
                                        }
                                    }

                                    importTracker = hasWorkaround(test, "wait-for-import") ? [] : null;
                                    if (hasWorkaround(test, "xhr-events")) {
                                        installXhrEvents(test);
                                    }
                                    if (hasWorkaround(test, "es-module-import")) {
                                        installEsModuleImport(test);
                                    }
                                    if (hasWorkaround(test, "global-self")) {
                                        installGlobalSelf(test);
                                    }
                                    if (hasWorkaround(test, "dom-controls")) {
                                        installDomControls(test);
                                    }
                                    if (hasWorkaround(test, "basis-worker")) {
                                        installBasisWorker(test);
                                    }
                                    let createdScene = evalExample(test, pgCode);
                                    if (importTracker) {
                                        createdScene = Promise.resolve(createdScene).then(function (scene) {
                                            return waitForTrackedImports(test, scene);
                                        });
                                    }

                                    if (createdScene && createdScene.then) {
                                        // Bound async creation before scene readiness begins; native blocking needs an external timeout.
                                        const createSceneTimeoutMs = CREATE_SCENE_TIMEOUT_MS;
                                        let createSceneTimeoutId;
                                        try {
                                            createdScene = await Promise.race([
                                                Promise.resolve(createdScene).then(function (scene) {
                                                    if (finished && scene && !scene.isDisposed) {
                                                        scene.dispose();
                                                    }
                                                    return scene;
                                                }),
                                                new Promise(function (resolve, reject) {
                                                    rejectSceneCreation = reject;
                                                    createSceneTimeoutId = setTimeout(function () {
                                                        reject(new Error("createScene promise for " + test.playgroundId +
                                                            " did not resolve within " + (createSceneTimeoutMs / 1000) + "s."));
                                                    }, createSceneTimeoutMs);
                                                })
                                            ]);
                                        }
                                        finally {
                                            clearTimeout(createSceneTimeoutId);
                                            rejectSceneCreation = undefined;
                                        }
                                    } else {
                                        currentScene = createdScene;
                                    }

                                    if (finished) {
                                        return;
                                    }
                                    currentScene = createdScene;
                                    stopSceneProcessing = processCurrentScene(test, referenceImage, done, compareFunction);
                                }
                                catch (e) {
                                    console.error("Failed to evaluate playground snippet " + test.playgroundId + ": " + e);
                                    failTest(done);
                                }
                            }, 0);
                        }
                        catch (e) {
                            console.error("Failed to evaluate playground snippet " + test.playgroundId + ": " + e);
                            failTest(done);
                        }
                    },
                    undefined,  // onProgress
                    undefined,  // database
                    false,      // useArrayBuffer (snippet response is JSON text)
                    function (request, exception) {
                        const status = request ? (request.status + " " + request.statusText) : "no response";
                        console.error("Failed to load playground snippet " + test.playgroundId + " after retries: " + status);
                        if (exception) {
                            console.error(exception);
                        }
                        failTest(done);
                    }
                );
            }
            loadPG();
        } else {
            // Fix references
            if (test.specificRoot) {
                BABYLON.Tools.BaseUrl = config.root + test.specificRoot;
            }

            const request = new XMLHttpRequest();
            request.open('GET', config.root + test.scriptToRun, true);

            // Babylon Native's XMLHttpRequest polyfill only dispatches to
            // addEventListener; assigning the DOM on<event> properties silently
            // does nothing and the load hangs forever.
            let handled = false;
            request.addEventListener('readystatechange', function () {
                if (request.readyState === 4) {
                    if (finished) {
                        return;
                    }
                    try {
                        if (handled) {
                            return;
                        }
                        handled = true;

                        // The polyfill sets readyState=4 before raising 'error',
                        // so a failed fetch reaches here first.
                        if (request.status < 200 || request.status >= 300) {
                            console.error("Failed to load " + test.scriptToRun + ": status " + request.status);
                            failTest(done);
                            return;
                        }

                        let scriptToRun = request.responseText.replace(/..\/..\/assets\//g, config.root + "/Assets/");
                        scriptToRun = scriptToRun.replace(/..\/..\/Assets\//g, config.root + "/Assets/");
                        scriptToRun = scriptToRun.replace(/\/assets\//g, config.root + "/Assets/");

                        if (test.replace) {
                            const split = test.replace.split(",");
                            for (let i = 0; i < split.length; i += 2) {
                                const source = split[i].trim();
                                const destination = split[i + 1].trim();
                                scriptToRun = scriptToRun.replace(source, destination);
                            }
                        }

                        if (test.replaceUrl) {
                            const split = test.replaceUrl.split(",");
                            for (let i = 0; i < split.length; i++) {
                                const source = split[i].trim();
                                const regex = new RegExp(source, "g");
                                scriptToRun = scriptToRun.replace(regex, config.root + test.rootPath + source);
                            }
                        }

                        const scriptCode = scriptToRun + test.functionToCall + "(engine)";
                        // Leave the native XHR callback stack before constructing deep scenes.
                        setTimeout(function () {
                            if (finished) {
                                return;
                            }
                            try {
                                currentScene = evalExample(test, scriptCode);
                                stopSceneProcessing = processCurrentScene(test, referenceImage, done, compareFunction);
                            }
                            catch (e) {
                                console.error(e);
                                failTest(done);
                            }
                        }, 0);
                    }
                    catch (e) {
                        console.error(e);
                        failTest(done);
                    }
                }
            });
            request.addEventListener('error', function () {
                if (handled) {
                    return;
                }
                handled = true;
                console.error("Network error during test load.");
                failTest(done);
            });

            request.send(null);
        }
    }
    function runTest(index, outerDone) {
        const test = config.tests[index];
        uncapturedErrorsAtTestStart = getUncapturedErrorCount();
        const done = makeTestDone(outerDone, test, index);
        appliedWorkarounds = [];
        if (index >= config.tests.length) {
            done(false);
            return;
        }

        const testInfo = "Running " + test.title;
        console.log(testInfo);
        TestUtils.setTitle(testInfo);

        try {
            const useLargeWorldRendering = !!test.useLargeWorldRendering;
            if (!engine || !!engine.getCreationOptions().useLargeWorldRendering !== useLargeWorldRendering) {
                if (engine && !isDawn) {
                    engine.dispose();
                    engine = undefined;
                    globalThis.engine = undefined;
                }
                engine = createEngine(useLargeWorldRendering);
                globalThis.engine = engine;
            }
        } catch (e) {
            console.error(e);
            failTest(done);
            return;
        }
        done.setResourceStartFrameNumber(resourceStartFrameNumber());

        seed = 1;
        Math.random = seededRandom;

        // Restore per-test isolation for global Babylon loader state. Some
        // playgrounds add a BABYLON.SceneLoader.OnPluginActivatedObservable
        // observer and never remove it -- e.g. "Yeti" (#QATUCH#32) forces the
        // glTF loader's animationStartMode to ALL. Left in place, every later
        // glTF scene auto-plays EVERY animation group instead of just the first,
        // blending all animations and rendering the wrong animated pose (this is
        // why "GLTF Serializer Skinning and Animation" failed only when a prior
        // test leaked such an observer). Clearing here drops leaked observers; a
        // test's own observer is (re)added later in its own createScene.
        if (BABYLON.SceneLoader && BABYLON.SceneLoader.OnPluginActivatedObservable) {
            BABYLON.SceneLoader.OnPluginActivatedObservable.clear();
        }

        // Reset global engine flags that some playgrounds set and never restore.
        // e.g. "Reverse depth buffer and shadows" (#WL4Q8J#20) and the CSM variant
        // set engine.useReverseDepthBuffer = true; left on, every later test renders
        // with a reversed depth test and depth-sensitive tests fail (e.g. "Sample
        // depth texture" rendered black). A test that needs it re-enables it in its
        // own createScene, or sets useReverseDepthBuffer in config.json the way
        // Babylon.js's visualization tests do.
        if (typeof engine.useReverseDepthBuffer !== "undefined") {
            engine.useReverseDepthBuffer = isConfigFlagSet(test.useReverseDepthBuffer);
        }

        // WebGPU compatibility mode, set per test like Babylon.js's visualization
        // tests (useNonCompatibilityMode) so one test can't leak it into the next.
        if (engine.isWebGPU && typeof engine.compatibilityMode !== "undefined") {
            engine.compatibilityMode = !isConfigFlagSet(test.useNonCompatibilityMode);
        }

        // Reset snapshot rendering. "FAST snapshot CPU particles" (#AW6Q7E#0)
        // uses BABYLON.SnapshotRenderingHelper.enableSnapshotRendering(), which
        // sets engine.snapshotRendering = true. Snapshot mode caches the render
        // command buffer, so every later test replays the snapshot's draws
        // instead of its own -- GPU particle systems in particular then render
        // stale/shifted output and drift across the pixel-diff threshold. A test
        // that needs snapshot mode re-enables it in its own createScene.
        if (typeof engine.snapshotRendering !== "undefined") {
            engine.snapshotRendering = false;
        }

        // Reset the per-class ForceGLSL statics. "Test code inlining" (#YG3BBF#51)
        // sets BABYLON.PBRBaseMaterial.ForceGLSL = true and never restores it. On
        // bgfx that is a no-op (GLSL is the only path), but on WebGPU it pushes
        // every later PBR material onto the GLSL transpiler, which then rejects
        // shader includes that rely on the WGSL path -- the Atmosphere scenes fail
        // to compile ("unexpected SAMPLER2D") and never become ready. Collect the
        // classes once, then restore the default before each test; a test that
        // wants GLSL sets it again in its own createScene.
        if (forceGlslOwners === undefined) {
            forceGlslOwners = [];
            for (const key of Object.keys(BABYLON)) {
                let value;
                try {
                    value = BABYLON[key];
                } catch (e) {
                    continue;
                }
                if ((typeof value === "function" || (value && typeof value === "object")) &&
                    Object.getOwnPropertyDescriptor(value, "ForceGLSL")) {
                    forceGlslOwners.push(value);
                }
            }
        }
        for (const owner of forceGlslOwners) {
            try {
                owner.ForceGLSL = false;
            } catch (e) {
                // Read-only on some classes; nothing to restore in that case.
            }
        }

        if (generateReferences) {
            loadPlayground(test, done, undefined, saveRenderedResult);
        } else {
            // Pixel comparisons require a catalog reference before loading the scene.
            if (!test.onlyVisual && !test.referenceImage) {
                console.error("MISSING_REFERENCE_IMAGE: Test '" + (test.title || "(unnamed)") +
                    "' has no 'referenceImage' field in config.json - cannot run pixel comparison.");
                missingRefCount++;
                failTest(done);
                return;
            }

            // run test and image comparison
            const url = "app:///ReferenceImages/" + test.referenceImage;

            const onLoadFileError = function (request, exception) {
                // Keep the diagnostic tag used by CI.
                console.error("MISSING_REFERENCE_IMAGE: Test '" + (test.title || "(unnamed)") +
                    "' failed to load reference at " + url + ". " +
                    (exception ? exception : "(no exception details)"));
                missingRefCount++;
                failTest(done);
            };

            const onload = function (data, responseURL) {
                if (typeof (data) === "string") {
                    throw new Error("Decode Image from string data not yet implemented.");
                }

                const referenceImage = TestUtils.decodeImage(data);
                loadPlayground(test, done, referenceImage, compare);
            };

            BABYLON.Tools.LoadFile(url, onload, undefined, undefined, /*useArrayBuffer*/true, onLoadFileError);
        }
    }

    // Only define no-op DOM stubs if the host hasn't already provided functional
    // ones. The NativeWebGPU (WebGPU) backend installs a real 2D canvas + document
    // (needed for WebGPU texture upload); the bgfx backend provides neither, so
    // these fallbacks apply there.
    if (typeof OffscreenCanvas === "undefined") {
        OffscreenCanvas = function (width, height) {
            return {
                width: width
                , height: height
                , getContext: function (type) {
                    return {
                        fillRect: function (x, y, w, h) { }
                        , measureText: function (text) { return 8; }
                        , fillText: function (text, x, y) { }
                    };
                }
            };
        }
    }

    // Expose the native Canvas Image under its DOM name.
    if (typeof globalThis.Image === "undefined" && typeof _native !== "undefined" && _native.Image) {
        globalThis.Image = _native.Image;
    }

    if (typeof globalThis.KeyboardEvent === "undefined") {
        // InputManager only needs keyboard-event state, not a DOM event implementation.
        globalThis.KeyboardEvent = function (type, init) {
            this.type = type;
            for (const key in (init || {})) {
                this[key] = init[key];
            }
            if (this.key === undefined) { this.key = ""; }
            if (this.code === undefined) { this.code = ""; }
            if (this.keyCode === undefined) { this.keyCode = 0; }
            if (this.ctrlKey === undefined) { this.ctrlKey = false; }
            if (this.altKey === undefined) { this.altKey = false; }
            if (this.shiftKey === undefined) { this.shiftKey = false; }
            if (this.metaKey === undefined) { this.metaKey = false; }
            if (this.repeat === undefined) { this.repeat = false; }
            this.target = null;
            this.defaultPrevented = false;
            this.preventDefault = function () { this.defaultPrevented = true; };
            this.stopPropagation = function () { };
            this.stopImmediatePropagation = function () { };
        };
    }

    // InputManager only needs pointer-event state, not a DOM event implementation.
    if (typeof globalThis.PointerEvent === "undefined") {
        globalThis.PointerEvent = function (type, init) {
            this.type = type;
            for (const key in (init || {})) {
                this[key] = init[key];
            }
            if (this.pointerId === undefined) { this.pointerId = 1; }
            if (this.pointerType === undefined) { this.pointerType = "mouse"; }
            if (this.button === undefined) { this.button = 0; }
            if (this.buttons === undefined) { this.buttons = 0; }
            if (this.clientX === undefined) { this.clientX = 0; }
            if (this.clientY === undefined) { this.clientY = 0; }
            if (this.movementX === undefined) { this.movementX = 0; }
            if (this.movementY === undefined) { this.movementY = 0; }
            this.target = null;
            this.defaultPrevented = false;
            this.preventDefault = function () { this.defaultPrevented = true; };
            this.stopPropagation = function () { };
        };
    }

    if (typeof document === "undefined") {
        document = {
            createElement: function (type) {
                if (type === "canvas") {
                    return engine.createCanvas(64, 64);
                }
                return {};
            },
            removeEventListener: function () { }
        };
    }

    const xhr = new XMLHttpRequest();
    xhr.open("GET", "app:///Scripts/config.json", true);

    xhr.addEventListener("readystatechange", function () {
        if (xhr.status === 200) {
            config = JSON.parse(xhr.responseText);

            const workaroundErrors = validateWorkarounds(config.tests);
            if (workaroundErrors.length > 0) {
                for (let i = 0; i < workaroundErrors.length; ++i) {
                    console.error("config.json: " + workaroundErrors[i]);
                }
                console.error("Known workarounds: " + Object.keys(WORKAROUNDS).join(", "));
                TestUtils.exit(1);
                return;
            }

            if (listTests) {
                // TSV exclusions reflect the catalog, regardless of --include-excluded.
                for (let i = 0; i < config.tests.length; ++i) {
                    const t = config.tests[i];
                    const reason = getExclusionReason(t) || "";
                    const workarounds = Array.isArray(t.workarounds) ? t.workarounds.join(",") : "";
                    console.log(i + "\t" + (t.title || "") + "\t" + (t.referenceImage || "") + "\t" + reason + "\t" + workarounds);
                }
                TestUtils.exit(0);
                return;
            }

            const runnableTests = config.tests.filter((test, index) => shouldRunTest(test, index) && getSkipReason(test) === null);
            const selectedTests = justOnce ? runnableTests.slice(0, 1) : runnableTests;
            // Precision is global, and cached matrices can only be promoted before the first engine.
            useHighPrecisionMatrices = selectedTests.some(test => test.useLargeWorldRendering || test.useHighPrecisionMatrix);

            // Run tests
            const recursiveRunTest = function (i) {
                // Filter mismatches stay silent and do not consume --once.
                while (i < config.tests.length) {
                    const t = config.tests[i];
                    const matchesFilter = shouldRunTest(t, i);
                    if (!matchesFilter) {
                        i++;
                        continue;
                    }
                    const reason = getSkipReason(t);
                    if (reason !== null) {
                        console.log("Skipping '" + (t.title || "(unnamed)") + "' -- " + reason);
                        skippedCount++;
                        i++;
                        continue;
                    }
                    break;
                }
                if (i >= config.tests.length) {
                    finishValidation(failedCount > 0 ? -1 : 0);
                    return;
                }
                const currentTitle = config.tests[i].title || "(unnamed)";
                runTest(i, function (status) {
                    ranCount++;
                    if (!status) {
                        failedCount++;
                        failedTitles.push(currentTitle);
                        // failTest() already triggered the debugger before
                        // reaching this callback; no second `debugger` here.
                        if (stopOnFirstFailure) {
                            finishValidation(-1);
                            return;
                        }
                    } else {
                        passedCount++;
                    }
                    if (readbackCanceled) {
                        console.error("Framebuffer readback was canceled (graphics device lost) during '" + currentTitle +
                            "'; aborting the remaining tests.");
                        finishValidation(-1);
                        return;
                    }
                    i++;
                    if (justOnce || i >= config.tests.length) {
                        finishValidation(failedCount > 0 ? -1 : 0);
                        return;
                    }
                    // Defer next iteration to avoid blowing Chakra's
                    // recursion stack on long test lists.
                    setTimeout(function () { recursiveRunTest(i); }, 0);
                });
            }

            recursiveRunTest(0);
        }
    }, false);


    function startValidation() {
        console.log("Starting");
        TestUtils.setTitle("Starting Native Validation Tests");
        TestUtils.updateSize(testWidth, testHeight);
        if (resourceReportName) {
            if (isDawn || typeof TestUtils.getBgfxStats !== "function") {
                resourceProfileUnavailableReason = "A bgfx-backed TestUtils.getBgfxStats implementation is required.";
                console.warn("Resource profile: " + resourceProfileUnavailableReason);
            } else {
                try {
                    TestUtils.getBgfxStats();
                } catch (error) {
                    resourceProfileUnavailableReason = "Unable to start bgfx statistics sampling: " + (error.stack || error);
                    console.warn("Resource profile: " + resourceProfileUnavailableReason);
                }
            }
        }
        xhr.send();
    }

    // The WebGPU engine loads its GLSL -> SPIR-V -> WGSL transpilers (the glslang
    // and twgsl WASM modules) lazily, on the first effect that is authored in
    // GLSL: _preparePipelineContextAsync awaits prepareGlslangAndTintAsync()
    // whenever shaderLanguage is GLSL and _glslangAndTintAreFullyLoaded is false.
    // That await makes the *first* GLSL effect compile asynchronously no matter
    // what, even with disableParallelShaderCompilation, so a scene that probes
    // effect.isReady() right after createEffect sees false and takes its "not
    // ready" branch. Whether it sees true then depends purely on whether some
    // earlier test already warmed the modules, which makes results depend on test
    // ordering (a test can pass in a full run and fail in isolation). Warm the
    // transpilers once up front so every test starts from the same state.
    const warmShaderTranspilersAsync = function (engine) {
        if (typeof engine.prepareGlslangAndTintAsync !== "function") {
            return Promise.resolve();
        }
        return engine.prepareGlslangAndTintAsync();
    };

    function loadFontAssetAsync(url) {
        return BABYLON.Tools.LoadFileAsync(url, true).then(function (data) {
            if (!(data instanceof ArrayBuffer) || data.byteLength === 0) {
                throw new Error("Invalid font response from " + url);
            }
            return data;
        });
    }

    const initializeEngine = isDawn ? globalThis._playgroundWebGPUReady.then(function (engine) {
        return warmShaderTranspilersAsync(engine);
    }) : Promise.resolve();
    initializeEngine.then(function () {
        return Promise.all([
            loadFontAssetAsync("app:///Scripts/DroidSans.ttf"),
            loadFontAssetAsync("app:///Scripts/Arimo-Regular.ttf"),
            loadFontAssetAsync("app:///Scripts/Tinos-Regular.ttf")
        ]);
    }).then(function (fonts) {
        _native.Canvas.loadTTF("droidsans", fonts[0]);
        _native.Canvas.loadTTF("monospace", fonts[0]);
        _native.Canvas.loadTTF("Times New Roman", fonts[2]);
        return _native.Canvas.loadTTFAsync("Arial", fonts[1]);
    }).then(function () {
        _native.RootUrl = "https://playground.babylonjs.com";
        startValidation();
    }).catch(function (error) {
        console.error("Failed to initialize validation resources: " + (error.stack || error));
        TestUtils.exit(1);
    });
})();
