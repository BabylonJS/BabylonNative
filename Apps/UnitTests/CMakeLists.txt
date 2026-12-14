if(NOT((WIN32 AND NOT WINDOWS_STORE) OR (APPLE AND NOT IOS) OR (UNIX AND NOT ANDROID)))
    message(FATAL_ERROR "Unsupported platform: ${CMAKE_SYSTEM_NAME}")
endif()

option(BABYLON_NATIVE_TESTS_USE_NOOP_METAL_DEVICE "Use a noop Metal device for Apple platforms." OFF)

set(BABYLONJS_ASSETS
    "../node_modules/babylonjs/babylon.es5.js")

set(BABYLONJS_MATERIALS_ASSETS
    "../node_modules/babylonjs-materials/babylonjs.materials.es5.js")

set(TEST_ASSETS
    "tests.externalTexture.deviceLoss.js"
    "tests.externalTexture.layerCount.js"
    "tests.externalTexture.msaa.js"
    "tests.externalTexture.render.js"
    "tests.javaScript.repeatedSceneLoadUnload.js"
    "tests.javaScript.all.js"
    "tests.shaderCache.basicScene.js"
    "tests.shaderCompilation.comprehensiveGLSL.js")
set(TEST_ASSET_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_CFG_INTDIR}/Assets")
list(TRANSFORM TEST_ASSETS PREPEND "${TEST_ASSET_DIRECTORY}/")

set(TEST_FONT_ASSETS
    "../Dependencies/Arimo-Regular.ttf"
    "../Dependencies/Arimo-OFL.txt"
    "../Dependencies/Arimo-PROVENANCE.txt")
set(PACKAGED_TEST_ASSETS
    "Assets/image-reload.png"
    "Assets/droidsans.ttf"
    "Assets/droidsans.LICENSE.txt")

