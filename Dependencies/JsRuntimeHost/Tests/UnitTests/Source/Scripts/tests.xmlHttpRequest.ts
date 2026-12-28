import { expect } from "chai";

describe("XMLHTTPRequest", function () {
    function createRequest(method: string, url: string, body: any = undefined, responseType: any = undefined): Promise<XMLHttpRequest> {
        return new Promise((resolve) => {
            const xhr = new XMLHttpRequest();
            xhr.open(method, url);
            if (responseType !== undefined) {
                xhr.responseType = responseType;
            }
            xhr.addEventListener("loadend", () => resolve(xhr));
            xhr.send(body);
        });
    }

    function createRequestWithHeaders(method: string, url: string, headers: any, body?: string): Promise<XMLHttpRequest> {
        return new Promise((resolve) => {
            const xhr = new XMLHttpRequest();
            xhr.open(method, url);
            headers.forEach((value: string, key: string) => xhr.setRequestHeader(key, value));
            xhr.addEventListener("loadend", () => resolve(xhr));
            xhr.send(body);
        });
    }

    function recordEvents(xhr: XMLHttpRequest, types: string[]) {
        const events: string[] = [];
        types.forEach((type) => xhr.addEventListener(type, () => events.push(`${type}:${xhr.readyState}`)));
        return events;
    }

    function waitForEvent(xhr: XMLHttpRequest, type: string, timeout = 10000): Promise<void> {
        return new Promise((resolve, reject) => {
            let listener: () => void;
            const guard = setTimeout(() => {
                xhr.removeEventListener(type, listener);
                reject(new Error(`Timed out waiting for ${type}`));
            }, timeout);
            listener = () => {
                clearTimeout(guard);
                xhr.removeEventListener(type, listener);
                resolve();
            };
            xhr.addEventListener(type, listener);
        });
    }

    this.timeout(0);

    it("should have readyState=4 when load ends", async function () {
        const xhr = await createRequest("GET", "https://github.com/");
        expect(xhr.readyState).to.equal(4);
    });

    it("should have status=200 for a file that exists", async function () {
        const xhr = await createRequest("GET", "https://github.com/");
        expect(xhr.status).to.equal(200);
    });

    it("should load URLs with escaped unicode characters", async function () {
        const xhr = await createRequest("GET", "https://raw.githubusercontent.com/BabylonJS/Assets/master/meshes/%CF%83%CF%84%CF%81%CE%BF%CE%B3%CE%B3%CF%85%CE%BB%CE%B5%CE%BC%CE%AD%CE%BD%CE%BF%CF%82%20%25%20%CE%BA%CF%8D%CE%B2%CE%BF%CF%82.glb");
        expect(xhr.status).to.equal(200);
    });

    it("should load URLs with unescaped unicode characters", async function () {
        const xhr = await createRequest("GET", "https://raw.githubusercontent.com/BabylonJS/Assets/master/meshes/στρογγυλεμένος%20%25%20κύβος.glb");
        expect(xhr.status).to.equal(200);
    });

    it("should load URLs with unescaped unicode characters and spaces", async function () {
        const xhr = await createRequest("GET", "https://raw.githubusercontent.com/BabylonJS/Assets/master/meshes/στρογγυλεμένος %25 κύβος.glb");
        expect(xhr.status).to.equal(200);
    });

    it("should have status=404 for a file that does not exist", async function () {
        const xhr = await createRequest("GET", "https://github.com/babylonJS/BabylonNative404");
        expect(xhr.status).to.equal(404);
    });

    it("should expose statusText", async function () {
        const okXhr = await createRequest("GET", "https://github.com/");
        expect(okXhr.statusText).to.equal("OK");
        const notFoundXhr = await createRequest("GET", "https://github.com/babylonJS/BabylonNative404");
        expect(notFoundXhr.statusText).to.equal("Not Found");
    });

    it("should fire 'load' rather than 'error' for a completed HTTP 404 response", async function () {
        this.timeout(30000);
        const result = await new Promise<{ loadFired: boolean; errorFired: boolean; loadendFired: boolean; status: number; readyState: number }>((resolve, reject) => {
            const xhr = new XMLHttpRequest();
            let loadFired = false;
            let errorFired = false;
            let loadendFired = false;
            const guard = setTimeout(() => reject(new Error("XHR neither errored nor loadended within 25s")), 25000);
            xhr.addEventListener("load", () => { loadFired = true; });
            xhr.addEventListener("error", () => { errorFired = true; });
            xhr.addEventListener("loadend", () => {
                loadendFired = true;
                clearTimeout(guard);
                resolve({ loadFired, errorFired, loadendFired, status: xhr.status, readyState: xhr.readyState });
            });
            xhr.open("GET", "https://github.com/babylonJS/BabylonNative404");
            xhr.send();
        });
        expect(result.status).to.equal(404);
        expect(result.loadFired).to.equal(true);
        expect(result.errorFired).to.equal(false);
        expect(result.loadendFired).to.equal(true);
        expect(result.readyState).to.equal(4);
    });

    it("should expose errorCode/errorDetail diagnostics after a transport failure", async function () {
        this.timeout(30000);
        const xhr: any = await createRequest("GET", "http://127.0.0.1:1/");
        expect(xhr.status).to.equal(0);
        // Non-standard, additive diagnostics: always strings; populated on Apple/Linux and empty
        // on Windows/Android until those backends populate UrlLib's accessors. Either way the
        // standard error event + status===0 behavior (asserted above) is unchanged.
        expect(xhr.errorCode).to.be.a("string");
        expect(xhr.errorDetail).to.be.a("string");
    });

    it("should expose empty errorCode/errorDetail after a successful request", async function () {
        const xhr: any = await createRequest("GET", "app:///Assets/symlink_target.js");
        expect(xhr.errorCode).to.equal("");
        expect(xhr.errorDetail).to.equal("");
    });

    it("should distinguish a completed local load from a missing local transport error", async function () {
        async function run(url: string) {
            const xhr = new XMLHttpRequest();
            const events = recordEvents(xhr, ["readystatechange", "load", "error", "loadend"]);
            const complete = new Promise<void>((resolve) => xhr.addEventListener("loadend", () => resolve()));
            xhr.open("GET", url);
            xhr.send();
            await complete;
            return { xhr, events };
        }

        const loaded = await run("app:///Assets/symlink_target.js");
        expect(loaded.events).to.eql(["readystatechange:1", "readystatechange:4", "load:4", "loadend:4"]);
        expect(loaded.xhr.status).to.equal(200);
        for (const url of [
            "app:///Assets/xhr_transport_error_missing.txt",
            "file:///__jsruntimehost_missing__/xhr_transport_error_missing.txt",
        ]) {
            const failed = await run(url);
            expect(failed.events, url).to.eql(["readystatechange:1", "readystatechange:4", "error:4", "loadend:4"]);
            expect(failed.xhr.status, url).to.equal(0);
            expect(failed.xhr.statusText, url).to.equal("");
        }
    });

    it("should expose empty responses for each supported responseType after a transport error", async function () {
        for (const responseType of ["text", "arraybuffer", "json"] as XMLHttpRequestResponseType[]) {
            const xhr = await createRequest("GET", "app:///Assets/xhr_transport_error_missing.txt", undefined, responseType);
            expect(xhr.status, responseType).to.equal(0);
            expect(xhr.statusText, responseType).to.equal("");
            if (responseType === "text") {
                expect(xhr.response).to.equal("");
                expect(xhr.responseText).to.equal("");
            } else {
                expect(xhr.response, responseType).to.equal(null);
                expect(() => xhr.responseText).to.throw().with.property("name", "InvalidStateError");
            }
        }
    });

    it("should return null for an invalid JSON response", async function () {
        const xhr = await createRequest("GET", "app:///Assets/symlink_target.js", undefined, "json");
        expect(xhr.status).to.equal(200);
        expect(xhr.response).to.equal(null);
        expect(() => xhr.responseText).to.throw().with.property("name", "InvalidStateError");
    });

    it("should parse and cache a successful JSON response", async function () {
        const xhr = await createRequest("GET", "app:///Assets/sample.json", undefined, "json");
        const response = xhr.response;
        expect(response).to.deep.equal({
            name: "fetch-polyfill-test",
            value: 42,
            nested: { enabled: true, items: [1, 2, 3] },
        });
        expect(xhr.response).to.equal(response);
        expect(() => xhr.responseText).to.throw().with.property("name", "InvalidStateError");
    });

    it("should parse and cache primitive JSON responses", async function () {
        for (const [source, expected] of [["null", null], ["42", 42], ["true", true], ["\"value\"", "value"]]) {
            const url = URL.createObjectURL(new Blob([source], { type: "application/json" }));
            try {
                const xhr = await createRequest("GET", url, undefined, "json");
                expect(xhr.response, source).to.equal(expected);
                expect(xhr.response, source).to.equal(expected);
            } finally {
                URL.revokeObjectURL(url);
            }
        }
    });

    it("should make abort before send inert", function () {
        const xhr = new XMLHttpRequest();
        const events = recordEvents(xhr, ["readystatechange", "abort", "loadend"]);

        xhr.open("GET", "app:///Assets/symlink_target.js");
        xhr.abort();
        expect(events).to.eql(["readystatechange:1"]);
        expect(xhr.readyState).to.equal(XMLHttpRequest.OPENED);
        expect(xhr.status).to.equal(0);
        expect(xhr.statusText).to.equal("");
    });

    it("should synchronously abort an active send in event order", async function () {
        const xhr = new XMLHttpRequest();
        const events = recordEvents(xhr, ["readystatechange", "load", "error", "abort", "loadend"]);
        const staleRequestSettled = waitForEvent(xhr, "__jsRuntimeHostStaleRequestSettled");

        xhr.open("GET", "app:///Assets/Halo_Believe.ply");
        xhr.send();
        xhr.abort();

        expect(events).to.eql(["readystatechange:1", "readystatechange:4", "abort:4", "loadend:4"]);
        expect(xhr.readyState).to.equal(XMLHttpRequest.UNSENT);
        expect(xhr.status).to.equal(0);
        expect(xhr.statusText).to.equal("");
        await staleRequestSettled;
        expect(events).to.eql(["readystatechange:1", "readystatechange:4", "abort:4", "loadend:4"]);
    });

    it("should preserve loadend when reopening from an abort handler", async function () {
        const xhr = new XMLHttpRequest();
        const events: string[] = [];
        const staleRequestSettled = waitForEvent(xhr, "__jsRuntimeHostStaleRequestSettled");
        xhr.addEventListener("abort", () => {
            events.push("abort");
            xhr.open("GET", "app:///Assets/symlink_target.js");
        });
        xhr.addEventListener("loadend", () => events.push("loadend"));

        xhr.open("GET", "app:///Assets/Halo_Believe.ply");
        xhr.send();
        xhr.abort();
        await staleRequestSettled;

        expect(events).to.eql(["abort", "loadend"]);
        expect(xhr.readyState).to.equal(XMLHttpRequest.OPENED);
    });

    it("should reset without events when aborted after completion", async function () {
        const xhr = new XMLHttpRequest();
        const events = recordEvents(xhr, ["readystatechange", "load", "error", "abort", "loadend"]);
        const complete = new Promise<void>((resolve) => xhr.addEventListener("loadend", () => resolve()));

        xhr.open("GET", "app:///Assets/symlink_target.js");
        xhr.send();
        await complete;
        const completedEvents = events.slice();
        xhr.abort();

        expect(events).to.eql(completedEvents);
        expect(xhr.readyState).to.equal(XMLHttpRequest.UNSENT);
        expect(xhr.status).to.equal(0);
        expect(xhr.statusText).to.equal("");
    });

    it("should reject a second send while the first is active", function () {
        const xhr = new XMLHttpRequest();
        xhr.open("GET", "app:///Assets/Halo_Believe.ply");
        xhr.send();
        expect(() => xhr.send()).to.throw().with.property("name", "InvalidStateError");
        xhr.abort();
    });

    it("should reject setting request headers outside OPENED before send", async function () {
        const xhr = new XMLHttpRequest();
        expect(() => xhr.setRequestHeader("X-Test", "unsent")).to.throw().with.property("name", "InvalidStateError");

        xhr.open("GET", "app:///Assets/symlink_target.js");
        expect(() => xhr.setRequestHeader("X-Test", "opened")).not.to.throw();
        const complete = waitForEvent(xhr, "loadend");
        xhr.send();
        expect(() => xhr.setRequestHeader("X-Test", "sending")).to.throw().with.property("name", "InvalidStateError");
        await complete;

        expect(() => xhr.setRequestHeader("X-Test", "done")).to.throw().with.property("name", "InvalidStateError");
    });

    it("should allow changing responseType while a send remains OPENED", function () {
        const xhr = new XMLHttpRequest();
        xhr.open("GET", "app:///Assets/Halo_Believe.ply");
        xhr.send();
        expect(() => { xhr.responseType = "arraybuffer"; }).not.to.throw();
        xhr.abort();
    });

    it("should reject changing responseType after completion", async function () {
        const xhr = await createRequest("GET", "app:///Assets/symlink_target.js");
        expect(() => { xhr.responseType = "arraybuffer"; }).to.throw().with.property("name", "InvalidStateError");
    });

    it("should cancel an active send when reopened without dispatching stale events", async function () {
        const xhr = new XMLHttpRequest();
        const events: string[] = [];
        for (const type of ["load", "error", "abort", "loadend"]) {
            xhr.addEventListener(type, () => events.push(type));
        }

        const staleRequestSettled = waitForEvent(xhr, "__jsRuntimeHostStaleRequestSettled");
        xhr.open("GET", "app:///Assets/Halo_Believe.ply");
        xhr.send();
        xhr.open("GET", "app:///Assets/symlink_target.js");
        expect(xhr.readyState).to.equal(XMLHttpRequest.OPENED);
        expect(xhr.status).to.equal(0);

        const complete = new Promise<void>((resolve) => xhr.addEventListener("loadend", () => resolve()));
        xhr.send();
        await Promise.all([complete, staleRequestSettled]);

        expect(events).to.eql(["load", "loadend"]);
        expect(xhr.status).to.equal(200);
        expect(xhr.responseText).to.equal("var symlink_target_js = true;");
    });

    it("should keep listeners when reusing a completed request", async function () {
        const xhr = new XMLHttpRequest();
        const statuses: number[] = [];
        xhr.addEventListener("loadend", () => statuses.push(xhr.status));

        for (let index = 0; index < 2; ++index) {
            const complete = waitForEvent(xhr, "loadend");
            xhr.open("GET", "app:///Assets/symlink_target.js");
            xhr.send();
            await complete;
        }

        expect(statuses).to.eql([200, 200]);
    });

    it("should keep listeners when reusing an aborted request", async function () {
        const xhr = new XMLHttpRequest();
        const statuses: number[] = [];
        xhr.addEventListener("loadend", () => statuses.push(xhr.status));

        const aborted = waitForEvent(xhr, "loadend");
        const staleRequestSettled = waitForEvent(xhr, "__jsRuntimeHostStaleRequestSettled");
        xhr.open("GET", "app:///Assets/Halo_Believe.ply");
        xhr.send();
        xhr.abort();
        await Promise.all([aborted, staleRequestSettled]);

        const complete = waitForEvent(xhr, "loadend");
        xhr.open("GET", "app:///Assets/symlink_target.js");
        xhr.send();
        await complete;

        expect(statuses).to.eql([0, 200]);
    });

    it("should preserve loadend when aborting from a load handler", async function () {
        const xhr = new XMLHttpRequest();
        const events: string[] = [];
        xhr.addEventListener("load", () => {
            events.push(`load:${xhr.readyState}`);
            xhr.abort();
        });
        xhr.addEventListener("loadend", () => events.push(`loadend:${xhr.readyState}`));

        const complete = waitForEvent(xhr, "loadend");
        xhr.open("GET", "app:///Assets/symlink_target.js");
        xhr.send();
        await complete;

        expect(events).to.eql(["load:4", "loadend:0"]);
        expect(xhr.readyState).to.equal(XMLHttpRequest.UNSENT);
    });

    it("should preserve loadend when reopening from a load handler", async function () {
        const xhr = new XMLHttpRequest();
        const events: string[] = [];
        const terminalSettled = new Promise<void>((resolve) => {
            xhr.addEventListener("loadend", () => {
                events.push("loadend");
                resolve();
            });
            xhr.addEventListener("__jsRuntimeHostStaleRequestSettled", () => resolve());
        });
        xhr.addEventListener("load", () => {
            events.push("load");
            xhr.open("GET", "app:///Assets/Halo_Believe.ply");
        });

        xhr.open("GET", "app:///Assets/symlink_target.js");
        xhr.send();
        await terminalSettled;

        expect(events).to.eql(["load", "loadend"]);
        expect(xhr.readyState).to.equal(XMLHttpRequest.OPENED);
    });

    it("should preserve terminal events when reopening from readystatechange DONE", async function () {
        const xhr = new XMLHttpRequest();
        const events: string[] = [];
        let reopened = false;
        const terminalSettled = new Promise<void>((resolve) => {
            xhr.addEventListener("loadend", () => {
                events.push("loadend");
                resolve();
            });
            xhr.addEventListener("__jsRuntimeHostStaleRequestSettled", () => resolve());
        });
        xhr.addEventListener("readystatechange", () => {
            if (xhr.readyState === XMLHttpRequest.DONE && !reopened) {
                reopened = true;
                events.push("readystatechange");
                xhr.open("GET", "app:///Assets/Halo_Believe.ply");
            }
        });
        xhr.addEventListener("load", () => events.push("load"));

        xhr.open("GET", "app:///Assets/symlink_target.js");
        xhr.send();
        await terminalSettled;

        expect(events).to.eql(["readystatechange", "load", "loadend"]);
        expect(xhr.readyState).to.equal(XMLHttpRequest.OPENED);
    });

    it("should abort a replacement request started from a load handler", async function () {
        const xhr = new XMLHttpRequest();
        const events: string[] = [];
        let replacementStarted = false;
        let staleRequestCount = 0;
        let finish: () => void;
        const settled = new Promise<void>((resolve, reject) => {
            const guard = setTimeout(() => reject(new Error("Replacement request did not settle within 10s")), 10000);
            finish = () => {
                clearTimeout(guard);
                resolve();
            };
        });

        xhr.addEventListener("__jsRuntimeHostStaleRequestSettled", () => {
            if (++staleRequestCount === 1) {
                finish();
            }
        });
        xhr.addEventListener("load", () => {
            if (!replacementStarted) {
                events.push("initial-load");
                replacementStarted = true;
                xhr.open("GET", "app:///Assets/Halo_Believe.ply");
                xhr.send();
                xhr.abort();
            } else {
                events.push("replacement-load");
                finish();
            }
        });
        xhr.addEventListener("error", () => {
            if (replacementStarted) {
                events.push("replacement-error");
                finish();
            }
        });
        xhr.addEventListener("abort", () => events.push("abort"));
        xhr.addEventListener("loadend", () => events.push("loadend"));

        xhr.open("GET", "app:///Assets/symlink_target.js");
        xhr.send();
        await settled;

        expect(events).to.eql(["initial-load", "abort", "loadend", "loadend"]);
        expect(xhr.readyState).to.equal(XMLHttpRequest.UNSENT);
    });

    it("should continue after a listener removes itself during dispatch", async function () {
        const xhr = new XMLHttpRequest();
        const calls: string[] = [];
        const remover = () => {
            calls.push("remover");
            xhr.removeEventListener("loadend", remover);
        };
        xhr.addEventListener("loadend", remover);
        xhr.addEventListener("loadend", () => calls.push("after"));

        const complete = new Promise<void>((resolve) => xhr.addEventListener("loadend", () => resolve()));
        xhr.open("GET", "app:///Assets/symlink_target.js");
        xhr.send();
        await complete;

        expect(calls).to.eql(["remover", "after"]);
    });

    it("should recover if the JavaScript listener store is replaced", async function () {
        const xhr: any = new XMLHttpRequest();
        xhr.__jsRuntimeHostXMLHttpRequestEventListeners = null;
        const calls: string[] = [];
        const complete = new Promise<void>((resolve) => {
            xhr.addEventListener("loadend", () => {
                calls.push("loadend");
                resolve();
            });
        });

        xhr.open("GET", "app:///Assets/symlink_target.js");
        xhr.send();
        await complete;

        expect(calls).to.eql(["loadend"]);
    });

    it("should throw something when opening //", async function () {
        function openDoubleSlash() {
            const xhr = new XMLHttpRequest();
            xhr.open("GET", "//");
            xhr.send();
        }
        expect(openDoubleSlash).to.throw();
    });

    it("should throw something when opening a url with no scheme", function () {
        function openNoProtocol() {
            const xhr = new XMLHttpRequest();
            xhr.open("GET", "noscheme.glb");
            xhr.send();
        }
        expect(openNoProtocol).to.throw();
    });

    it("should throw something when sending before opening", function () {
        function sendWithoutOpening() {
            const xhr = new XMLHttpRequest();
            xhr.send();
        }
        expect(sendWithoutOpening).to.throw();
    });

    // TODO: httpbin server seems to be flaky right now. Re-enable these tests later.
    // if (hostPlatform !== "Unix") {
    //     it("should make a POST request with no body successfully", async function () {
    //         const xhr = await createRequest("POST", "https://httpbin.org/post");
    //         expect(xhr).to.have.property("readyState", 4);
    //         expect(xhr).to.have.property("status", 200);
    //     });

    //     it("should make a POST request with body successfully", async function () {
    //         const xhr = await createRequest("POST", "https://httpbin.org/post", "sampleBody");
    //         expect(xhr).to.have.property("readyState", 4);
    //         expect(xhr).to.have.property("status", 200);
    //     });
    // }

    // it("should make a GET request with headers successfully", async function () {
    //     const headersMap = new Map([["foo", "3"], ["bar", "3"]]);
    //     const xhr = await createRequestWithHeaders("GET", "https://httpbin.org/get", headersMap);
    //     expect(xhr).to.have.property("readyState", 4);
    //     expect(xhr).to.have.property("status", 200);
    // });

    // if (hostPlatform !== "Unix") {
    //     it("should make a POST request with body and headers successfully", async function () {
    //         const headersMap = new Map([["foo", "3"], ["bar", "3"]]);
    //         const xhr = await createRequestWithHeaders("POST", "https://httpbin.org/post", headersMap, "testBody");
    //         expect(xhr).to.have.property("readyState", 4);
    //         expect(xhr).to.have.property("status", 200);
    //     });
    // }

    if (hostPlatform === "macOS" || hostPlatform === "Unix" || hostPlatform === "Win32") {
        it("should load URL pointing to symlink", async function () {
            const xhr = await createRequest("GET", "app:///Assets/symlink_1.js");
            expect(xhr).to.have.property("responseText", "var symlink_target_js = true;");
        });

        it("should load URL pointing to symlink that points to a symlink", async function () {
            const xhr = await createRequest("GET", "app:///Assets/symlink_2.js");
            expect(xhr).to.have.property("responseText", "var symlink_target_js = true;");
        });
    }

    it("should load URL as array buffer", async function () {
        const xhr = await createRequest("GET", "app:///Assets/symlink_target.js", undefined, "arraybuffer");
        var expected = new Uint8Array("var symlink_target_js = true;".split("").map(x => x.charCodeAt(0)));
        var response = new Uint8Array(xhr.response);
        expect(response).to.eql(expected);
    });

    it("should load a PLY file and parse vertex count from header using TextDecoder", async function () {
        this.timeout(30000);
        const xhr = await createRequest("GET", "app:///Assets/Halo_Believe.ply", undefined, "arraybuffer");
        expect(xhr.status).to.equal(200);

        const ubuf = new Uint8Array(xhr.response);
        const header = new TextDecoder().decode(ubuf.slice(0, 1024 * 10));
        const headerEnd = "end_header\n";
        const headerEndIndex = header.indexOf(headerEnd);
        expect(headerEndIndex).to.be.greaterThan(0);

        const vertexCount = parseInt(/element vertex (\d+)\n/.exec(header)![1]);
        expect(vertexCount).to.equal(18713);
    });

    it("should not truncate responseText or response at an embedded null byte", async function () {
        const xhr = await createRequest("GET", "app:///Assets/embedded_nulls.txt");
        expect(xhr.status).to.equal(200);
        expect(xhr.responseText).to.equal("start\0middle\0end");
        expect(xhr.responseText.length).to.equal(16);
        expect(xhr.response).to.equal(xhr.responseText);
    });

    it("should drop a leading UTF-8 byte order mark from responseText and response", async function () {
        const xhr = await createRequest("GET", "app:///Assets/utf8_bom.txt");
        expect(xhr.status).to.equal(200);
        expect(xhr.responseText).to.equal("bom text");
        expect(xhr.response).to.equal(xhr.responseText);
    });

    it("should preserve U+FEFF after a leading UTF-8 byte order mark", async function () {
        const xhr = await createRequest("GET", "app:///Assets/utf8_bom_u_feff.txt");
        expect(xhr.status).to.equal(200);
        expect(xhr.responseText).to.equal("\uFEFFbom text");
        expect(xhr.response).to.equal(xhr.responseText);
    });

    if (hostPlatform === "Win32") {
        it("should preserve U+FEFF after an HTTP response BOM", async function () {
            const xhr = await createRequest("GET", utf8BomHttpUrl);
            expect(xhr.status).to.equal(200);
            expect(xhr.responseText).to.equal("\uFEFFbom text");
            expect(xhr.response).to.equal(xhr.responseText);
        });
    }
});
