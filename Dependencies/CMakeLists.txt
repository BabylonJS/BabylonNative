set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)

# --------------------------------------------------
# AndroidExtensions
# --------------------------------------------------
if(ANDROID OR BABYLON_NATIVE_BUILD_SOURCETREE)
    add_subdirectory(AndroidExtensions EXCLUDE_FROM_ALL)
endif()

# --------------------------------------------------
# arcana.cpp
# --------------------------------------------------
FetchContent_MakeAvailable_With_Message(arcana.cpp)

# --------------------------------------------------
# arcore-android-sdk
# --------------------------------------------------
if(ANDROID OR BABYLON_NATIVE_BUILD_SOURCETREE)
    FetchContent_MakeAvailable_With_Message(arcore-android-sdk)
endif()

# --------------------------------------------------
# base-n
# --------------------------------------------------
FetchContent_MakeAvailable_With_Message(base-n)

add_library(base-n INTERFACE)
target_include_directories(base-n INTERFACE "${base-n_SOURCE_DIR}/include")

# --------------------------------------------------
# bgfx.cmake
# --------------------------------------------------
#[[
Imported from https://github.com/BabylonJS/bgfx.cmake at
8fd48e454f624f964ced930af597fa5b4526be18. The initial 53 files retained their
original contents, modes, CC0 license and attribution headers.

All 706 commits were relocated under Dependencies/bgfx.cmake without squashing,
preserving authors, dates, messages, renames, empty commits and merge topology.
The rewritten import tip is 39f003f6ae0b6e92b1c3bd0152f164c0e56000b2.
Historical gitlinks were removed; no bx, bimg or bgfx implementation or history
was imported. Path rewriting changes commit IDs and invalidates signatures;
BabylonNative's existing history was not rewritten.

The wrapper matches https://github.com/bkaradzic/bgfx.cmake at
5ae5fa5b121974b9de084539bb784d97fa4cd8a6 plus proposed upstream changes:
bx/bimg/bgfx FetchContent names, inline fallback pins, removal of nonexistent
source subdirectories and redundant GIT_SHALLOW FALSE settings, and corresponding
README and release-helper updates.
Its fallback pins match that baseline; BabylonNative's root CMakeLists.txt
declares the native pins first and selects _deps/{bgfx,bx,bimg}-src.
Source overrides and precedence are documented in bgfx.cmake/README.md.
Offline packages must include the tracked wrapper and selected child sources
separately. Native options and target adjustments belong here, not in the wrapper.

Upstream's .github directory is excluded in a native-only commit; its five files
and their history remain in the imported ancestry. Never export that exclusion
as a deletion of upstream automation.

For future history updates, reuse the imported ancestry and the same path/gitlink
transformation without pruning commits. Keep adaptations separate and change
native child pins deliberately in the root CMakeLists.txt. Managed sources update
on reconfigure; explicit source overrides are never checked out.

Export wrapper changes from a standalone checkout of the current upstream
baseline, not the original import tip. Preserve upstream automation and update
its release workflow's fetched-source paths for the dependency-name changes.
Keep native pins, options and packaging out of that patch.

Do not squash this import when landing. Upstream currently permits only squash
merges; landing requires a maintainer-approved history-preserving mechanism.
]]
set(BGFX_BUILD_EXAMPLES OFF)
set(BGFX_BUILD_TOOLS OFF)
set(BGFX_CONFIG_C99_API 0)
set(BGFX_CONFIG_DEFAULT_MAX_ENCODERS 2)
set(BGFX_CONFIG_MAX_VERTEX_STREAMS 18)
set(BGFX_CONFIG_MIN_RESOURCE_COMMAND_BUFFER_SIZE 16)
set(BGFX_CONFIG_MULTITHREADED ON)
set(BGFX_CONFIG_VIDEO OFF)
set(BGFX_CUSTOM_TARGETS OFF)
set(BGFX_INSTALL OFF)
set(BGFX_OPENGL_USE_EGL ON)
set(BGFX_USE_DEBUG_SUFFIX OFF)

# Canvas workloads can exceed bgfx's default of 128 framebuffer handles.
if(NOT BGFX_CONFIG_MAX_FRAME_BUFFERS)
    set(BGFX_CONFIG_MAX_FRAME_BUFFERS 2048)
endif()