file(GLOB TEST_SCRIPTS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/JavaScript/src/*.ts")
set_source_files_properties(${TEST_SCRIPTS} PROPERTIES HEADER_FILE_ONLY TRUE)

if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Windows")
    find_program(BABYLON_NATIVE_TESTS_NPM_EXECUTABLE NAMES npm.cmd npm REQUIRED)
else()
    if("${BABYLON_NATIVE_TESTS_NPM_EXECUTABLE}" MATCHES "(\\.[cC][mM][dD]|-NOTFOUND)$")
        unset(BABYLON_NATIVE_TESTS_NPM_EXECUTABLE CACHE)
        unset(BABYLON_NATIVE_TESTS_NPM_EXECUTABLE)
    endif()
    find_program(BABYLON_NATIVE_TESTS_NPM_EXECUTABLE NAMES npm REQUIRED)
    if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux" AND (DEFINED ENV{WSL_DISTRO_NAME} OR DEFINED ENV{WSL_INTEROP}))
        file(STRINGS "${BABYLON_NATIVE_TESTS_NPM_EXECUTABLE}" BABYLON_NATIVE_TESTS_NPM_WINDOWS_NODE_REFERENCE
            REGEX "node\\.exe" LIMIT_COUNT 1)
        if(BABYLON_NATIVE_TESTS_NPM_WINDOWS_NODE_REFERENCE)
            unset(BABYLON_NATIVE_TESTS_NPM_EXECUTABLE CACHE)
            unset(BABYLON_NATIVE_TESTS_NPM_EXECUTABLE)
            message(FATAL_ERROR
                "npm invokes Windows node.exe under WSL. "
                "Install Linux Node.js/npm and ensure it precedes Windows paths on PATH.")
        endif()
        unset(BABYLON_NATIVE_TESTS_NPM_WINDOWS_NODE_REFERENCE)
    endif()
endif()
add_custom_command(
    OUTPUT ${TEST_ASSETS}
    COMMAND "${BABYLON_NATIVE_TESTS_NPM_EXECUTABLE}" run build -- --output-path "${TEST_ASSET_DIRECTORY}" --no-output-compare-before-emit
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/JavaScript"
    MAIN_DEPENDENCY "${CMAKE_CURRENT_SOURCE_DIR}/JavaScript/src/tests.javaScript.all.ts"
    DEPENDS ${TEST_SCRIPTS}
        "${CMAKE_CURRENT_SOURCE_DIR}/JavaScript/webpack.config.js"
        "${CMAKE_CURRENT_SOURCE_DIR}/JavaScript/.babelrc"
        "${CMAKE_CURRENT_SOURCE_DIR}/JavaScript/babel-plugin-replace-bigint.js"
        "${CMAKE_CURRENT_SOURCE_DIR}/JavaScript/package.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/../package.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/../package-lock.json"
    VERBATIM)

set(SOURCES
    "Source/App.h"
    "Source/App.cpp"
    "Source/Tests.BgfxCallback.cpp"
    "Source/Tests.Canvas.TextMetrics.cpp"
    "Source/Tests.Canvas.Readback.cpp"
    "Source/Tests.Device.FrameEncoder.cpp"
    "Source/Tests.Device.SwapChain.cpp"
    "Source/Tests.ExternalTexture.cpp"
    "Source/Tests.ExternalTexture.Lifecycle.cpp"
    "Source/Tests.ExternalTexture.DeviceLoss.cpp"
    "Source/Tests.ExternalTexture.LayerCount.cpp"
    "Source/Tests.ExternalTexture.Msaa.cpp"
    "Source/Tests.ExternalTexture.Render.cpp"
    "Source/Tests.JavaScript.cpp"
    "Source/Tests.JavaScript.ResourceLeaks.cpp"
    "Source/Tests.NativeEngine.InstanceData.cpp"
    "Source/Tests.NativeEngine.ImageFormats.cpp"
    "Source/Tests.NativeEngine.IntegerClear.cpp"
    "Source/Tests.NativeEngine.StorageBuffer.cpp"
    "Source/Tests.NativeEngine.Compute.cpp"
    "Source/Tests.NativeEngine.Mipmaps.cpp"
    "Source/Tests.NativeEngine.PrimitiveModeExpansion.cpp"
    "Source/Tests.NativeEngine.DepthTextures.cpp"
    "Source/Tests.NativeEngine.CubeRenderTargets.cpp"
    "Source/Tests.NativeEngine.Msaa.cpp"
    "Source/Tests.NativeEngine.Teardown.cpp"
    "Source/Tests.NativeEngine.TransformFeedback.cpp"
    "Source/Tests.NativeEngine.TextureFormats.cpp"
    "Source/Tests.NativeEngine.Textures.cpp"
    "Source/Tests.NativeOptimizations.cpp"
    "Source/Tests.NativeEngine.VertexArray.cpp"
    "Source/Tests.ShaderCache.cpp"
    "Source/Tests.ShaderCache.TransformFeedback.cpp"
    "Source/Tests.ShaderCompilation.cpp"
    "Source/Tests.ShaderCompilation.FragCoord.cpp"
    "Source/Tests.Shutdown.cpp"
    "Source/Tests.UniformPadding.cpp"
    "Source/Helpers.h"
    "Source/DeviceImplTestAccess.h"
    "Source/Helpers.${GRAPHICS_API}.${BABYLON_NATIVE_PLATFORM_IMPL_EXT}")

if(GRAPHICS_API STREQUAL "D3D11" OR GRAPHICS_API STREQUAL "D3D12")
    set(SOURCES ${SOURCES}
        "Source/Tests.Device.cpp")
endif()

if(GRAPHICS_API STREQUAL "D3D11")
    set(SOURCES ${SOURCES}
        "Source/Tests.Device.${GRAPHICS_API}.cpp"
        "Source/Tests.Device.D3D11.ExternalBackBuffer.cpp"
        "Source/Tests.ExternalTexture.D3D11.cpp"
        "Source/Tests.ExternalTexture.BlitFormat.D3D11.cpp")
endif()

if(GRAPHICS_API STREQUAL "D3D12")
    set(SOURCES ${SOURCES}
        "Source/Tests.ExternalTexture.BlitFormat.D3D12.cpp")
endif()

if(GRAPHICS_API STREQUAL "Metal")
    set(SOURCES ${SOURCES}
        "Source/Tests.Device.Metal.mm"
        "Source/Tests.ExternalTexture.Metal.cpp")
endif()

if(APPLE)
    set(SOURCES ${SOURCES} "Source/App.Apple.mm")
    if(BABYLON_NATIVE_TESTS_USE_NOOP_METAL_DEVICE)
        set(ADDITIONAL_COMPILE_DEFINITIONS
            PRIVATE USE_NOOP_METAL_DEVICE
            PRIVATE SKIP_EXTERNAL_TEXTURE_TESTS)
    elseif(BABYLON_NATIVE_TESTS_RUN_METAL_EXTERNAL_TEXTURE_ARRAYS)
        set(ADDITIONAL_COMPILE_DEFINITIONS
            PRIVATE SKIP_EXTERNAL_TEXTURE_TESTS
            PRIVATE RUN_EXTERNAL_TEXTURE_ARRAY_TESTS)
    endif()
    find_library(JAVASCRIPTCORE_LIBRARY JavaScriptCore)
    set(ADDITIONAL_LIBRARIES PRIVATE ${JAVASCRIPTCORE_LIBRARY})
elseif(UNIX AND NOT ANDROID)
    set(SOURCES ${SOURCES} "Source/App.X11.cpp")
elseif(WIN32)
    set(SOURCES ${SOURCES}
        "Source/App.Win32.cpp"
        "Source/RenderDoc.h"
        "Source/RenderDoc.cpp")
    set(ADDITIONAL_COMPILE_DEFINITIONS ${ADDITIONAL_COMPILE_DEFINITIONS} PRIVATE HAS_RENDERDOC)
endif()

add_executable(UnitTests ${BABYLONJS_ASSETS} ${BABYLONJS_MATERIALS_ASSETS} ${TEST_ASSETS} ${TEST_FONT_ASSETS} ${PACKAGED_TEST_ASSETS} ${TEST_SCRIPTS} ${SOURCES})
if(BABYLON_NATIVE_PLUGIN_NATIVEWEBGPU AND BABYLON_NATIVE_PLUGIN_TESTUTILS AND WIN32 AND NOT WINDOWS_STORE)
    target_sources(UnitTests PRIVATE "Source/Tests.NativeWebGPU.cpp")
    target_link_libraries(UnitTests PRIVATE NativeWebGPU)
endif()
if(BABYLON_NATIVE_PLUGIN_NATIVEENGINE_LOAD_IMAGES)
    target_compile_definitions(UnitTests PRIVATE HAS_NATIVE_IMAGE_LOADING)
    target_link_libraries(UnitTests PRIVATE UrlLib)
endif()
target_include_directories(UnitTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../Plugins/NativeEngine/Source")
target_include_directories(UnitTests PRIVATE "${BGFX_DIR}/3rdparty")
target_link_libraries(UnitTests
    PRIVATE AppRuntime
    PRIVATE Blob
    PRIVATE Canvas
    PRIVATE Console
    PRIVATE GraphicsDevice
    PRIVATE GraphicsDeviceContext
    PRIVATE ExternalTexture
    PRIVATE NativeEngine
    PRIVATE NativeEncoding
    PRIVATE ScriptLoader
    PRIVATE ShaderCache
    PRIVATE ShaderCacheInternal
    PRIVATE Window
    PRIVATE XMLHttpRequest
    PRIVATE gtest_main
    PRIVATE bimg_decode
    PRIVATE bimg_encode
    PRIVATE bimg
    ${ADDITIONAL_LIBRARIES})

target_compile_definitions(UnitTests PRIVATE ${ADDITIONAL_COMPILE_DEFINITIONS})

if(BABYLON_NATIVE_PLUGIN_SHADERCOMPILER)
    target_link_libraries(UnitTests PRIVATE ShaderCompilerInternal)
    target_compile_definitions(UnitTests PRIVATE HAS_SHADER_COMPILER)
    if(BABYLON_NATIVE_DISABLE_WEBMIN)
        target_compile_definitions(UnitTests PRIVATE HAS_SHADER_INTERFACE_BLOCKS)
    endif()
endif()

if(BABYLON_NATIVE_PLUGIN_TESTUTILS)
    target_link_libraries(UnitTests PRIVATE TestUtils)
    target_compile_definitions(UnitTests PRIVATE HAS_TEST_UTILS)
endif()

if(BABYLON_NATIVE_PLUGIN_NATIVECAPTURE)
    target_link_libraries(UnitTests PRIVATE NativeCapture)
    target_compile_definitions(UnitTests PRIVATE HAS_NATIVE_CAPTURE)
endif()

# NativeDraco and NativeMeshopt default to OFF, so link and exercise them only when the
# consuming build opted in. CI turns both on for the jobs that run UnitTests.
if(BABYLON_NATIVE_PLUGIN_NATIVEDRACO)
    target_link_libraries(UnitTests PRIVATE NativeDraco)
    target_compile_definitions(UnitTests PRIVATE HAS_NATIVE_DRACO)
endif()

if(BABYLON_NATIVE_PLUGIN_NATIVEMESHOPT)
    target_link_libraries(UnitTests PRIVATE NativeMeshopt)
    target_compile_definitions(UnitTests PRIVATE HAS_NATIVE_MESHOPT)
endif()

if(BABYLON_NATIVE_PLUGIN_NATIVEOPTIMIZATIONS)
    target_link_libraries(UnitTests PRIVATE NativeOptimizations)
    target_compile_definitions(UnitTests PRIVATE HAS_NATIVE_OPTIMIZATIONS)
endif()

if(GRAPHICS_API STREQUAL "D3D12")
    target_compile_definitions(UnitTests PRIVATE SKIP_RENDER_TESTS BABYLON_NATIVE_GRAPHICS_API_D3D12)
endif()

if(GRAPHICS_API STREQUAL "D3D11")
    target_compile_definitions(UnitTests PRIVATE BABYLON_NATIVE_GRAPHICS_API_D3D11)
endif()

if(GRAPHICS_API STREQUAL "Vulkan")
    target_link_libraries(UnitTests PRIVATE ShaderCompilerInternal spirv-cross-core glslang)
    # Vulkan packaging paths (e.g. the >16 sampler rejection) are gated on this define.
    # ExternalTexture / native-texture helpers are not implemented for Vulkan yet, so skip
    # those tests rather than failing at link or runtime.
    target_compile_definitions(UnitTests PRIVATE
        BABYLON_NATIVE_GRAPHICS_API_VULKAN
        SKIP_EXTERNAL_TEXTURE_TESTS)
endif()

if(GRAPHICS_API STREQUAL "OpenGL")
    # Multisample: bgfx backs an MSAA render target with a renderbuffer it allocates itself,
    # so an imported texture never receives the resolved pixels. Rendering into the caller's
    # texture instead needs GL_TEXTURE_2D_MULTISAMPLE, which is ES 3.1, while Babylon Native
    # pins bgfx to ES 3.0 (BGFX_CONFIG_RENDERER_OPENGLES=30).
    # See https://github.com/BabylonJS/BabylonNative/issues/1809.
    #
    # Device loss: the test creates textures on a device handle while bgfx is torn down. On
    # OpenGL the "device" is a context bgfx created, and a bare context carries no display or
    # surface, so Helpers::CreateDevice cannot make one current to allocate against.
    # See https://github.com/BabylonJS/BabylonNative/issues/1810.
    #
    # Flipped sampling: the sampler and texture row flips these tests cover only run on
    # top-left-origin backends; GLSL samples in GL's native bottom-left orientation.
    #
    # Layer views: sampling one layer of an imported array through a sampler2D needs a texture
    # view, which bgfx does not create for imported textures on the ES 3.0 renderer, so the
    # layer renders black.
    # See https://github.com/BabylonJS/BabylonNative/issues/2187.
    target_compile_definitions(UnitTests PRIVATE
        SKIP_MULTISAMPLE_TESTS
        SKIP_DEVICE_LOSS_TESTS
        SKIP_FLIPPED_SAMPLING_TESTS
        SKIP_EXTERNAL_TEXTURE_LAYER_VIEW_TESTS)
endif()

add_test(NAME UnitTests COMMAND UnitTests)

# See https://gitlab.kitware.com/cmake/cmake/-/issues/23543
# If we can set minimum required to 3.26+, then we can use the `copy -t` syntax instead.
add_custom_command(TARGET UnitTests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E $<IF:$<BOOL:$<TARGET_RUNTIME_DLLS:UnitTests>>,copy,true> $<TARGET_RUNTIME_DLLS:UnitTests> $<TARGET_FILE_DIR:UnitTests> COMMAND_EXPAND_LISTS)

if(ANGLE_LIBEGL)
    add_custom_command(TARGET UnitTests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${ANGLE_LIBEGL}" "$<TARGET_FILE_DIR:UnitTests>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${ANGLE_LIBGLESV2}" "$<TARGET_FILE_DIR:UnitTests>"
        COMMENT "Copying ANGLE libraries to UnitTests output directory"
    )
endif()

foreach(ASSET ${BABYLONJS_ASSETS} ${BABYLONJS_MATERIALS_ASSETS} ${TEST_FONT_ASSETS} ${PACKAGED_TEST_ASSETS})
    get_filename_component(ASSET_NAME "${ASSET}" NAME)
    add_custom_command(
        OUTPUT "${CMAKE_CFG_INTDIR}/Assets/${ASSET_NAME}"
        COMMAND "${CMAKE_COMMAND}" -E copy "${CMAKE_CURRENT_SOURCE_DIR}/${ASSET}" "${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_CFG_INTDIR}/Assets/${ASSET_NAME}"
        COMMENT "Copying ${ASSET_NAME}"
        MAIN_DEPENDENCY "${CMAKE_CURRENT_SOURCE_DIR}/${ASSET}")
endforeach()

set_property(TARGET UnitTests PROPERTY FOLDER Apps)
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${SOURCES})
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/../node_modules/babylonjs PREFIX Assets FILES ${BABYLONJS_ASSETS})
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/../node_modules/babylonjs-materials PREFIX Assets FILES ${BABYLONJS_MATERIALS_ASSETS})
source_group("Assets" FILES ${TEST_ASSETS})
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/../Dependencies PREFIX Assets FILES ${TEST_FONT_ASSETS})
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/Assets PREFIX Assets FILES ${PACKAGED_TEST_ASSETS})
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/JavaScript/src PREFIX TypeScript FILES ${TEST_SCRIPTS})
