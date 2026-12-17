# Babylon.js versions in CI

Babylon Native installs the dependencies in `Apps/package.json` during CMake configuration.
`Apps/CMakeLists.txt` calls the shared `npm(install)` helper, so the app and native test builds run
`npm install`, not `npm ci`. The lock file still resolves the published package baseline exactly;
the CI summary reads the installed `Apps/node_modules/*/package.json` files rather than reporting
only the semver ranges in `Apps/package.json`. The mobile visual workflow separately runs
`npm ci` for its portable runner and pinned Babylon.js shared-suite checkout; those installs
provide the test harness and visual inputs, not the bundle packaged in the native app.

## Pull-request jobs

| Jobs | Babylon.js input | Tests that consume it |
| --- | --- | --- |
| Win32 D3D11 (x86, x64, JSI, V8, QuickJS) | Published versions resolved by `Apps/package-lock.json` | `UnitTests`, including `JavaScript.All`; the V8 job also runs Playground validation |
| Win32 NativeWebGPU | Published versions resolved by `Apps/package-lock.json` | `UnitTests` and Playground validation |
| Linux OpenGL/Vulkan (JSC, QuickJS) | Published versions resolved by `Apps/package-lock.json` | `UnitTests`, including `JavaScript.All`; Clang/JSC also runs Playground validation |
| Win32 and Linux installation tests | Published versions resolved by `Apps/package-lock.json` during `Install/Test` configuration | `TestInstall`, including `JavaScript.All` and `ShaderCache.SaveAndLoad` |
| Android mobile visual tests (BrowserStack) | App bundle: published versions resolved by `Apps/package-lock.json`; scenes and references: Babylon.js commit pinned by `Apps/Playground/Tests/Mobile/babylonjs-ref.txt` | Nine-scene native framebuffer validation against the packaged app |

The Win32 D3D12 and Linux NativeWebGPU jobs do not run the Babylon.js JavaScript or Playground
validation suites. The `AndroidTests` pull-request job exercises JsRuntimeHost rather than the
Babylon.js bundle. Separately, `Mobile visual tests` packages the lock-file baseline into the
Android Playground app, and the trusted BrowserStack workflow runs the nine-scene visual check.
That check takes its scene catalog and reference images from the pinned Babylon.js checkout, not
from the native Playground catalog and images described below.

## Nightly jobs

| Jobs | Babylon.js input | Tests that consume it |
| --- | --- | --- |
| `Nightly` | CMake first installs the lock-file baseline, then `Apps/scripts/getNightly.js` replaces the selected UMD bundles from `preview.babylonjs.com` | Packaged Playground validation and packaged `UnitTests` |
| Win32 and Linux Hermes | Published versions resolved by `Apps/package-lock.json` | `UnitTests`, including `JavaScript.All` |
| Win32 V8 sanitizer build and validation shards | Published versions resolved by `Apps/package-lock.json` | `UnitTests` and sharded Playground validation |
| macOS sanitizer, Linux ASan+UBSan, and Linux TSan | Published versions resolved by `Apps/package-lock.json` | `UnitTests`, including `JavaScript.All` |

The version summary preserves both facts for the `Nightly` job: it lists the installed pinned
package versions and separately reads `BABYLON.Engine.Version` from the overwritten core bundle.
Other nightly Android jobs build Playground with the lock-file baseline but do not execute its
Babylon.js validation suite.

## Validation scene and image inputs

Playground validation packages `Apps/Playground/Scripts/config.json` as
`app:///Scripts/config.json`. In the current catalog, 929 entries use `playgroundId`: the runner
fetches those snippets from `https://snippet.babylonjs.com`, and 22 IDs without an explicit
revision default to `#0`. The other 18 entries use the catalog's
`https://cdn.babylonjs.com` root: 11 load scene files and 7 load demo scripts. Reference images
are checked in under `Apps/Playground/ReferenceImages` and are packaged as
`app:///ReferenceImages/<referenceImage>`.

The advisory CI summary records the config entry count and SHA-256, the reference-image file count
and Git tree, the source revision, and the counts and endpoints for each scene-source kind.
Together these identify the package/bundle, scene catalog, and image baseline used by a run
without downloading anything extra.

## Compatibility regression proposal

Keep the published, lock-file-resolved version as the blocking baseline so failures stay
reproducible. Add one advisory scheduled job that runs the same `JavaScript.All` and Playground
validation coverage after replacing the UMD bundles with the latest Babylon.js preview. Its
summary must record both the pinned package versions and the preview bundle version. A preview
failure should open or update a compatibility investigation, but must not hide or replace the
pinned result and must not block publication of the pinned nightly artifacts. Promote a
known-good published Babylon.js version through a separate reviewed lock-file update.
