// Babylon Native-owned fetch() conformance and regression tests.
// Imported web-platform-tests cases live separately in tests.fetch.wpt.ts (see VENDORED.md).

import { expect } from "chai";

// UrlRequest_Windows_Shared.h serves Win32 and UWP identically.
const isWindows = hostPlatform === "Win32" || hostPlatform === "UWP";
// Tracked in BabylonJS/BabylonNative#2305 (Apple/Android custom HTTP/1.x reason phrases).
const exposesReasonPhrase = hostPlatform === "Unix" || isWindows;
// Tracked in BabylonJS/BabylonNative#2307 (Apple NSURLSession / Unix libcurl empty Location
// redirect handling and Unix POST support).
const followsEmptyLocationPostRedirect = isWindows || hostPlatform === "Android";

async function rejection(promise: Promise<unknown>): Promise<any> {
    try {
        await promise;
    } catch (e) {
        return e;
    }
    return undefined;
}

describe("fetch (Babylon Native)", function () {
    this.timeout(10000);

    const xhrResources = loopbackHttpOrigin + "/xhr/resources/";
    const fetchResources = loopbackHttpOrigin + "/fetch/api/resources/";

    it("statusText is the reason phrase of an HTTP/1.1 response", async function () {
        const ok = await fetch(xhrResources + "status.py?code=200&text=" + encodeURIComponent("OH HELLO"));
        expect(ok.status).to.equal(200);
        expect(ok.ok).to.equal(true);
        expect(ok.statusText).to.equal(exposesReasonPhrase ? "OH HELLO" : "OK");

        const notFound = await fetch(xhrResources + "status.py?code=404&text=" + encodeURIComponent("NOT HERE"));
        expect(notFound.status).to.equal(404);
        expect(notFound.ok).to.equal(false);
        expect(notFound.statusText).to.equal(exposesReasonPhrase ? "NOT HERE" : "Not Found");
    });

    for (const status of [301, 302, 303, 307, 308]) {
        it(`Redirect ${status} 5 times`, async function () {
            const maxCount = 5;
            const url = fetchResources + "redirect.py?redirect_status=" + status + "&max_count=" + maxCount + "&location=" + encodeURIComponent(fetchResources + "redirect.py");
            const response = await fetch(url);
            expect(response.status).to.equal(200);
            expect(response.redirected).to.equal(true);
            expect(await response.text()).to.equal(maxCount.toString());
        });
    }

    // A -> B -> A redirect cycle returns to the original URL, so Response.redirected must track
    // actual redirects rather than comparing the final URL to the requested one.
    for (const status of [302, 307]) {
        it(`Response.redirected is true for a ${status} A -> B -> A redirect cycle`, async function () {
            const urlA = loopbackHttpOrigin + `/redirect-cycle/a?id=fetch-cycle-${status}&code=${status}`;
            const response = await fetch(urlA);
            expect(response.status).to.equal(200);
            expect(response.url).to.equal(urlA);
            expect(response.redirected).to.equal(true);
            expect(await response.text()).to.equal("CYCLE_COMPLETE");
        });
    }

    // RFC 9110 section 15.4 / Fetch section 4.4: a present-but-empty Location header resolves
    // against the current request URL, switching POST -> 303 -> GET on the same URL.
    // Excluded on Apple and Unix (BabylonJS/BabylonNative#2307; remove each platform's exclusion
    // once its backend follows empty Location redirects and Unix supports POST).
    (followsEmptyLocationPostRedirect ? it : it.skip)("follows a 303 redirect with an empty Location header using GET to the same URL", async function () {
        const url = loopbackHttpOrigin + "/redirect-empty-location";
        const response = await fetch(url, { method: "POST", body: "payload" });
        expect(response.status).to.equal(200);
        expect(response.redirected).to.equal(true);
        expect(response.url).to.equal(url);
        expect(response.headers.get("x-request-method")).to.equal("GET");
        expect(await response.text()).to.equal("EMPTY_LOCATION_FOLLOWED");
    });

    it("does not follow a 303 response with no Location header", async function () {
        const url = loopbackHttpOrigin + "/redirect-missing-location";
        const response = await fetch(url);
        expect(response.status).to.equal(303);
        expect(response.redirected).to.equal(false);
        expect(response.url).to.equal(url);
    });

    it("resolves for an HTTP error status", async function () {
        for (const status of [400, 404, 500, 503]) {
            const response = await fetch(xhrResources + "status.py?code=" + status);
            expect(response.status).to.equal(status);
            expect(response.ok).to.equal(false);
            expect(response.redirected).to.equal(false);
        }
    });

    it("rejects with a TypeError for a refused connection", async function () {
        const error = await rejection(fetch(loopbackClosedPortOrigin + "/"));
        expect(error).to.be.an.instanceof(TypeError);
    });
});
