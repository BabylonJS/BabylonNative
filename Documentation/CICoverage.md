# CI coverage map

This map describes the workflows on `master` at `e906e3549`. It is derived from the
live GitHub Actions workflows in [`.github/workflows`](../.github/workflows), the
Azure pipelines [`nightly.yml`](../nightly.yml) and
[`nightly-extended.yml`](../nightly-extended.yml), and the platform defaults in
[`CMakeLists.txt`](../CMakeLists.txt) and
[`Dependencies/JsRuntimeHost/Core/Node-API/CMakeLists.txt`](../Dependencies/JsRuntimeHost/Core/Node-API/CMakeLists.txt).

## Test names used below

| Short name | What runs |
|---|---|
| BN Unit | `Apps/UnitTests` |
| JSRH Unit | `Dependencies/JsRuntimeHost/Tests/UnitTests` |
| URL Unit | `Dependencies/UrlLib/Tests` |
| Module | `Apps/ModuleLoadTest` |
| Node-API | `Dependencies/JsRuntimeHost/Tests/NodeApi` |
| Visual | Playground `validation_native.js` pixel validation |
| Mobile Visual | Playwright runner in `Apps/Playground/Tests/Mobile`, which compares native framebuffer captures from a real device with Babylon.js's shared web reference images |
| Consumer | Installed-library sample applications in `Install/Test` |

Unless a row says otherwise, GitHub Actions jobs run for both pull requests to
`master` and pushes to `master`. `RelWithDebInfo` is the normal desktop CI
configuration. Android Playground jobs use Gradle `assembleRelease`; Android
JSRH test APKs use `assembleDebug` and run on an x86-64 Android 33 emulator.

## Pull-request and master-push CI

The entry point is [`.github/workflows/ci.yml`](../.github/workflows/ci.yml).
Reusable workflow runner images, build options, and test commands come from the
linked `build-*` and `test-*` files. Each reusable file has one internal
`build`, `test`, or `test-install` job; the table uses the caller job ID that
appears in the CI run.

