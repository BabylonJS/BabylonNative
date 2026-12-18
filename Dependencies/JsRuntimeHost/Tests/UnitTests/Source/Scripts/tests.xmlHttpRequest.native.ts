// Babylon Native-owned XMLHttpRequest conformance and regression tests.
// Imported web-platform-tests cases live separately in tests.xmlHttpRequest.wpt.ts (see VENDORED.md).

import { expect } from "chai";

// UrlRequest_Windows_Shared.h serves Win32 and UWP identically: both expose HTTP/1.x wire reason
// phrases and neither reads non-2xx error-status response bodies.
const isWindows = hostPlatform === "Win32" || hostPlatform === "UWP";
// Tracked in BabylonJS/BabylonNative#2305 (Apple/Android custom HTTP/1.x reason phrases).
const exposesReasonPhrase = hostPlatform === "Unix" || isWindows;
// Tracked in BabylonJS/BabylonNative#2306 (Windows/Android non-2xx response bodies).
const exposesErrorStatusBody = !isWindows && hostPlatform !== "Android";

const standardReasonPhrases: { [status: number]: string } = {
    200: "OK", 204: "No Content", 401: "Unauthorized", 402: "Payment Required", 404: "Not Found",
    502: "Bad Gateway", 503: "Service Unavailable", 699: "",
};

// Chakra does not define globalThis; a non-strict Function returns the global object.
const globalObject: any = Function("return this")();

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

function withGlobalPropertyOverride<T>(name: string, descriptor: PropertyDescriptor, body: () => T): T {
    const original = Object.getOwnPropertyDescriptor(globalObject, name);
    Object.defineProperty(globalObject, name, descriptor);
    try {
        return body();
    } finally {
        if (original) {
            Object.defineProperty(globalObject, name, original);
        } else {
            delete globalObject[name];
        }
    }
}

async function withGlobalPropertyOverrideAsync<T>(name: string, descriptor: PropertyDescriptor, body: () => Promise<T>): Promise<T> {
    const original = Object.getOwnPropertyDescriptor(globalObject, name);
    Object.defineProperty(globalObject, name, descriptor);
    try {
        return await body();
    } finally {
        if (original) {
            Object.defineProperty(globalObject, name, original);
        } else {
            delete globalObject[name];
        }
    }
}

// Verifies the test host reports one of the platform names from JsRuntimeHost's CMakeLists.txt
// so platform capability predicates cannot silently fall through.
describe("Test host", function () {
    it("reports the platform it runs on", function () {
        expect(["Android", "iOS", "macOS", "UWP", "Win32", "Unix"]).to.include(hostPlatform);
    });
});

