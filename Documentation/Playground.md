# The Playground App

The Playground app, which is the only in-repo Babylon Native app supported 
on all platforms, evolved from a simple test harness designed to run 
small bespoke JavaScript scripts in order to exercise under-development
code paths. This is still the most common usage of the Playground, and 
will likely remain so for many developers. However, the long-term vision
of the Playground app is significantly more sophisticated and may open the
door for new use cases, both for the Playground app and for Babylon Native 
in general.

## The Current State

At present, the Playground app is primarily used to execute 
[experience.js](../Apps/Playground/Scripts/experience.js); most commonly, 
developers will modify experience.js to test whatever feature is currently
being developed, sometimes checking in the change with an enabling flag if
they feel that other developers may also benefit from the same test. 
There are, however, a few additional features and use cases that are less 
obvious.

Though designed to execute experience.js by default, the Playground app is 
also capable of loading and executing arbitrary JavaScript files. How this 
is done varies by platform -- Win32 allows JS files to be passed as 
command line arguments while UWP allows them to be executed via protocol 
activation, for example -- but the behavior is the same on all platforms
where invocation is supported: the app will first load the Babylon.js 
scripts (Babylon itself, the glTF loaders, etc.), then execute the 
requested external JS file, then execute a special "playground runner" 
intended to call behaviors that may have been defined in the requested JS
file. Essentially, this allows for externally-defined JS files to control 
the behavior of the Playground app as an alternative to experience.js --
at runtime and without the need to recompile or redeploy.

On Win32 and macOS, `--headless` also disables the JavaScript debugger listener to avoid
firewall prompts during automated runs. Interactive debugging is unchanged.
On macOS it renders into an unshown Metal window, driving frames explicitly
without opening the storyboard window or activating the app. It still requires
a graphical macOS session and a Metal device.

For example, from the repository root after building Playground:

```sh
build/macOS/Apps/Playground/RelWithDebInfo/Playground.app/Contents/MacOS/Playground \
  --headless --test-index=140,159,167 app:///Scripts/validation_native.js
```

Use `--list` to list tests (it implies `--headless`), or add `--include-excluded` to compare an
excluded test against its existing reference. The runner exits nonzero on failure;
omit the test filters to run the automatically selected suite. `--once` runs only
the first matching runnable test, not the entire selection.

Validation packages its licensed fonts and Havok runtime; tests marked
`requiresHavok` initialize Havok before scene creation.
Between scenes, validation resets engine state and Draco configuration/modules
so tests can switch codecs without inheriting an incompatible decoder.
GUI image loading shares the initial scene-readiness deadline; it does not
consume shader-convergence ticks or advance the comparison frame.

`BABYLON_NATIVE_PLAYGROUND_MOBILE_TESTS` (default `OFF`, Android and iOS) compiles the test-only
mobile Playwright controller into the Playground. Android enables it with the Gradle property
`-PmobileVisualTests`. Never distribute a build with this option enabled; see
[Apps/Playground/Tests/Mobile](../Apps/Playground/Tests/Mobile/README.md).

### Runtime performance report

`--perf` runs four fixed, asset-free scenes covering PBR materials, many draw calls,
shadows/post-processing, and particles. It warms each scene, measures repeated runs,
and writes `Performance/runtime-performance.json` beside the Playground output.
The report is advisory: it records medians, p90, ranges, standard deviation, and
run-to-run coefficient of variation, but evaluates no regression limit. The mode
requires a bgfx-backed graphics API; NativeWebGPU reports an unsupported-mode error.
Reported dimensions come from the engine rendering completed frames. Raw 64-bit TestUtils counters
are decimal strings; derived times and exactly representable report values are numbers.
`TestUtils.getBgfxStats()` returns a cached snapshot from the latest completed bgfx frame, so it
is safe to read between frames and never waits for a new frame. Before the first after-render
snapshot is available it returns `{ ready: false }`; completed snapshots return `ready: true`.
The first call starts snapshot sampling, so hosts that never request statistics pay no per-frame
sampling cost.
Performance mode treats the not-ready result as an unmeasured warm-up frame and accounts for
bgfx's buffered frame handoff.
CPU frame intervals are captured with their submitted frame; renderer counters are read from
the following snapshot because bgfx publishes them one frame later.
GPU timestamp queries can complete several submissions later, so the report accepts a GPU result
only when its bgfx frame number is at least the first measured submission's frame number. Short
runs may therefore report no GPU sample rather than attribute a pre-measurement result.
Runs longer than 4096 measured frames use a bounded deterministic sample for median
and p90 while keeping count, range, mean, and standard deviation exact.

