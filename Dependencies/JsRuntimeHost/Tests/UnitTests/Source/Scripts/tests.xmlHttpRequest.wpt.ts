// XMLHttpRequest conformance tests ported from the web-platform-tests project:
//   Source:   https://github.com/web-platform-tests/wpt (directory xhr/)
//   Revision: 1a552156513b76aec6a7d6b325c8b07c2ed2fafd
//   Provenance and local modifications: ./VENDORED.md
//
// Copyright © web-platform-tests contributors. Distributed under the 3-Clause BSD License; the
// full text is in NOTICE.md at the root of this repository.
//
// Imported upstream assertions are preserved verbatim; cases a platform backend cannot meet are
// excluded with a tracking issue and removal condition (see VENDORED.md). Babylon Native-owned
// tests live in tests.xmlHttpRequest.native.ts and tests.xmlHttpRequest.ts.

import { expect } from "chai";

// UrlRequest_Windows_Shared.h serves Win32 and UWP identically: both expose HTTP/1.x wire reason
// phrases and neither reads non-2xx error-status response bodies.
const isWindows = hostPlatform === "Win32" || hostPlatform === "UWP";
// Tracked in BabylonJS/BabylonNative#2305 (Apple/Android custom HTTP/1.x reason phrases).
const exposesReasonPhrase = hostPlatform === "Unix" || isWindows;
// Tracked in BabylonJS/BabylonNative#2306 (Windows/Android non-2xx response bodies).
const exposesErrorStatusBody = !isWindows && hostPlatform !== "Android";

// The subset of the testharness.js async_test API that the ported tests use. Exceptions thrown by
// an event handler do not reach mocha, so every handler is wrapped in a step that fails the test.
interface AsyncTest {
    step_func<T extends (...args: any[]) => void>(func: T): T;
    step_func_done<T extends (...args: any[]) => void>(func?: T): T;
    unreached_func(description: string): () => void;
    step_timeout(func: () => void, milliseconds: number): void;
    done(): void;
}

function async_test(body: (test: AsyncTest) => void): Promise<void> {
    return new Promise<void>((resolve, reject) => {
        const step = (func: (...args: any[]) => void, args: any[]) => {
            try {
                func(...args);
            } catch (e) {
                reject(e);
            }
        };
        const test: AsyncTest = {
            step_func: (func: any) => ((...args: any[]) => step(func, args)) as any,
            step_func_done: (func?: any) => ((...args: any[]) => {
                if (func) {
                    step(func, args);
                }
                resolve();
            }) as any,
            unreached_func: (description: string) => () => reject(new Error(description)),
            step_timeout: (func: () => void, milliseconds: number) => { setTimeout(() => step(func, []), milliseconds); },
            done: resolve,
        };
        step(() => body(test), []);
    });
}

// xhr/resources/xmlhttprequest-event-order.js: readystatechange is recorded as the readyState
// number, every other event as "type(loaded,total,lengthComputable)".
function prepare_xhr_for_event_order_test(xhr: XMLHttpRequest): Array<number | string> {
    const recorded: Array<number | string> = [];
    xhr.addEventListener("readystatechange", () => {
        recorded.push(xhr.readyState);
    });
    for (const type of ["loadstart", "progress", "abort", "timeout", "error", "load", "loadend"]) {
        xhr.addEventListener(type, (e: any) => {
            recorded.push(e.type + "(" + e.loaded + "," + e.total + "," + e.lengthComputable + ")");
        });
    }
    return recorded;
}

