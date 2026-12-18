set(EMBEDDING_SHARED_INCLUDE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/Include/Shared")

set(SOURCES
    "${EMBEDDING_SHARED_INCLUDE_ROOT}/Babylon/Embedding/LogLevel.h"
    "${EMBEDDING_SHARED_INCLUDE_ROOT}/Babylon/Embedding/Runtime.h"
    "${EMBEDDING_SHARED_INCLUDE_ROOT}/Babylon/Embedding/RuntimeOptions.h"
    "${EMBEDDING_SHARED_INCLUDE_ROOT}/Babylon/Embedding/View.h"
    "Source/Runtime.cpp"
    "Source/RuntimeImpl.h"
    "Source/View.cpp")

add_library(Embedding ${SOURCES})

warnings_as_errors(Embedding)

target_include_directories(Embedding PUBLIC "${EMBEDDING_SHARED_INCLUDE_ROOT}")

# Always-on dependencies. The Embedding layer formalizes the canonical
# Babylon Native setup, so the standard polyfills (Blob / Console / Fetch /
# File / Performance / TextDecoder / TextEncoder / XMLHttpRequest) are
# always linked.
target_link_libraries(Embedding
    PUBLIC napi
    # GraphicsDevice is PUBLIC because View.h (a public header)
    # references `Babylon::Graphics::WindowT` from <Babylon/Graphics/Platform.h>.
    PUBLIC GraphicsDevice
    # GraphicsDeviceContext is PRIVATE — needed so View.cpp can see
    # <Babylon/Graphics/DeviceQueries.h> for the free
    # `Babylon::Graphics::GetDevicePixelRatio(window)` helper used to
    # convert physical → logical pixels on the first `View::Resize`
    # call (before the `Device` exists or while it is still bound to
    # the previous window on a re-attach). Internal Graphics types are
    # never exposed across the Embedding public surface.
    PRIVATE GraphicsDeviceContext
    PRIVATE arcana
    PRIVATE AppRuntime
    PRIVATE ScriptLoader
    PRIVATE Blob
    PRIVATE Console
    PRIVATE Fetch
    PRIVATE File
    PRIVATE Performance
    PRIVATE TextDecoder
    PRIVATE TextEncoder
    PRIVATE XMLHttpRequest)

# ----- Conditionally-included polyfills -----
#
# Options that the public headers depend on are recorded in Config.h (see
# below). The public definitions here reach in-tree targets that link
# Embedding, such as the Playground; JsRuntimeHost polyfills only need private
# definitions.

if(BABYLON_NATIVE_POLYFILL_WINDOW)
    target_compile_definitions(Embedding PUBLIC BABYLON_NATIVE_POLYFILL_WINDOW=1)
    target_link_libraries(Embedding PRIVATE Window)
endif()

if(BABYLON_NATIVE_POLYFILL_CANVAS)
    target_compile_definitions(Embedding PUBLIC BABYLON_NATIVE_POLYFILL_CANVAS=1)
    target_link_libraries(Embedding PRIVATE Canvas)
endif()

if(TARGET AbortController)
    target_compile_definitions(Embedding PRIVATE JSRUNTIMEHOST_POLYFILL_ABORTCONTROLLER=1)
    target_link_libraries(Embedding PRIVATE AbortController)
endif()

if(TARGET Streams)
    target_compile_definitions(Embedding PRIVATE JSRUNTIMEHOST_POLYFILL_STREAMS=1)
    target_link_libraries(Embedding PRIVATE Streams)
endif()

if(TARGET Compression)
    target_compile_definitions(Embedding PRIVATE JSRUNTIMEHOST_POLYFILL_COMPRESSION=1)
    target_link_libraries(Embedding PRIVATE Compression)
endif()

if(TARGET Scheduling)
    target_compile_definitions(Embedding PRIVATE JSRUNTIMEHOST_POLYFILL_SCHEDULING=1)
    target_link_libraries(Embedding PRIVATE Scheduling)
endif()

if(TARGET URL)
    target_compile_definitions(Embedding PRIVATE JSRUNTIMEHOST_POLYFILL_URL=1)
    target_link_libraries(Embedding PRIVATE URL)
endif()

if(TARGET WebSocket)
    target_compile_definitions(Embedding PRIVATE JSRUNTIMEHOST_POLYFILL_WEBSOCKET=1)
    target_link_libraries(Embedding PRIVATE WebSocket)
endif()

# ----- Conditionally-included plugins -----

# NativeWebGPU takes the rendering role in Embedding when both backends are built.
# NativeEngine remains available to standalone tools and its unit tests.
if(BABYLON_NATIVE_PLUGIN_NATIVEENGINE AND NOT BABYLON_NATIVE_PLUGIN_NATIVEWEBGPU)
    target_compile_definitions(Embedding PUBLIC BABYLON_NATIVE_PLUGIN_NATIVEENGINE=1)
    target_link_libraries(Embedding PRIVATE NativeEngine)
endif()

# NativeWebGPU (experimental WebGPU-via-Dawn backend). When enabled, the
# View/Runtime route the graphics-device lifecycle to the NativeWebGPU plugin
# instead of the bgfx Graphics::Device.
if(BABYLON_NATIVE_PLUGIN_NATIVEWEBGPU)
    target_compile_definitions(Embedding PUBLIC BABYLON_NATIVE_PLUGIN_NATIVEWEBGPU=1)
    target_link_libraries(Embedding PRIVATE NativeWebGPU)
endif()

if(BABYLON_NATIVE_PLUGIN_NATIVEINPUT)
    target_link_libraries(Embedding PRIVATE NativeInput)
endif()

if(BABYLON_NATIVE_PLUGIN_NATIVECAMERA)
    target_compile_definitions(Embedding PUBLIC BABYLON_NATIVE_PLUGIN_NATIVECAMERA=1)
    target_link_libraries(Embedding PRIVATE NativeCamera)
endif()

if(BABYLON_NATIVE_PLUGIN_NATIVECAPTURE)
    target_compile_definitions(Embedding PUBLIC BABYLON_NATIVE_PLUGIN_NATIVECAPTURE=1)
    target_link_libraries(Embedding PRIVATE NativeCapture)
endif()

if(BABYLON_NATIVE_PLUGIN_NATIVEENCODING)
    target_compile_definitions(Embedding PUBLIC BABYLON_NATIVE_PLUGIN_NATIVEENCODING=1)
    target_link_libraries(Embedding PRIVATE NativeEncoding)
endif()

if(BABYLON_NATIVE_PLUGIN_NATIVEDRACO)
    target_compile_definitions(Embedding PUBLIC BABYLON_NATIVE_PLUGIN_NATIVEDRACO=1)
    target_link_libraries(Embedding PRIVATE NativeDraco)
endif()

if(BABYLON_NATIVE_PLUGIN_NATIVEMESHOPT)
    target_compile_definitions(Embedding PUBLIC BABYLON_NATIVE_PLUGIN_NATIVEMESHOPT=1)
    target_link_libraries(Embedding PRIVATE NativeMeshopt)
endif()

if(BABYLON_NATIVE_PLUGIN_NATIVEOPTIMIZATIONS)
    target_compile_definitions(Embedding PUBLIC BABYLON_NATIVE_PLUGIN_NATIVEOPTIMIZATIONS=1)
    target_link_libraries(Embedding PRIVATE NativeOptimizations)
endif()

if(BABYLON_NATIVE_PLUGIN_NATIVETRACING)
    target_compile_definitions(Embedding PUBLIC BABYLON_NATIVE_PLUGIN_NATIVETRACING=1)
    target_link_libraries(Embedding PRIVATE NativeTracing)
endif()

if(BABYLON_NATIVE_PLUGIN_NATIVEXR AND TARGET NativeXr)
    # Public surface: Runtime::SetXrWindow / IsXrActive when this flag
    # is set. RuntimeImpl.h includes <Babylon/Plugins/NativeXr.h>, but
    # that's an internal header so the dependency stays PRIVATE here.
    # NativeXr is only compiled on Android/iOS (see Plugins/CMakeLists.txt),
    # so we additionally check `TARGET NativeXr` to skip XR support on
    # platforms where the plugin isn't built even if the flag is ON.
    target_link_libraries(Embedding PRIVATE NativeXr)
else()
    # Config.h.in reads this variable, so it must say whether XR is built here.
    set(BABYLON_NATIVE_PLUGIN_NATIVEXR OFF)
endif()

if(BABYLON_NATIVE_PLUGIN_SHADERCACHE)
    target_link_libraries(Embedding PRIVATE ShaderCache)
endif()

if(BABYLON_NATIVE_PLUGIN_TESTUTILS)
    target_compile_definitions(Embedding PUBLIC BABYLON_NATIVE_PLUGIN_TESTUTILS=1)
    target_link_libraries(Embedding PRIVATE TestUtils)
endif()

# ----- Generated configuration header -----
#
# Projects that build against an installed copy compile the public headers
# without this target's compile definitions. Config.h.in lists the options
# the public headers depend on; the generated <Babylon/Embedding/Config.h>
# records their values so the library and its consumers agree on, for
# example, the layout of RuntimeOptions.

set(EMBEDDING_GENERATED_INCLUDE_ROOT "${CMAKE_CURRENT_BINARY_DIR}/Include")
configure_file(Config.h.in "${EMBEDDING_GENERATED_INCLUDE_ROOT}/Babylon/Embedding/Config.h")
target_include_directories(Embedding PUBLIC "${EMBEDDING_GENERATED_INCLUDE_ROOT}")

set_property(TARGET Embedding PROPERTY FOLDER Embedding)
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${SOURCES})

# ----- Per-platform interop layers -----
#
# Each platform's interop layer lives in its own subdirectory and is
# opt-in via its own CMake flag. They depend on the cross-platform
# `Embedding` target above.

if(BABYLON_NATIVE_EMBEDDING_ANDROID)
    add_subdirectory(Android)
endif()

if(BABYLON_NATIVE_EMBEDDING_APPLE)
    add_subdirectory(Apple)
endif()