Windows D3D11:

```powershell
$revision = git rev-parse HEAD
build\win32\Apps\Playground\RelWithDebInfo\Playground.exe --perf `
  --perf-revision=$revision --perf-configuration=RelWithDebInfo
```

Linux OpenGL (use `VK_ICD_FILENAMES` and a Vulkan build for lavapipe):

```sh
xvfb-run --auto-servernum build/Linux/Apps/Playground/Playground \
  --perf --perf-revision="$(git rev-parse HEAD)" --perf-configuration=RelWithDebInfo
```

Override the defaults with `--perf-warmup=N`, `--perf-frames=N`,
`--perf-runs=N`, or `--perf-report=PATH`. Convert one report to Markdown, or
compare separately collected base and head reports:

```sh
node .github/scripts/performance-report.mjs head.json --base base.json
```

Hosted runners commonly use software rasterizers on shared VMs. Their absolute
numbers are noisy; only paired base/head results collected on the same runner
allocation should inform a regression decision.

### Validation resource profile

Validation can record the latest completed bgfx resource snapshot before each
executed test is disposed:

```powershell
$revision = git rev-parse HEAD
build\win32\Apps\Playground\RelWithDebInfo\Playground.exe `
  --resource-report=Resources/validation-resources.json `
  --resource-revision=$revision `
  --resource-configuration=RelWithDebInfo `
  --test "PBR" `
  app:///Scripts/validation_native.js
```

Each entry includes live buffers, framebuffers, occlusion queries, programs,
shaders, textures, uniforms, vertex layouts, transient buffer use, and bgfx
texture, render-target, and reported GPU memory. The report also records the
backend, renderer, adapter, JavaScript engine, configuration, selected tests,
and submitted bgfx frame. Resource collection and report writing are advisory:
an unavailable snapshot or write error is logged and does not change validation
pass/fail.

Render a report or compare separately collected base and head reports:

```sh
node .github/scripts/resource-report.mjs head.json
node .github/scripts/resource-report.mjs head.json --base base.json
```

Compare only profiles with the same backend, JavaScript engine, build
configuration, test selection, and test order. The comparison lists resource
deltas but evaluates no limit. NativeWebGPU validation has no bgfx statistics
and does not produce this profile.

The Playground app also features a "hot reload" capability on certain
platforms (Win32 and UWP, for now). The current implementation is that 
pressing a button (`R` at present, likely to be remapped to `F5` in the 
future) while the app is in focus causes the Playground to tear down 
its entire `AppRuntime` object -- which includes the JavaScript context -- 
and reload the experience from disk without actually requiring a restart of
the app. This feature is of little use when executing experience.js, which 
is colocated with the Playground app and is rarely modified except when 
working in the Babylon Native repository. However, if the Playground app
was launched to execute an external JavaScript file, the hot reload feature
will reload _that file_ from disk, and any changes made to it since the last
time it was loaded will be immediately visible in the experience.

