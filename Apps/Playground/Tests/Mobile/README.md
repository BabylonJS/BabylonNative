# Native mobile Playwright tests

The mobile Playwright spec in this directory uses Babylon.js's shared visual test runner, scene catalog and reference images. Its native adapter owns engine setup, frame capture and cleanup; the browser adapter stays in Babylon.js. Playwright owns test selection, snapshot assertions, retries and worker replacement. The mobile runner does not invoke `validation_native.js` or change the shared comparison tolerances.

```text
Shared Playwright scene test -> Native adapter -> mobile transport
                                              |
                                    BrowserStack Local tunnel
                                              |
                                   Android/iOS Playground
                                   evaluate / captured RGBA
                                              |
Shared web-reference snapshot <- lossless PNG <-+
```

## Build

Android requires the normal Playground toolchain. From `Apps/Playground/Android`, build the opt-in ARM64 package:

```powershell
.\gradlew.bat 'assembleRelease' '-PjsEngine=V8' '-PARM64Only' '-PNDK_VERSION=28.2.13676358' '-PmobileVisualTests' '-PBABYLON_NATIVE_PLUGIN_NATIVEDRACO=ON' '-PBABYLON_NATIVE_PLUGIN_NATIVEMESHOPT=ON' '-PSANITIZERS=OFF'
```

iOS requires macOS and the repository's supported Xcode toolchain. Configure with `BABYLON_NATIVE_PLAYGROUND_MOBILE_TESTS=ON` and `BABYLON_NATIVE_PLUGIN_TESTUTILS=ON`, build Playground for `iphoneos` with `CODE_SIGNING_ALLOWED=NO`, and zip `Payload/Playground.app` into an IPA. `.github/workflows/mobile-app-build.yml` contains the build/archive steps. BrowserStack re-signs this test package; it is not an App Store package.

Without a mobile endpoint, the app retains ordinary Playground startup. Default builds omit the command transport. The runner supplies the endpoint when it launches the app; both platforms require `http://bs-local.com:<port>/device/<id>` or the equivalent loopback address `127.0.0.1`. The opt-in iOS App Transport Security exception is limited to `bs-local.com`. Never distribute a test-enabled app as a production app: it accepts JavaScript from its private controller.

## Run the shared suite

Prepare a Babylon.js checkout containing `registerVisualizationTests` in `visualizationPlaywright.utils.ts`, using its documented package-manager version and `npm ci`. From this directory, restore host dependencies with `npm ci`, then run `npm test` and `npm run test:shared`.

| Variable | Meaning |
| --- | --- |
| `BABYLON_JS_ROOT` | Absolute path to that prepared Babylon.js checkout. Its Playwright installation, visual test runner, catalog and web reference images are used directly. |
| `BROWSERSTACK_USERNAME`, `BROWSERSTACK_ACCESS_KEY` | Host-only credentials from the approved account owner/secret store. Not needed for discovery or portable controls. |
| `MOBILE_APP` | Absolute path to this checkout's opt-in APK or unsigned IPA, containing protocol 2. Older catalog-wrapper packages are rejected. |
| `MOBILE_PLATFORM` | `android` or `ios`. Selects the app platform. |
| `MOBILE_DEVICE`, `MOBILE_OS_VERSION` | Exact pair in the live App Automate inventory. No nearest-device substitution. |
| `BROWSERSTACK_LOCAL_BINARY` | Installed BrowserStack Local executable; defaults to the user's `.browserstack` directory. |
| `MOBILE_OUTPUT` | Optional result directory; default `mobile-results` beside this file. |
| `MOBILE_TEST_GREP` | Optional Playwright title filter, also supplied by the manual workflow. |
| `TIMEOUT` | Optional shared per-scene timeout in milliseconds; mobile default 300000. Device startup is measured separately, before Playwright starts. |
| `MOBILE_SESSION_START_TIMEOUT_SECONDS` | Maximum time for an Appium session request to start; default 180 seconds. Automated checks set this to 960 seconds to allow BrowserStack's 15-minute App Automate queue to complete. |
| `MOBILE_EXPECTED_BABYLON_VERSION` | Optional Babylon.js version the package must report, replacing this checkout's `Apps/package-lock.json`. The automatic device checks set it from the version recorded beside the package, because pull-request packages are built from the merge commit while the checks run trusted scripts from `master`. |

Examples after setting the checkout and device variables:

```powershell
npm run visual -- --list
npm run visual -- --grep 'Particle system'
npm run visual -- --workers 2 --retries 1
npm run visual -- --shard 1/2
```

The run starts one cloud device and tunnel per worker slot before launching Playwright. BrowserStack App Automate queues sessions when parallel slots are occupied, for up to 15 minutes; the automated check allows 16 minutes for session creation and retries a queue-capacity rejection up to three times, 30 seconds apart. Scenes share the app and device, but each gets a fresh engine. Failed assertions retire the Playwright worker, not its device: the replacement worker acquires the same slot after scene/engine cleanup. An acknowledged scene error is recoverable; a command timeout or failed cleanup poisons that device and fails the run without silently replaying commands or allocating a replacement. Default is one worker with no test retries. Worker counts must be positive integers, not percentages. Increase workers only within available account capacity, leaving room for other users. Sharding divides the shared Playwright tests, not native-catalog indices. Snapshot updates and replacement projects/configurations are forbidden.

BrowserStack Local routes only `bs-local.com` through the tunnel; other device requests use the public network.