# These formats have neither browser image support nor Babylon.js texture loaders.
set(BIMG_CONFIG_PARSE_3DL OFF)
set(BIMG_CONFIG_PARSE_CLF OFF)
set(BIMG_CONFIG_PARSE_CSP OFF)
set(BIMG_CONFIG_PARSE_CUBE OFF)
set(BIMG_CONFIG_PARSE_PIC OFF)
set(BIMG_CONFIG_PARSE_PNM OFF)
set(BIMG_CONFIG_PARSE_PSD OFF)

if(WIN32 AND NOT DEFINED BIMG_CONFIG_USE_WIC)
    set(BIMG_CONFIG_USE_WIC ON)
endif()

add_subdirectory(bgfx.cmake EXCLUDE_FROM_ALL)

# Plugins and apps currently need these paths from the wrapper's directory scope.
# TODO: Review those consumers and remove the source-path exports if possible.
get_directory_property(BGFX_DIR DIRECTORY bgfx.cmake DEFINITION BGFX_DIR)
get_directory_property(BIMG_DIR DIRECTORY bgfx.cmake DEFINITION BIMG_DIR)
set(BGFX_DIR "${BGFX_DIR}" PARENT_SCOPE)
set(BIMG_DIR "${BIMG_DIR}" PARENT_SCOPE)

# Turn off debug annotations as it causes an access violation in D3D12.
# This flag is set using compile definitions because the bgfx.cmake option is ignored in debug configuration.
# See https://github.com/BabylonJS/bgfx.cmake/blob/0af3c9865a66aff1748a51bb466b24f05a123043/cmake/bgfx/bgfx.cmake#L126.
target_compile_definitions(bgfx PRIVATE BGFX_CONFIG_DEBUG_ANNOTATION=0)

target_compile_definitions(bgfx PUBLIC BGFX_PLATFORM_SUPPORTS_WGSL=0)

# bgfx bundles the Khronos GLES headers but adds them as a PRIVATE include
# directory, and Windows has no system copy the way Linux and Android do.
# Expose the path so the OpenGL backends of our own targets can use it.
set(BGFX_KHRONOS_INCLUDE_DIR "${BGFX_DIR}/3rdparty/khronos" CACHE INTERNAL "" FORCE)

if(GRAPHICS_API STREQUAL "D3D11")
    target_compile_definitions(bgfx PRIVATE BGFX_CONFIG_RENDERER_DIRECT3D11=1)
elseif(GRAPHICS_API STREQUAL "D3D12")
    target_compile_definitions(bgfx PRIVATE BGFX_CONFIG_RENDERER_DIRECT3D12=1)
elseif(GRAPHICS_API STREQUAL "Metal")
    target_compile_definitions(bgfx PRIVATE BGFX_CONFIG_RENDERER_METAL=1)
elseif(GRAPHICS_API STREQUAL "OpenGL")
    target_compile_definitions(bgfx PRIVATE BGFX_CONFIG_RENDERER_OPENGLES=30)
    target_compile_definitions(bgfx PRIVATE BGFX_GL_CONFIG_BLIT_EMULATION=1)
    target_compile_definitions(bgfx PRIVATE BGFX_GL_CONFIG_TEXTURE_READ_BACK_EMULATION=1)
elseif(GRAPHICS_API STREQUAL "Vulkan")
    target_compile_definitions(bgfx PRIVATE BGFX_CONFIG_RENDERER_VULKAN=1)
endif()
set_property(TARGET bimg PROPERTY FOLDER Dependencies/bgfx/3rdparty)
set_property(TARGET bimg_encode PROPERTY FOLDER Dependencies/bgfx/3rdparty)
set_property(TARGET bimg_decode PROPERTY FOLDER Dependencies/bgfx/3rdparty)
if(TARGET tinyexr)
    set_property(TARGET tinyexr PROPERTY FOLDER Dependencies/bgfx/3rdparty)
endif()
set_property(TARGET bgfx PROPERTY FOLDER Dependencies/bgfx)
set_property(TARGET bimg PROPERTY FOLDER Dependencies/bgfx)
set_property(TARGET bx PROPERTY FOLDER Dependencies/bgfx)
target_compile_definitions(bx PRIVATE _CRT_SECURE_NO_WARNINGS)