| Job ID | Trigger | Platform / runner; target architecture | Engine | Graphics backend | Build configuration | Tests and checks |
|---|---|---|---|---|---|---|
| `MacOS` | Master push only | macOS / `macos-26`; runner-native architecture | JavaScriptCore | Metal | Xcode, `RelWithDebInfo`; UnitTests initially use the no-op Metal device | Visual on Metal, BN Unit, Module, JSRH Unit, URL Unit, Node-API; then rebuilds and runs three ExternalTexture tests on real Metal. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-macos.yml)) |
| `MacOS_Ninja` | Master push only | macOS / `macos-26`; runner-native architecture | JavaScriptCore | Metal | Ninja Multi-Config, `RelWithDebInfo`; no-op Metal UnitTests | BN Unit, Module, JSRH Unit, URL Unit, Node-API. Playground is built but Visual is not run. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-macos.yml)) |
| `MacOS_QuickJS` | Master push only | macOS / `macos-26`; runner-native architecture | QuickJS | Metal | Xcode, `RelWithDebInfo`; no-op Metal UnitTests | BN Unit, Module, JSRH Unit, URL Unit, Node-API. Playground is built but Visual is not run. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-macos.yml)) |
| `iOS_Xcode26` | Master push only | iOS device build on `macos-26`; Xcode-selected device architecture, plus arm64 simulator test artifact | JavaScriptCore | Metal | Playground `Release`; JSRH simulator app `RelWithDebInfo` | Builds the Playground without signing and packages the JSRH Unit simulator app; it does not run either artifact. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-ios.yml), [mobile test action](../.github/actions/build-mobile-tests/action.yml)) |
| `iOSTests` | Master push only | iPhone 17 simulator on `macos-26`; arm64 simulator | JavaScriptCore | None exercised | `RelWithDebInfo` test app from `iOS_Xcode26` | JSRH Unit only. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/test-ios.yml)) |
| `Win32_x86_D3D11` | PR and master push | Windows / `windows-2022`; x86 | Chakra | D3D11 | Visual Studio 2022, `RelWithDebInfo` | BN Unit, Module, JSRH Unit, URL Unit, Node-API. No Visual. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-win32.yml)) |
| `Win32_x64_D3D11` | PR and master push | Windows / `windows-2022`; x64 | Chakra | D3D11 | Visual Studio 2022, `RelWithDebInfo` | BN Unit, Module, JSRH Unit, URL Unit, Node-API. No Visual. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-win32.yml)) |
| `Win32_x64_JSI_D3D11` | PR and master push | Windows / `windows-2022`; x64 | JSI | D3D11 | Visual Studio 2022, `RelWithDebInfo` | BN Unit, Module, JSRH Unit, URL Unit. Node-API conformance and Visual are skipped. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-win32.yml)) |
| `Win32_x64_V8_D3D11` | PR and master push | Windows / `windows-2022`; x64 | V8 | D3D11 | Visual Studio 2022, `RelWithDebInfo` | Visual, BN Unit, Module, JSRH Unit, URL Unit, Node-API. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-win32.yml)) |
| `Win32_x64_QuickJS_D3D11` | PR and master push | Windows / `windows-2022`; x64 | QuickJS | D3D11 | Visual Studio 2022, `RelWithDebInfo` | BN Unit, Module, JSRH Unit, URL Unit, Node-API. No Visual. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-win32.yml)) |
| `Win32_x64_D3D12` | PR and master push | Windows / `windows-2022`; x64 | Chakra | D3D12 | Visual Studio 2022, `RelWithDebInfo` | Module startup smoke test, which boots the real D3D12 device, initializes startup modules, and completes one frame without loading a user scene or comparing pixels; JSRH Unit, URL Unit, Node-API. The solution builds BN Unit, but the workflow condition does not run it; Visual is also skipped. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-win32.yml), [Module startup](../Apps/ModuleLoadTest/Source/App.cpp)) |
| `Win32_x64_D3D11_PrecompiledShaderTest` | PR and master push | Windows / `windows-2022`; x64 | Chakra | D3D11 | Visual Studio 2022, `RelWithDebInfo`, runtime shader compilation disabled | PrecompiledShaderTest, JSRH Unit, URL Unit. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-win32-shader.yml)) |
| `UWP_x64` | PR and master push | UWP / `windows-2022`; x64 | Chakra | D3D11 | Visual Studio 2022, `RelWithDebInfo` | Build only; no executable is run. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-uwp.yml)) |
| `UWP_x64_JSI` | PR and master push | UWP / `windows-2022`; x64 | JSI | D3D11 | Visual Studio 2022, `RelWithDebInfo` | Build only; no executable is run. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-uwp.yml)) |
| `UWP_x64_V8` | PR and master push | UWP / `windows-2022`; x64 | V8 | D3D11 | Visual Studio 2022, `RelWithDebInfo` | Build only; no executable is run. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-uwp.yml)) |
| `UWP_arm64` | PR and master push | UWP / `windows-2022`; arm64 | Chakra | D3D11 | Visual Studio 2022, `RelWithDebInfo` | Build only; no executable is run. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-uwp.yml)) |
| `UWP_arm64_JSI` | PR and master push | UWP / `windows-2022`; arm64 | JSI | D3D11 | Visual Studio 2022, `RelWithDebInfo` | Build only; no executable is run. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-uwp.yml)) |
| `Ubuntu_Clang_JSC` | PR and master push | Linux / `ubuntu-24.04`; runner-native x64 | JavaScriptCore | OpenGL on Mesa/Xvfb | Clang + Ninja, `RelWithDebInfo` | Node-API-JSI configure smoke test, Visual, BN Unit, Module, JSRH Unit, URL Unit, Node-API. On PRs only, also records an advisory runtime performance report; no baseline or limit is evaluated. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-linux.yml)) |
| `Ubuntu_GCC_JSC` | PR and master push | Linux / `ubuntu-24.04`; runner-native x64 | JavaScriptCore | OpenGL on Mesa/Xvfb | GCC + Ninja, `RelWithDebInfo` | BN Unit, Module, JSRH Unit, URL Unit, Node-API. No Visual or performance report. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-linux.yml)) |
| `Ubuntu_Clang_QuickJS` | PR and master push | Linux / `ubuntu-24.04`; runner-native x64 | QuickJS | OpenGL on Mesa/Xvfb | Clang + Ninja, `RelWithDebInfo` | BN Unit, Module, JSRH Unit, URL Unit, Node-API. No Visual. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-linux.yml)) |
| `Ubuntu_Clang_Vulkan` | PR and master push | Linux / `ubuntu-24.04`; runner-native x64 | JavaScriptCore | Vulkan on Mesa lavapipe/Xvfb | Clang + Ninja, `RelWithDebInfo` | Visual with the `linux-vulkan-lavapipe` profile, BN Unit plus an explicit two-test Vulkan sampler-boundary check, Module, JSRH Unit, URL Unit, Node-API. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-linux.yml)) |
| `Android_Ubuntu_JSC` | PR and master push | Android build on `ubuntu-24.04`; arm64-v8a Playground and x86-64 test APKs | JavaScriptCore | OpenGL ES | Gradle Playground `Release`; JSRH test APKs `Debug` | Builds the Playground and packages JSRH Unit APKs with the embedded Node-API conformance harness; no tests run in this job. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-android.yml), [test builder](../.github/scripts/build-android-tests.sh)) |
| `Android_Ubuntu_V8` | PR and master push | Android build on `ubuntu-24.04`; arm64-v8a Playground and x86-64 test APKs | V8 | OpenGL ES | Gradle Playground `Release`; JSRH test APKs `Debug` | Builds the Playground and packages JSRH Unit APKs with the embedded Node-API conformance harness; no tests run in this job. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-android.yml), [test builder](../.github/scripts/build-android-tests.sh)) |
| `Android_Ubuntu_QuickJS` | PR and master push | Android build on `ubuntu-24.04`; arm64-v8a Playground and x86-64 test APKs | QuickJS | OpenGL ES | Gradle Playground `Release`; JSRH test APKs `Debug` | Builds the Playground and packages JSRH Unit APKs; no tests run in this job. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-android.yml), [test builder](../.github/scripts/build-android-tests.sh)) |
| `AndroidTests` | PR and master push | Android 33 Google APIs emulator on `ubuntu-24.04`; x86-64 | JavaScriptCore, V8, QuickJS | SwiftShader emulator; no BN graphics test | Debug test APKs | Runs JSRH Unit sequentially for all three engines; the JavaScriptCore and V8 packages also run the embedded Node-API conformance harness. QuickJS does not enable that harness. No BN Unit, URL Unit, or Visual. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/test-android.yml), [Node-API selection](../Dependencies/JsRuntimeHost/Tests/CMakeLists.txt), [Android harness](../Dependencies/JsRuntimeHost/Tests/UnitTests/Source/Android/app/src/main/cpp/CMakeLists.txt)) |
| `Android_Installation` | PR and master push | Android build on `ubuntu-24.04`; arm64-v8a, `android-25`, `c++_shared` | JavaScriptCore | OpenGL ES | Ninja, `RelWithDebInfo`; NativeXR off | Build and install, then configure and build `TestInstallEmbedding`; the cross-compiled consumer is not run. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/test-install-android.yml)) |
| `iOS_Installation` | Master push only | iOS device build on `macos-26`; Xcode-selected device architecture | JavaScriptCore | Metal | Xcode, `RelWithDebInfo` | Configure, build, and install only; no consumer binary runs. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/test-install-ios.yml)) |
| `Linux_Installation` | PR and master push | Linux / `ubuntu-latest`; runner-native x64 | JavaScriptCore | OpenGL | Ninja, `RelWithDebInfo` | Build and install, then build and run `TestInstallEmbedding` and `TestInstall`. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/test-install-linux.yml)) |
| `MacOS_Installation` | Master push only | macOS / `macos-26`; runner-native architecture | JavaScriptCore | Metal | Xcode, `RelWithDebInfo` | Configure, build, and install only; no consumer binary runs. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/test-install-macos.yml)) |
| `Win32_Installation` | PR and master push | Windows / `windows-2022`; runner-default Visual Studio target (not explicitly pinned) | Chakra | D3D11 | Visual Studio 2022, `RelWithDebInfo` | Build and install, then build and run `TestInstallEmbedding.exe` and `TestInstall.exe`. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/test-install-win32.yml)) |
| `Win32_x64_NativeWebGPU` | PR and master push | Windows / `windows-2022`; x64 | V8 | WebGPU through Dawn/D3D12 for Playground and NativeWebGPU unit cases; NativeEngine D3D11 for the remaining BN Unit cases | Visual Studio 2022, `RelWithDebInfo` | WebGPU Visual on WARP; BN Unit, including the four cases in `Tests.NativeWebGPU.cpp`; JSRH Unit; URL Unit. Module and Node-API are skipped. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-win32.yml), [NativeWebGPU tests](../Apps/UnitTests/Source/Tests.NativeWebGPU.cpp), [Dawn backend selection](../CMakeLists.txt)) |
| `MacOS_NativeWebGPU` | Master push only | macOS / `macos-26`; runner-native architecture | JavaScriptCore | WebGPU through Dawn/Metal | Xcode, `RelWithDebInfo` | Compiles and links the NativeWebGPU plugin; runs JSRH Unit and URL Unit only. No WebGPU host or graphics test runs. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-macos.yml)) |
| `iOS_NativeWebGPU` | Master push only | iOS device build on `macos-26`; device architecture, plus arm64 simulator artifact | JavaScriptCore | WebGPU through Dawn/Metal | Device `Release`; JSRH simulator app `RelWithDebInfo` | Compiles and links the NativeWebGPU plugin and packages a JSRH Unit artifact; neither is run by this job or by `iOSTests`. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-ios.yml)) |
| `Ubuntu_NativeWebGPU` | PR and master push | Linux / `ubuntu-24.04`; runner-native x64 | JavaScriptCore | WebGPU through Dawn/Vulkan | Clang + Ninja, `RelWithDebInfo` | Compiles and links `NativeWebGPU`; runs JSRH Unit and URL Unit. No WebGPU host or graphics test runs. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-linux.yml)) |
| `Android_NativeWebGPU` | PR and master push | Android build on `ubuntu-latest`; arm64-v8a plugin and x86-64 test APKs | V8 | WebGPU through Dawn/Vulkan | Native plugin `Release`; JSRH test APKs `Debug` | Compiles and links the NativeWebGPU plugin and packages JSRH Unit APKs. `AndroidTests` depends only on the three NativeEngine Android jobs and invokes only JavaScriptCore, V8, and QuickJS runtime packages; no WebGPU graphics test runs. ([caller](../.github/workflows/ci.yml), [workflow](../.github/workflows/build-android.yml), [runtime workflow](../.github/workflows/test-android.yml)) |
| `ci-complete` | PR and master push | Linux / `ubuntu-24.04`; runner-native x64 | N/A | N/A | N/A | Aggregation gate only. It fails unless every dependency succeeds, except for the explicitly allowed Apple PR skips. ([workflow](../.github/workflows/ci.yml)) |

