# Node-API conformance tests

`NodeApiTests` runs JavaScript tests against dynamically loaded native addons through `node_lite`, a minimal test host rather than a Node.js implementation. Each desktop test runs in a separate process. Addons resolve the host's Node-API implementation; they must not link a second static copy of the runtime.

The suite is built with `JSRUNTIMEHOST_TESTS=ON` and `JSRUNTIMEHOST_NODE_API_TESTS=ON` for desktop C Node-API engines; the second option is off by default, so app builds do not compile the addons or change the `napi` library type. JSI is excluded because its C++ shim does not implement the C addon interface. Build the `NodeApiTests` target and run the executable from its output directory. The build stages JavaScript assets, addons, and engine runtime libraries there.

## Source

`test/js-native-api` is a copy of `test/js-native-api` from [Node.js v24.13.0](https://github.com/nodejs/node/tree/v24.13.0/test/js-native-api) (released 2026-01-13, commit `def0bdf8abee441cfcbf793a8dc24a6f3b899573`). `test/js-native-api/VENDORED.md` records this provenance for vendoring checks. Every upstream file is byte-identical to that release except the lines marked `[BN patch]`; the `CMakeLists.txt` files, `VENDORED.md`, and `test_arraybuffer_detach` directory are local:

| File | Patch |
|---|---|
| `test_general/test.js` | Expects `napi_get_version` to report 5, the version JsRuntimeHost's Chakra, JavaScriptCore and QuickJS implementations report, instead of Node.js's 10. Hermes, which uses its own Node-API implementation, is expected to report 10. JsRuntimeHost's V8 implementation reports 9; this script is excluded for V8. |

`test/.gitattributes` turns off line-ending conversion and `test/.clang-format` turns off formatting, so the copy stays byte-identical. To update, replace the upstream files with the new release's copy, reapply each `[BN patch]`, and update the release, date and commit above and in `VENDORED.md`.

`include/js_native_api.h` adapts the vendored sources to the shared header: it defines the `node_api_basic_env` family of aliases and maps the standard three-argument `napi_run_script` to the shared four-argument variant.

`test/bn-regressions` holds regression tests for defects found in JsRuntimeHost's Node-API implementations. They are not part of the Node.js suite, and they load the vendored addons.

## Enabled tests

The enabled native directories are listed in `JSR_NODE_API_NATIVE_TEST_DIRS` in `CMakeLists.txt`: every vendored directory whose tests need only Node-API version 5. The remaining directories need a newer version or `NAPI_EXPERIMENTAL`, and are enabled only once the shared headers support it:

| Directory | Needs |
|---|---|
| `6_object_wrap`, `test_finalizer`, `test_sharedarraybuffer` | `NAPI_EXPERIMENTAL` |
| `test_bigint`, `test_instance_data` | 6 |
| `test_typedarray` | 7 |
| `test_object` | 6 and 8 |
| `test_cannot_run_js`, `test_error`, `test_properties`, `test_reference` | 9 |
| `test_string` | 10 |

The local `test_arraybuffer_detach` suite covers the version 7 ArrayBuffer detach API exposed as an extension to version 5. See `Core/Node-API/README.md`.

An addon that imports an API an engine does not implement cannot load, so `CMakeLists.txt` does not build that directory for that engine. Its scripts are still registered, and each must match an entry in `kExclusions` in `test_main.cpp`. Every script that fails because of an engine defect or a runner limitation has an entry there and is reported as skipped with the reason. An engine defect's entry links that engine's tracking issue; remove the entry when the defect is fixed, so the test guards the fix.

On Chakra and JavaScriptCore the host cannot detect an unhandled promise rejection: the in-box Chakra has no API for tracking rejections, and JavaScriptCore offers one only as a private interface. A test that fails only through a rejected promise, such as an assertion in a promise chain or a `gcUntil` call in `test/common/gc.js` that runs out of retries, therefore passes on those engines ([#2127](https://github.com/BabylonJS/BabylonNative/issues/2127), [#2129](https://github.com/BabylonJS/BabylonNative/issues/2129)).

## Android

On Android, the existing runtime test app embeds the harness for V8 and JavaScriptCore. Scripts run in-process with independent runtimes; addons remain separate shared libraries packaged with the app. The runner cannot spawn child processes, so the scripts that do are skipped there. Other Android engines and iOS are not enabled.

## Scope and license

These are Node-API version 5 conformance cases, not proof of complete support for any version. The suite originates from [JsRuntimeHost#116](https://github.com/BabylonJS/JsRuntimeHost/pull/116). Microsoft and V8 source notices are retained; `LICENSE` contains the Node.js copyright and permission notices.