foreach(_bimg_target IN ITEMS bimg_decode bimg_encode tinyexr)
    if(TARGET ${_bimg_target})
        target_compile_definitions(${_bimg_target} PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
endforeach()

if(NOT APPLE AND NOT ANDROID AND CMAKE_SYSTEM_PROCESSOR MATCHES "(x86_64|amd64|AMD64)" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    foreach(_bx_target IN ITEMS bx bgfx bimg bimg_decode bimg_encode)
        if(TARGET ${_bx_target})
            target_compile_options(${_bx_target} PRIVATE -msse4.2)
        endif()
    endforeach()
endif()

if(UNIX AND NOT APPLE AND NOT ANDROID)
    # Use GLVND libraries for EGL support in bgfx
    set(OpenGL_GL_PREFERENCE GLVND)
endif()

# --------------------------------------------------
# glslang
# --------------------------------------------------
set(BUILD_EXTERNAL OFF)
set(ENABLE_SPVREMAPPER OFF)
set(ENABLE_GLSLANG_BINARIES OFF)
set(ENABLE_HLSL OFF)
set(ENABLE_OPT OFF)
set(ENABLE_CTEST OFF)
set(SKIP_GLSLANG_INSTALL ON)
# BABYLON_NATIVE_DISABLE_WEBMIN is used to disable WebMin in both glslang and SPIRV-Cross.
# This flag should be removed when the code coverage in these library corresponds to exactly what we use in Babylon.js
# and webGL2 glsl. 
if(BABYLON_NATIVE_DISABLE_WEBMIN)
    set(ENABLE_GLSLANG_WEBMIN OFF)
else()
    set(ENABLE_GLSLANG_WEBMIN ON)
endif()
set(ENABLE_GLSLANG_WEBMIN_DEVEL OFF)

if(NOT TARGET glslang)
    FetchContent_MakeAvailable_With_Message(glslang)

    set_property(TARGET GenericCodeGen PROPERTY FOLDER Dependencies/glslang)
    set_property(TARGET glslang PROPERTY FOLDER Dependencies/glslang)
    set_property(TARGET glslang-default-resource-limits PROPERTY FOLDER Dependencies/glslang)
    set_property(TARGET OGLCompiler PROPERTY FOLDER Dependencies/glslang)
    set_property(TARGET OSDependent PROPERTY FOLDER Dependencies/glslang)
    set_property(TARGET MachineIndependent PROPERTY FOLDER Dependencies/glslang)
    set_property(TARGET SPIRV PROPERTY FOLDER Dependencies/glslang)
endif()

# Assigns an IDE folder to every target a dependency declares, including those in
# nested directories. draco alone contributes ~25 internal object libraries; listing
# them by name would silently go stale whenever the dependency reorganizes its build,
# leaving targets ungrouped at the solution root.
function(group_directory_targets DIR FOLDER_NAME)
    get_property(_targets DIRECTORY "${DIR}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(_target IN LISTS _targets)
        # INTERFACE libraries have no build output and cannot carry a FOLDER.
        get_target_property(_type ${_target} TYPE)
        if(NOT _type STREQUAL "INTERFACE_LIBRARY")
            set_property(TARGET ${_target} PROPERTY FOLDER "${FOLDER_NAME}")
        endif()
    endforeach()

    get_property(_subdirs DIRECTORY "${DIR}" PROPERTY SUBDIRECTORIES)
    foreach(_subdir IN LISTS _subdirs)
        group_directory_targets("${_subdir}" "${FOLDER_NAME}")
    endforeach()
endfunction()

# --------------------------------------------------
# draco (mesh compression/decompression, native replacement for the WASM modules)
# --------------------------------------------------
if(BABYLON_NATIVE_PLUGIN_NATIVEDRACO AND NOT TARGET draco AND NOT TARGET draco_static)
    set(DRACO_TESTS OFF CACHE BOOL "" FORCE)
    set(DRACO_INSTALL OFF CACHE BOOL "" FORCE)
    set(DRACO_BUILD_EXECUTABLES OFF CACHE BOOL "" FORCE)
    set(DRACO_JS_GLUE OFF CACHE BOOL "" FORCE)

    # Build the full Draco bitstream rather than the glTF subset. Babylon.js routes every
    # DracoDecoder/DracoEncoder through NativeDraco when it is present, including callers
    # that explicitly configure the full draco_decoder.wasm to read non-glTF streams (e.g.
    # older .drc files, which the subset rejects with "Unsupported major version"). The
    # full build matches the full draco_encoder.wasm Babylon.js uses by default for encoding.
    set(DRACO_GLTF_BITSTREAM OFF CACHE BOOL "" FORCE)

    FetchContent_MakeAvailable_With_Message(draco)

    # The combined draco library target is named `draco` for MSVC and
    # `draco_static` for other toolchains (static build); `draco::draco` aliases
    # whichever exists.
    if(TARGET draco)
        set(_draco_lib draco)
    else()
        set(_draco_lib draco_static)
    endif()

    # draco adds its include paths as PRIVATE (see cmake/draco_targets.cmake
    # draco_add_library), so linking draco::draco does not expose the draco/*
    # headers to consumers. Re-export them as PUBLIC on the combined target.
    # The generated draco/draco_features.h is emitted under CMAKE_BINARY_DIR
    # (draco uses ${CMAKE_BINARY_DIR} as its generated-sources root).
    target_include_directories(${_draco_lib} SYSTEM PUBLIC
        "${draco_SOURCE_DIR}"
        "${draco_SOURCE_DIR}/src"
        "${draco_BINARY_DIR}"
        "${CMAKE_BINARY_DIR}")

    # Assign IDE folders for every draco target, not just the combined library.
    group_directory_targets("${draco_SOURCE_DIR}" Dependencies/draco)
endif()

# --------------------------------------------------
# meshoptimizer (mesh decompression, native replacement for the WASM decoder)
# --------------------------------------------------
if(BABYLON_NATIVE_PLUGIN_NATIVEMESHOPT AND NOT TARGET meshoptimizer)
    set(MESHOPT_BUILD_DEMO OFF CACHE BOOL "" FORCE)
    set(MESHOPT_BUILD_GLTFPACK OFF CACHE BOOL "" FORCE)
    set(MESHOPT_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(MESHOPT_WERROR OFF CACHE BOOL "" FORCE)

    FetchContent_MakeAvailable_With_Message(meshoptimizer)

    group_directory_targets("${meshoptimizer_SOURCE_DIR}" Dependencies/meshoptimizer)
endif()

# --------------------------------------------------
# googletest
# --------------------------------------------------
if(BABYLON_NATIVE_BUILD_APPS AND NOT ANDROID AND NOT IOS AND NOT VISIONOS)
    if(WIN32)
        # For Windows: Prevent overriding the parent project's compiler/linker settings
        # Default build type for my test projects are /MDd (MultiThreaded DLL) but GTests default to /MTd (MultiTreaded)
        # see https://github.com/google/googletest/blob/main/googletest/README.md
        # "Enabling this option will make gtest link the runtimes dynamically too, and match the project in which it is included."
        set(gtest_force_shared_crt OFF)
    endif()

    FetchContent_MakeAvailable_With_Message(googletest)

    set_property(TARGET gmock PROPERTY FOLDER Dependencies/GoogleTest)
    set_property(TARGET gmock_main PROPERTY FOLDER Dependencies/GoogleTest)
    set_property(TARGET gtest PROPERTY FOLDER Dependencies/GoogleTest)
    set_property(TARGET gtest_main PROPERTY FOLDER Dependencies/GoogleTest)
endif()

# --------------------------------------------------
# UrlLib and JsRuntimeHost
# --------------------------------------------------
set(URLLIB_TESTS OFF)
set(JSRUNTIMEHOST_TESTS OFF)
if(BABYLON_NATIVE_BUILD_APPS AND NOT WINDOWS_STORE AND NOT VISIONOS)
    if(NOT ANDROID AND NOT IOS)
        set(URLLIB_TESTS ON)
    endif()
    set(JSRUNTIMEHOST_TESTS ON)
endif()

add_subdirectory(UrlLib)
add_subdirectory(JsRuntimeHost)

# Two JsRuntimeHost targets cannot be built without RTTI:
#   v8inspector - includes asio, whose headers use typeid() unconditionally
#                 (any_executor.hpp, service_registry.hpp, handler_work.hpp).
#                 Clang and GCC reject this outright; MSVC only warns.
#                 Only defined for V8 with the inspector enabled
#                 (JsRuntimeHost Core/AppRuntime/CMakeLists.txt).
#   jsi         - Hermes (fetched by JsRuntimeHost) builds its API/hermes
#                 targets with RTTI, and their vtables reference "typeinfo for
#                 facebook::jsi::*" which only jsi.cpp emits. Compiling jsi
#                 without RTTI drops those definitions and the link fails.
#                 The same target name is used by Node-API-JSI for V8JSI.
# Each call is gated on the engine that defines the target, so a target that
# stops existing upstream fails configuration instead of silently going by.
if(NAPI_JAVASCRIPT_ENGINE STREQUAL "V8" AND JSRUNTIMEHOST_CORE_APPRUNTIME AND JSRUNTIMEHOST_CORE_APPRUNTIME_V8_INSPECTOR)
    babylon_native_force_rtti(v8inspector)
endif()

if(NAPI_JAVASCRIPT_ENGINE STREQUAL "JSI" OR NAPI_JAVASCRIPT_ENGINE STREQUAL "Hermes")
    babylon_native_force_rtti(jsi)
endif()

if(APPLE AND NAPI_JAVASCRIPT_ENGINE STREQUAL "JavaScriptCore" AND TARGET napi)
    # find_library adds the SDK framework directory with -F, which does not
    # classify framework headers as system headers. JsRuntimeHost uses
    # -pedantic -Werror, so make that classification explicit for napi and all
    # consumers while preserving warnings-as-errors for project sources.
    get_filename_component(_JAVASCRIPTCORE_FRAMEWORKS_DIR "${JAVASCRIPTCORE_LIBRARY}" DIRECTORY)
    if(_JAVASCRIPTCORE_FRAMEWORKS_DIR MATCHES "\\.framework$")
        get_filename_component(_JAVASCRIPTCORE_FRAMEWORKS_DIR "${_JAVASCRIPTCORE_FRAMEWORKS_DIR}" DIRECTORY)
    endif()
    # One joined argument: CMake de-duplicates repeated options, so a separate "-iframework"
    # token would be dropped (leaving a bare path) as soon as any other target adds one, and
    # a single argument is quoted correctly when the SDK path contains spaces.
    # Without a discovered framework (NAPI_BUILD_ABI=OFF and no JAVASCRIPTCORE_LIBRARY) a
    # bare "-iframework" would consume the next compiler argument, so add nothing.
    if(JAVASCRIPTCORE_LIBRARY AND IS_DIRECTORY "${_JAVASCRIPTCORE_FRAMEWORKS_DIR}")
        target_compile_options(napi PUBLIC "-iframework${_JAVASCRIPTCORE_FRAMEWORKS_DIR}")
    endif()
    unset(_JAVASCRIPTCORE_FRAMEWORKS_DIR)
endif()

# --------------------------------------------------
# metal-cpp
# --------------------------------------------------
if(APPLE OR BABYLON_NATIVE_BUILD_SOURCETREE)
    FetchContent_MakeAvailable_With_Message(metal-cpp)
endif()

if(APPLE)
    # Generate a single header.
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(METAL_CPP_GENERATED_DIR "${CMAKE_BINARY_DIR}/metal-cpp")
    execute_process(
        COMMAND ${Python3_EXECUTABLE}
            "${metal-cpp_SOURCE_DIR}/SingleHeader/MakeSingleHeader.py"
            "${metal-cpp_SOURCE_DIR}/Foundation/Foundation.hpp"
            "${metal-cpp_SOURCE_DIR}/Metal/Metal.hpp"
            "${metal-cpp_SOURCE_DIR}/QuartzCore/QuartzCore.hpp"
            -o "${METAL_CPP_GENERATED_DIR}/Include/Metal/Metal.hpp"
        RESULT_VARIABLE METAL_CPP_RESULT)
    if(NOT METAL_CPP_RESULT EQUAL 0)
        message(FATAL_ERROR "Failed to generate metal-cpp single header")
    endif()

    # metal-cpp is consumed as a header-only library. The metal-cpp
    # implementation (the NS / MTL / CA `*_PRIVATE_IMPLEMENTATION` globals) is
    # already compiled into bgfx's Metal renderer, which embeds and builds its
    # own copy of metal-cpp (see bgfx's renderer_mtl.cpp). Compiling a second
    # copy here would define those globals in both libmetal-cpp.a and libbgfx.a;
    # whether that produces ~1900 "duplicate symbol" link errors then depends
    # purely on the (fragile) order in which the two static archives appear on
    # the link line. We instead expose metal-cpp as headers only and let the
    # single bgfx-provided implementation satisfy the symbols at link time.
    # Graphics — the only consumer — always links bgfx on Apple, so the
    # implementation symbols always resolve.
    add_library(metal-cpp INTERFACE)
    target_include_directories(metal-cpp SYSTEM INTERFACE "${METAL_CPP_GENERATED_DIR}/Include")
    target_link_libraries(metal-cpp
        INTERFACE "-framework Foundation"
        INTERFACE "-framework Metal"
        INTERFACE "-framework QuartzCore")
endif()

# --------------------------------------------------
# SPIRV-Cross
# --------------------------------------------------
set(SPIRV_CROSS_CLI OFF)
set(SPIRV_CROSS_ENABLE_TESTS OFF)
set(SPIRV_CROSS_ENABLE_CPP OFF)
set(SPIRV_CROSS_ENABLE_REFLECT OFF)
set(SPIRV_CROSS_ENABLE_C_API OFF)
set(SPIRV_CROSS_ENABLE_UTIL OFF)
set(SPIRV_CROSS_SKIP_INSTALL ON)
# BABYLON_NATIVE_DISABLE_WEBMIN : see comment in section above.
if(BABYLON_NATIVE_DISABLE_WEBMIN)
    set(SPIRV_CROSS_ENABLE_WEBMIN OFF)
else()
    set(SPIRV_CROSS_ENABLE_WEBMIN ON)
endif()
# Vulkan's ShaderCompiler still uses spirv-cross (GLSL backend) for reflection /
# binding rewrites even though the emitted binary is SPIR-V.
if(NOT GRAPHICS_API STREQUAL "OpenGL" AND NOT GRAPHICS_API STREQUAL "Vulkan")
    set(SPIRV_CROSS_ENABLE_GLSL OFF)
endif()
if(NOT GRAPHICS_API STREQUAL "Metal")
    set(SPIRV_CROSS_ENABLE_MSL OFF)
endif()
if(NOT GRAPHICS_API STREQUAL "D3D11" AND NOT GRAPHICS_API STREQUAL "D3D12")
    set(SPIRV_CROSS_ENABLE_HLSL OFF)
endif()
FetchContent_MakeAvailable_With_Message(SPIRV-Cross)
set_property(TARGET spirv-cross-core PROPERTY FOLDER Dependencies/SPIRV-Cross)
if(TARGET spirv-cross-glsl)
    set_property(TARGET spirv-cross-glsl PROPERTY FOLDER Dependencies/SPIRV-Cross)
endif()
if(TARGET spirv-cross-msl)
    set_property(TARGET spirv-cross-msl PROPERTY FOLDER Dependencies/SPIRV-Cross)
endif()
if(TARGET spirv-cross-hlsl)
    set_property(TARGET spirv-cross-hlsl PROPERTY FOLDER Dependencies/SPIRV-Cross)
endif()

# HACK: Re-enabled disabled warnings in SPIRV-Cross as they cause alerts in BinSkim
foreach(target spirv-cross-core spirv-cross-glsl spirv-cross-msl spirv-cross-hlsl)
    if(TARGET ${target})
        get_target_property(compileOptions ${target} COMPILE_OPTIONS)
        list(REMOVE_ITEM compileOptions /wd4267 /wd4996)
        set_target_properties(${target} PROPERTIES COMPILE_OPTIONS "${compileOptions}")
    endif()
endforeach()

# Disable warnings until unused parameter [-Wunused-parameter] get fixed.
if(TARGET SPIRV)
    disable_warnings(SPIRV)
endif()
if(TARGET MachineIndependent)
    disable_warnings(MachineIndependent)
endif()

# --------------------------------------------------
# WindowsAppSDK
# --------------------------------------------------
if(WINDOWS_STORE)
    add_subdirectory(WindowsAppSDK)
endif()

# --------------------------------------------------
# xr
# --------------------------------------------------
# Currently supported on Android via ARCore, and iOS via ARKit.
if((BABYLON_NATIVE_PLUGIN_NATIVEXR AND (ANDROID OR IOS)) OR BABYLON_NATIVE_BUILD_SOURCETREE)
    add_subdirectory(xr)
    set_property(TARGET xr PROPERTY FOLDER Dependencies/xr)
    warnings_as_errors(xr)
endif()
