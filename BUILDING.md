# Building

This quick overview will help you get started developing in the Babylon Native
repository. We support development on Windows, macOS, and Linux. This overview is intended
for developers familiar with common native development practices.

## **All Development Platforms**

**Required Tools:** [git](https://git-scm.com/), [CMake 3.21 or newer](https://cmake.org/),
and [Node.js](https://nodejs.org/en/) `^20.19.0` or `>=22.12.0`. CMake runs
`npm install` while configuring applications, so `node` and `npm` must be on `PATH`.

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

The reproducible desktop configurations below match CI: Win32 x64 with Visual Studio
2022 and D3D11, and Ubuntu 24.04 x86_64 with JavaScriptCore 4.1 and OpenGL. WSL requires
WSL2. WSL1, other Linux distributions, and 32-bit Linux are not tested. D3D12, Vulkan,
and NativeWebGPU are not part of this baseline; see their sections below for current
limitations. The baseline commands enable NativeDraco and NativeMeshopt so their
decoder tests run locally as they do in CI.

## **Building on Windows 10, Targeting Windows Desktop (Win32)**

_Follow the steps from [All Development Platforms](#all-development-platforms) before proceeding._

**Required Tools:** [Visual Studio 2022](https://visualstudio.microsoft.com/vs/) 17.x
with the **Desktop development with C++** workload and a Windows SDK, and
[Python 3](https://www.python.org/) (required by dependencies).

For Windows development, CMake will generate a Visual Studio solution. From the root
of the repository on the command line, run the following command:

```powershell
cmake -S . -B build\win32 -G "Visual Studio 17 2022" -A x64 `
    -DGRAPHICS_API=D3D11 `
    -DBABYLON_NATIVE_PLUGIN_NATIVEDRACO=ON `
    -DBABYLON_NATIVE_PLUGIN_NATIVEMESHOPT=ON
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

To build the x64 D3D11 `RelWithDebInfo` applications and run UnitTests:

```powershell
cmake --build build\win32 --config RelWithDebInfo --target UnitTests Playground -- /m:6
Push-Location build\win32\Apps\UnitTests\RelWithDebInfo
.\UnitTests.exe
Pop-Location
```

### Windows visual validation (V8)

CI runs the D3D11 visual-validation catalog only with V8. Use a separate build
directory because JavaScript engines cannot share a CMake cache:

```powershell
cmake -S . -B build\win32_v8 -G "Visual Studio 17 2022" -A x64 `
    -DGRAPHICS_API=D3D11 -DNAPI_JAVASCRIPT_ENGINE=V8 `
    -DBABYLON_NATIVE_PLUGIN_NATIVEDRACO=ON `
    -DBABYLON_NATIVE_PLUGIN_NATIVEMESHOPT=ON
cmake --build build\win32_v8 --config RelWithDebInfo --target Playground -- /m:6
Push-Location build\win32_v8\Apps\Playground\RelWithDebInfo
.\Playground.exe --test-timeout=120 app:///Scripts/validation_native.js
Pop-Location
```

### NativeWebGPU WebGPU (experimental)

Enable the optional Dawn backend to run Babylon.js WebGPUEngine on Windows:

```powershell
cmake -S . -B build\win32_dawn -G "Visual Studio 17 2022" -A x64 `
    -DBABYLON_NATIVE_PLUGIN_NATIVEWEBGPU=ON -DNAPI_JAVASCRIPT_ENGINE=V8 `
    -DBABYLON_NATIVE_PLUGIN_NATIVEDRACO=ON `
    -DBABYLON_NATIVE_PLUGIN_NATIVEMESHOPT=ON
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

### Windows Chakra build and UnitTests

For Win32/x64/D3D11 with Windows Chakra (not ChakraCore), use:

```powershell
cmake -S . -B build\win32 -G "Visual Studio 17 2022" -A x64 `
    -DGRAPHICS_API=D3D11 -DNAPI_JAVASCRIPT_ENGINE=Chakra `
    -DBABYLON_NATIVE_PLUGIN_NATIVEDRACO=ON `
    -DBABYLON_NATIVE_PLUGIN_NATIVEMESHOPT=ON
cmake --build build\win32 --config RelWithDebInfo --target UnitTests Playground ModuleLoadTest
Push-Location build\win32\Apps\UnitTests\RelWithDebInfo
.\UnitTests.exe
Pop-Location
Push-Location build\win32\Apps\ModuleLoadTest\RelWithDebInfo
.\ModuleLoadTest.exe
Pop-Location
```

The apps load the published ECMAScript 5 (ES5) bundles for Chakra compatibility.
Full visual validation is not supported with Chakra; use the V8 configuration above.
Use short build paths if Windows compiler paths approach 260 characters.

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
cmake -B build/uwp -DCMAKE_SYSTEM_NAME=WindowsStore -DCMAKE_SYSTEM_VERSION=10.0
```

Note that, by default, this will target the same processor architecture that is being
used to build the solution. If your development environment uses a 64-bit CPU, CMake's
generated solution will target `x64`. To manually target specific architectures, tell
CMake the intended architecture using the `-A` flag, as shown below. Supported
arguments for using this flag with Babylon Native include `Win32` for 32-bit
processors, `x64` for 64-bit processors, `arm` for ARM processors, and `arm64` for
ARM64 processors.

```
cmake -B build/uwp_arm64 -DCMAKE_SYSTEM_NAME=WindowsStore -DCMAKE_SYSTEM_VERSION=10.0 -A arm64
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
cmake -B build/uwp_arm64 -DCMAKE_SYSTEM_NAME=WindowsStore -DCMAKE_SYSTEM_VERSION=10.0 -A arm64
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
cmake -B build/iOS -G Xcode -DIOS=ON
```

To enable bitcode support, add this option to the cmake command line parameters:

```
-DENABLE_BITCODE=ON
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
cmake -B build/visionOS -G Xcode -DVISIONOS=ON
```

To enable bitcode support, add this option to the cmake command line parameters:

```
-DENABLE_BITCODE=ON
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
[Clang](https://clang.llvm.org/) or [GCC](https://gcc.gnu.org/), Ninja, and the
common tools listed above.

*See also: [**Building on Windows using WSL**](Documentation/WSL.md)*

The minimal requirement target is an OpenGL 3.3 compatible GPU. The baseline
installs Clang 9+ and GCC 9+ so either CI compiler can be selected.

The commands below target Ubuntu 24.04 x86_64 with JavaScriptCore 4.1 and OpenGL.
Ubuntu 24.04's default Node.js 18 package is too old; install a supported Node.js
release listed under [All Development Platforms](#all-development-platforms) first.
Install the build and headless-test dependencies:

```bash
sudo apt-get update
sudo apt-get install -y \
    libjavascriptcoregtk-4.1-dev libgl1-mesa-dev libcurl4-openssl-dev libsoup-3.0-dev \
    libwayland-dev clang g++ cmake ninja-build xvfb xauth
```

Linux embedders that link the installed static archives directly must also add the
libsoup 3 linker flags, for example with `pkg-config --libs libsoup-3.0`.

### JavaScriptCore

Configure and build the applications:

```bash
cmake -S . -B build/Linux -G Ninja \
    -DJAVASCRIPTCORE_LIBRARY=/usr/lib/x86_64-linux-gnu/libjavascriptcoregtk-4.1.so \
    -DNAPI_JAVASCRIPT_ENGINE=JavaScriptCore \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DBX_CONFIG_DEBUG=ON \
    -DBABYLON_NATIVE_BGFX_TRACE=OFF \
    -DGRAPHICS_API=OpenGL \
    -DOpenGL_GL_PREFERENCE=GLVND \
    -DBABYLON_DEBUG_TRACE=ON \
    -DBABYLON_NATIVE_PLUGIN_NATIVEDRACO=ON \
    -DBABYLON_NATIVE_PLUGIN_NATIVEMESHOPT=ON
cmake --build build/Linux --target UnitTests Playground -j 6
(
    cd build/Linux/Apps/UnitTests
    xvfb-run --auto-servernum ./UnitTests
)
(
    cd build/Linux/Apps/Playground
    xvfb-run --auto-servernum ./Playground --test-timeout=120 \
        app:///Scripts/validation_native.js
)
```

### V8

Install the following package:

```
sudo apt-get install libv8-dev
```

Then, configure a Ninja build:

```
cmake -B build/LinuxV8 -G Ninja -DNAPI_JAVASCRIPT_ENGINE=V8
```

For other configurations, run a build after configuring:

```
cmake --build <build-directory>
```

Select GCC or Clang before the first configure. For example, for Clang:

```
export CC=/usr/bin/clang
export CXX=/usr/bin/clang++
```

For GCC:

```
export CC=/usr/bin/gcc
export CXX=/usr/bin/g++
```

Changing compilers requires a new build directory; CMake caches the compiler
after the first configure.

## Testing an Installed Build

The install consumer supports desktop Win32 and Linux. Use an explicit install prefix
and pass that exact, case-sensitive path to `Install/Test`. The cached default is
`<build>/install` (lowercase); do not point the consumer at a different or stale
`<build>/Install` directory.

On Linux:

```bash
sudo apt-get install -y libgles-dev
cmake -S . -B build/InstallLinux -G Ninja \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DBABYLON_NATIVE_BUILD_APPS=OFF \
    -DBABYLON_DEBUG_TRACE=ON
cmake --build build/InstallLinux -j 6
cmake --install build/InstallLinux \
    --prefix "$PWD/build/InstallLinux/Install"
cmake -S Install/Test -B build/TestInstallLinux -G Ninja \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DINSTALL_DIR="$PWD/build/InstallLinux/Install"
cmake --build build/TestInstallLinux -j 6
(
    cd build/TestInstallLinux
    ./TestInstallEmbedding
    xvfb-run --auto-servernum ./TestInstall \
        --gtest_filter='-JavaScript.All:ShaderCache.SaveAndLoad'
)
```

On Windows:

```powershell
$installDir = "$PWD\build\InstallWin32\Install"
cmake -S . -B build\InstallWin32 -G "Visual Studio 17 2022" -A x64 `
    -DBABYLON_NATIVE_BUILD_APPS=OFF -DBABYLON_DEBUG_TRACE=ON
cmake --build build\InstallWin32 --config RelWithDebInfo -- /m:6
cmake --install build\InstallWin32 --prefix "$installDir" --config RelWithDebInfo
cmake -S Install\Test -B build\TestInstallWin32 -DINSTALL_DIR="$installDir"
cmake --build build\TestInstallWin32 --config RelWithDebInfo -- /m:6
Push-Location build\TestInstallWin32\RelWithDebInfo
.\TestInstallEmbedding.exe
.\TestInstall.exe --gtest_filter=-JavaScript.All:ShaderCache.SaveAndLoad
Pop-Location
```

The two excluded tests load npm assets that are not part of the installed tree.

## Image Format Parsing

Bundled image parsers default to AVIF, BMP, EXR, GIF, HDR, JPEG, PNG, TGA, and WebP, matching browser image formats and Babylon.js texture loaders. PIC, PNM, and PSD are disabled by Babylon Native; HEIF is OFF upstream.

Configure the supported formats with bgfx.cmake's `BIMG_CONFIG_PARSE_<FORMAT>` settings (`ON`, `OFF`, or empty), for example `-DBIMG_CONFIG_PARSE_WEBP=OFF`. Empty values inherit `BIMG_CONFIG_PARSE_ENABLE`, which defaults to ON. PIC, PNM, and PSD remain disabled regardless of cache or parent-project settings. These settings do not control bimg's texture-container parsers.

On Windows, Windows Imaging Component (WIC) decoding defaults to ON for enabled PNG, JPEG, BMP, and GIF formats instead of their bundled decoders. Set `-DBIMG_CONFIG_USE_WIC=OFF` to use the bundled decoders. Explicit cache and parent-project settings are respected; WIC does not enable formats disabled by their `BIMG_CONFIG_PARSE_<FORMAT>` settings.

## Selecting the Graphics API

For Win32, UWP, Android, and Linux, it's possible to build for different graphics API.
With CMake, add this parameter to the command line:
```
-DGRAPHICS_API=<XXX>
```

For Win32 and UWP, `<XXX>` can be `D3D11` (default), `D3D12`, or `Vulkan`.

For Linux, `<XXX>` can be `OpenGL` (default) or `Vulkan`.

Headless Ubuntu Vulkan runs require the Mesa software ICD:

```bash
sudo apt-get install -y libvulkan-dev mesa-vulkan-drivers xvfb xauth
export VK_ICD_FILENAMES="$(find /usr/share/vulkan/icd.d -maxdepth 1 \
    -name 'lvp_icd*.json' -print -quit)"
test -n "$VK_ICD_FILENAMES"
```

The full Vulkan visual-validation suite is not currently supported; CI runs only
its maintained smoke subset. See [#1878](https://github.com/BabylonJS/BabylonNative/issues/1878).

For Android, the switch to Vulkan instead of OpenGL (default) is done with Gradle by adding a command line parameter:
```
-PGRAPHICS_API=Vulkan
```

If no `GRAPHICS_API` is provided, the build will use the default.

**Note**

- For Apple devices, Metal is the only possible choice.
- Vulkan and D3D12 are under development and might not be stable enough for production purposes.
