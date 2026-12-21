This page describes the Continuous Integration (CI) used for BabylonNative.
[The CI coverage map](CICoverage.md) lists every job by trigger, platform, engine, graphics backend, build configuration, and tests.
The CI helps improve the quality of code for all platforms and avoid regression by testing the engine against various test scenes. Idealy, there is one test scene for every single feature of babylonjs.
Validation works by running the engine with a JS script that creates a scene. The rendering is captured and compared with a reference image.
If the rendered and reference images are too different, the test fails, an error will raise in the CI (failed build) and rendered/error images are stored as an download artefact than can help debug.
This is done for various platforms when a PR is opened, for nightly build and when a PR is merged in master branch.
To keep PR feedback fast, the slow or runner-scarce jobs run only in Azure nightly pipelines (at the repo root; both can also be queued manually): Hermes builds and the macOS-hosted Android builds run in `nightly.yml`, and the Win32 and macOS sanitizer builds run in `nightly-extended.yml`. Pushing a new commit to a PR cancels that PR's in-flight CI run.
CI will also take care of code quality: Warnings are treated as error and will break the build. A PR can't be merged if the build fails.

PR and master-push checks run through `.github/workflows/ci.yml`. The Linux and
Win32 builds restore a weekly ccache generation saved by the first master push in
that week; PR runs only restore it. Android uses ccache within each job, but does
not persist compiler outputs because cross-run hit rates are too low to justify
the repository cache quota. Win32 builds keep the Visual Studio
generator and MSBuild. Following
[ccache's MSVC guide](https://github.com/ccache/ccache/wiki/MS-Visual-Studio), MSBuild
runs a copy of `ccache.exe` named `cl.exe` (`CLToolPath`, set through `CMAKE_VS_GLOBALS`)
with `UseMultiToolTask=true`. Debug info uses `/Z7` (embedded in each object file),
and precompiled headers are disabled, because ccache can't cache `/Zi` or PCH compiles.
The Hermes and Android jobs in `nightly.yml` also use ccache, kept with the Azure
`Cache@2` task and restored from the job's previous run. The macOS Android jobs use a
versioned ccache binary rather than building Homebrew dependencies on the runner.
The Android jobs in `ci.yml` also cache Gradle's downloaded dependencies
(`~/.gradle/caches/modules-2`) with the same policy. The cache reduces how often the jobs
download from Maven Central and hit its rate limit, but doesn't prevent it: the first run
after the key changes, an evicted cache, or dependencies missing from a fallback cache still
download from Maven. The JavaScript engines share one cache, keyed on the Playground and
JsRuntimeHost test Gradle files and Gradle wrapper properties; the NativeWebGPU job only
restores it.
Android CI pins NDK versions that the `ubuntu-24.04` runner image already includes (see the
image's [Android section](https://github.com/actions/runner-images/blob/main/images/ubuntu/Ubuntu2404-Readme.md#android)):
29.0.14206865 for the Playground builds and binary size, and 27.3.13750724 for the unit tests,
which use the image's SDK CMake. The Android jobs in `nightly.yml` use 29.0.14206865 too, which
the `macOS-26` image also includes. Update the pins when the images change their NDKs. The jobs
also use the images' Ninja, and install it only if an image no longer has it.
`.github/scripts/install-android-sdk-packages.sh` checks each pinned package and downloads only
the missing ones, which the emulator jobs always need (the emulator and its system image aren't
on the image). Google's servers sometimes return a truncated archive, and neither `sdkmanager`
nor Gradle retries the download, so the script retries up to three times and checks that each
package's `source.properties` exists.

The Win32, Linux, and Android jobs publish advisory `build-metrics-*` JSON artifacts and
job summaries. They report configure, build, test, dependency, ccache, and build-directory
metrics. The representative Win32 x64 V8 D3D11 and Linux Clang JavaScriptCore OpenGL jobs
also rerun CMake configure and the same build targets to record immediate incremental times.
Build-directory usage includes intermediates, `_deps` reports the FetchContent subtree, and
produced executables/libraries reports their aggregate on-disk footprint, including Node-API
addons. Android inventories the Playground and unit-test Gradle output directories rather than
the native staging tree. These footprint metrics are distinct from final binary size, which is
compared by `binary-size.yml`. Failed incremental commands are marked failed without publishing
their durations. Metrics collection and the post-test incremental measurement cannot fail the
build.

`.github/workflows/binary-size.yml` reports how a PR changes three Playground binaries:
the Win32 x64 D3D11 (Chakra) `RelWithDebInfo` executable, the Android arm64-v8a
(V8) `libBabylonNativeEmbedding.so` from the release APK, and a stripped Linux x64
Clang JavaScriptCore OpenGL `RelWithDebInfo` CI build. Each job builds the PR's merge
base and then its head. The Win32 build is configured like `Win32_x64_D3D11` plus `/MAP`;
the Android and Linux builds use the same arguments as `Android_Ubuntu_V8` and
`Ubuntu_Clang_JSC`, respectively. The Win32 and Linux jobs restore their matching
CI ccache, while Android restores the shared Gradle dependency cache, so keep their
build settings and cache keys in sync with the regular CI jobs. The Android job clears
the native CMake state before each side so cached option values from the base cannot
affect the head; the Linux job reconfigures from a fresh CMake cache. Compiler outputs
remain available to ccache, and the head builds incrementally from the base build tree.

`.github/scripts/binary-size.ps1` compares PE or ELF file and section sizes. Win32
linker maps attribute changes to static libraries and symbols. Android and Linux keep
an unstripped copy outside the report for symbol attribution. Android reports the
stripped size from the release APK; Linux reports a stripped CI build and uses GNU
binutils, while Android uses the NDK's LLVM tools. Reports go to each job summary and
to the `binary-size`, `binary-size-android-arm64` and `binary-size-linux-x64`
artifacts. A final unprivileged pull-request job extracts only the base and head sizes
for the three fixed configurations and stores those integers with the pull-request
number and head SHA in the data-only `binary-size-pr-comment` artifact. After the run
completes, `.github/workflows/binary-size-comment.yml` validates that structured
artifact and creates or updates one sticky pull-request comment. A
change of 1% or 64 KiB gets a notice; growth or shrinkage of 5% or 1 MiB gets a
warning. The check is advisory and never fails because of a size change. The Win32 and
Linux CI configurations turn on `BX_CONFIG_DEBUG` and `BABYLON_DEBUG_TRACE`, so read
their deltas rather than the absolute sizes. The Win32 and Android jobs can also be run
manually (`workflow_dispatch`) to compare any two commits; Linux and the comment-data
job run only for pull requests, and manual runs do not post pull-request comments.
The comment-data job lists the current run's artifacts, downloads each available fixed
report name into its own directory, and fails if a listed download fails; configurations
that did not produce an artifact remain omitted without hiding successful partial data.

The comment workflow has `pull-requests: write`, but never checks out or executes pull
request code. Its other permission is `actions: read`. It downloads only the exact
`binary-size-pr-comment` artifact from the completed run, bounds the compressed and
expanded sizes, accepts one regular JSON file containing only bounded integers and
fixed report IDs, and checks that the artifact's pull-request number and full head SHA
match the source repository, branch and commit of a unique live open pull request.
`workflow_run.pull_requests` is checked when GitHub supplies it; fork runs can leave
that list empty, so the workflow queries the pull-request API using the trusted run
source and applies the same repository, branch and SHA checks. The privileged workflow
renders Markdown only from fixed labels and validated integers. Artifact text is never
published or interpolated into a shell script, and the comment API receives JSON built
by a trusted inline script. The workflow updates only a marker comment owned by
`github-actions[bot]`.

`.github/scripts/test-binary-size-elf.ps1` builds a tiny changed-symbol fixture with
the NDK compiler and verifies that case-distinct ELF symbol labels remain separate in
the rendered report. `.github/scripts/test-binary-size-linux.ps1` verifies
extensionless ELF reporting with GNU binutils and runs in the Linux size job.
`.github/scripts/test-binary-size-comment.py` extracts the privileged workflow's inline
validators and runs malformed ZIP, strict schema, stale pull-request and sticky-comment
fixtures in the unprivileged comment-data job.

Hermes jobs free disk space before building by removing unused hosted-runner
toolchains through `.github/scripts/free-disk-space.ps1`. This applies to
the nightly jobs and reusable GitHub workflows, including macOS-hosted Android
when Hermes is selected. Native compilers, required Android tools, and build
caches are preserved; other JavaScript engine jobs are unchanged.

Hermes builds (Win32 x64 D3D11, Linux Clang, and Android on Ubuntu) and the
macOS-hosted Android builds run only in the Azure Pipelines `nightly.yml`
pipeline, scheduled at 23:00 UTC Monday through Friday, or when that pipeline is
run manually. These configurations retain their CI build and test settings and
use the repository's npm dependency versions; the existing `Nightly` job separately tests
the Babylon.js preview download and publishes packaged binaries.

The nightly pipeline's downloadable binaries remain the existing Win32 x64
`RelWithDebInfo` Playground and UnitTests packages, with their existing artifact
names and contents. The packaging job pins `windows-2022` to match its Visual Studio
2022 generator.
The `Nightly` job doesn't wait for the other jobs in the pipeline. It publishes
packages after its own build and packaged validation/unit tests succeed.
Babylon.js downloads these packages only from fully succeeded runs, so a failure
in any job of `nightly.yml` still makes Babylon.js keep using the previous
successful run's packages. The packaged nightly job uploads error pictures on
failure; all Win32 jobs upload crash dumps and associated binaries on failure.
Other configurations retain their pipeline logs without artifact uploads.

Sanitizer builds (Win32 x64 V8 D3D11, macOS and Linux) run only in the Azure Pipelines
`nightly-extended.yml` pipeline, scheduled at 01:00 UTC Tuesday through Saturday
(after `nightly.yml`), or when that pipeline is run manually. Nothing consumes its
artifacts, so sanitizer failures don't block the Babylon.js nightly packages.
The Win32 sanitizer build job runs UnitTests and publishes the Playground binaries;
the visual validation tests then run in parallel jobs (4 by default, set by the
`win32ValidationShards` pipeline parameter); with N jobs, each job takes every Nth
`config.json` entry through the Playground `--test-index` option. Each validation job uploads
rendered pictures on success or failure, and error pictures, crash dumps and
associated binaries on failure, with the job number appended to the artifact name.
The macOS sanitizer job retains its UnitTests core-dump upload on failure.
It compiles only bgfx's `NS::String::utf8String` wrapper without UBSan alignment
instrumentation because Objective-C tagged strings intentionally don't satisfy the wrapper
type's C++ alignment; other alignment reports remain fatal.
On Linux, `Linux_UnitTests_Sanitizers` runs UnitTests under AddressSanitizer and
UndefinedBehaviorSanitizer with JavaScriptCore, and `Linux_UnitTests_ThreadSanitizer`
runs them under ThreadSanitizer with QuickJS, both with OpenGL on Mesa's software
renderer. The `ENABLE_THREAD_SANITIZER` CMake option (default `OFF`, Clang and GCC
only) builds Babylon Native and its JsRuntimeHost dependency with `-fsanitize=thread`;
it can't be combined with `ENABLE_SANITIZERS`. The TSan job uses QuickJS because the system
JavaScriptCore is not instrumented, and its signal-based thread suspension during
garbage collection deadlocks intermittently under TSan.

`JavaScript.RepeatedSceneLoadUnloadReleasesGraphicsResources` complements the exit-time
LeakSanitizer check by creating, rendering and disposing the same representative scene
repeatedly in one process on a shared engine. After warm-up, every cycle must return bgfx's
live buffer, framebuffer, program, shader, texture, uniform and vertex-layout counts, plus
bgfx's texture and render-target memory estimates, to the same baseline.

The test also writes advisory `[memory snapshot]` records at five lifecycle points: when this test
starts, before it creates the graphics device and JavaScript runtime; after the representative
scene renders; after that scene is disposed and bgfx's deferred destruction frames have elapsed;
after the engine and JavaScript runtime shut down while the graphics device is still available for
bgfx accounting; and after the graphics device shuts down. In a full `UnitTests` run, the
test-startup record can include allocator and driver caches left by earlier tests. Run this case
alone in a fresh process when comparing startup measurements. These values are observations rather
than pass/fail thresholds because garbage collection, allocator caches, shared pages and graphics
driver behavior can change process memory without indicating a leak.

Each snapshot separates the following sources:

- **Process memory:** Win32 reports the process working set and private usage from
  `GetProcessMemoryInfo`. Linux reports `VmRSS` from `/proc/self/status` and private clean plus
  private dirty mappings from `/proc/self/smaps_rollup`. macOS reports resident size and physical
  footprint from `task_info(TASK_VM_INFO)`; macOS does not expose a directly equivalent private
  byte count through that API. RSS includes shared resident pages, Windows private usage includes
  committed private pages whether resident or not, Linux private mappings exclude shared mappings,
  and macOS physical footprint uses the operating system's compressed/shared accounting. None of
  these values includes device-local graphics memory that is not mapped into the process.
- **JavaScript heap:** Hermes snapshots record the numeric heap, allocation and external-memory
  fields exposed by `HermesInternal.getInstrumentedStats()`. A compatible
  `performance.memory` object is also recorded when an engine supplies one. Chakra, JavaScriptCore,
  QuickJS and the embedded V8 configuration normally report this source as unavailable because
  Node-API has no standard heap-statistics API. External-memory fields cover only memory that the
  engine knows has been attached to JavaScript values, not every native allocation reachable from
  JavaScript.
- **bgfx:** live resource counts and bgfx's texture/render-target byte estimates cover objects
  tracked by bgfx. They are unavailable in the test-startup and final-shutdown records, where
  no graphics device exists. They exclude Babylon Native CPU allocations, JavaScript heap storage,
  allocator bookkeeping and caches, and graphics-driver allocations that bgfx does not report.

The test-startup, runtime-shutdown and final-shutdown records intentionally report the
JavaScript heap as unavailable because the JavaScript runtime does not exist at those points.
Compare snapshots from repeated runs made with the same backend, JavaScript engine and build
configuration; the metrics are not interchangeable across platforms or configurations.

CI validation is composed of 3 main parts:
- The test datas
- The ValidationTests script
- The platform integration

For adding new Validation Tests, [you'll find extensive documentation here.](Documentation/AddingNewValidationTests.md)

# Test datas
They are shared with babylonjs for the most part.
Validation test scenes are listed in `Apps\Playground\Scripts\config.json`. It lists playground identifier that will be opened sequentialy. Per PG is may have additional parameters for validation pixels difference threshold.
This json is a subset of babylonjs' one. The goal is to use the exact same file once the engine is in a sufficiently stable state.

```json
{
    "root": "https://cdn.babylonjs.com",
    "tests": [
        {
            "title": "setParent",
            "playgroundId": "#JD49CT#2",
            "referenceImage": "setParent.png"
        },
        ...
}
```

Once the PG is loaded and a screenshot is saved on disk, it's compared to a reference image.
Those images are accessible here : [https://github.com/BabylonJS/Babylon.js/tree/master/tests/validation/ReferenceImages](https://github.com/BabylonJS/Babylon.js/tree/master/tests/validation/ReferenceImages)

If a new scene to test is added in the json file, a new reference must be added to babylonjs repo.
If a new feature or a bug fix makes the reference image different, it must also be updated.

# Playground validation mode

The desktop workflows initialize the engine through the Playground and run
`Apps\Playground\Scripts\validation_native.js`.
That js script is responsible for loading the json, running each test PG, make the screen capture and compare images.
When completed, the executable returns a value (0 for success, any other value for failure) that is used by the pipeline to determine the build success.

## The app executable

The Playground's validation mode:
- creates a window
- initializes the engine and JS standard components
- initializes validation JS components
- loads `validation_native.js`
- returns a value depending on success

The validation JS components are function needed for the execution of the validation script.
It adds features like loading and saving .png from a byte array, asks the renderer to do a screen shot, get working directories and exiting the app.
These features are multiplatform and the code can be found under
`Plugins/TestUtils/Source`.

## The test script

The native runner reuses its engine between scenes, while the browser harness keeps one page
and creates and disposes an engine for every test; page globals such as the Draco defaults
persist in both. After every test, cleanup disposes every scene left on the engine,
releases every texture still in the engine's texture cache (except the engine's own
placeholder textures), and restores the Draco decoder and encoder defaults. It also disables reverse depth
and explicitly restores the native `LEQUAL` depth comparison with
`engine.setDepthFunctionToLessOrEqual()`, along with resetting stencil and scissor state.

It loads the json using XMLHttpRequest, then for each entry in the json, loads the Playground, runs it, make a capture.
The most important part is the image comparison. It works the same way as babylonjs validation test.
The function `compare` is responsible for comparing each pixel. Every pixel for a same coordinate that is too much different between reference and rendering are counted.
If the number of different pixels are over a threshold, the test fails.
The difference threshold for a pixel is parametrized by the variable `threshold`. The range is [0..255]
The number of different pixels is parametrized by the variable `errorRatio`. The range of this value is (0 : no different pixel allowed, 100: every pixel can be different)

# The platform integration

Before running the Playground validation mode, the build must succeed at building the platform. Any syntax error, warning, linking issue,... will result in a failure.
To be successful, the build must be able to generate all executables for all platforms and run Playground validation for supported ones.
Integration for the various platform can be tricky and is very specific to the platform. 
It's possible to open a window and have an openGL or Direct3D with a headless server.
For Apple platforms and Metal, it's was not possible to do the same.

The build and test steps for PR checks are defined in the reusable workflows
under `.github/workflows/`. Nightly build and test steps are defined in
`nightly.yml` and `nightly-extended.yml`.

## Win32

By far the simplest CI tests. Runs the freshly built executable in the working directory.
On Win32, the engine-variant jobs run visual validation (`validation_native.js`) only with V8 (`Win32_x64_V8_D3D11` in PR CI and the Win32 sanitizer validation jobs in `nightly-extended.yml`), so results don't depend on engine-specific behavior. The existing packaged `Nightly` job also runs visual validation. The Chakra, JSI, Hermes and QuickJS jobs still build and run UnitTests and ModuleLoadTest; sanitizer jobs skip ModuleLoadTest.
```shell
    cd build\Win32_x64_V8\Apps\Playground\RelWithDebInfo
    Playground --test-timeout=120 app:///Scripts/validation_native.js
```
Results and Errors directory are used for the Artifacts (see below).

## Linux

Almost the same as Win32, but the headless display has to be configured:
```shell
    cd build/Linux/Apps/Playground
    xvfb-run --auto-servernum ./Playground --test-timeout=120 \
        app:///Scripts/validation_native.js
```

The Clang/JavaScriptCore OpenGL and Vulkan jobs run the full set of automatically selected
Playground validation tests under Xvfb. The Vulkan job selects Mesa lavapipe through
`VK_ICD_FILENAMES` and activates the `linux-vulkan-lavapipe` validation profile;
tests with a documented profile exclusion in `config.json` are skipped, while the
rest use the shared reference images and thresholds.

## Android

Android PR CI builds and runs the JsRuntimeHost unit-test applications in an emulator.
It does not currently run Playground visual validation.

## Artifacts

Artifact is a zip file, accessible thru the Azure build page. That zip file contains the rendered images and error screen that can be used for debugging. On Android, it also contains the logcat.
To see the artifact, go the the build page:

![BuildPage](Images/CI_BuildPage.jpg)

Click on the published artifact item to see all the published artifact for that particular build:

![BuildPage](Images/CI_Artifacts.jpg)

Then, for the intended plaform, download the .zip:

![BuildPage](Images/CI_DownloadZip.jpg)

Finally, open the zip file. It will contain all rendered images for the build. If the build fails at build time, no artifact will be produced. If the image comparison fails, an artifact containing the image difference will be published.

![BuildPage](Images/CI_ArtifactImage.jpg)
