# Focused Worker conformance regressions

`workers/` holds two files copied unmodified from
[web-platform-tests/wpt](https://github.com/web-platform-tests/wpt);
`VENDORED.md` records the revision. The rest of the WPT checkout and
`testharness.js` are deliberately not vendored.

`bn-regressions/` holds JsRuntimeHost's own tests. Each one links the upstream
test or browser-engine fix it was adapted from:

- `focused-api.js` is a host-native port of eight WPT assertions that found
  real gaps in the initial implementation: worker-global identity and readonly
  behavior, EventTarget removal/targeting, `onmessage` normalization and
  dispatch, `postMessage()`'s return value, and zero-argument `importScripts()`.
- `WorkerGlobalScope-close.js` checks that `close()` preserves same-task
  messages/errors while discarding later tasks.
- `Worker-early-message.js` checks the startup queue and the complementary
  terminate-before-start cleanup path.
- `Worker-run-forever.js` checks JSC interruption during top-level evaluation,
  based on WPT's terminate-during-evaluation regression.
- `Worker-termination-stress.js` repeats shutdown with an inbound task pending,
  guarding the cross-thread destruction pattern fixed by WebKit in July 2026.

`runner.js` launches these tests and the two vendored worker scripts
(`workers/support/Worker-structure-message.js` for structured transfer and
`workers/constructors/Worker/terminate.js` for termination) directly, without
WPT infrastructure, and adapts the document-side structured-clone, transfer,
startup, close, and termination checks to the JsRuntimeHost unit-test host. It
also checks that a throwing structured-clone getter propagates the original
exception and leaves transferables attached, guarding Servo's 2025
exception-clearing regression. The infinite-evaluation case runs only when the
selected engine has a native execution-interrupt hook.
