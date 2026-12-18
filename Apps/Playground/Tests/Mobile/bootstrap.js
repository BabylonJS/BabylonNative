globalThis.window = globalThis;
globalThis.OffscreenCanvas = function (width, height) {
    return {
        width,
        height,
        getContext: function () {
            return {
                fillRect: function () {},
                fillText: function () {},
                measureText: function () {
                    return { width: 0 };
                },
            };
        },
    };
};
globalThis.document = {
    createElement: function (type) {
        // The shared runner creates the engine before any scene asks for a canvas.
        return type === "canvas" ? window.engine.createCanvas(64, 64) : {};
    },
    removeEventListener: function () {},
};

// Browser visualization tests create their engine with antialias=false.
TestUtils.setMSAASamples(0);

BABYLON.Tools.DefaultRetryStrategy = function (url, request, retryIndex) {
    if (retryIndex >= 5 || url.indexOf("file:") !== -1) {
        return -1;
    }
    return request.status === 0 || request.status === 429 || request.status >= 500
        ? Math.pow(2, retryIndex) * 500
        : -1;
};

_native.RootUrl = "https://playground.babylonjs.com";

// The transport awaits this before running scenes, so text and GUI scenes have their fonts.
Promise.all(["DroidSans", "Arimo-Regular", "Tinos-Regular"].map(function (name) {
    var url = "app:///Scripts/" + name + ".ttf";
    return BABYLON.Tools.LoadFileAsync(url, true).then(function (data) {
        if (!(data instanceof ArrayBuffer) || data.byteLength === 0) {
            throw new Error("Invalid font response from " + url);
        }
        return data;
    });
})).then(function (fonts) {
    _native.Canvas.loadTTF("droidsans", fonts[0]);
    _native.Canvas.loadTTF("monospace", fonts[0]);
    _native.Canvas.loadTTF("Times New Roman", fonts[2]);
    return _native.Canvas.loadTTFAsync("Arial", fonts[1]);
});