describe("XMLHttpRequest (web-platform-tests)", function () {
    // The timeout of a test in the WPT harness.
    this.timeout(10000);

    const resources = loopbackHttpOrigin + "/xhr/resources/";

    // Response header values combined per name, shared by getAllResponseHeaders() and
    // getResponseHeader(). Omitted cases are documented in VENDORED.md.
    const combinedHeaders: Array<[string, string, string]> = [
        ["content-length", "0", "header-content-length"],
        ["double-trouble", ", ", "headers-double-empty"],
        ["foo-test", "1, 2, 3", "headers-basic"],
        ["www-authenticate", "1, 2, 3, 4", "headers-www-authenticate"],
    ];

    describe("getAllResponseHeaders()", function () {
        // xhr/getallresponseheaders.htm
        it("returns the headers lower-cased, combined and sorted", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                client.onload = t.step_func_done(() => {
                    expect(client.getAllResponseHeaders()).to.equal("also-here: Mr. PB\r\newok: lego\r\nfoo-test: 1, 2\r\n__custom: token\r\n");
                });
                client.onerror = t.unreached_func("unexpected error");
                client.open("GET", resources + "headers.asis");
                client.send(null);
            });
        });

        // xhr/getallresponseheaders.htm
        for (const [name, value, resource] of combinedHeaders) {
            it(`returns "${name}: ${value}" for ${resource}.asis`, function () {
                return async_test((t) => {
                    const client = new XMLHttpRequest();
                    client.onload = t.step_func_done(() => {
                        expect(client.getAllResponseHeaders()).to.equal(name + ": " + value + "\r\n");
                    });
                    client.onerror = t.unreached_func("unexpected error");
                    client.open("GET", resources + resource + ".asis");
                    client.send();
                });
            });
        }

        // xhr/getallresponseheaders-status.htm
        it("excludes the status line and is empty before the headers are received", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                expect(client.getAllResponseHeaders()).to.equal("");
                client.onreadystatechange = t.step_func(() => {
                    const headers = client.getAllResponseHeaders().toLowerCase();
                    if (client.readyState === 1) {
                        expect(headers).to.equal("");
                    }
                    if (client.readyState > 1) {
                        expect(headers.indexOf("200 ok")).to.equal(-1);
                        expect(headers.indexOf("http/1.")).to.equal(-1);
                    }
                    if (client.readyState === 4) {
                        t.done();
                    }
                });
                client.open("GET", resources + "headers.py");
                client.send(null);
            });
        });
    });

    describe("getResponseHeader()", function () {
        // xhr/getresponseheader.any.js
        for (const [name, value, resource] of combinedHeaders) {
            it(`getResponseHeader('${name}') expects ${value}`, function () {
                return async_test((t) => {
                    const client = new XMLHttpRequest();
                    client.onload = t.step_func_done(() => {
                        expect(client.getResponseHeader(name)).to.equal(value);
                    });
                    client.onerror = t.unreached_func("unexpected error");
                    client.open("GET", resources + resource + ".asis");
                    client.send();
                });
            });
        }

        // xhr/getresponseheader-case-insensitive.htm
        it("matches the header name case-insensitively", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                client.onreadystatechange = t.step_func(() => {
                    if (client.readyState === 4) {
                        expect(client.getResponseHeader("x-custom-header")).to.equal("test");
                        expect(client.getResponseHeader("X-Custom-Header")).to.equal("test");
                        expect(client.getResponseHeader("X-CUSTOM-HEADER")).to.equal("test");
                        expect(client.getResponseHeader("X-custom-HEADER")).to.equal("test");
                        expect(client.getResponseHeader("X-CUSTOM-header-COMMA")).to.equal("1, 2");
                        expect(client.getResponseHeader("X-CUSTOM-no-such-header-in-response")).to.equal(null);
                        expect(client.getResponseHeader("CONTENT-TYPE")).to.equal("text/plain");
                        t.done();
                    }
                });
                client.open("GET", resources + "headers.py");
                client.send(null);
            });
        });
    });

    describe("status and statusText", function () {
        // xhr/status-async.htm: asserts both the exact HTTP/1.1 reason phrase on the wire and the
        // response body. Cases a backend cannot meet are excluded rather than weakened:
        // - macOS/iOS/Android: custom HTTP/1.x reason phrases (BabylonJS/BabylonNative#2305;
        //   remove each exclusion once its backend exposes HTTP/1.x wire reason phrases).
        // - Win32/UWP/Android: non-2xx error-status response bodies (BabylonJS/BabylonNative#2306;
        //   remove each exclusion once its backend reads non-2xx response bodies).
        const statuses: Array<[number, string, string, string]> = [
            [204, "UNICORNSWIN", "", ""],
            [401, "OH HELLO", "Not today.", ""],
            [402, "FIVE BUCKS", "<x>402</x>", "text/xml"],
            [402, "FREE", "Nice!", "text/doesnotmatter"],
            [402, "402 TEH AWESOME", "", ""],
            [502, "YO", "", ""],
            [502, "lowercase", "SWEET POTATO", "text/plain"],
            [503, "HOUSTON WE HAVE A", "503", "text/plain"],
            [699, "WAY OUTTA RANGE", "699", "text/plain"],
        ];
        for (const [code, text, content, type] of statuses) {
            const excludedForReasonPhrase = !exposesReasonPhrase;
            const excludedForErrorBody = code >= 400 && content.length > 0 && !exposesErrorStatusBody;
            const testFn = (excludedForReasonPhrase || excludedForErrorBody) ? it.skip : it;
            testFn(`reports status ${code} "${text}"`, function () {
                return async_test((t) => {
                    const client = new XMLHttpRequest();
                    client.onreadystatechange = t.step_func(() => {
                        if (client.readyState > 1) {
                            expect(client.status).to.equal(code);
                            expect(client.statusText).to.equal(text);
                            expect(client.getResponseHeader("X-Request-Method")).to.equal("GET");
                            if (client.readyState === 4) {
                                expect(client.responseText).to.equal(content);
                                t.done();
                            }
                        } else {
                            expect(client.status).to.equal(0);
                            expect(client.statusText).to.equal("");
                        }
                    });
                    client.open("GET", resources + "status.py?code=" + encodeURIComponent(code) + "&text=" + encodeURIComponent(text) + "&content=" + encodeURIComponent(content) + "&type=" + encodeURIComponent(type));
                    client.send(null);
                });
            });
        }

        // xhr/status-error.htm
        for (const code of [200, 400, 401, 404, 410, 500, 699]) {
            it(`does not fire error for HTTP status ${code}`, function () {
                return async_test((t) => {
                    const client = new XMLHttpRequest();
                    client.open("GET", resources + "status.py?code=" + code);
                    client.onreadystatechange = t.step_func(() => {
                        expect(client.response).to.equal("", "response data");
                        expect(client.status).to.equal(code, "response status");
                        if (client.readyState === client.DONE) {
                            // Give extra time for a bogus error event to pop up.
                            t.step_timeout(() => { t.done(); }, 100);
                        }
                    });
                    client.onerror = t.unreached_func("HTTP error should not throw error event");
                    client.send();
                });
            });
        }
    });

    describe("responseURL", function () {
        // xhr/responseurl.html
        it("404 response has proper responseURL", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                expect(client.responseURL).to.equal("");
                client.onloadend = t.step_func_done(() => {
                    expect(client.status).to.equal(404);
                    expect(client.responseURL).to.equal(resources + "foo.html");
                });
                client.open("GET", resources + "foo.html");
                client.send();
            });
        });

        // xhr/responseurl.html
        it("redirected response has proper responseURL", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                expect(client.responseURL).to.equal("");
                const target = "well-formed.xml";
                client.onloadend = t.step_func_done(() => {
                    expect(client.status).to.equal(200);
                    expect(client.responseURL).to.equal(resources + target);
                });
                client.open("GET", resources + "redirect.py?location=" + target);
                client.send();
            });
        });

        // xhr/responseurl-after-abort.any.js
        function assertNetworkError(client: XMLHttpRequest) {
            expect(client.status).to.equal(0, "status");
            expect(client.statusText).to.equal("", "statusText");
            expect(client.getAllResponseHeaders()).to.equal("", "getAllResponseHeaders()");
            expect(client.responseURL).to.equal("", "responseURL");
        }

        // xhr/responseurl-after-abort.any.js
        it("abort() during HEADERS_RECEIVED clears responseURL", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                client.onreadystatechange = t.step_func(() => {
                    if (client.readyState !== 2) {
                        return;
                    }
                    expect(client.status).to.equal(200);
                    expect(client.responseURL).to.not.equal("", "responseURL before abort()");
                    client.abort();
                    assertNetworkError(client);
                });
                client.onloadend = t.step_func_done(() => {
                    assertNetworkError(client);
                });
                client.open("GET", resources + "well-formed.xml");
                client.send(null);
            });
        });

        // xhr/responseurl-after-abort.any.js
        it("abort() during LOADING clears responseURL", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                let aborted = false;
                client.onreadystatechange = t.step_func(() => {
                    if (client.readyState !== 3 || aborted) {
                        return;
                    }
                    aborted = true;
                    expect(client.status).to.equal(200);
                    expect(client.responseURL).to.not.equal("", "responseURL before abort()");
                    client.abort();
                    assertNetworkError(client);
                });
                client.onloadend = t.step_func_done(() => {
                    expect(aborted, "reached LOADING").to.equal(true);
                    assertNetworkError(client);
                });
                client.open("GET", resources + "well-formed.xml");
                client.send(null);
            });
        });

        // xhr/responseurl-after-abort.any.js
        it("abort() during DONE clears responseURL", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                client.onload = t.step_func_done(() => {
                    expect(client.readyState).to.equal(4);
                    expect(client.responseURL).to.not.equal("", "responseURL before abort()");
                    client.abort();
                    expect(client.readyState).to.equal(0);
                    assertNetworkError(client);
                });
                client.open("GET", resources + "well-formed.xml");
                client.send(null);
            });
        });

        // xhr/responseurl-after-abort.any.js
        it("responseURL reflects the new response after abort() and reuse", function () {
            return async_test((t) => {
                const url = resources + "well-formed.xml";
                const client = new XMLHttpRequest();
                client.open("GET", url);
                client.send(null);
                client.abort();
                assertNetworkError(client);
                // A reused XMLHttpRequest must report the new response's URL, not the aborted one.
                client.onload = t.step_func_done(() => {
                    expect(client.status).to.equal(200);
                    expect(client.responseURL).to.equal(url + "?reused");
                });
                client.open("GET", url + "?reused");
                client.send(null);
            });
        });
    });

    describe("events", function () {
        // xhr/event-load.any.js
        it("fires load right after readystatechange to DONE", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                let done = false;
                client.onload = t.step_func((e: any) => {
                    expect(e.type).to.equal("load");
                    expect(client.readyState).to.equal(4);
                    done = true;
                    t.done();
                });
                client.onreadystatechange = t.step_func(() => {
                    if (client.readyState !== 4) {
                        return;
                    }
                    t.step_timeout(() => {
                        expect(done, "Didn't get load event within 4ms of readystatechange==4").to.equal(true);
                    }, 4);
                });
                client.open("GET", resources + "well-formed.xml");
                client.send(null);
            });
        });

        // xhr/event-loadstart.any.js
        it("fires loadstart in the OPENED state", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                let done = false;
                client.onloadstart = t.step_func((e: any) => {
                    expect(e.type).to.equal("loadstart");
                    expect(client.readyState).to.equal(1);
                    done = true;
                    t.done();
                });
                t.step_timeout(() => {
                    expect(done, "onloadstart not called after 500 ms").to.equal(true);
                }, 500);
                client.open("GET", resources + "well-formed.xml");
                client.send(null);
            });
        });

        // xhr/event-loadend.any.js
        it("fires loadend", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                let done = false;
                client.onloadend = t.step_func((e: any) => {
                    expect(e.type).to.equal("loadend");
                    done = true;
                    t.done();
                });
                client.onreadystatechange = t.step_func(() => {
                    if (client.readyState !== 4) {
                        return;
                    }
                    t.step_timeout(() => {
                        expect(done, "onloadend not called after 100 ms").to.equal(true);
                    }, 100);
                });
                client.open("GET", resources + "well-formed.xml");
                client.send(null);
            });
        });

        // xhr/send-response-event-order.htm, as a GET that asks content.py for the same 12 bytes.
        it("fires the events of a successful request in order", function () {
            return async_test((t) => {
                const xhr = new XMLHttpRequest();
                const recorded = prepare_xhr_for_event_order_test(xhr);
                xhr.addEventListener("loadend", t.step_func_done(() => {
                    expect(recorded).to.deep.equal([1, "loadstart(0,0,false)", 2, 3, "progress(12,12,true)", 4, "load(12,12,true)", "loadend(12,12,true)"]);
                }));
                xhr.open("GET", resources + "content.py?content=Test%20Message", true);
                xhr.send();
            });
        });

        // xhr/event-error.sub.any.js, with a refused connection in place of an unresolvable host.
        it("fires error for a network error", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                client.onerror = t.step_func_done((e: any) => {
                    expect(e.type).to.equal("error");
                });
                client.open("GET", loopbackClosedPortOrigin + "/");
                client.send("null");
            });
        });

        // xhr/send-network-error-async-events.sub.htm
        it("fires the events of a network error in order", function () {
            return async_test((t) => {
                const xhr = new XMLHttpRequest();
                const expected = ["loadstart", 4, "error", "loadend"];
                const actual: Array<number | string> = [];
                xhr.onreadystatechange = t.step_func(() => {
                    if (xhr.readyState === 4) {
                        actual.push(xhr.readyState);
                    }
                });
                xhr.onloadstart = t.step_func((e: any) => { actual.push(e.type); });
                xhr.onloadend = t.step_func_done((e: any) => {
                    actual.push(e.type);
                    expect(actual).to.deep.equal(expected);
                });
                xhr.onerror = t.step_func((e: any) => { actual.push(e.type); });
                xhr.open("GET", loopbackClosedPortOrigin + "/", true);
                xhr.send();
            });
        });

        // xhr/xmlhttprequest-network-error.htm, with a refused connection in place of a redirect loop.
        it("has empty members during a network error", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                client.onreadystatechange = t.step_func(() => {
                    expect(client.status).to.equal(0, "status");
                    expect(client.statusText).to.equal("", "statusText");
                    expect(client.getAllResponseHeaders()).to.equal("", "getAllResponseHeaders");
                    expect(client.getResponseHeader("content-type")).to.equal(null, "getResponseHeader");
                    expect(client.responseText).to.equal("", "responseText");
                    expect(client.responseURL).to.equal("", "responseURL");
                    if (client.readyState === 4) {
                        t.done();
                    }
                });
                client.open("GET", loopbackClosedPortOrigin + "/");
                client.send(null);
            });
        });
    });

    describe("abort()", function () {
        // xhr/event-abort.any.js
        it("fires abort", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                let done = false;
                client.onabort = t.step_func(() => {
                    done = true;
                    t.done();
                });
                client.open("GET", resources + "well-formed.xml");
                client.send(null);
                client.abort();
                t.step_timeout(() => {
                    expect(done, "onabort not called after 4 ms").to.equal(true);
                }, 4);
            });
        });

        // xhr/abort-after-send.any.js
        it("after send() fires readystatechange, abort and loadend synchronously and resets the request", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                let control_flag = false;
                const recorded = prepare_xhr_for_event_order_test(client);
                client.addEventListener("readystatechange", t.step_func(() => {
                    if (client.readyState === 4) {
                        control_flag = true;
                        expect(client.responseText).to.equal("");
                        expect(client.status).to.equal(0);
                        expect(client.statusText).to.equal("");
                        expect(client.getAllResponseHeaders()).to.equal("");
                        expect(client.getResponseHeader("Content-Type")).to.equal(null);
                    }
                }));
                client.open("GET", resources + "well-formed.xml", true);
                client.send(null);
                client.abort();
                expect(control_flag).to.equal(true);
                expect(client.readyState).to.equal(0);
                expect(recorded).to.deep.equal([1, "loadstart(0,0,false)", 4, "abort(0,0,false)", "loadend(0,0,false)"]);
                t.done();
            });
        });

        // xhr/abort-event-order.htm
        it("in loadstart fires readystatechange, abort and loadend and leaves the request UNSENT", function () {
            return async_test((t) => {
                const xhr = new XMLHttpRequest();
                const recorded = prepare_xhr_for_event_order_test(xhr);
                xhr.addEventListener("loadstart", t.step_func(() => {
                    expect(xhr.readyState, "Loadstart event should fire in readyState 1").to.equal(1);
                    xhr.abort();
                    expect(recorded).to.deep.equal([1, "loadstart(0,0,false)", 4, "abort(0,0,false)", "loadend(0,0,false)"]);
                    expect(xhr.readyState, "state should be UNSENT").to.equal(0);
                    t.done();
                }));
                xhr.open("GET", resources + "content.py", true);
                xhr.send();
            });
        });

        // xhr/abort-during-done.window.js (async)
        it("during DONE resets the request without firing readystatechange", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                const result: number[] = [];
                const expected = [1, 2, 3, 4];
                client.onreadystatechange = t.step_func(() => {
                    result.push(client.readyState);
                    if (client.readyState === 4) {
                        expect(client.readyState).to.equal(4);
                        expect(client.status).to.equal(200);
                        client.abort();
                        expect(client.readyState).to.equal(0);
                        expect(client.status).to.equal(0);
                        expect(client.statusText).to.equal("");
                        expect(client.getAllResponseHeaders()).to.equal("");
                        t.step_timeout(() => {
                            expect(result).to.deep.equal(expected);
                            t.done();
                        }, 100); // wait a bit in case XHR timeout causes spurious event
                    }
                });
                client.open("GET", resources + "well-formed.xml");
                client.send(null);
            });
        });
    });

    describe("timeout", function () {
        // xhr/event-timeout.any.js
        it("fires timeout", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                let done = false;
                client.ontimeout = t.step_func(() => {
                    expect(client.readyState).to.equal(4);
                    done = true;
                    t.done();
                });
                client.timeout = 5;
                client.open("GET", resources + "delay.py?ms=20000");
                client.send(null);
                t.step_timeout(() => {
                    expect(done, "ontimeout not called.").to.equal(true);
                }, 1000);
            });
        });
    });

    describe("redirects", function () {
        // xhr/send-redirect.htm, for the Fetch redirect statuses with GET.
        function redirect(code: number, redirectLocation: string) {
            it(`follows a ${code} redirect to ${decodeURIComponent(redirectLocation)}`, function () {
                return async_test((t) => {
                    const client = new XMLHttpRequest();
                    client.onreadystatechange = t.step_func(() => {
                        if (client.readyState === 4) {
                            expect(client.getResponseHeader("x-request-method")).to.equal("GET");
                            expect(client.status).to.equal(200);
                            t.done();
                        }
                    });
                    client.open("GET", resources + `redirect.py?location=${redirectLocation}&code=${code}`);
                    client.send(null);
                });
            });
        }

        const redirectedLocation = encodeURIComponent("redirect.py?location=content.py");
        for (const code of [301, 302, 303, 307, 308]) {
            redirect(code, "content.py");
        }
        for (const code of [301, 302, 303, 307]) {
            redirect(code, redirectedLocation);
        }
    });
});
