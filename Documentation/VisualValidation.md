# Visual validation reference policy

Babylon Native's Playground visual validation compares a rendered image with a
checked-in PNG from `Apps/Playground/ReferenceImages`. The catalog is
`Apps/Playground/Scripts/config.json`, and the comparison is implemented by
`Apps/Playground/Scripts/validation_native.js`.

## Reference provenance

Use the Babylon.js reference for a scene that exists in the Babylon.js visual
test catalog. Copy it from `tests/validation/ReferenceImages` at a named
Babylon.js commit or release, and record that revision in the pull request.
Reference-sync changes must preserve Native-only catalog settings unless their
change is separately justified.

A Native-specific reference is acceptable only when the test has no Babylon.js
reference or intentionally validates Native-only output, such as a Native-only
scene or capture size. Record the scene revision, Babylon Native commit,
graphics API, platform, JavaScript engine, dimensions, and the reason a
Babylon.js reference cannot be used. A locally generated image must not replace
the Babylon.js reference merely because Native misses it.

## Scene selection and exclusions

Enable a scene when it has a reference, is deterministic, and passes both in
isolation and in its normal suite order. Select the narrowest applicable
exclusion:

- `excludedGraphicsApis` for a graphics-API limitation.
- `excludedPlatforms` for a platform or platform/JavaScript-engine limitation.
- `excludedValidationProfiles` for a particular CI renderer or adapter.
- `requiredNativeCaps` when a NativeEngine capability is required.
- `excludeFromAutomaticTesting` only when every automatic configuration is
  affected.

Every exclusion needs a precise `reason` and a public tracking issue. Include
the observed error or pixel-difference ratio and the configurations that pass
and fail. Do not convert an unexplained failure into a broader exclusion.
Re-enable a scene only after the applicable CI configuration passes. An
isolated pass is insufficient when the scene still fails after preceding
tests; keep it excluded and track the state leak or ordering dependency.

## Comparison and tolerance

For each pixel, the runner compares red, green, and blue channels. A pixel is
different when any channel's absolute difference is greater than or equal to
`threshold`. The default threshold is 25 on the 0-255 channel scale. The test
fails when the percentage of different pixels is greater than `errorRatio`;
the default error ratio is 2.5 percent.

Never raise `threshold` or `errorRatio` to make a newly failing test pass.
First verify the reference provenance, inspect the rendered and error images,
repeat the test, run it in suite order, and investigate the rendering change.
Fix a regression, update an intentionally changed reference, or add a narrowly
tracked exclusion.

A per-test override is acceptable only for a known, deterministic rasterization
or backend difference established while adding or deliberately changing the
test, not as a reaction to an unexplained regression. Its review evidence must
include:

- repeated measured ratios on every affected visual-validation backend;
- a passing unaffected configuration for comparison;
- rendered, reference, and error-overlay images;
- an explanation of why the difference is expected and cannot reasonably be
  removed; and
- the smallest value that covers the measured stable result, plus a tracking
  issue when the override represents a gap.

## Reviewing reference updates

A reference update must accompany an intentional rendering change or an
identified Babylon.js reference update. The pull request must attach the old
reference, new rendered result, new reference, and diff/error overlay, and
state the source revision for each changed reference.

Validate every backend that runs the affected scene:

- Win32 D3D11 with V8;
- Linux OpenGL with JavaScriptCore;
- Linux Vulkan (lavapipe profile) with JavaScriptCore; and
- Win32 NativeWebGPU with V8.

If a backend excludes the scene, cite its tracking issue instead of claiming
coverage. A Babylon Native maintainer other than the author approves the image
change after reviewing the visual diff and the backend results. Upstream
Babylon.js approval does not replace Native review.

## CI artifacts and retention

The Win32 and Linux workflows upload the `Results` directory as a
`*-rendered-pictures` artifact. Failed visual runs also upload the `Errors`
directory as a `*-error-pictures` artifact. `Results` contains the rendered
PNGs; `Errors` contains the comparison overlays written for failing tests. The
checked-in reference remains available at the tested commit.

The visual artifact steps in `.github/workflows/build-win32.yml` and
`.github/workflows/build-linux.yml` do not set `retention-days`, so they inherit
the repository artifact retention setting. The repository setting is 90 days.
The separate build-metrics artifacts explicitly retain data for 7 days and are
not substitutes for visual evidence attached to a reference-review pull
request.