### Temporary Apple pull-request skip

Nine Apple job IDs have the live condition
`if: github.event_name != 'pull_request'`: `MacOS`, `MacOS_Ninja`,
`iOS_Xcode26`, `MacOS_QuickJS`, `iOSTests`, `iOS_Installation`,
`MacOS_Installation`, `MacOS_NativeWebGPU`, and `iOS_NativeWebGPU`.
`ci-complete` directly permits skipped results for eight of them; `iOS_Xcode26`
is represented through its dependent `iOSTests` job. This is tracked by
[#2233](https://github.com/BabylonJS/BabylonNative/issues/2233) and was
introduced by [#2234](https://github.com/BabylonJS/BabylonNative/pull/2234).
Apple coverage therefore first runs after merge, on the `master` push.

## Pull-request binary-size workflows

[`.github/workflows/binary-size.yml`](../.github/workflows/binary-size.yml)
runs on non-documentation pull requests and can also be dispatched manually.
[`.github/workflows/binary-size-comment.yml`](../.github/workflows/binary-size-comment.yml)
runs after a completed Binary Size pull-request run.

| Job ID | Trigger | Platform / runner; architecture | Engine / backend | Configuration | Tests and checks |
|---|---|---|---|---|---|
| `Comment_renderer_tests` | Non-doc PR or manual | Linux / `ubuntu-24.04`; x64 | N/A | Node.js | Unit tests for the unprivileged binary-size comment renderer. |
| `Win32_x64_D3D11` | Non-doc PR or manual | Windows / `windows-2022`; x64 | Chakra / D3D11 | `RelWithDebInfo` | Builds merge base and head Playground executables and maps; compares PE file, section, library, and symbol size. No runtime tests. |
| `Android_arm64_V8` | Non-doc PR or manual | Android build on `ubuntu-24.04`; arm64-v8a | V8 / OpenGL ES | Gradle `Release` APK | Builds merge base and head; compares the stripped shipped `libBabylonNativeEmbedding.so` and uses the unstripped library for symbol attribution. No runtime tests. |
| `Linux_x64_Clang_JSC` | Non-doc PR only | Linux / `ubuntu-24.04`; x64 | JavaScriptCore / OpenGL | Clang + Ninja, `RelWithDebInfo` | Tests the ELF reporting script, builds merge base and head, and compares the stripped Playground with unstripped symbol attribution. No runtime tests. |
| `comment` | Completed Binary Size PR run | Linux / `ubuntu-24.04`; x64 | N/A | Node.js | Loads the renderer from the trusted workflow commit and creates or updates the bounded sticky PR comment. It does not check out or execute PR code. |

## Mobile visual workflows

[`.github/workflows/mobile-visual-tests.yml`](../.github/workflows/mobile-visual-tests.yml)
runs on pull requests to `master` and pushes to `master` and builds only
Android, to save hosted macOS runners. A successful build triggers
[`.github/workflows/mobile-visual-tests-browserstack.yml`](../.github/workflows/mobile-visual-tests-browserstack.yml),
which reports the "Mobile visual tests (BrowserStack)" check on pull requests
and also runs after `master` pushes. iOS is built and run only by the manual
[`.github/workflows/mobile-visual-tests-manual.yml`](../.github/workflows/mobile-visual-tests-manual.yml).
All three use [`mobile-app-build.yml`](../.github/workflows/mobile-app-build.yml)
for packages.

| Job ID | Trigger | Platform / runner; architecture | Engine / backend | Configuration | Tests and checks |
|---|---|---|---|---|---|
| `build` (Mobile visual tests) | PR and master push | Android build on `ubuntu-latest`; arm64-v8a | V8 / OpenGL ES | Gradle `Release` APK with the mobile test controller, NativeDraco, and NativeMeshopt | Builds and uploads the APK and its lockfile Babylon.js version; also runs the mobile runner's own tests. No device run. |
| `validate` (Mobile visual tests (BrowserStack)) | After a successful PR or `master`-push build | Samsung Galaxy S22, Android 12.0, on BrowserStack | V8 / OpenGL ES | APK from `build` | Mobile Visual for nine scenes, against reference images from the Babylon.js commit pinned in [`babylonjs-ref.txt`](../Apps/Playground/Tests/Mobile/babylonjs-ref.txt). Checks that the running app reports the packaged Babylon.js version. |
| `build` / `validate` (Mobile visual tests (manual)) | Manual | Android build on `ubuntu-latest` and iOS build on `macos-26`; devices default to Samsung Galaxy S22 / Android 12.0 and iPhone 14 / iOS 26 | V8 / OpenGL ES on Android; JavaScriptCore / Metal on iOS | Android `Release` APK; unsigned iOS `Release` IPA | Builds the selected platforms. Mobile Visual runs only when `run-cloud` is set, against a Babylon.js commit given as input, for all eligible scenes unless filtered. |

## Azure nightly

[`nightly.yml`](../nightly.yml) has `trigger: none` and `pr: none`. Its default
schedule is 23:00 UTC Monday-Friday on `master`; it can also be queued manually.

| Job ID | Platform / runner; target architecture | Engine | Graphics backend | Build configuration | Tests and checks |
|---|---|---|---|---|---|
| `Nightly` | Windows / `windows-2022`; x64 | V8 | D3D11 | Visual Studio 2022, `RelWithDebInfo` | Builds all targets, archives and re-extracts Playground and BN Unit packages, checks the packaged font, then runs packaged Visual and packaged BN Unit. |
| `Win32_x64_Hermes_D3D11` | Windows / `windows-2022`; x64 | Hermes | D3D11 | Visual Studio 2022, `RelWithDebInfo` | BN Unit, JSRH Unit, URL Unit, Module. No Visual or Node-API. |
| `Ubuntu_Clang_Hermes` | Linux / `ubuntu-24.04`; x64 | Hermes | OpenGL on Mesa/Xvfb | Clang + Ninja, `RelWithDebInfo` | BN Unit, JSRH Unit, URL Unit, Module. No Visual or Node-API. |
| `Android_Ubuntu_Hermes` | Android build on `ubuntu-24.04`; arm64-v8a Playground and x86-64 test APKs | Hermes | OpenGL ES | Gradle Playground `Release`; JSRH test APKs `Debug` | Builds Playground and JSRH runtime-test packages; no tests run in this job. |
| `Android_Ubuntu_Hermes_Runtime` | Android 33 Google APIs emulator on `ubuntu-24.04`; x86-64 | Hermes | SwiftShader emulator; no BN graphics test | Debug test APKs | JSRH Unit only. |
| `Android_MacOS_JavaScriptCore` | Android build on `macOS-26`; arm64-v8a | JavaScriptCore | OpenGL ES | Gradle `Release` | Playground build only. |
| `Android_MacOS_V8` | Android build on `macOS-26`; arm64-v8a | V8 | OpenGL ES | Gradle `Release` | Playground build only. |
| `Android_MacOS_QuickJS` | Android build on `macOS-26`; arm64-v8a | QuickJS | OpenGL ES | Gradle `Release` | Playground build only. |

The three `Android_MacOS_*` rows are the default expansion of the
`androidEngines` parameter.

## Azure extended nightly

[`nightly-extended.yml`](../nightly-extended.yml) has `trigger: none` and
`pr: none`. Its default schedule is 01:00 UTC Tuesday-Saturday on `master`; it
can also be queued manually.

| Job ID | Platform / runner; architecture | Engine | Graphics backend | Build configuration | Tests and checks |
|---|---|---|---|---|---|
| `Win32_x64_D3D11_Sanitizers_Build` | Windows / `windows-2022`; x64 | V8 | D3D11 | Visual Studio 2022, `RelWithDebInfo`, `ENABLE_SANITIZERS=ON` | BN Unit, JSRH Unit, URL Unit; publishes the sanitized Playground for validation shards. Module and Node-API are not run. |
| `Win32_x64_D3D11_Sanitizers_Validation` | Windows / `windows-2022`; x64 | V8 | D3D11 | Same sanitized Playground | Visual, split over four parallel jobs by default using interleaved `config.json` indices. |
| `MacOS_Sanitizers` | macOS / `macOS-26`; runner-native architecture | JavaScriptCore | Metal, with no-op Metal UnitTests | Xcode, `RelWithDebInfo`, ASan+UBSan | Builds Playground, then runs BN Unit, JSRH Unit, and URL Unit. Visual is not run. |
| `Linux_Runtime_Sanitizers` (`AddressUndefined`) | Linux / `ubuntu-24.04`; x64 | JavaScriptCore | None; JsRuntimeHost-only build | Clang + Ninja, `RelWithDebInfo`, ASan+UBSan | Standalone JSRH Unit. |
| `Linux_Runtime_Sanitizers` (`Thread`) | Linux / `ubuntu-24.04`; x64 | JavaScriptCore | None; JsRuntimeHost-only build | Clang + Ninja, `RelWithDebInfo`, TSan | Standalone JSRH Unit with the JSC concurrent collector disabled. |
| `Linux_UnitTests_Sanitizers` | Linux / `ubuntu-24.04`; x64 | JavaScriptCore | OpenGL on Mesa/Xvfb | Clang + Ninja, `RelWithDebInfo`, ASan+UBSan+LSan | BN Unit only. |
| `Linux_UnitTests_ThreadSanitizer` | Linux / `ubuntu-24.04`; x64 | QuickJS | OpenGL on Mesa/Xvfb | Clang + Ninja, `RelWithDebInfo`, TSan | BN Unit only. |
| `MacOS_Runtime_ThreadSanitizer` | macOS / `macOS-26`; runner-native architecture | JavaScriptCore | None; JsRuntimeHost-only build | Xcode, `RelWithDebInfo`, TSan | Standalone JSRH Unit only. |

## Babylon.js inputs

| CI family | Babylon.js consumed | Evidence |
|---|---|---|
| GitHub PR and master CI, Binary Size, mobile app packages, and application-building Azure jobs except `Nightly` | `npm install` uses [`Apps/package.json`](../Apps/package.json#L11-L20) and its lockfile. The lock resolves the Babylon.js packages to **9.38.1**, including [`babylonjs`](../Apps/package-lock.json#L2496-L2501). | [`Apps/CMakeLists.txt`](../Apps/CMakeLists.txt#L1), [`Dependencies/CMakeExtensions/CMakeLists.txt`](../Dependencies/CMakeExtensions/CMakeLists.txt#L72-L103) |
| Azure `Nightly` | Configure first installs the lockfile packages, then `npm run getNightly` ([`nightly.yml` lines 43-50](../nightly.yml#L43-L50)) replaces 14 Babylon.js runtime bundles and source maps with the current files from `https://preview.babylonjs.com` ([`getNightly.js` lines 48-63](../Apps/scripts/getNightly.js#L48-L63)). This is the current Babylon.js preview payload, not an npm `latest` version and not a version number pinned in the pipeline. | [`Apps/package.json` lines 8-9](../Apps/package.json#L8-L9), [`Apps/scripts/getNightly.js`](../Apps/scripts/getNightly.js) |
| Runtime-only sanitizer jobs | No Babylon.js application package is consumed; these configure and test `Dependencies/JsRuntimeHost` directly. | [`nightly-extended.yml`](../nightly-extended.yml) |
| Mobile Visual references | Scene definitions and reference images come from a Babylon.js source checkout: the commit pinned in [`babylonjs-ref.txt`](../Apps/Playground/Tests/Mobile/babylonjs-ref.txt) for the BrowserStack workflow, or the commit given to the manual workflow. The app itself still runs the lockfile version. | [`mobile-visual-tests-browserstack.yml`](../.github/workflows/mobile-visual-tests-browserstack.yml), [`playwright.config.cjs`](../Apps/Playground/Tests/Mobile/playwright.config.cjs) |

## Validation exclusions

The live list is
[`Apps/Playground/Scripts/config.json`](../Apps/Playground/Scripts/config.json).
It currently contains 947 test entries; 195 entries have at least one visible
exclusion field. Counts overlap because one entry can exclude several backends
or platforms.

| Exclusion field/value | Entries |
|---|---:|
| `excludeFromAutomaticTesting: true` | 27 |
| Graphics API `WebGPU` | 82 |
| Graphics API `D3D11` | 47 |
| Graphics API `OpenGL` | 38 |
| Graphics API `Vulkan` | 36 |
| Graphics API `D3D12` | 35 |
| Graphics API `Metal` | 35 |
| Platform/engine `Android/JavaScriptCore` | 34 |
| Platform `Unix` | 13 |
| Platform/engine `Unix/JavaScriptCore` | 7 |
| Validation profile `linux-vulkan-lavapipe` | 4 |
| Validation profile `babylonjs-nightly` | 17 |

The reasons remain next to the affected entries in `config.json`; the lists are
not duplicated here.

## Visible gaps

| Area | Coverage gap |
|---|---|
| Apple PR coverage | All nine Apple jobs are skipped on pull requests. macOS Metal/JSC and QuickJS, iOS/JSC, Apple install, and Apple NativeWebGPU failures are first detected by the post-merge `master` run. |
| D3D11 | Windows runs BN Unit across Chakra, JSI, V8, QuickJS, and nightly Hermes, but Visual runs only with V8. The x86 job covers only Chakra. UWP Chakra/JSI/V8 configurations are build-only. |
| D3D12 NativeEngine | Only Win32 x64 Chakra is configured. Module provides a startup smoke test by booting the real D3D12 device and completing one frame, but it does not load a user scene or validate pixels. BN Unit is built but not run, and there is no Visual test. |
| Vulkan NativeEngine | Linux Clang + JavaScriptCore + lavapipe runs BN Unit, Module, JSRH Unit, URL Unit, Node-API, and Visual with the `linux-vulkan-lavapipe` profile. BN Unit compiles with `SKIP_EXTERNAL_TEXTURE_TESTS`, and the visual profile excludes four `config.json` entries. No V8, QuickJS, Hermes, JSI, Windows, or Android NativeEngine Vulkan test job exists. |
| Metal | macOS Visual runs only in `MacOS` (JavaScriptCore, Xcode), after merge. Most macOS UnitTests use the no-op Metal device; only `MacOS` reruns three ExternalTexture cases on real Metal. iOS runs JSRH Unit only; iOS Mobile Visual runs only from the manual workflow. |
| OpenGL / GLES | Linux Visual runs only with Clang + JavaScriptCore. Linux QuickJS and nightly Hermes run BN Unit but no Visual; GCC/JSC runs no Visual. Android JSC and V8 run JSRH Unit plus embedded Node-API conformance, while QuickJS and Hermes run JSRH Unit only; none runs BN Unit or Visual. Android device rendering is covered only by Mobile Visual: nine scenes with V8 on one device. The macOS-hosted Android jobs are build-only. |
| WebGPU | Win32 x64 V8 runs WebGPU Visual and four NativeWebGPU unit cases using Dawn/D3D12 on WARP. macOS/iOS Dawn/Metal and Linux/Android Dawn/Vulkan are compile/link coverage only; their component tests do not exercise WebGPU graphics. There is no WebGPU sanitizer job. |
| Build-only artifacts | `MacOS_Ninja`, `MacOS_QuickJS`, and `iOS_Xcode26` Playgrounds are built but not visually run; UWP runs no binaries; iOS NativeWebGPU test artifacts are not consumed; macOS and iOS install jobs do not build or run a consumer, and the Android install job builds but cannot run its cross-compiled consumer. |
| Component tests | Android runs embedded Node-API conformance with JavaScriptCore and V8, but not with QuickJS or nightly Hermes. iOS has no Node-API conformance run; JSI and the desktop NativeWebGPU jobs skip it. URL Unit is not run on Android or iOS. |
| Sanitizers | Sanitizers are extended-nightly only. There is no Android, iOS, UWP, D3D12, Vulkan, or WebGPU sanitizer coverage. macOS sanitizer Visual is build-only. |
| Binary size | Automated deltas cover only Win32 x64 Chakra/D3D11, Android arm64 V8/GLES, and Linux x64 Clang/JSC/OpenGL. |
| Performance | Only `Ubuntu_Clang_JSC` on pull requests records a single advisory `RelWithDebInfo` performance report. CI does not collect a base report, compare against a performance baseline, or enforce a performance limit. |