The runner uploads the package once per invocation and shares that exact hash-checked upload across workers and retries. There is no persistent upload cache. Discovery does not upload or allocate a device.

The runtime Babylon.js version must match `Apps/package-lock.json`, or `MOBILE_EXPECTED_BABYLON_VERSION` when set. The shared suite fetches snippets/assets and compares exported native frames with its existing web references. Differences from the old native catalog's selection and outcomes are expected; historical native-catalog runs do not qualify this shared-suite integration.

## Results and cleanup

`playwright-results.json` contains one named result per selected scene, step timings, retries, worker indices and normal Playwright failures. Snapshot mismatches retain actual/expected/difference images under `test-results/`; passing screenshots are not separately saved. Playwright clears only that child directory, preserving run-owned upload and session evidence created before test startup. Each session's `sessions/<id>/session.json` records package hash, device/runtime, startup timing, worker index, cloud occupancy and cleanup. Startup, transport and cleanup errors are explicit; unexecuted scenes are not passes.

`app-upload.json` records the single shared upload's duration and package hash. `run.json` records total time, Playwright time, device startup times, worker lease history and run/cleanup failures. Session summaries retain cloud occupancy for every run. The run owner releases all devices/tunnels when Playwright exits, including partial startup, nonzero exit and graceful interruption. Native device logs are fetched after startup, command or cleanup failures; host-only snapshot mismatches retain Playwright's image evidence without waiting for unrelated device logs.

Screenshot export consumes the native adapter's last requested frame, preserves RGBA bytes and validates PNG dimensions/checksums. Missing captures fail rather than reusing a previous scene's image. Commands are correlated and acknowledged; timeouts poison that session instead of replaying ambiguous work.

The controller binds to loopback with a random endpoint. BrowserStack Local must register the exact cloud identifier before allocation. Credentials never enter app arguments or scripts. Traces, video, network capture and Appium debug screenshots are disabled. Private tunnel logs remain outside result artifacts and are deleted on cleanup. Device diagnostics and saved metadata are credential-redacted.

## Changing the Babylon.js pin

`babylonjs-ref.txt` pins the shared suite as `BabylonJS/Babylon.js@<full commit SHA>`. The scene list depends only on that commit, so it changes only when a pull request changes this file. CI doesn't compare scene lists; the author of that pull request does:

1. Prepare a Babylon.js checkout at the old pin and one at the new pin, as described in [Run the shared suite](#run-the-shared-suite). From this directory, list and compare their scenes. Listing needs no device or credentials, and both platforms select the same scenes.

   ```powershell
   $env:MOBILE_PLATFORM = 'android'
   $env:BABYLON_JS_ROOT = '<old checkout>'; $env:PLAYWRIGHT_JSON_OUTPUT_NAME = "$PWD\mobile-results\scenes-old.json"; node run.cjs --list --reporter=json > $null
   $env:BABYLON_JS_ROOT = '<new checkout>'; $env:PLAYWRIGHT_JSON_OUTPUT_NAME = "$PWD\mobile-results\scenes-new.json"; node run.cjs --list --reporter=json > $null
   node compare-scenes.cjs mobile-results\scenes-old.json mobile-results\scenes-new.json <old-repository> <old-sha> <new-repository> <new-sha>
   ```

2. Paste the output into the pull request description. For each removed scene, give the Babylon.js reason (removed, renamed or newly excluded) and say whether losing that coverage on Native is acceptable.
3. Run the added scenes on Android and iOS with the `Mobile visual tests (manual)` workflow's `test-grep` input, report the results, and link an issue for each failure.
4. Check that the automatic smoke set still selects exactly the nine qualified scenes: with the new checkout, set `MOBILE_TEST_GREP` to the value in `.github/workflows/mobile-visual-tests-browserstack.yml` and run `node run.cjs --list`. It must report `Total: 9 tests`. If a scene was renamed or removed, or a new title matches, update that expression.

## Continuous integration

Pull requests and pushes to `master` build the opt-in Android APK without BrowserStack credentials, run portable controls, and upload the package as a short-lived artifact. Automatic runs build only Android, which saves scarce hosted macOS runners; the manual workflow builds and runs iOS. A separate `workflow_run` workflow, defined on the default branch, downloads pull-request packages and runs the trusted Native test runner against BrowserStack; successful pushes to `master` also run the device tests. A fork's build can produce any package, so an outside contributor's package reaches BrowserStack only after a maintainer approves that pull request's workflow runs. That depends on the repository's Actions setting that requires approval for all outside contributors; don't relax it. Automatic checks run a fixed nine-scene smoke set qualified on both platforms; the `Mobile visual tests (manual)` workflow can select individual tests or run the full eligible suite. The trusted workflow does not check out or execute pull-request scripts while credentials are available. Both device workflows install BrowserStack Local with `.github/scripts/install-browserstack-local.sh`, which runs it only after BrowserStack's signed checksum verifies against the pinned signing key. The upstream `browserstack-mobile` environment holds the BrowserStack credentials and is limited to `master`.

The manual workflow builds the packages itself and can run only a selected platform, choose devices, and test a trusted commit from `BabylonJS/Babylon.js`. Keep its credentials on the `browserstack-mobile` environment, never in workflow inputs, repository files, recovery scripts, URLs or artifacts. Cloud jobs use one device per selected platform, at most two simultaneously. Extra device/operating-system combinations require measured qualification; one device does not establish platform-wide coverage. This workflow does not authorize production rollout or a purchase.
