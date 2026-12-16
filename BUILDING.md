# Building

This quick overview will help you get started developing in the Babylon Native
repository. We support development on Windows, macOS, and Linux. This overview is intended
for developers familiar with common native development practices.

## **All Development Platforms**

**Required Tools:** [git](https://git-scm.com/), [CMake](https://cmake.org/), [node.js](https://nodejs.org/en/)

The first step for all development environments and targets is to clone the repo. Use a
git-enabled terminal to follow the steps below.

```
git clone https://github.com/BabylonJS/BabylonNative.git
```

Babylon Native's build system is based on CMake, which customarily uses a separate
build directory. Build directory location is up to you, but we highly recommend using
the `build` directory from the repository root. The `.gitignore` file is set up to
ignore this `build` directory.

The bgfx CMake wrapper is tracked in `Dependencies/bgfx.cmake`; CMake fetches
only its pinned bgfx, bx and bimg sources. Default child roots are
`<build>/_deps/{bgfx,bx,bimg}-src` and wrapper binaries are under
`<build>/Dependencies/bgfx.cmake`. Explicit `BGFX_DIR`, `BX_DIR`, `BIMG_DIR` or
`FETCHCONTENT_SOURCE_DIR_BGFX`, `_BX` and `_BIMG` overrides
select local trees.
The root always uses the tracked wrapper, not a wrapper-source override.
See the bgfx notes in [Dependencies/CMakeLists.txt](Dependencies/CMakeLists.txt)
for source selection. Source packages must include the tracked wrapper and each
selected child source tree separately.

AndroidExtensions, CMakeExtensions, JsRuntimeHost and UrlLib are vendored with
their history under `Dependencies/`. The root includes CMakeExtensions as a shared
helper module and adds the other components with `add_subdirectory`, without
FetchContent source overrides for these in-tree components. Their nested projects
also use these sibling directories instead of fetching the former standalone
repositories. Build files live under `<build>/Dependencies/`; source-tree packaging
uses the tracked sources without producing `_deps/*-src` compatibility copies.

AndroidExtensions and the bgfx wrapper retain `EXCLUDE_FROM_ALL`, so unneeded
dependency targets do not enter the default build. UrlLib and JsRuntimeHost
participate in the default build, including enabled component unit tests.

**NOTE:** CMake considers what are sometimes called "build flavors" (Win32/x86 versus
Win32/x64 versus UWP/x64, etc.) to be entirely different build targets which should have
separate build folders. For cross-platform development, we commonly use multiple
subfolders inside the `build` folder, such as `build/win32_x86` and `build/uwp_x64`, to
house the builds for different platforms, with each subfolder treated just like the
`build` folder in the instructions below.

## **Building on Windows 10, Targeting Windows Desktop (Win32)**

_Follow the steps from [All Development Platforms](#all-development-platforms) before proceeding._

**Required Tools:** [Visual Studio 2022](https://visualstudio.microsoft.com/vs/) with
C++ development tools, [Python 3.0](https://www.python.org/) or newer (required by
dependencies)

For Windows development, CMake will generate a Visual Studio solution. From the root
of the repository on the command line, run the following command:

```
cmake -B build\win32
```

Note that, by default, this will target the same processor architecture that is being
used to build the solution. If your development environment uses a 64-bit CPU, CMake's
generated solution will target `x64`. To manually target specific architectures, tell
CMake the intended architecture using the `-A` flag, as shown below. Supported
arguments for using this flag with Babylon Native include `Win32` for 32-bit
processors and `x64` for 64-bit processors.

```
cmake -B build\win32_x86 -A Win32
```

CMake will generate a new `BabylonNative.sln` file in the specified build folder.
When CMake is complete, open `BabylonNative.sln` by double-clicking on it in
Windows Explorer or by running the following command:

```
start build\win32\BabylonNative.sln
```

By default, the `Playground` demo app will be set as the Visual Studio start-up
project.

### NativeWebGPU WebGPU (experimental)

Enable the optional Dawn backend to run Babylon.js WebGPUEngine on Windows:

```powershell
cmake -B build\win32_dawn -A x64 -DBABYLON_NATIVE_PLUGIN_NATIVEWEBGPU=ON -DNAPI_JAVASCRIPT_ENGINE=V8
cmake --build build\win32_dawn --config RelWithDebInfo --target Playground UnitTests
Set-Location build\win32_dawn\Apps\Playground\RelWithDebInfo
.\Playground.exe --headless app:///Scripts/validation_native.js
```

The Win32 WebGPU validation step runs in CI with `--generate-references`, so it
is a crash/smoke run without pixel comparison. Uncaptured Dawn GPU errors fail
the current test and force a nonzero process exit, including in this mode.
The Dawn validation adapter reports both its graphics API and JavaScript engine
so the shared catalog applies backend and engine exclusions consistently.

The current integration requires the Canvas, Blob and URL polyfills. Embedding
initializes the shared JsRuntimeHost polyfills before NativeWebGPU; standalone
hosts must do the same. UTF-16 decoding, asynchronous WebAssembly compilation,
and blob URL resolution use JsRuntimeHost's implementations, not Dawn-specific
replacements. The V8 finalizer-draining compatibility code is still needed until
the vendored JsRuntimeHost implements deferred-finalizer support.

The plugin uses the existing shared URL transport unchanged. No external
transport checkout, source override or separate pull request is required.

NativeWebGPU Canvas2D uses real NanoVG/Dawn rasterization and straight-RGBA GPU
readback for getImageData, PNG encoding, and external-image uploads. Backend
initialization and mapping failures are explicit errors; there is no blit-only
or fake-image fallback. The WebGPU validation runner initializes unready
DynamicTexture canvases with an actual texture update before waiting for
material readiness, avoiding a GUI initialization cycle without forcing ready
flags or advancing test render frames.

Canvas gradients interpolate straight RGBA stops, as verified against Chrome;
premultiplication happens during painting, not while interpolating the ramp.
Dawn text measurement uses the shared Canvas glyph advances and ink/font
extents for the same loaded face used by drawing, rather than estimated Arial
widths. Font state is restored together with NanoVG state.

NativeWebGPU's typed `Tick` and `ResizeSurface` APIs drive frames and the presentation
canvas. Babylon.js engine creation, the Playground's `NativeEngine` alias, and shader-helper script
loading live in `Scripts/dawn_playground.js`, explicitly loaded by the Playground
bootstrap, not in the plugin.

The default validation run compares rendered pixels against committed references.
`--generate-references` checks scene loading/rendering and uncaptured GPU errors,
and writes images; it is not a pixel-regression check. Software-adapter output may differ from
hardware-generated references, so the CI smoke run uses reference-generation mode.

### Windows Chakra validation

For Win32/x64/D3D11 with Windows Chakra (not ChakraCore), use:

```powershell
cmake -S . -B build\win32 -G "Visual Studio 17 2022" -A x64 -DGRAPHICS_API=D3D11 -DNAPI_JAVASCRIPT_ENGINE=Chakra
cmake --build build\win32 --config RelWithDebInfo --target UnitTests Playground ModuleLoadTest
Push-Location build\win32\Apps\UnitTests\RelWithDebInfo
.\UnitTests.exe
Pop-Location
Push-Location build\win32\Apps\Playground\RelWithDebInfo
.\Playground.exe --headless app:///Scripts/validation_native.js
Pop-Location
Push-Location build\win32\Apps\ModuleLoadTest\RelWithDebInfo
.\ModuleLoadTest.exe
Pop-Location
```

The apps load the published ECMAScript 5 (ES5) bundles for Chakra compatibility.
Use short build paths if Windows compiler paths approach 260 characters.
The full validation command intentionally has no `--once` or test filter.

## **Building on Windows 10, Targeting Universal Windows Platform (UWP)**

_Follow the steps from [All Development Platforms](#all-development-platforms) before proceeding._

**Required Tools:** [Visual Studio 2022](https://visualstudio.microsoft.com/vs/) with
C++ and UWP development tools, [Python 3.0](https://www.python.org/) or newer (required
by dependencies)

For Windows development, CMake will generate a Visual Studio solution. By default it
will target Win32. To target UWP (which CMake describes as `Windows Store`), you must
specify a couple CMake variables. From the root of the repository on the command line,
run the following command:

```
cmake -B build/uwp -D CMAKE_SYSTEM_NAME=WindowsStore -D CMAKE_SYSTEM_VERSION=10.0
```

Note that, by default, this will target the same processor architecture that is being
used to build the solution. If your development environment uses a 64-bit CPU, CMake's
generated solution will target `x64`. To manually target specific architectures, tell
CMake the intended architecture using the `-A` flag, as shown below. Supported
arguments for using this flag with Babylon Native include `Win32` for 32-bit
processors, `x64` for 64-bit processors, `arm` for ARM processors, and `arm64` for
ARM64 processors.

```
cmake -B build/uwp_arm64 -D CMAKE_SYSTEM_NAME=WindowsStore -D CMAKE_SYSTEM_VERSION=10.0 -A arm64
```

CMake will generate a new `BabylonNative.sln` file in the specified build folder.
When CMake is complete, open `BabylonNative.sln` by double-clicking on it in
Windows Explorer or by running the following command:

```
start build\uwp\BabylonNative.sln
```

By default, the `Playground` demo app will be set as the Visual Studio start-up
project.

## **Building on Windows 10, Targeting HoloLens 2**

_Follow the steps from [All Development Platforms](#all-development-platforms) before proceeding._

**Required Tools:** [Visual Studio 2022](https://visualstudio.microsoft.com/vs/) with
C++ and UWP development tools, [Python 3.0](https://www.python.org/) or newer (required
by dependencies)

HoloLens 2 supports `arm64` UWP applications. To create a HoloLens 2 Visual Studio
solution for a physical device, run the following command from the repository root:

```
cmake -B build/uwp_arm64 -D CMAKE_SYSTEM_NAME=WindowsStore -D CMAKE_SYSTEM_VERSION=10.0 -A arm64
```

**Additional notes for HoloLens 2 development**:
* At this time, running immersive applications on **HoloLens 2 emulators** is **NOT** supported. We are tracking support for **HoloLens 2 emulators** [here](https://github.com/BabylonJS/BabylonNative/issues/448).
* For the Playground app, setting the `hololens` javascript variable to true in `experience.js` will configure the experience for **HoloLens 2**.
* HoloLens 2 immersive experiences require the `Spatial Perception` UWP capability. This capability is enabled in the application's `Package.appxmanifest`. When creating a custom BabylonNative project, one will need to enable the `Spatial Perception` UWP cability in their app's `Package.appxmanifest`. For more information on UWP capabilities, see [here](https://docs.microsoft.com/en-us/windows/uwp/packaging/app-capability-declarations).
* HoloLens 2 immersive experiences are built on top of `OpenXR`. Updates to the `OpenXR` runtime should automtically be installed on physical **HoloLens 2** devices through the Windows Store. If for some reason updates are not automatically installed (custom device configurations, lack of network connectivity, etc), developers may need to manually install updates for the `OpenXR` runtime through the Windows Store. For more information on installing newer versions of `OpenXR`, see [here](https://docs.microsoft.com/en-us/windows/mixed-reality/develop/native/openxr-getting-started).

## **Building on macOS, Targeting macOS**

**Required Tools:** [Xcode 11](https://developer.apple.com/xcode/) or newer,
[Python 3.0](https://www.python.org/) or newer (required by dependencies)

For macOS development, CMake will generate a Makefile by default. It may be possible
to build Babylon Native for macOS using this approach, but only the Xcode method is
supported at present. To generate an Xcode project using CMake, you must specify the
correct build system generator for CMake to use. Run the following command from the
repository root:

```
cmake -B build/macOS -G Xcode
```

CMake will generate a new `BabylonNative.xcodeproj` file in the specified build folder.
Open the project by double-clicking on it in Finder or by entering the following command:

```
open build/macOS/BabylonNative.xcodeproj
```

To select which project to build with Xcode, select the correct project name in the
menu to the right of the greyed-out `Stop` button adjacent to the `Play` button in
the top-left corner of the Xcode window. For example, to build and run the Playground
demo app, click on the project selector and find `Playground` in the list of possible
selections. The `Play` button will subsequently allow you to build, run, and debug
the selected Babylon Native demo app.

## **Building on macOS, Targeting iOS**

_Follow the steps from [All Development Platforms](#all-development-platforms) before proceeding._

**Required Tools:** [Xcode 11](https://developer.apple.com/xcode/) or newer,
[Python 3.0](https://www.python.org/) or newer (required by dependencies)

For macOS development, CMake will generate a Makefile by default. It may be possible
to build Babylon Native for macOS using this approach, but only the Xcode method is
supported at present. To generate an Xcode project using CMake, you must specify the
correct build system generator for CMake to use. Additionally, you must tell CMake
what toolchain to use, which provides additional information about how to generate an
iOS Xcode project correctly. Run the following command from the repository root:

```
cmake -B build/iOS -G Xcode -D IOS=ON
```

To enable bitcode support, add this option to the cmake command line parameters:

```
-D ENABLE_BITCODE=ON
```

CMake will generate a new `BabylonNative.xcodeproj` file in the specified build folder.
Open the project by double-clicking on it in Finder or by entering the following command:

```
open build/iOS/BabylonNative.xcodeproj
```

To select which project to build with Xcode, select the correct project name in the
menu to the right of the greyed-out `Stop` button adjacent to the `Play` button in
the top-left corner of the Xcode window. For example, to build and run the Playground
demo app, click on the project selector and find `Playground` in the list of possible
selections. The `Play` button will subsequently allow you to build, run, and debug
the selected Babylon Native demo app.

### Troubleshooting
```
CMake Error at /Applications/CMake 2.app/Contents/share/cmake-3.26/Modules/Platform/iOS-Initialize.cmake:4 (message):
   is not an iOS SDK
```
If you see an error like this, it might be because you have updated Xcode and/or installed a new version of the iOS SDK since last time CMake was run. Try cleaning (e.g. `git clean -dxff`, but back up any changes you want to keep) and re-running the CMake command.

## **Building on macOS, Targeting visionOS**

_Follow the steps from [All Development Platforms](#all-development-platforms) before proceeding._

**Required Tools:** [Xcode 15](https://developer.apple.com/xcode/) or newer,
[Python 3.0](https://www.python.org/) or newer (required by dependencies)

For macOS development, CMake will generate a Makefile by default. It may be possible
to build Babylon Native for macOS using this approach, but only the Xcode method is
supported at present. To generate an Xcode project using CMake, you must specify the
correct build system generator for CMake to use. Additionally, you must tell CMake
what toolchain to use, which provides additional information about how to generate an
visionOS Xcode project correctly. Run the following command from the repository root:

```
cmake -B build/visionOS -G Xcode -D VISIONOS=ON
```

To enable bitcode support, add this option to the cmake command line parameters:

```
-D ENABLE_BITCODE=ON
```

CMake will generate a new `BabylonNative.xcodeproj` file in the specified build folder.
Open the project by double-clicking on it in Finder or by entering the following command:

```
open build/visionOS/BabylonNative.xcodeproj
```

To select which project to build with Xcode, select the correct project name in the
menu to the right of the greyed-out `Stop` button adjacent to the `Play` button in
the top-left corner of the Xcode window. For example, to build and run the Playground
demo app, click on the project selector and find `Playground` in the list of possible
selections. The `Play` button will subsequently allow you to build, run, and debug
the selected Babylon Native demo app.

## **Building on Windows, Targeting Android**

_Follow the steps from [All Development Platforms](#all-development-platforms) before proceeding._

**Required Tools:**
[Android Studio](https://developer.android.com/studio), [Node.js](https://nodejs.org/en/download/), [Ninja](https://ninja-build.org/)

The minimal requirement target is Android 5.0 with an OpenGL ES 3.0 compatible GPU.

Only building with Android Studio is supported. CMake is not used directly. Instead, Gradle
is used for building and CMake is automatically invocated for building the native part.
An `.apk` that can be executed on your device or simulator is the output.

First, download the latest release of Ninja, extract the binary, and add it to your system path.

Babylon Native on Android supports two JavaScript engines: V8 and JavaScriptCore. V8 is
used by default if no engine is specified. To change the engine to JavaScriptCore, open
the file `Apps\Playground\Android\gradle.properties` and add the following line:

```
jsEngine=JavaScriptCore
```

Open the project located at `Apps\Playground\Android` with Android Studio. Then in the menu,
select `Run` -> `Run 'app'`. If you don't have an Android device plugged in or no Android image
in the Android emulator, that option will be greyed and inaccessible. Instructions and tips
on how to install the emulator are [available here](Documentation/AndroidEmulator.md).

## **Building on Ubuntu, Targeting Linux**

_Follow the steps from [All Development Platforms](#all-development-platforms) before proceeding._

**Required Tools:**
[Clang](https://clang.llvm.org/) or [GCC](https://gcc.gnu.org/)

*See also: [**Building on Windows using WSL**](Documentation/WSL.md)*

The minimal requirement target is an OpenGL 3.3 compatible GPU. Clang 9+ or GCC 9+ are required for building.

First step is to install packages mandatory for building. For example, with a GCC toolchain:

```
sudo apt-get install libgl1-mesa-dev x11proto-core-dev libx11-dev libcurl4-openssl-dev g++ cmake ninja-build
```

Depending on the JavaScript engine you want to use, you will have to install the package accordingly:

### JavaScriptCore

Install the following package:

```
sudo apt-get install libjavascriptcoregtk-4.1-dev
```

Then, run cmake targetting a Ninja make file:

```
cmake -B build/linux -G Ninja
```

### V8

Install the following package, which installs Node.js's V8 (`libnode-dev`):

```
sudo apt-get install libv8-dev
```

Then, run cmake targetting a Ninja make file:

```
cmake -B build/linux -G Ninja -D NAPI_JAVASCRIPT_ENGINE=V8
```

CMake finds V8's headers in `/usr/include/node` and `libnode`.

- It needs V8 11 to 13.x, which Debian 13 and Ubuntu 26.04 have. Ubuntu 24.04's V8 10.2 builds,
  but its async WebAssembly promises (`WebAssembly.instantiate`) don't settle.
- For a V8 elsewhere, give `-D V8_INCLUDE_DIR=<headers>` and `-D V8_LIBRARIES=<libnode, or libv8,
  libv8_libplatform and libv8_libbase>`, and `-D V8_COMPILE_DEFINITIONS=...` for a V8 built with
  pointer compression or the sandbox (see `Dependencies/JsRuntimeHost/README.md`).
- The V8 inspector doesn't build on Linux yet, so it's off there.

And finally, for any JavaScript engine, run a build:

```
cmake --build build/linux
```

You can switch compiler between GCC and Clang by defining shell variables.
And example for clang

```
export CC=/usr/bin/clang
export CXX=/usr/bin/clang++
```

and GCC

```
export CC=/usr/bin/gcc
export CXX=/usr/bin/g++
```

You will have to run CMake again to take changes into account.

## Image Format Parsing

Bundled image parsers default to AVIF, BMP, EXR, GIF, HDR, JPEG, PNG, TGA, and WebP, matching browser image formats and Babylon.js texture loaders. PIC, PNM, and PSD are disabled by Babylon Native; HEIF is OFF upstream.

Configure the supported formats with bgfx.cmake's `BIMG_CONFIG_PARSE_<FORMAT>` settings (`ON`, `OFF`, or empty), for example `-DBIMG_CONFIG_PARSE_WEBP=OFF`. Empty values inherit `BIMG_CONFIG_PARSE_ENABLE`, which defaults to ON. PIC, PNM, and PSD remain disabled regardless of cache or parent-project settings. These settings do not control bimg's texture-container parsers.

On Windows, Windows Imaging Component (WIC) decoding defaults to ON for enabled PNG, JPEG, BMP, and GIF formats instead of their bundled decoders. Set `-DBIMG_CONFIG_USE_WIC=OFF` to use the bundled decoders. Explicit cache and parent-project settings are respected; WIC does not enable formats disabled by their `BIMG_CONFIG_PARSE_<FORMAT>` settings.

## Selecting the Graphics API

For Win32, UWP, Android, and Linux, it's possible to build for different graphics API.
With CMake, add this parameter to the command line:
```
-D GRAPHICS_API=<XXX>
```

For Win32 and UWP, `<XXX>` can be `D3D11` (default), `D3D12`, or `Vulkan`.

For Linux, `<XXX>` can be `OpenGL` (default) or `Vulkan`.

For Android, the switch to Vulkan instead of OpenGL (default) is done with Gradle by adding a command line parameter:
```
-PGRAPHICS_API=Vulkan
```

If no `GRAPHICS_API` is provided, the build will use the default.

**Note**

- For Apple devices, Metal is the only possible choice.
- Vulkan and D3D12 are under development and might not be stable enough for production purposes.