This combination of features is how the Playground app got its name. With
external file execution and hot reload, it is very possible to have a 
JavaScript file open in a text editor and loaded into the Playground app 
at the same time, side by side. Edits can then be made and saved in the
JavaScript file, and all that's necessary to see that code running live is
to click on the Playground app's window and press `R`. This capability 
deliberately emulates the 
[Babylon.js Playground](https://playground.babylonjs.com/) to the point that
it's often possible to take the exact same code that works on the Web
playground (assuming it doesn't directly invoke browser APIs such as the 
DOM), save it to a local JavaScript file, and successfully run it in the 
Babylon Native Playground app. (Enabling this is the purpose of the 
"playground runner" script mentioned above. JavaScript files created in
this way characteristically define a `createScene()` function and consume
externally defined `engine` and `scene` variables, so the "playground 
runner" checks for the presence of a `createScene()` function and, if it 
exists, provides the required variables and calls the function.)

## A Standalone Playground

The capabilities described above are fairly rudimentary, but they have been 
added as a proof-of-concept for the larger and more long-term vision of the 
Playground app the Babylon team intends to actualize. Ultimately, the 
Playground app is planned to acquire features that may make it worthwhile
to release as a standalone app -- perhaps through the Windows 10 app store 
or other means -- and might power novel usage and development scenarios 
including real app development on devices on which no developer experience 
currently exists.

In particular, the Babylon team is interested in exploring the possibility 
of rapid and approachable development on and for self-contained XR devices
such as the Microsoft HoloLens and the Oculus Quest. At present, developing 
experiences for such devices requires a degree of tooling and expertise 
that reduces the approachability of the experience: users must download 
SDKs, perhaps game engines, connect their devices to separate development
machines, etc. in order to even begin to see results from their immersive
native XR development efforts. In theory, however, all that's needed to 
develop an experience for the Babylon Native Playground app is the 
Playground app itself and a text editor. (A physical keyboard may also 
prove helpful when writing code.)

This prospect -- an easy, accessible, on-device development experience 
powered by a standalone Playground app -- opens the door for several 
scenarios. With such a capability, it should be possible to develop
fully-functional native XR experiences on the XR device itself, without 
requiring external tools or even a separate development computer. It 
should be possible for developers to jump into the process extremely 
easily and quickly: download the Playground app, download a source code
editor, write a simple JS file, then launch that file in the Playground.
It should be possible for such developers to leverage the same JavaScript
and Babylon.js development experience that can also serve them on the Web;
and at the same time their native Playground apps can leverage capabilities
that are not available on the Web (nonstandardized platform capabilities, 
file access, etc.). Furthermore, it should be possible to do such 
development completely offline, and potentially even in the field.

In summary (though a number features must still be added to bring this 
vision to life), the currently-intended vision for the Babylon Native 
Playground app is that it should become a runtime of sorts -- a sort of 
common-denominator Babylon Native compiled feature set that allows a 
certain kind of real Babylon Native apps to be written and run in scenarios 
that might not have been accessible otherwise.

## Packaging and "Apps"

Implicit to the above discussion of developing and running Playground-based 
experiences as independent concepts is the idea of a "Playground App." 
In order to fully support the usages discussed above, the Playground app
must be able to load experiences that are more complex than a single JS 
file. The groundwork for such experiences is already in place: the 
Windows Playgrounds are all technically capable of loading multiple
JS files and already support relative paths so that resources adjacent to
the external JavaScript file can be referenced easily. However, what is
currently in place is both too minimal and too cryptic to be useful.

To fully support the use cases described above, it is likely that a formal
notion of a "Playground App" must be codified. What this notion would 
entail is an ongoing discussion, and so this section of this documentation 
page is expected to be expanded in the future as discussions progress.
However, the following high-level specifications are currently considered
priorities for whatever "App" mechanism is ultimately resolved upon.

- Apps must be easy (both conceptually and technically) to create.
- It must be possible -- and ideally easy -- to redistribute apps, 
    preferably as single files.
- It must be easy to launch a Playground app. The mechanism by which such 
    an app might be easily launched is likely to vary by deployment 
    platform.
- It should be possible to unpack and customize an app, thereby enabling 
    knowlegeable users to adapt distributed apps on-the-fly to new 
    capabilities and usage scenarios.

As mentioned above, discussions around the Playground app are ongoing, and
this page will be updated as new information becomes available. For any 
inquiries, please contact the Babylon team by posting a question in on the 
[forum](https://forum.babylonjs.com/).
