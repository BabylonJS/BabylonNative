# Executable Test Coverage Map

This page maps Babylon Native's important public and JavaScript-visible surfaces to the
executable tests that exercise them. It describes the repository at this document's commit;
tests that are only in review are called out separately and are **not** counted as coverage.

This is a behavior map, not a CI-job inventory. The complementary platform, engine, backend,
and job matrix is being added in
[`Documentation/CICoverage.md` by #2244](https://github.com/BabylonJS/BabylonNative/pull/2244).

## Test layers

| Layer | What it proves | Source |
|---|---|---|
| Babylon Native C++ unit tests | Native API contracts, graphics operations, ownership, teardown, and selected JavaScript integration | [`Apps/UnitTests/Source`](../Apps/UnitTests/Source), with JavaScript cases in [`Apps/UnitTests/JavaScript/src`](../Apps/UnitTests/JavaScript/src) |
| JsRuntimeHost unit tests | Runtime, scheduling, Node-API, and web-polyfill behavior across configured JavaScript engines | [`Dependencies/JsRuntimeHost/Tests/UnitTests`](../Dependencies/JsRuntimeHost/Tests/UnitTests) |
| UrlLib unit tests | Backend-level URL request success, failure, cancellation, reuse, lifetime, and custom schemes | [`Dependencies/UrlLib/Tests`](../Dependencies/UrlLib/Tests) |
| Validation scenes | End-to-end Babylon.js loading, rendering, and pixel output | [`Apps/Playground/Scripts/config.json`](../Apps/Playground/Scripts/config.json) and [`validation_native.js`](../Apps/Playground/Scripts/validation_native.js) |
| Install/module tests | Installed-library linkage and unexpected runtime module loading | [`Install/Test`](../Install/Test) and [`Apps/ModuleLoadTest`](../Apps/ModuleLoadTest) |

## Where execution differs

These differences affect how the coverage tables below should be read.

| Configuration | Executed coverage and exclusions |
|---|---|
| Windows D3D11 | Runs Babylon Native, JsRuntimeHost, and UrlLib unit tests. The configured JavaScript engines run the shared suites; V8 runs visual validation. D3D11-only native-device and external-back-buffer tests are selected by [`Apps/UnitTests/CMakeLists.txt`](../Apps/UnitTests/CMakeLists.txt). |
| Windows D3D12 | Builds the Babylon Native unit-test target but does not execute it (`Unit Tests` is guarded by `graphics-api != 'D3D12'` in [`build-win32.yml`](../.github/workflows/build-win32.yml)). Validation is also disabled. The backend remains tracked by [#1621](https://github.com/BabylonJS/BabylonNative/issues/1621). |
| Linux OpenGL | Runs Babylon Native, JsRuntimeHost, and UrlLib unit tests. JavaScriptCore/Clang runs visual validation. ExternalTexture MSAA and top-left-origin sampling cases are compiled out; [#1809](https://github.com/BabylonJS/BabylonNative/issues/1809) tracks the MSAA limitation. |
| Linux Vulkan | Runs Babylon Native unit tests and JavaScriptCore visual validation on lavapipe. `SKIP_EXTERNAL_TEXTURE_TESTS` skips ExternalTexture plus cases gated by the same macro, including the mapped FragCoord shader-failure, float-texture readback, attachment-preserving clear, scissor, and queued-draw tests. |
| macOS Metal | The full Babylon Native unit suite uses a noop Metal device and defines `SKIP_EXTERNAL_TEXTURE_TESTS`, so it skips the same ExternalTexture and render/readback cases as Vulkan. A separate real-Metal invocation runs only `ExternalTexture.AddToContextAsyncWithLayerIndex`, `ExternalTexture.RenderTextureArray`, and `ExternalTexture.RenderTextureArrayLayerIndex` in [`build-macos.yml`](../.github/workflows/build-macos.yml). Device-loss coverage is blocked by [#2225](https://github.com/BabylonJS/BabylonNative/issues/2225). |
| NativeWebGPU | `Tests.NativeWebGPU.cpp` is added only to Win32 UnitTests. Windows also runs NativeWebGPU validation; Linux and macOS workflows compile the plugin without the Babylon Native graphics unit suite. |
| Android | Runs the JsRuntimeHost JavaScript suite on JavaScriptCore, V8, and QuickJS through [`test-android.yml`](../.github/workflows/test-android.yml). Pull requests build an Android/V8 validation package through [`mobile-visual-tests.yml`](../.github/workflows/mobile-visual-tests.yml), then [`mobile-visual-tests-browserstack.yml`](../.github/workflows/mobile-visual-tests-browserstack.yml) runs a nine-scene device smoke suite. Android does not run `Apps/UnitTests` or direct UrlLib tests. |
| iOS | Runs the JsRuntimeHost JavaScriptCore suite through [`test-ios.yml`](../.github/workflows/test-ios.yml); iOS visual validation is available through [`mobile-visual-tests-manual.yml`](../.github/workflows/mobile-visual-tests-manual.yml), not the regular pull-request workflow. It does not run `Apps/UnitTests` or direct UrlLib tests. |
| Apple pull requests | Apple jobs are temporarily skipped on pull requests and still run after merge; [#2233](https://github.com/BabylonJS/BabylonNative/issues/2233) owns restoration. |

## Public and JavaScript-visible API map

### Host, embedding, and graphics device

| Surface | Executable coverage | Result and gap |
|---|---|---|
| `AppRuntime`, dispatch, scheduling, and collection | `AppRuntime.DestroyDoesNotDeadlock`, `AppRuntime.TimerDrivenCollectionAfterFirstRuntimeExits`, `AppRuntime.UnhandledRejectionsReachHandler`, `SchedulingLifecycle.RuntimeShutdownCancelsBorrowedTimers`, and `Shutdown.JsRuntimeSchedulerDropRetainsOnlyJavaScriptState` in [`Dependencies/JsRuntimeHost/Tests/UnitTests/Source`](../Dependencies/JsRuntimeHost/Tests/UnitTests/Source) | Direct lifecycle coverage exists across the configured host engines. Engine-specific finalizer cases are `NodeApi.V8FinalizersRunBeforeShutdown`, `NodeApi.HermesDrainJobsReleasesWeakRefTargets`, and `NodeApi.ReferenceSentinelCanFinalizeAfterDetach`. |
| Blob, File, FileReader, and object URLs | `Blob.creates blob from TypedArray`, `File.is an instance of Blob`, `FileReader.transitions readyState to DONE after abort()`, `URL.createObjectURL.resolves a blob: URL through fetch`, and the XMLHttpRequest revoke cases in [`tests.blob.ts`](../Dependencies/JsRuntimeHost/Tests/UnitTests/Source/Scripts/tests.blob.ts), [`tests.file.ts`](../Dependencies/JsRuntimeHost/Tests/UnitTests/Source/Scripts/tests.file.ts), [`tests.fileReader.ts`](../Dependencies/JsRuntimeHost/Tests/UnitTests/Source/Scripts/tests.fileReader.ts), and [`tests.url.ts`](../Dependencies/JsRuntimeHost/Tests/UnitTests/Source/Scripts/tests.url.ts) | Covers construction, byte/text reads, event order, abort, inheritance, object-URL fetch/XHR integration, and revoke failures. Streaming Blob methods remain in [#1990](https://github.com/BabylonJS/BabylonNative/issues/1990). |
| URL, AbortController, Performance, and text codecs | URL parse/setter/relative-resolution cases in [`tests.url.ts`](../Dependencies/JsRuntimeHost/Tests/UnitTests/Source/Scripts/tests.url.ts); `AbortController.throwIfAborted() throws the reason only once aborted` in [`tests.abortController.ts`](../Dependencies/JsRuntimeHost/Tests/UnitTests/Source/Scripts/tests.abortController.ts); `Performance.should return increasing values from performance.now()` in [`tests.performance.ts`](../Dependencies/JsRuntimeHost/Tests/UnitTests/Source/Scripts/tests.performance.ts); and invalid-label/null/BOM/UTF-16 cases in [`tests.textDecoder.ts`](../Dependencies/JsRuntimeHost/Tests/UnitTests/Source/Scripts/tests.textDecoder.ts) and [`tests.textEncoder.ts`](../Dependencies/JsRuntimeHost/Tests/UnitTests/Source/Scripts/tests.textEncoder.ts) | Direct JavaScript contract coverage exists across configured JsRuntimeHost engines. |
| Window polyfill | Initialized by the Babylon Native `JavaScript.All`, ExternalTexture, shader, resource-leak, and shutdown fixtures (for example [`Tests.JavaScript.cpp`](../Apps/UnitTests/Source/Tests.JavaScript.cpp)) | **Gap:** no focused Window contract suite; current assertions are incidental to consumers. |
| `Embedding::Runtime`, `RuntimeOptions`, and `View` | [`Install/Test/Embedding.cpp`](../Install/Test/Embedding.cpp) constructs a `Runtime` and checks its initial suspended state | **Gap:** no executable `View` attach/detach, resize, frame, suspend/resume, queued-call, move, or destruction-order coverage. [#2259](https://github.com/BabylonJS/BabylonNative/issues/2259) owns it. |
| `Graphics::Device` frame lifecycle | `Device.ActiveEncoderIsNullOutsideFrame`, `Device.FrameCompletionScopeProvidesEncoderOutsideFrame`, `Device.QueuedFrameScopeCompletesBeforeFrameClosure`, and `Device.ShutdownDrainsQueuedBackBufferClear` in [`Tests.Device.FrameEncoder.cpp`](../Apps/UnitTests/Source/Tests.Device.FrameEncoder.cpp) | Covers frame gates, queued work, encoder publication, and shutdown draining on executing desktop backends. |
| Device/window/back-buffer updates | `Device.UpdateDevice`, `Device.UpdateDeviceThrowsWhenRenderingEnabled`, `Device.ReplacingWindowPreservesDeviceAndTargetsNewSurface`, `Device.ExternalBackBufferCaptureAndUpdate`, and the `WindowDepthBackBuffer*` cases in [`Tests.Device.cpp`](../Apps/UnitTests/Source/Tests.Device.cpp), [`Tests.Device.D3D11.cpp`](../Apps/UnitTests/Source/Tests.Device.D3D11.cpp), [`Tests.Device.SwapChain.cpp`](../Apps/UnitTests/Source/Tests.Device.SwapChain.cpp), and [`Tests.Device.D3D11.ExternalBackBuffer.cpp`](../Apps/UnitTests/Source/Tests.Device.D3D11.ExternalBackBuffer.cpp) | D3D11 has the deepest native-object and external-view coverage. D3D12 cases compile but are not executed in CI. |
| Device loss and diagnostics | D3D11 executes `Device.DeviceLossCancelsReadbacksBeforeRecovery`, `Device.ScreenshotCancellationReachesJavaScript`, and `Device.OffscreenCaptureStopsAfterDeviceLoss` from [`Tests.Device.cpp`](../Apps/UnitTests/Source/Tests.Device.cpp). The backend-independent callback fixture executes `BgfxCallback.DeviceLossIsLatchedUntilCleared` and `BgfxCallback.OtherFatalErrorsStillAbort` from [`Tests.BgfxCallback.cpp`](../Apps/UnitTests/Source/Tests.BgfxCallback.cpp). | The three Device cases are D3D11-only in CI because `Tests.Device.cpp` is selected only for D3D11/D3D12 and D3D12 UnitTests do not run. ExternalTexture restoration has separate backend coverage below; real-Metal restoration is missing under [#2225](https://github.com/BabylonJS/BabylonNative/issues/2225). |

### NativeEngine resources and rendering

| Surface | Executable coverage | Result and gap |
|---|---|---|
| Textures, formats, and mipmaps | `NativeEngineTextureFormats.RejectedInitializationPreservesExistingTexture`, `NativeEngineTextureFormats.RejectedDimensionsAndLayersPreserveExistingTexture`, `NativeEngineTextureFormats.ReportedMaxTextureSizeMatchesValidation`, `NativeEngineMipmaps.SRGBAndLinearMipChains`, and `NativeEngineCommands.TextureDeleteIsOrderedAfterEarlierTextureCopy` | Covers successful allocation plus invalid formats/dimensions, preservation after rejection, mip behavior, and delete ordering. See [`Tests.NativeEngine.TextureFormats.cpp`](../Apps/UnitTests/Source/Tests.NativeEngine.TextureFormats.cpp), [`Tests.NativeEngine.Mipmaps.cpp`](../Apps/UnitTests/Source/Tests.NativeEngine.Mipmaps.cpp), and [`Tests.NativeEngine.Textures.cpp`](../Apps/UnitTests/Source/Tests.NativeEngine.Textures.cpp). |
| Buffers and vertex layouts | `NativeEngineStorageBuffer.RejectsInvalidSizesBeforeAllocating`, `NativeEngineStorageBuffer.RejectedUpdatesPreserveShadow`, `NativeEngineVertexArray.DisposalAndDestructionReleaseLayouts`, `NativeEngineVertexArray.LiveArrayKeepsLayoutAfterBufferDisposalAndFrame`, `NativeEngineVertexArray.LayoutExhaustionIsReportedAndCanRecover`, and `NativeEngineInstanceData.PoolCreationFailureLeavesNoInvalidHandleOrPendingUpload` | Covers invalid sizes, state preservation, disposal ordering, retained layouts, pool exhaustion, and failed allocation cleanup. See [`Tests.NativeEngine.StorageBuffer.cpp`](../Apps/UnitTests/Source/Tests.NativeEngine.StorageBuffer.cpp), [`Tests.NativeEngine.VertexArray.cpp`](../Apps/UnitTests/Source/Tests.NativeEngine.VertexArray.cpp), and [`Tests.NativeEngine.InstanceData.cpp`](../Apps/UnitTests/Source/Tests.NativeEngine.InstanceData.cpp). |
| Draw/readback/render-state paths | [`Tests.NativeEngine.PrimitiveModeExpansion.cpp`](../Apps/UnitTests/Source/Tests.NativeEngine.PrimitiveModeExpansion.cpp) declares `NativeEnginePrimitiveModeExpansion.InvalidRangesAndUpdatesThrow` and `NativeEnginePrimitiveModeExpansion.OversizedExpansionThrowsBeforeAllocation`. [`Tests.ShaderCompilation.FragCoord.cpp`](../Apps/UnitTests/Source/Tests.ShaderCompilation.FragCoord.cpp) declares `NativeEngineReadback.FloatTexturesUsePinnedJavaScriptByteContract`, `NativeEngineScissor.OutsideTargetClipsDrawAndClear`, and `NativeEngineClear.PreservesUnselectedRenderTargetAttachments`. | Focused tests assert invalid ranges and selected pixel/state results. The three FragCoord-file cases are skipped by `SKIP_EXTERNAL_TEXTURE_TESTS`, so they do not cover Vulkan or the full noop-Metal suite. |
| End-to-end rendering | Validation scenes including `Native Canvas` (`#TKVFSA#8`), `Texture cache` (`#3TFH5I#0`), `Interleaved buffers test` (`#AVFNTW#5`), and `Interleaved buffers test (updateAfterRender = true)` (`#VF9GO4#0`) in [`config.json`](../Apps/Playground/Scripts/config.json) | Broad Babylon.js behavior and pixel coverage, but not a substitute for lifetime or failure assertions. There is no D3D12 validation run. |
| Repeated scene resource release | `JavaScript.RepeatedSceneLoadUnloadReleasesGraphicsResources` in [`Tests.JavaScript.ResourceLeaks.cpp`](../Apps/UnitTests/Source/Tests.JavaScript.ResourceLeaks.cpp), driven by [`tests.javaScript.repeatedSceneLoadUnload.ts`](../Apps/UnitTests/JavaScript/src/tests.javaScript.repeatedSceneLoadUnload.ts) | Detects retained graphics resources across repeated Babylon.js scene load/unload. It does not prove host/plugin teardown after the runtime itself is destroyed. |

### ExternalTexture and native resource ownership

| Surface | Executable coverage | Result and gap |
|---|---|---|
| Construction, JavaScript wrapping, and replacement | `ExternalTexture.Construction`, `ExternalTexture.CreateForJavaScript`, `ExternalTexture.Update`, `ExternalTexture.AddToContextAsyncAndUpdate`, and `ExternalTexture.RenderTargetClearAndReplace` in [`Tests.ExternalTexture.cpp`](../Apps/UnitTests/Source/Tests.ExternalTexture.cpp) and [`Tests.ExternalTexture.Render.cpp`](../Apps/UnitTests/Source/Tests.ExternalTexture.Render.cpp) | Shared API behavior is covered on backends where the external-texture helpers are enabled. |
| Array layers | `ExternalTexture.AddToContextAsyncWithLayerIndex`, `ExternalTexture.WrapNativeTextureLayerCount`, `ExternalTexture.RenderTextureArray`, and `ExternalTexture.RenderTextureArrayLayerIndex` in [`Tests.ExternalTexture.cpp`](../Apps/UnitTests/Source/Tests.ExternalTexture.cpp), [`Tests.ExternalTexture.LayerCount.cpp`](../Apps/UnitTests/Source/Tests.ExternalTexture.LayerCount.cpp), and [`Tests.ExternalTexture.Render.cpp`](../Apps/UnitTests/Source/Tests.ExternalTexture.Render.cpp) | These are the regression coverage requested by [#1743](https://github.com/BabylonJS/BabylonNative/issues/1743). Three workflow-selected cases also run in the real-Metal workflow. |
| JavaScript/native ownership | `ExternalTexture.JavaScriptDisposeInternalTexturePreventsUpdate`, `JavaScriptDisposeThinTexturePreventsUpdate`, and `NativeImportRetainsOwnerThroughHandleDestruction` in [`Tests.ExternalTexture.Lifecycle.cpp`](../Apps/UnitTests/Source/Tests.ExternalTexture.Lifecycle.cpp) | Covers JavaScript disposal and owner retention through native-handle destruction. |
| Native format/capability paths | D3D11 `ExternalTextureD3D11.CapabilityDetectionAndWrappedUpdates`, `ExternalTextureD3D11.SamplingTracksUpdatesAndRejectsOutputOnly`, and `ExternalTexture.PreservesNativeFormatForBlits` in [`Tests.ExternalTexture.D3D11.cpp`](../Apps/UnitTests/Source/Tests.ExternalTexture.D3D11.cpp) and [`Tests.ExternalTexture.BlitFormat.D3D11.cpp`](../Apps/UnitTests/Source/Tests.ExternalTexture.BlitFormat.D3D11.cpp); D3D12 `ExternalTexture.ReadsTypelessR32ThroughFloatOverride` in [`Tests.ExternalTexture.BlitFormat.D3D12.cpp`](../Apps/UnitTests/Source/Tests.ExternalTexture.BlitFormat.D3D12.cpp); Metal `ExternalTextureMetalUsage.ImportAndReplace` in [`Tests.ExternalTexture.Metal.cpp`](../Apps/UnitTests/Source/Tests.ExternalTexture.Metal.cpp) | Backend-specific behavior is uneven. D3D12 execution is disabled, Metal runs a narrow filter, and Vulkan compiles out ExternalTexture. |
| GPU in-flight lifetime | No test submits D3D12 work, releases/replaces the last imported-resource reference, and waits for GPU completion | **High-risk gap:** [#2166](https://github.com/BabylonJS/BabylonNative/issues/2166) tracks keeping D3D12 ExternalTexture resources alive through in-flight work. |
| Device-loss restoration | `ExternalTexture.RestoreAfterDeviceLoss` in [`Tests.ExternalTexture.DeviceLoss.cpp`](../Apps/UnitTests/Source/Tests.ExternalTexture.DeviceLoss.cpp) | Runs where device-replacement helpers exist. Metal is skipped under [#2225](https://github.com/BabylonJS/BabylonNative/issues/2225). |
| MSAA imports | `ExternalTexture.PreservesWrappedMsaaFlags`, `ExternalTexture.RenderWithMsaaSamples1`, and `ExternalTexture.RenderWithMsaaSamples4` in [`Tests.ExternalTexture.Msaa.cpp`](../Apps/UnitTests/Source/Tests.ExternalTexture.Msaa.cpp) | OpenGL skips the multisample case; [#1809](https://github.com/BabylonJS/BabylonNative/issues/1809) owns the backend limitation. |

### Canvas and plugins

| Surface | Executable coverage | Result and gap |
|---|---|---|
| Canvas readback, image, and intermediate resources | `CanvasReadback.HostOwnerMayOutliveRuntime`, `FlushOwnsFrameScopeWithActiveEncoder`, `BlurReleasesIntermediateBuffersOnFailure`, `QueuedRepresentationsPreservePixelsAndMips`, `CanvasTextureHonorsInvertY`, and `CanvasImages.SvgRejectsInvalidDimensions` in [`Tests.Canvas.Readback.cpp`](../Apps/UnitTests/Source/Tests.Canvas.Readback.cpp) | Covers owner lifetime, frame integration, cleanup after failure, queued representations, texture orientation, and image rejection. |
| Canvas JavaScript API | The `Canvas2D` suite in [`tests.javaScript.all.ts`](../Apps/UnitTests/JavaScript/src/tests.javaScript.all.ts), including `keeps a gradient assigned to fillStyle alive across a collection`, invalid native receivers, state restoration, and invalid image dimensions | Success and selected invalid-input paths are covered. Invalid `CanvasGradient.addColorStop` offsets are **in review**, not present at this head: [#2254](https://github.com/BabylonJS/BabylonNative/pull/2254). |
| NativeEncoding | `NativeEncoding` cases `should encode a PNG`, `should handle multiple concurrent encoding tasks`, and `should reject if Blob construction fails` in [`tests.javaScript.all.ts`](../Apps/UnitTests/JavaScript/src/tests.javaScript.all.ts) | Success, concurrency, and one rejection path are covered. Async teardown remains part of [#1420](https://github.com/BabylonJS/BabylonNative/issues/1420). |
| NativeDraco and NativeMeshopt | JavaScript `NativeDraco` and `NativeMeshopt` suites cover reference decode/round-trip plus malformed, truncated, empty, range, stride, mode, and type errors; `NativeMeshopt.LegacyEntryPointMatchesGroupedDecoder` covers compatibility | Enabled only in builds that opt into each plugin; CI UnitTests enables both. |
| NativeOptimizations | `NativeOptimizations.VertexTransformsAcceptArrayMatricesAndDefaultRanges`, `NativeOptimizations.SplatSortingAcceptsTypedAndNumberArrayMatrices`, and `NativeOptimizations.SplatIndexSortingHonorsIntervalsAndParts` in [`Tests.NativeOptimizations.cpp`](../Apps/UnitTests/Source/Tests.NativeOptimizations.cpp) | Focused matrix and sorting coverage; skipped when the plugin is disabled. |
| ShaderCache and compiler | `ShaderCache.SaveAndLoad`, `ShaderCache.TransformFeedbackEntriesRoundTripSeparatelyFromGraphics`, `ShaderCompilation.CompileComprehensiveGLSL`, `ShaderCompilation.UnsupportedSamplerArrayReportsError`, and the Vulkan sampler boundary cases in [`Tests.ShaderCache.cpp`](../Apps/UnitTests/Source/Tests.ShaderCache.cpp), [`Tests.ShaderCache.TransformFeedback.cpp`](../Apps/UnitTests/Source/Tests.ShaderCache.TransformFeedback.cpp), and [`Tests.ShaderCompilation.cpp`](../Apps/UnitTests/Source/Tests.ShaderCompilation.cpp) | Covers cache round-trip, transform-feedback separation, broad compilation, and selected failures/backend limits. |
| NativeWebGPU | `NativeWebGPU.CanvasReadbackPreservesStateAcrossRuntimeLifetimes`, `NativeWebGPU.ExternalImagePacksRedAndRgChannels`, `NativeWebGPU.RenderAndComputePassQueriesAreForwarded`, and `NativeWebGPU.UncapturedGpuErrorsAreCounted` in [`Tests.NativeWebGPU.cpp`](../Apps/UnitTests/Source/Tests.NativeWebGPU.cpp) | NativeWebGPU unit coverage is Win32-only; other workflows compile the plugin. |
| NativeCapture | `Device.OffscreenCaptureStopsAfterDeviceLoss` initializes NativeCapture and verifies capture stops on device loss | No standalone callback-registration/disposal suite. Callback mutation and exception isolation are tracked by [#2226](https://github.com/BabylonJS/BabylonNative/issues/2226). |
| NativeCamera, NativeInput, NativeTracing | No focused executable tests were found under `Apps/UnitTests` or `Dependencies/JsRuntimeHost/Tests` | **Gap:** application/validation use is incidental, not an asserted public contract. NativeInput ownership is tracked by [#993](https://github.com/BabylonJS/BabylonNative/issues/993); NativeCamera callback safety is included in [#2226](https://github.com/BabylonJS/BabylonNative/issues/2226). |
| NativeXr | `Device.QueuedFrameScopeCompletesBeforeFrameClosure` in [`Tests.Device.FrameEncoder.cpp`](../Apps/UnitTests/Source/Tests.Device.FrameEncoder.cpp) models NativeXr's queued framebuffer work | There is no desktop plugin-level NativeXr suite. Targeted lifecycle fixes/tests are **in review** in [#2170](https://github.com/BabylonJS/BabylonNative/pull/2170), not present at this head. |

## Transport map

### XMLHttpRequest

The JavaScript-visible suite is
[`tests.xmlHttpRequest.ts`](../Dependencies/JsRuntimeHost/Tests/UnitTests/Source/Scripts/tests.xmlHttpRequest.ts).

| Contract | Executable tests | Gap |
|---|---|---|
| Completion and HTTP status | `should have readyState=4 when load ends`, `should have status=200 for a file that exists`, `should have status=404 for a file that does not exist`, and `should expose statusText` | These use public network endpoints for HTTP cases. |
| URL and body decoding | Escaped/unescaped Unicode URL cases; `should load a PLY file ... using TextDecoder`; embedded-null and UTF-8 BOM cases; `should load URL as array buffer` | App-resource cases are deterministic. The Win32 HTTP BOM case is platform-specific. |
| JavaScript state errors | `should throw something when opening //`, `... a url with no scheme`, and `... sending before opening` | Additional state-machine and event-order error paths are **in review**, not present at this head. |
| HTTP and transport failures | `should fire 'error' event for a remote URL that returns HTTP 404` and `should expose errorCode/errorDetail diagnostics after a transport failure` | Error detail is populated on Apple/Linux and may be empty on Windows/Android. [#2048](https://github.com/BabylonJS/BabylonNative/issues/2048) tracks diagnostic fidelity reaching the embedding app. |
| Runtime teardown | `Shutdown.XMLHttpRequestCompletionAfterRuntimeDestroyedIsDropped` and `Shutdown.XMLHttpRequestCompletionReleasesAnchor` in [`Tests.Shutdown.cpp`](../Dependencies/JsRuntimeHost/Tests/UnitTests/Source/Tests.Shutdown.cpp) | Uses a held local server to prove dropped dispatch and engine-handle release. A real local-file late-completion case is **in review** in [#2255](https://github.com/BabylonJS/BabylonNative/pull/2255). |

### UrlLib

The direct backend suite is
[`UrlRequestErrorReporting.cpp`](../Dependencies/UrlLib/Tests/UrlRequestErrorReporting.cpp) and
[`SchemeResolver.cpp`](../Dependencies/UrlLib/Tests/SchemeResolver.cpp).

| Contract | Executable tests | Gap |
|---|---|---|
| Success and response state | `UrlRequestErrorReporting.SuccessfulLocalFileReportsNoError`, `UrlRequestErrorReporting.SuccessfulResponseWithoutContentType`, `SchemeResolver.HandledResolverPopulatesStringResponse`, and `SchemeResolver.HandledResolverPopulatesBufferResponse` | Direct tests run only on desktop. |
| Failure state | `UrlRequestErrorReporting.MissingLocalFileReportsError`, `UrlRequestErrorReporting.ConnectionRefusedReportsError`, `UrlRequestErrorReporting.DnsResolutionFailureReportsError`, `UrlRequestErrorReporting.MissingAppResourceReportsError`, and `SchemeResolver.NotHandledResolverSurfacesTransportError` | Shared status/body assertions run before platform-specific diagnostic skips, completing the work requested by [#1917](https://github.com/BabylonJS/BabylonNative/issues/1917). |
| Reuse and cancellation | `UrlRequestErrorReporting.ReopenClearsPriorError` and `UrlRequestErrorReporting.AbortInterruptsInFlightRequest` | Cancellation has a bounded local server. Transport diagnostic assertions remain backend-specific. |
| Lifetime | `UrlRequestLifetime.LastReferenceReleasedOnCompletionThread` | The Apple destroy-while-in-flight use-after-free remains open as [#2047](https://github.com/BabylonJS/BabylonNative/issues/2047); the current test keeps a strong reference until completion. |
| Custom schemes | `SchemeResolver.ResolverRunsExactlyOncePerRequest`, `SchemeResolver.EmptyStatusTextFallsBackToReasonPhrase`, `SchemeResolver.ThrowingResolverSurfacesTransportError`, `SchemeResolver.RegisteringNullResolverThrows`, and `SchemeResolver.UnregisterStopsDivertingScheme` | Covers resolver errors and lifecycle on desktop only. |
| Mobile backends | Higher-level XHR/fetch tests execute, but the direct suite is rejected by [`Dependencies/UrlLib/Tests/CMakeLists.txt`](../Dependencies/UrlLib/Tests/CMakeLists.txt) on Android/iOS | [#2258](https://github.com/BabylonJS/BabylonNative/issues/2258) owns direct mobile success, cancellation, reuse, error, and lifetime coverage. |

### Fetch-like API

[`tests.fetch.ts`](../Dependencies/JsRuntimeHost/Tests/UnitTests/Source/Scripts/tests.fetch.ts)
covers successful and 404 HTTP responses; `text()`, `arrayBuffer()`, `json()`, and `blob()`;
case-insensitive headers; `clone()`; a method in the init object; missing arguments; transport and
missing-asset rejection; and pre-aborted/in-flight `AbortSignal`.

The suite asserts that transport failures reject with a `TypeError("fetch failed")` and put variable
backend detail in `cause`. It does not cover streaming bodies because the implementation has no
streaming surface; [#1990](https://github.com/BabylonJS/BabylonNative/issues/1990) owns
`Response.body`, constructible `Response`, `Blob.slice()`/`stream()`, and Streams globals.

### WebSocket

[`tests.webSocket.ts`](../Dependencies/JsRuntimeHost/Tests/UnitTests/Source/Scripts/tests.webSocket.ts)
contains `should connect correctly with one websocket connection`, the multiple-connection case,
and two error-callback cases. The entire suite is guarded by `hostPlatform !== "Unix"`, so the Unix
backend gets no executable WebSocket test. The tests also depend on a public echo service.
[#2257](https://github.com/BabylonJS/BabylonNative/issues/2257) owns deterministic Linux coverage.
[#2052](https://github.com/BabylonJS/BabylonNative/issues/2052) separately tracks missing
instance-level WebSocket and XMLHttpRequest constants.

## Resource-lifetime and teardown map

| Lifetime boundary | Executable tests at this head | Remaining risk |
|---|---|---|
| Texture deletion after queued GPU commands | `NativeEngineCommands.TextureDeleteIsOrderedAfterEarlierTextureCopy` | Backend-specific GPU completion is not proven on D3D12; see [#2166](https://github.com/BabylonJS/BabylonNative/issues/2166). |
| Buffer/layout ownership | The `NativeEngineVertexArray.*` disposal, old-device, shared-layout, and exhaustion cases; `NativeEngineInstanceData.QueuedDrawRetainsDataBeforeUpdate` | D3D12 UnitTests are not executed. `QueuedDrawRetainsDataBeforeUpdate` is also skipped on Vulkan and in the full noop-Metal suite because it is gated by `SKIP_EXTERNAL_TEXTURE_TESTS`. |
| Native objects passed to `Graphics::Device` | D3D11 `Device.ReportsDeviceReleasedByCaller` and external-back-buffer update/rejection cases in [`Tests.Device.D3D11.ExternalBackBuffer.cpp`](../Apps/UnitTests/Source/Tests.Device.D3D11.ExternalBackBuffer.cpp); Metal `Device.KeepsMetalLayerAliveAfterCallerReleasesIt`, `Device.ReleasesReplacedMetalLayerAfterNextFrame`, `Device.DoesNotReportMetalLayersTheCallerKeeps`, and `Device.RendersToMetalLayerReleasedAfterConstruction` in [`Tests.Device.Metal.mm`](../Apps/UnitTests/Source/Tests.Device.Metal.mm); shared swap-chain replacement cases in [`Tests.Device.SwapChain.cpp`](../Apps/UnitTests/Source/Tests.Device.SwapChain.cpp) | D3D11 and Metal have explicit reference-retention assertions. Vulkan/OpenGL handles cannot be retained, and D3D12's compiled cases are not run. |
| ExternalTexture ownership | `ExternalTexture.NativeImportRetainsOwnerThroughHandleDestruction` and the JavaScript dispose cases in [`Tests.ExternalTexture.Lifecycle.cpp`](../Apps/UnitTests/Source/Tests.ExternalTexture.Lifecycle.cpp), Metal `ExternalTextureMetalUsage.ImportAndReplace`, and device-loss restoration where enabled | No D3D12 in-flight GPU-lifetime regression; Metal device-loss skipped. |
| NativeEngine async work | `NativeEngineTeardown.DisposeDrainsInFlightAsyncTask`, `NativeEngineTeardown.TextureCompletionSurvivesOwnerDestruction`, and `NativeEngineTeardown.DeletedAsyncProgramDoesNotSettle` in [`Tests.NativeEngine.Teardown.cpp`](../Apps/UnitTests/Source/Tests.NativeEngine.Teardown.cpp) | A teardown-with-queued-work expansion is **in review** in [#2271](https://github.com/BabylonJS/BabylonNative/pull/2271) and not counted here. |
| Host shutdown | `Shutdown.PendingTimers`, `Shutdown.PendingPromiseAndMicrotask`, `Shutdown.UnhandledException`, `Shutdown.RuntimeDrainsNativeEngineAsyncWorkDuringOpenFrame`, and `Shutdown.RepeatedRuntimeAndDeviceCycles` in [`Apps/UnitTests/Source/Tests.Shutdown.cpp`](../Apps/UnitTests/Source/Tests.Shutdown.cpp) | [#1215](https://github.com/BabylonJS/BabylonNative/issues/1215) established the shutdown-test need. [#2255](https://github.com/BabylonJS/BabylonNative/pull/2255) is **in review** with repeated host/plugin construction, local-file XHR teardown, and open-frame device destruction. |
| Plugin teardown | NativeEngine has the focused teardown cases above; NativeWebGPU tests call `Deinitialize`; shutdown tests initialize common polyfills/plugins | NativeEncoding async teardown remains in [#1420](https://github.com/BabylonJS/BabylonNative/issues/1420). NativeCamera/Input/Capture/Tracing do not have a common repeated teardown suite. |

## Error-path map

| Error class | Tests that assert the failure | Gap |
|---|---|---|
| JavaScript argument/type/range errors | Canvas2D invalid receiver/image cases; `NativeEngineStorageBuffer.RejectsInvalidSizesBeforeAllocating`; `NativeEnginePrimitiveModeExpansion.InvalidRangesAndUpdatesThrow`; Draco/Meshopt malformed/range/type cases | CanvasGradient offset validation is in review in [#2254](https://github.com/BabylonJS/BabylonNative/pull/2254). |
| Allocation/creation failure | `NativeEngineInstanceData.PoolCreationFailureLeavesNoInvalidHandleOrPendingUpload`, `NativeEngineTextureFormats.RejectedInitializationPreservesExistingTexture`, and `CanvasReadback.BlurReleasesIntermediateBuffersOnFailure` | Failure injection is concentrated in shared/D3D11 paths. |
| Shader failure | `ShaderCompilation.UnsupportedSamplerArrayReportsError` and `ShaderCompilation.VulkanRejectsMoreThanSixteenSamplers` in [`Tests.ShaderCompilation.cpp`](../Apps/UnitTests/Source/Tests.ShaderCompilation.cpp), plus `ShaderCompilation.FragCoordSetupAndPreparationFailuresPropagate` in [`Tests.ShaderCompilation.FragCoord.cpp`](../Apps/UnitTests/Source/Tests.ShaderCompilation.FragCoord.cpp) | `FragCoordSetupAndPreparationFailuresPropagate` is skipped on Vulkan and in the full noop-Metal suite; other output-language/backend coverage also differs. |
| Device/backend failure | Device-loss, screenshot cancellation, offscreen capture, invalid D3D11 depth views, and NativeWebGPU uncaptured-error cases | No executed D3D12 suite; real-Metal device loss is missing. |
| Transport failure | UrlLib missing-file/refused/DNS/abort/resolver cases; XHR HTTP/transport cases; fetch transport/missing-asset/abort cases; WebSocket invalid-server/domain cases | Direct mobile UrlLib coverage [#2258](https://github.com/BabylonJS/BabylonNative/issues/2258), Unix WebSocket coverage [#2257](https://github.com/BabylonJS/BabylonNative/issues/2257), and Apple abandoned-request safety [#2047](https://github.com/BabylonJS/BabylonNative/issues/2047) remain open. |
| Late completion during teardown | JsRuntimeHost `Shutdown.ScriptLoaderCompletionAfterRuntimeDestroyedIsDropped`, XHR drop/anchor tests, and NativeEngine teardown tests | Cross-plugin queued-work coverage is still incomplete; [#1420](https://github.com/BabylonJS/BabylonNative/issues/1420) is the owner. |

## Highest-risk gaps

Risk uses a 1–5 likelihood and impact scale; score is `likelihood × impact`. Likelihood considers
whether the defect is reproduced or structurally untested. Impact considers crashes/corruption,
platform breadth, and whether the affected path is a public host contract.

| Rank | Gap | Likelihood | Impact | Score | Reason and owner |
|---:|---|---:|---:|---:|---|
| 1 | D3D12 runtime and tests disabled | 5 | 5 | 25 | The backend is known not to initialize and its UnitTests/validation do not execute, so regressions cannot be distinguished from the existing failure. Owned by [#1621](https://github.com/BabylonJS/BabylonNative/issues/1621). |
| 2 | Apple UrlLib request destroyed while in flight | 5 | 5 | 25 | A use-after-free was observed; current tests avoid destruction until settlement rather than proving safe abandonment. Owned by [#2047](https://github.com/BabylonJS/BabylonNative/issues/2047). |
| 3 | Embedding `Runtime`/`View` lifecycle | 4 | 5 | 20 | The public host layer coordinates runtime, graphics, plugins, windows, and shutdown, but only a constructor smoke test exists. Owned by [#2259](https://github.com/BabylonJS/BabylonNative/issues/2259); tests are in review in [#2287](https://github.com/BabylonJS/BabylonNative/pull/2287). |
| 4 | Direct Android/iOS UrlLib behavior and lifetime | 4 | 4 | 16 | Mobile has distinct backends, but direct cancellation, reuse, resolver, and lifetime tests are excluded. Owned by [#2258](https://github.com/BabylonJS/BabylonNative/issues/2258); Android coverage is in review in [#2282](https://github.com/BabylonJS/BabylonNative/pull/2282). |
| 5 | D3D12 imported-resource GPU lifetime | 3 | 5 | 15 | The backend stores an external resource while submitted GPU work may outlive the wrapper, and no executable regression covers the fence boundary. Owned by [#2166](https://github.com/BabylonJS/BabylonNative/issues/2166); a fix and regression test are in review in [#2279](https://github.com/BabylonJS/BabylonNative/pull/2279). |
| 6 | Cross-plugin async work during runtime teardown | 3 | 5 | 15 | NativeEngine has focused drain tests, but there is no common repeated teardown contract for every asynchronous plugin. A regression can retain JavaScript state, hang shutdown, or access torn-down native state. Owned by [#1420](https://github.com/BabylonJS/BabylonNative/issues/1420); additional queued-work coverage is in review in [#2271](https://github.com/BabylonJS/BabylonNative/pull/2271). |
| 7 | Real-Metal device-loss restoration | 3 | 4 | 12 | The test is explicitly compiled out because replacement-device helpers do not exist; loss can invalidate every imported resource. Owned by [#2225](https://github.com/BabylonJS/BabylonNative/issues/2225). |
| 8 | Linux WebSocket behavior | 4 | 3 | 12 | The entire suite is skipped on Unix, so success, close, multiple connections, and error callbacks can regress together. Owned by [#2257](https://github.com/BabylonJS/BabylonNative/issues/2257); Linux coverage is in review in [#2285](https://github.com/BabylonJS/BabylonNative/pull/2285). |

## In-review coverage not counted above

- [#2254](https://github.com/BabylonJS/BabylonNative/pull/2254): invalid
  `CanvasGradient.addColorStop` offsets and conversion/error behavior.
- [#2255](https://github.com/BabylonJS/BabylonNative/pull/2255): repeated
  device/runtime/plugin shutdown, local-file XMLHttpRequest completion after runtime destruction,
  and device destruction with an open frame.
- [#2271](https://github.com/BabylonJS/BabylonNative/pull/2271): teardown with queued work; this
  map continues to treat the cross-plugin teardown boundary as a gap until it lands.
- [#2273](https://github.com/BabylonJS/BabylonNative/pull/2273): XMLHttpRequest transport-error
  state and event lifecycle; this map lists only the assertions present at this head.
- [#2279](https://github.com/BabylonJS/BabylonNative/pull/2279): D3D12 imported-resource lifetime
  through GPU completion.
- [#2282](https://github.com/BabylonJS/BabylonNative/pull/2282): direct Android UrlLib behavior
  and lifetime coverage.
- [#2285](https://github.com/BabylonJS/BabylonNative/pull/2285): deterministic Linux WebSocket
  coverage.
- [#2287](https://github.com/BabylonJS/BabylonNative/pull/2287): `Embedding::Runtime` and `View`
  lifecycle coverage.
