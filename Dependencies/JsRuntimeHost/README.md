[![CI](https://github.com/BabylonJS/BabylonNative/actions/workflows/ci.yml/badge.svg)](https://github.com/BabylonJS/BabylonNative/actions/workflows/ci.yml)

# JavaScript Runtime Host
The JsRuntimeHost is a library that provides cross-platform C++ JavaScript hosting for
any JavaScript engines with Node-API support such as Chakra, V8, or JavaScriptCore. The
Node-API contract from Node.js allows consumers of this library to interact with the
JavaScript engine with a consistent interface. This library also provides some optional
polyfills that consumers can include if required.

> **Hermes support is experimental.** The Hermes (`static_h`) engine integration is
> available on Windows, Android, and Linux for evaluation purposes only. **Hermes is
> not supported on Apple platforms (iOS or macOS)** — configuring the build with
> `NAPI_JAVASCRIPT_ENGINE=Hermes` on those targets will fail with a CMake error.


## **Building - All Development Platforms**

**Required Tools:** [git](https://git-scm.com/), [CMake](https://cmake.org/), [node.js](https://nodejs.org/en/)

Clone BabylonNative to work on JsRuntimeHost in `Dependencies/JsRuntimeHost`.

Use a git-enabled terminal to run the following command.

```
git clone https://github.com/BabylonJS/BabylonNative.git
```

The unit tests require some NPM packages. From the root of the repository on the command line, run the following commands. The CMake or Android Gradle build generates `tests.js` in its build directory and packages it as `Assets/tests.js`; installing packages alone does not build the bundle.

```
cd BabylonNative/Dependencies/JsRuntimeHost/Tests
npm install
```

## **Building on Windows, Targeting Android**

_Follow the steps from [All Development Platforms](#all-development-platforms) before proceeding._

**Required Tools:**
[Android Studio](https://developer.android.com/studio), [Node.js](https://nodejs.org/en/download/), [Ninja](https://ninja-build.org/)

The minimal requirement target is Android 5.0.

Only building with Android Studio is supported. CMake is not used directly. Instead, Gradle
is used for building and CMake is automatically invocated for building the native part.
An `.apk` that can be executed on your device or simulator is the output.

First, download the latest release of Ninja, extract the binary, and add it to your system path.

Once you have Android Studio downloaded, you need to set up an Android emulator if you do not have a physical Android device. You can do this by selecting `Tools` -> `Device Manager` and then selecting a device. (We are using Pixel 2 API 27). 

Open the project located at
`BabylonNative\Dependencies\JsRuntimeHost\Tests\UnitTests\Source\Android` with Android Studio. Note that this can take a while to load. (The bottom right corner of the Android Studio window shows you what is currently being loaded.)

Then in the LEFT PANE, right click on `app`, and select `Run 'All Tests'`, as displayed in the image below.

![Run All Tests](./Documentation/Images/android_build.png)

If you don't have an Android device plugged in or no Android image in the Android emulator, that option will be greyed and inaccessible. 

**Troubleshooting:**
If the `app\cpp` folder on the left navigation pane is empty, select `File` -> `Sync Project with Gradle Files` and try to re-run the project by selecting `Run` -> `Run 'All Tests'`.

## **Building on Linux with V8**

Linux builds use JavaScriptCore by default. V8 needs V8 11 to 13.x from the system or your
build. A distribution's Node.js development package has it (`libnode-dev` on Debian 13 and
Ubuntu 26.04, `nodejs-devel` on Fedora), and CMake finds its headers in `include/node` and
`libnode`:

```
cmake -B Build/linux-v8 -G Ninja -D NAPI_JAVASCRIPT_ENGINE=V8
```

- Elsewhere, give `V8_INCLUDE_DIR` (V8's headers) and `V8_LIBRARIES` (`libnode`, or V8's own
  `v8`, `v8_libplatform` and `v8_libbase`).
- `V8_COMPILE_DEFINITIONS` gives the definitions V8 was built with that its headers need: none
  for Node.js's V8, `V8_COMPRESS_POINTERS;V8_31BIT_SMIS_ON_64BIT_ARCH;V8_ENABLE_SANDBOX` for V8's
  default 64-bit build. If they don't match, V8 stops at startup with "Embedder-vs-V8 build
  configuration mismatch".
- The V8 inspector (`JSRUNTIMEHOST_CORE_APPRUNTIME_V8_INSPECTOR`) doesn't build on Linux yet, so
  it's off there.
- V8 10.2 (Ubuntu 24.04's) builds, but its async WebAssembly promises (`WebAssembly.instantiate`)
  don't settle.

## Contributing

Please read [CONTRIBUTING.md](../../CONTRIBUTING.md) for details on our code of conduct, and
the process for submitting pull requests.

## Reporting Security Issues

Security issues and bugs should be reported privately, via email, to the Microsoft 
Security Response Center (MSRC) at [secure@microsoft.com](mailto:secure@microsoft.com). 
You should receive a response within 24 hours. If for some reason you do not, please 
follow up via email to ensure we received your original message. Further information, 
including the [MSRC PGP](https://technet.microsoft.com/en-us/security/dn606155) key, can 
be found in the [Security TechCenter](https://technet.microsoft.com/en-us/security/default).