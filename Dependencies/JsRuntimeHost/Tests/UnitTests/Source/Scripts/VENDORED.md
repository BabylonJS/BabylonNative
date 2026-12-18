# Vendored code

- **Source:** https://github.com/web-platform-tests/wpt
- **Revision:** 1a552156513b76aec6a7d6b325c8b07c2ed2fafd
- **Upstream paths:** `xhr/`, `fetch/api/`
- **License:** 3-Clause BSD License (full text in `../../../../../../NOTICE.md`)

## Ported files

- `tests.xmlHttpRequest.wpt.ts`: ported from `xhr/`:
  - `xhr/getallresponseheaders.htm`
  - `xhr/getallresponseheaders-status.htm`
  - `xhr/getresponseheader.any.js`
  - `xhr/getresponseheader-case-insensitive.htm`
  - `xhr/status-async.htm`
  - `xhr/status-error.htm`
  - `xhr/responseurl.html`
  - `xhr/responseurl-after-abort.any.js`
  - `xhr/event-load.any.js`
  - `xhr/event-loadstart.any.js`
  - `xhr/event-loadend.any.js`
  - `xhr/send-response-event-order.htm`
  - `xhr/event-error.sub.any.js`
  - `xhr/send-network-error-async-events.sub.htm`
  - `xhr/xmlhttprequest-network-error.htm`
  - `xhr/event-abort.any.js`
  - `xhr/abort-after-send.any.js`
  - `xhr/abort-event-order.htm`
  - `xhr/abort-during-done.window.js`
  - `xhr/event-timeout.any.js`
  - `xhr/send-redirect.htm`
  - `xhr/resources/xmlhttprequest-event-order.js`
- `tests.fetch.wpt.ts`: ported from `fetch/api/`:
  - `fetch/api/basic/header-value-combining.any.js`
  - `fetch/api/headers/headers-combine.any.js`
  - `fetch/api/basic/response-url.sub.any.js`
  - `fetch/api/redirect/redirect-method.any.js`
  - `fetch/api/redirect/redirect-count.any.js`
  - `fetch/api/basic/scheme-others.sub.any.js`
- `../../../../../UrlLib/Tests/Support/Source/LoopbackHttpServer.cpp`: offline HTTP/1.1 test server serving the WPT resource endpoints (`xhr/resources/*`, `fetch/api/resources/redirect.py`) under the same paths.

## Harness adaptations

- Translated from WPT `testharness.js` (`async_test`, `promise_test`, `assert_*`) to Mocha/Chai (`it`, `expect`, local `async_test` shim).
- Network-error tests (`xhr/event-error.sub.any.js`, `xhr/send-network-error-async-events.sub.htm`, `xhr/xmlhttprequest-network-error.htm`) target the local refused loopback port (`loopbackClosedPortOrigin`) instead of an external unresolvable host or redirect loop so tests run deterministically offline.
- Tests and sub-cases exercising Web API surfaces not implemented by the `JsRuntimeHost` polyfills are omitted rather than weakened:
  - No synchronous XHR (`open(..., false)`), `HEAD` or custom HTTP methods (`CHICKEN`, etc.), `XMLHttpRequestUpload`, `ProgressEvent` constructor (`instanceof ProgressEvent`), `Document` / `responseXML`, or streaming incremental `LOADING` delivery (`xhr/event-readystatechange-loaded.any.js` / `trickle.py`).
  - `Headers` iteration uses `forEach()` only (`fetch/api/headers/headers-combine.any.js`).
  - `header-content-length-twice.asis`, `headers-some-are-empty.asis`, and the pathless origin URL in `fetch/api/basic/response-url.sub.any.js` are omitted because platform HTTP stacks disagree on duplicate `Content-Length`, control characters in header values, and trailing-slash normalization.
  - `xhr/send-redirect.htm` covers the Fetch redirect statuses (`301`, `302`, `303`, `307`, `308`) with `GET`.

## Platform exclusions

Imported WPT tests preserve the exact upstream assertions and exclude only cases a platform backend cannot meet:

- `tests.xmlHttpRequest.wpt.ts` — `xhr/status-async.htm`:
  - Excluded on `macOS`, `iOS`, and `Android` because Apple (`NSURLSession`) and Android (`HttpURLConnection`) do not expose custom HTTP/1.x status-line reason phrases (tracked in [BabylonJS/BabylonNative#2305](https://github.com/BabylonJS/BabylonNative/issues/2305); remove each platform's exclusion once its backend exposes HTTP/1.x wire reason phrases).
  - Rows with status `>= 400` and non-empty body are excluded on `Win32`, `UWP`, and `Android` because `UrlRequest_Windows_Shared.h` and `UrlRequest_Android.cpp` do not read non-2xx error response bodies (tracked in [BabylonJS/BabylonNative#2306](https://github.com/BabylonJS/BabylonNative/issues/2306); remove each platform's exclusion once its backend reads non-2xx bodies).

## Local files

All other test files in this directory — including `tests.xmlHttpRequest.native.ts`, `tests.fetch.native.ts`, `tests.xmlHttpRequest.ts`, `tests.fetch.ts`, and this `VENDORED.md` — are authored and owned by Babylon Native.
