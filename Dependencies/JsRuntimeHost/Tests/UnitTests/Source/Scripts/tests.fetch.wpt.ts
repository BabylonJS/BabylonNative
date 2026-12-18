// fetch() conformance tests ported from the web-platform-tests project:
//   Source:   https://github.com/web-platform-tests/wpt (directory fetch/api/)
//   Revision: 1a552156513b76aec6a7d6b325c8b07c2ed2fafd
//   Provenance and local modifications: ./VENDORED.md
//
// Copyright © web-platform-tests contributors. Distributed under the 3-Clause BSD License; the
// full text is in NOTICE.md at the root of this repository.
//
// Imported upstream assertions are preserved verbatim; Babylon Native-owned tests live in
// tests.fetch.native.ts and tests.fetch.ts.

import { expect } from "chai";

async function rejection(promise: Promise<unknown>): Promise<any> {
    try {
        await promise;
    } catch (e) {
        return e;
    }
    return undefined;
}

describe("fetch (web-platform-tests)", function () {
    // The timeout of a test in the WPT harness.
    this.timeout(10000);

    const xhrResources = loopbackHttpOrigin + "/xhr/resources/";
    const fetchResources = loopbackHttpOrigin + "/fetch/api/resources/";

    // fetch/api/basic/header-value-combining.any.js (omissions documented in VENDORED.md).
    const combinedHeaders: Array<[string, string, string]> = [
        ["content-length", "0", "header-content-length"],
        ["double-trouble", ", ", "headers-double-empty"],
        ["foo-test", "1, 2, 3", "headers-basic"],
        ["www-authenticate", "1, 2, 3, 4", "headers-www-authenticate"],
    ];
    for (const [name, value, resource] of combinedHeaders) {
        it(`response.headers.get('${name}') expects ${value}`, async function () {
            const response = await fetch(xhrResources + resource + ".asis");
            expect(response.headers.get(name)).to.equal(value);
        });
    }

    // fetch/api/headers/headers-combine.any.js ("Iterate combined values in sorted order"), against
    // the headers of a response: names lower-cased and sorted, values combined.
    it("iterates response headers with combined values in sorted order", async function () {
        const response = await fetch(xhrResources + "headers.asis");
        const expected = [["__custom", "token"], ["also-here", "Mr. PB"], ["ewok", "lego"], ["foo-test", "1, 2"]];
        const visited: string[][] = [];
        response.headers.forEach((value: string, name: string) => {
            visited.push([name, value]);
        });
        expect(visited).to.deep.equal(expected);
    });

    // fetch/api/basic/response-url.sub.any.js (pathless origin URL omitted; see VENDORED.md).
    for (const [fetched, expected] of [["/ada", "/ada"], ["/#", "/"], ["/#ada", "/"]]) {
        it(`Testing response url getter with ${fetched}`, async function () {
            const response = await fetch(loopbackHttpOrigin + fetched);
            expect(response.url).to.equal(loopbackHttpOrigin + expected);
        });
    }

    // fetch/api/redirect/redirect-method.any.js
    it("Response.redirected should be false on not-redirected responses", async function () {
        const response = await fetch(xhrResources + "content.py");
        expect(response.status).to.equal(200);
        expect(response.type).to.equal("basic");
        expect(response.redirected).to.equal(false);
        expect(response.url).to.equal(xhrResources + "content.py");
    });

    // fetch/api/redirect/redirect-method.any.js
    for (const status of [301, 302, 303, 307]) {
        it(`Redirect ${status} with GET`, async function () {
            const response = await fetch(xhrResources + "redirect.py?code=" + status + "&location=content.py");
            expect(response.status).to.equal(200);
            expect(response.type).to.equal("basic");
            expect(response.headers.get("x-request-method")).to.equal("GET");
            expect(response.redirected).to.equal(true);
            expect(response.url).to.equal(xhrResources + "content.py");
        });
    }

    // fetch/api/redirect/redirect-count.any.js: exact Fetch standard 20/21 redirect boundary.
    for (const status of [301, 302, 303, 307, 308]) {
        it(`Redirect ${status} 20 times`, async function () {
            const maxCount = 20;
            const url = fetchResources + "redirect.py?redirect_status=" + status + "&max_count=" + maxCount + "&location=" + encodeURIComponent(fetchResources + "redirect.py");
            const response = await fetch(url);
            expect(response.status).to.equal(200);
            expect(response.redirected).to.equal(true);
            expect(await response.text()).to.equal(maxCount.toString());
        });

        it(`Redirect ${status} 21 times`, async function () {
            const maxCount = 21;
            const url = fetchResources + "redirect.py?redirect_status=" + status + "&max_count=" + maxCount + "&location=" + encodeURIComponent(fetchResources + "redirect.py");
            const error = await rejection(fetch(url));
            expect(error).to.be.an.instanceof(TypeError);
        });
    }

    // fetch/api/basic/scheme-others.sub.any.js, for the first few of its schemes.
    for (const scheme of ["aaa", "cap", "cid"]) {
        it(`Fetching ${scheme}://127.0.0.1/ is KO`, async function () {
            const error = await rejection(fetch(loopbackHttpOrigin.replace("http", scheme) + "/"));
            expect(error).to.be.an.instanceof(TypeError);
        });
    }
});