describe("XMLHttpRequest (Babylon Native)", function () {
    this.timeout(10000);

    const resources = loopbackHttpOrigin + "/xhr/resources/";

    describe("status and platform reason-phrase fallback", function () {
        // Exercises status codes, headers, and per-backend statusText/body behavior on every
        // platform, including Apple/Android where xhr/status-async.htm is excluded under
        // BabylonJS/BabylonNative#2305 and Windows/Android under BabylonJS/BabylonNative#2306.
        const statuses: Array<[number, string, string, string]> = [
            [204, "UNICORNSWIN", "", ""],
            [401, "OH HELLO", "Not today.", ""],
            [402, "FIVE BUCKS", "<x>402</x>", "text/xml"],
            [502, "lowercase", "SWEET POTATO", "text/plain"],
            [503, "HOUSTON WE HAVE A", "503", "text/plain"],
            [699, "WAY OUTTA RANGE", "699", "text/plain"],
        ];
        for (const [code, text, content, type] of statuses) {
            it(`reports status ${code} and platform statusText`, function () {
                return async_test((t) => {
                    const client = new XMLHttpRequest();
                    client.onreadystatechange = t.step_func(() => {
                        if (client.readyState > 1) {
                            expect(client.status).to.equal(code);
                            expect(client.statusText).to.equal(exposesReasonPhrase ? text : standardReasonPhrases[code]);
                            expect(client.getResponseHeader("X-Request-Method")).to.equal("GET");
                            if (client.readyState === 4) {
                                if (code < 400 || exposesErrorStatusBody) {
                                    expect(client.responseText).to.equal(content);
                                }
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
    });

    describe("responseURL", function () {
        it("excludes the fragment", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                client.onloadend = t.step_func_done(() => {
                    expect(client.status).to.equal(200);
                    expect(client.responseURL).to.equal(resources + "well-formed.xml");
                });
                client.open("GET", resources + "well-formed.xml#fragment");
                client.send();
            });
        });
    });

    describe("single-chunk readyState delivery", function () {
        // UrlLib delivers responses in one piece, so readyState advances OPENED -> HEADERS_RECEIVED
        // -> LOADING -> DONE once per response rather than emitting multiple LOADING events.
        it("goes through OPENED, HEADERS_RECEIVED, LOADING and DONE in order", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                const states: number[] = [];
                client.onreadystatechange = t.step_func(() => {
                    states.push(client.readyState);
                    if (client.readyState === 4) {
                        expect(states).to.deep.equal([1, 2, 3, 4]);
                        t.done();
                    }
                });
                client.open("GET", resources + "well-formed.xml");
                client.send(null);
            });
        });
    });

    describe("abort() events, state, and diagnostics", function () {
        // Verifies JS event sequence and state reset when abort() is called while awaiting a
        // delayed response. Transport-level interruption is verified natively by
        // UrlRequestErrorReporting.AbortInterruptsInFlightRequest.
        it("fires readystatechange, abort and loadend and resets state when aborted while awaiting a delayed response", function () {
            return async_test((t) => {
                const client: any = new XMLHttpRequest();
                const recorded = prepare_xhr_for_event_order_test(client);
                const diagnostics: Array<{ event: string; code: string; detail: string }> = [];
                client.addEventListener("abort", t.step_func(() => {
                    diagnostics.push({ event: "abort", code: client.errorCode, detail: client.errorDetail });
                }));
                client.addEventListener("loadend", t.step_func(() => {
                    diagnostics.push({ event: "loadend", code: client.errorCode, detail: client.errorDetail });
                }));
                client.open("GET", resources + "delay.py?ms=20000");
                client.send(null);
                setTimeout(t.step_func(() => {
                    client.abort();
                    expect(recorded).to.deep.equal([1, "loadstart(0,0,false)", 4, "abort(0,0,false)", "loadend(0,0,false)"]);
                    expect(client.readyState).to.equal(0);
                    expect(client.status).to.equal(0);
                    expect(diagnostics).to.deep.equal([
                        { event: "abort", code: "", detail: "" },
                        { event: "loadend", code: "", detail: "" },
                    ]);
                    t.done();
                }), 100);
            });
        });

        it("does not emit further events when an aborted transfer settles", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                const recorded = prepare_xhr_for_event_order_test(client);
                client.open("GET", resources + "well-formed.xml", true);
                client.send(null);
                client.abort();
                expect(recorded).to.deep.equal([1, "loadstart(0,0,false)", 4, "abort(0,0,false)", "loadend(0,0,false)"]);
                t.step_timeout(() => {
                    expect(recorded).to.have.lengthOf(5);
                    expect(client.readyState).to.equal(0);
                    t.done();
                }, 200);
            });
        });
    });

    describe("timeout", function () {
        it("enables timeout when changed from 0 to a positive value mid-request", function () {
            return async_test((t) => {
                const client: any = new XMLHttpRequest();
                client.ontimeout = t.step_func_done(() => {
                    expect(client.readyState).to.equal(4);
                    expect(client.errorCode).to.equal("");
                    expect(client.errorDetail).to.equal("");
                });
                client.onload = t.unreached_func("should have timed out");
                client.open("GET", resources + "delay.py?ms=20000");
                client.send(null);
                t.step_timeout(() => {
                    client.timeout = 100;
                }, 30);
            });
        });

        it("disables timeout when changed to 0 mid-request", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                client.ontimeout = t.unreached_func("timeout should have been cancelled");
                client.onload = t.step_func_done(() => {
                    expect(client.status).to.equal(200);
                    expect(client.responseText).to.equal("TEST_DELAY");
                });
                client.timeout = 450;
                client.open("GET", resources + "delay.py?ms=700");
                client.send(null);
                t.step_timeout(() => {
                    client.timeout = 0;
                }, 40);
            });
        });

        // At ~400 ms after send(), lower timeout to 450 ms: a deadline relative to send() expires
        // near ~450 ms (~50 ms after change), whereas a restarted timer would expire near ~850 ms
        // (>= 450 ms after change). Both bounds separate the two outcomes cleanly.
        it("shortens timeout relative to send() time mid-request", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                const startedAt = Date.now();
                let changedAt = 0;
                client.ontimeout = t.step_func_done(() => {
                    const now = Date.now();
                    expect(client.readyState).to.equal(4);
                    expect(changedAt).to.be.above(0);
                    expect(now - changedAt, "timer restarted instead of keeping send() deadline").to.be.below(300);
                    expect(now - startedAt, "total elapsed exceeded relative-to-send() bound").to.be.below(700);
                });
                client.onload = t.unreached_func("should have timed out");
                client.timeout = 15000;
                client.open("GET", resources + "delay.py?ms=20000");
                client.send(null);
                t.step_timeout(() => {
                    changedAt = Date.now();
                    client.timeout = 450;
                }, 400);
            });
        });

        // At ~400 ms after send(), lower timeout to 350 ms (already elapsed): relative to send()
        // expires immediately (~0 ms after change, ~400 ms from send), whereas a restarted timer
        // would wait another 350 ms (>= 350 ms after change, >= 750 ms from send).
        it("fires timeout asynchronously when shortened below elapsed time mid-request", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                const startedAt = Date.now();
                let changedAt = 0;
                let timedOut = false;
                client.ontimeout = t.step_func_done(() => {
                    const now = Date.now();
                    timedOut = true;
                    expect(client.readyState).to.equal(4);
                    expect(changedAt).to.be.above(0);
                    expect(now - changedAt, "timer restarted instead of expiring immediately").to.be.below(200);
                    expect(now - startedAt, "total elapsed exceeded immediate-expiry bound").to.be.below(650);
                });
                client.onload = t.unreached_func("should have timed out");
                client.timeout = 15000;
                client.open("GET", resources + "delay.py?ms=20000");
                client.send(null);
                t.step_timeout(() => {
                    changedAt = Date.now();
                    client.timeout = 350;
                    // Setting timeout must not dispatch synchronously inside the setter.
                    expect(timedOut).to.equal(false);
                    expect(client.readyState).to.equal(1);
                }, 400);
            });
        });

        it("extends timeout when increased mid-request", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                client.ontimeout = t.unreached_func("timeout should have been extended");
                client.onload = t.step_func_done(() => {
                    expect(client.status).to.equal(200);
                    expect(client.responseText).to.equal("TEST_DELAY");
                });
                client.timeout = 400;
                client.open("GET", resources + "delay.py?ms=700");
                client.send(null);
                t.step_timeout(() => {
                    client.timeout = 5000;
                }, 40);
            });
        });

        it("applies Web IDL unsigned long conversion to timeout values", function () {
            const client: any = new XMLHttpRequest();
            const cases: Array<[any, number]> = [
                [0, 0],
                [-0, 0],
                [1.9, 1],
                [-0.9, 0],
                [-1, 0xFFFFFFFF],
                [-2, 0xFFFFFFFE],
                [NaN, 0],
                [Infinity, 0],
                [-Infinity, 0],
                [0xFFFFFFFF, 0xFFFFFFFF],
                [0x100000000, 0],
                [0x100000005, 5],
                ["250", 250],
                [null, 0],
                [undefined, 0],
                [true, 1],
                [{ valueOf() { return 42; } }, 42],
            ];
            for (const [input, expected] of cases) {
                client.timeout = input;
                expect(client.timeout, `timeout for ${String(input)}`).to.equal(expected);
            }
        });

        it("bounds signed timer waits and checks the monotonic deadline for timeouts above INT32_MAX", async function () {
            const INT32_MAX = 0x7FFFFFFF;
            const realSetTimeout = globalObject.setTimeout;
            const scheduledDelays: number[] = [];
            let triggeredEarlyOnce = false;

            await withGlobalPropertyOverrideAsync(
                "setTimeout",
                {
                    configurable: true,
                    writable: true,
                    enumerable: true,
                    value: function (cb: () => void, delay: number) {
                        scheduledDelays.push(delay);
                        if (!triggeredEarlyOnce && delay === INT32_MAX) {
                            // Simulate an early timer wakeup (or completion of the first INT32_MAX
                            // slice) well before the real 0xFFFFFFFF ms deadline: XHR must check
                            // the monotonic deadline and reschedule instead of firing timeout.
                            triggeredEarlyOnce = true;
                            return realSetTimeout(cb, 5);
                        }
                        return realSetTimeout(cb, delay);
                    },
                },
                () => async_test((t) => {
                    const client = new XMLHttpRequest();
                    client.ontimeout = t.unreached_func("0xFFFFFFFF timeout must not expire immediately");
                    client.onload = t.step_func_done(() => {
                        expect(client.status).to.equal(200);
                        expect(client.responseText).to.equal("TEST_DELAY");
                        expect(scheduledDelays.length).to.be.at.least(2);
                        for (const delay of scheduledDelays) {
                            expect(delay).to.be.at.least(0);
                            expect(delay).to.be.at.most(INT32_MAX);
                        }
                    });
                    client.timeout = -1; // Web IDL unsigned long -> 0xFFFFFFFF (> INT32_MAX)
                    expect(client.timeout).to.equal(0xFFFFFFFF);
                    client.open("GET", resources + "delay.py?ms=100");
                    client.send(null);
                })
            );
        });
    });

    describe("reentrant JavaScript during timer operations", function () {
        it("handles a setTimeout getter calling abort() during send() cleanly", function () {
            const realSetTimeout = globalObject.setTimeout;
            let abortCount = 0;
            let loadendCount = 0;

            const client = new XMLHttpRequest();
            client.timeout = 500;
            client.onabort = () => { abortCount++; };
            client.onloadend = () => { loadendCount++; };
            client.open("GET", resources + "delay.py?ms=5000");

            let reentered = false;
            withGlobalPropertyOverride(
                "setTimeout",
                {
                    configurable: true,
                    enumerable: true,
                    get() {
                        if (!reentered) {
                            reentered = true;
                            client.abort();
                        }
                        return realSetTimeout;
                    },
                },
                () => {
                    client.send(null);
                }
            );

            expect(reentered).to.equal(true);
            expect(abortCount).to.equal(1);
            expect(loadendCount).to.equal(1);
            expect(client.readyState).to.equal(0);
        });

        it("leaves the original request usable when setTimeout throws during send()", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                client.timeout = 5000;
                client.open("GET", resources + "content.py?content=retry-ok");

                expect(() => {
                    withGlobalPropertyOverride(
                        "setTimeout",
                        {
                            configurable: true,
                            writable: true,
                            enumerable: true,
                            value() {
                                throw new Error("setTimeout setup failure");
                            },
                        },
                        () => {
                            client.send(null);
                        }
                    );
                }).to.throw("setTimeout setup failure");

                // After failed timer setup, the original opened request must remain sendable.
                expect(client.readyState).to.equal(1);
                client.onload = t.step_func_done(() => {
                    expect(client.status).to.equal(200);
                    expect(client.responseText).to.equal("retry-ok");
                });
                client.onerror = t.unreached_func("retry send should succeed");
                client.send(null);
            });
        });

        it("does not clobber a replacement request when setTimeout reopens, sends, and throws", function () {
            return async_test((t) => {
                const realSetTimeout = globalObject.setTimeout;
                const client = new XMLHttpRequest();
                client.timeout = 5000;
                client.onload = t.step_func_done(() => {
                    expect(client.status).to.equal(200);
                    expect(client.responseText).to.equal("replacement-ok");
                });
                client.onerror = t.unreached_func("replacement request should not fail");
                client.open("GET", resources + "delay.py?ms=20000");

                let threw = false;
                let replaced = false;
                try {
                    withGlobalPropertyOverride(
                        "setTimeout",
                        {
                            configurable: true,
                            writable: true,
                            enumerable: true,
                            value(cb: () => void, ms: number) {
                                if (!replaced) {
                                    replaced = true;
                                    // Restore real setTimeout for the replacement request, open+send
                                    // the replacement, then throw back to the outer send().
                                    Object.defineProperty(globalObject, "setTimeout", {
                                        configurable: true,
                                        writable: true,
                                        enumerable: true,
                                        value: realSetTimeout,
                                    });
                                    client.open("GET", resources + "content.py?content=replacement-ok");
                                    client.send(null);
                                    throw new Error("outer setTimeout threw after replacement");
                                }
                                return realSetTimeout(cb, ms);
                            },
                        },
                        () => {
                            client.send(null);
                        }
                    );
                } catch (e: any) {
                    threw = true;
                    expect(e.message).to.equal("outer setTimeout threw after replacement");
                }
                expect(threw).to.equal(true);
                expect(replaced).to.equal(true);
            });
        });

        it("handles clearTimeout calling open() and send() during abort() without clobbering the new request", function () {
            return async_test((t) => {
                const realClearTimeout = globalObject.clearTimeout;
                const client = new XMLHttpRequest();
                const events: string[] = [];
                client.timeout = 5000;
                client.onabort = t.step_func(() => { events.push("abort"); });
                client.onload = t.step_func(() => {
                    events.push("load:" + client.responseText);
                });
                client.onloadend = t.step_func(() => {
                    events.push("loadend");
                    if (client.responseText === "after-clear") {
                        expect(events).to.deep.equal(["load:after-clear", "loadend"]);
                        t.done();
                    }
                });

                client.open("GET", resources + "delay.py?ms=20000");
                client.send(null);

                let reentered = false;
                withGlobalPropertyOverride(
                    "clearTimeout",
                    {
                        configurable: true,
                        writable: true,
                        enumerable: true,
                        value(id: number) {
                            realClearTimeout(id);
                            if (!reentered) {
                                reentered = true;
                                client.open("GET", resources + "content.py?content=after-clear");
                                client.send(null);
                            }
                        },
                    },
                    () => {
                        client.abort();
                    }
                );

                expect(reentered).to.equal(true);
            });
        });
    });

    describe("throwing open() validation", function () {
        it("does not cancel an in-flight request when open() throws for an invalid method or URL", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                const events: string[] = [];
                client.onload = t.step_func(() => {
                    events.push("load");
                    expect(client.status).to.equal(200);
                    expect(client.responseText).to.equal("TEST_DELAY");
                });
                client.onabort = t.unreached_func("throwing open() must not abort in-flight request");
                client.onerror = t.unreached_func("throwing open() must not error in-flight request");
                client.onloadend = t.step_func_done(() => {
                    events.push("loadend");
                    expect(events).to.deep.equal(["load", "loadend"]);
                });

                client.open("GET", resources + "delay.py?ms=150");
                client.send(null);

                expect(() => client.open("G ET", resources + "content.py")).to.throw();
                expect(() => client.open("GET", "noscheme.glb")).to.throw();
                expect(client.readyState).to.equal(1);
            });
        });
    });

    describe("reopening during response delivery", function () {
        it("delivers load and loadend when open() is called during DONE readystatechange", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                const events: string[] = [];
                let reopened = false;

                client.onreadystatechange = t.step_func(() => {
                    events.push("rs:" + client.readyState);
                    if (client.readyState === 4 && !reopened) {
                        reopened = true;
                        client.open("GET", resources + "content.py?content=second");
                    }
                });
                client.onload = t.step_func(() => {
                    events.push("load:" + client.readyState);
                });
                client.onloadend = t.step_func_done(() => {
                    events.push("loadend:" + client.readyState);
                    expect(reopened).to.equal(true);
                    // Reopened state (OPENED = 1) is preserved while load and loadend still fire.
                    expect(client.readyState).to.equal(1);
                    expect(events).to.deep.equal(["rs:1", "rs:2", "rs:3", "rs:4", "rs:1", "load:1", "loadend:1"]);
                });

                client.open("GET", resources + "content.py?content=first");
                client.send(null);
            });
        });

        it("delivers load and loadend when open() is called during final progress", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                const events: string[] = [];
                let reopened = false;

                client.onprogress = t.step_func(() => {
                    events.push("progress:" + client.readyState);
                    if (!reopened) {
                        reopened = true;
                        client.open("GET", resources + "content.py?content=second");
                    }
                });
                client.onload = t.step_func(() => {
                    events.push("load:" + client.readyState);
                });
                client.onloadend = t.step_func_done(() => {
                    events.push("loadend:" + client.readyState);
                    expect(reopened).to.equal(true);
                    expect(client.readyState).to.equal(1);
                    expect(events).to.deep.equal(["progress:3", "load:1", "loadend:1"]);
                });

                client.open("GET", resources + "content.py?content=first");
                client.send(null);
            });
        });

        it("delivers abort and loadend when open() is called during DONE readystatechange of abort()", function () {
            const client = new XMLHttpRequest();
            const events: string[] = [];
            let reopened = false;

            client.onreadystatechange = () => {
                events.push("rs:" + client.readyState);
                if (client.readyState === 4 && !reopened) {
                    reopened = true;
                    client.open("GET", resources + "content.py?content=reopened");
                }
            };
            client.onabort = () => { events.push("abort:" + client.readyState); };
            client.onloadend = () => { events.push("loadend:" + client.readyState); };

            client.open("GET", resources + "delay.py?ms=20000");
            client.send(null);
            client.abort();

            expect(reopened).to.equal(true);
            expect(client.readyState).to.equal(1);
            expect(events).to.deep.equal(["rs:1", "rs:4", "rs:1", "abort:1", "loadend:1"]);
        });

        it("suppresses subsequent old-request events when open() is called during HEADERS_RECEIVED", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                const events: string[] = [];
                let reopened = false;

                client.onreadystatechange = t.step_func(() => {
                    events.push("rs:" + client.readyState);
                    if (client.readyState === 2 && !reopened) {
                        reopened = true;
                        client.open("GET", resources + "content.py?content=second");
                        t.step_timeout(() => {
                            expect(client.readyState).to.equal(1);
                            expect(events).to.deep.equal(["rs:1", "rs:2", "rs:1"]);
                            t.done();
                        }, 50);
                    }
                });
                client.onprogress = t.unreached_func("progress must not fire after open() in HEADERS_RECEIVED");
                client.onload = t.unreached_func("load must not fire after open() in HEADERS_RECEIVED");
                client.onloadend = t.unreached_func("loadend must not fire after open() in HEADERS_RECEIVED");

                client.open("GET", resources + "content.py?content=first");
                client.send(null);
            });
        });

        it("does not fire load or a duplicate loadend when abort() is called during final progress", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                const events: string[] = [];

                client.onprogress = t.step_func(() => {
                    events.push("progress");
                    client.abort();
                });
                client.onabort = t.step_func(() => { events.push("abort"); });
                client.onload = t.unreached_func("load must not fire after abort() in progress");
                client.onloadend = t.step_func(() => { events.push("loadend"); });

                client.open("GET", resources + "content.py?content=first");
                client.send(null);

                t.step_timeout(() => {
                    expect(events).to.deep.equal(["progress", "abort", "loadend"]);
                    expect(client.readyState).to.equal(0);
                    t.done();
                }, 150);
            });
        });
    });

    describe("on<event> handler properties", function () {
        it("preserves non-callable objects and clears on non-object primitives", function () {
            const client: any = new XMLHttpRequest();
            expect(client.onload).to.equal(null);

            const nonCallable = { handleEvent() {} };
            client.onload = nonCallable;
            expect(client.onload).to.equal(nonCallable);

            for (const primitive of [null, undefined, 42, "fn", true, false, Symbol("s")]) {
                client.onload = nonCallable;
                expect(client.onload).to.equal(nonCallable);
                client.onload = primitive;
                expect(client.onload).to.equal(null, `expected null after assigning ${String(primitive)}`);
            }
        });

        it("preserves registration position for a non-callable object when later replaced by a function", function () {
            return async_test((t) => {
                const client: any = new XMLHttpRequest();
                const order: string[] = [];
                const placeholder = {};

                // Assigning a non-callable object claims the onload slot before listener-1.
                client.onload = placeholder;
                expect(client.onload).to.equal(placeholder);
                client.addEventListener("load", t.step_func(() => { order.push("listener-1"); }));
                // Replacing the non-callable object with a function must keep that earlier slot.
                client.onload = t.step_func(() => { order.push("onload-fn"); });
                client.onloadend = t.step_func_done(() => {
                    expect(order).to.deep.equal(["onload-fn", "listener-1"]);
                });

                client.open("GET", resources + "content.py?content=ok");
                client.send(null);
            });
        });

        it("skips non-callable objects during dispatch without error", function () {
            return async_test((t) => {
                const client: any = new XMLHttpRequest();
                let handleEventCalled = false;
                let listenerCalled = false;
                const nonCallable = {
                    handleEvent() {
                        handleEventCalled = true;
                    },
                };

                client.onload = nonCallable;
                client.addEventListener("load", t.step_func(() => {
                    listenerCalled = true;
                }));
                client.onloadend = t.step_func_done(() => {
                    expect(handleEventCalled).to.equal(false);
                    expect(listenerCalled).to.equal(true);
                    expect(client.onload).to.equal(nonCallable);
                });

                client.open("GET", resources + "content.py?content=ok");
                client.send(null);
            });
        });

        it("preserves on<event> properties across multiple requests on the same instance", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                const bodies: string[] = [];
                let loadendCount = 0;

                const onLoad = t.step_func(() => {
                    bodies.push(client.responseText);
                });
                const onLoadEnd = t.step_func(() => {
                    loadendCount++;
                    // Both on<event> getters must still return their assigned handlers after DONE.
                    expect(client.onload).to.equal(onLoad);
                    expect(client.onloadend).to.equal(onLoadEnd);

                    if (loadendCount === 1) {
                        // Reuse the same instance without re-assigning onload or onloadend.
                        client.open("GET", resources + "content.py?content=second");
                        client.send(null);
                    } else {
                        expect(bodies).to.deep.equal(["first", "second"]);
                        expect(Object.keys(client)).to.deep.equal([]);
                        t.done();
                    }
                });

                client.onload = onLoad;
                client.onloadend = onLoadEnd;
                client.open("GET", resources + "content.py?content=first");
                client.send(null);
            });
        });
    });

    describe("response visibility by readyState", function () {
        it("keeps responseText and text response empty until LOADING", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                const observed: Array<{ state: number; status: number; responseText: string; response: any }> = [];
                client.onreadystatechange = t.step_func(() => {
                    observed.push({
                        state: client.readyState,
                        status: client.status,
                        responseText: client.responseText,
                        response: client.response,
                    });
                    if (client.readyState === 4) {
                        expect(observed).to.deep.equal([
                            { state: 1, status: 0, responseText: "", response: "" },
                            { state: 2, status: 200, responseText: "", response: "" },
                            { state: 3, status: 200, responseText: "Test Message", response: "Test Message" },
                            { state: 4, status: 200, responseText: "Test Message", response: "Test Message" },
                        ]);
                        t.done();
                    }
                });
                client.open("GET", resources + "content.py?content=Test%20Message");
                client.send(null);
            });
        });

        it("returns null for arraybuffer response until DONE", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                client.responseType = "arraybuffer";
                expect(client.response).to.equal(null);
                const observed: Array<{ state: number; status: number; isNull: boolean; byteLength: number }> = [];
                client.onreadystatechange = t.step_func(() => {
                    const resp = client.response;
                    observed.push({
                        state: client.readyState,
                        status: client.status,
                        isNull: resp === null,
                        byteLength: resp instanceof ArrayBuffer ? resp.byteLength : -1,
                    });
                    if (client.readyState === 4) {
                        expect(observed).to.deep.equal([
                            { state: 1, status: 0, isNull: true, byteLength: -1 },
                            { state: 2, status: 200, isNull: true, byteLength: -1 },
                            { state: 3, status: 200, isNull: true, byteLength: -1 },
                            { state: 4, status: 200, isNull: false, byteLength: 12 },
                        ]);
                        t.done();
                    }
                });
                client.open("GET", resources + "content.py?content=Test%20Message");
                client.send(null);
            });
        });

        it("returns an empty ArrayBuffer for a 0-byte 204 response at DONE and null on network error", function () {
            return async_test((t) => {
                const okClient = new XMLHttpRequest();
                okClient.onload = t.step_func(() => {
                    expect(okClient.status).to.equal(204);
                    expect(okClient.response).to.be.an.instanceof(ArrayBuffer);
                    expect((okClient.response as ArrayBuffer).byteLength).to.equal(0);

                    const errClient = new XMLHttpRequest();
                    errClient.onerror = t.step_func_done(() => {
                        expect(errClient.readyState).to.equal(4);
                        expect(errClient.response).to.equal(null);
                    });
                    errClient.open("GET", loopbackClosedPortOrigin + "/");
                    errClient.responseType = "arraybuffer";
                    errClient.send(null);
                });
                okClient.open("GET", resources + "status.py?code=204");
                okClient.responseType = "arraybuffer";
                okClient.send(null);
            });
        });
    });

    describe("event listener ordering and dispatch mutation", function () {
        it("runs on<event> handlers and addEventListener listeners in registration order", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                const order: string[] = [];
                client.addEventListener("load", t.step_func(() => { order.push("listener-1"); }));
                client.onload = t.step_func(() => { order.push("onload-initial"); });
                client.addEventListener("load", t.step_func(() => { order.push("listener-2"); }));
                // Replacing onload preserves its position between listener-1 and listener-2.
                client.onload = t.step_func(() => { order.push("onload-replaced"); });
                client.onloadend = t.step_func_done(() => {
                    expect(order).to.deep.equal(["listener-1", "onload-replaced", "listener-2"]);
                });
                client.open("GET", resources + "content.py?content=ok");
                client.send(null);
            });
        });

        it("re-registers an on<event> handler at the end after clearing it with null", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                const order: string[] = [];
                client.onload = t.step_func(() => { order.push("onload-old"); });
                client.addEventListener("load", t.step_func(() => { order.push("listener-1"); }));
                client.onload = null;
                client.onload = t.step_func(() => { order.push("onload-new"); });
                client.onloadend = t.step_func_done(() => {
                    expect(order).to.deep.equal(["listener-1", "onload-new"]);
                });
                client.open("GET", resources + "content.py?content=ok");
                client.send(null);
            });
        });

        it("keeps on<event> separate from addEventListener/removeEventListener for the same function", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                let calls = 0;
                const shared = t.step_func(() => { calls++; });
                client.onload = shared;
                client.addEventListener("load", shared);
                client.onloadend = t.step_func(() => {
                    expect(calls).to.equal(2);

                    // Removing via removeEventListener must not clear onload.
                    const client2 = new XMLHttpRequest();
                    let calls2 = 0;
                    const shared2 = t.step_func(() => { calls2++; });
                    client2.onload = shared2;
                    client2.removeEventListener("load", shared2);
                    client2.onloadend = t.step_func_done(() => {
                        expect(calls2).to.equal(1);
                    });
                    client2.open("GET", resources + "content.py?content=ok");
                    client2.send(null);
                });
                client.open("GET", resources + "content.py?content=ok");
                client.send(null);
            });
        });

        it("skips listeners and on<event> handlers removed during active dispatch and ignores newly added ones", function () {
            return async_test((t) => {
                const client = new XMLHttpRequest();
                const order: string[] = [];
                const removedListener = t.step_func(() => { order.push("removed-listener"); });
                const addedDuringDispatch = t.step_func(() => { order.push("added-during-dispatch"); });
                const keptListener = t.step_func(() => { order.push("kept-listener"); });

                client.addEventListener("load", t.step_func(() => {
                    order.push("first");
                    client.removeEventListener("load", removedListener);
                    client.onload = null;
                    client.addEventListener("load", addedDuringDispatch);
                }));
                client.addEventListener("load", removedListener);
                client.onload = t.step_func(() => { order.push("removed-onload"); });
                client.addEventListener("load", keptListener);

                client.onloadend = t.step_func_done(() => {
                    expect(order).to.deep.equal(["first", "kept-listener"]);
                });
                client.open("GET", resources + "content.py?content=ok");
                client.send(null);
            });
        });
    });
});
