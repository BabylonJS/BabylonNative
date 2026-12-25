cmake_minimum_required(VERSION 3.18)

if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

include(FetchContent)
include("${CMAKE_CURRENT_LIST_DIR}/../../Dependencies/CMakeExtensions/CMakeLists.txt")

# --------------------------------------------------
# Declarations
# --------------------------------------------------
FetchContent_Declare(googletest
    URL "https://github.com/google/googletest/archive/refs/tags/v1.17.0.tar.gz")
# --------------------------------------------------

project(TestInstall)

set_property(GLOBAL PROPERTY USE_FOLDERS ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if((WIN32 AND NOT WINDOWS_STORE) OR (APPLE AND NOT IOS) OR (UNIX AND NOT ANDROID AND NOT APPLE))
    FetchContent_MakeAvailable_With_Message(googletest)
endif()

# __cplusplus value is not in sync with language version used. MVSC needs this flag to update it accordingly
# https://gitlab.kitware.com/cmake/cmake/-/issues/18837
if(MSVC)
    add_compile_options(/Zc:__cplusplus)
endif()

set(NAPI_JAVASCRIPT_ENGINE "Chakra")

if(ANDROID)
    message(STATUS "Install include directory: ${INSTALL_DIR}/include")
    set(INSTALL_LIBS_DIR "${INSTALL_DIR}/lib")
    message(STATUS "Install lib directory: ${INSTALL_LIBS_DIR}")

    file(GLOB INSTALL_LIBS "${INSTALL_LIBS_DIR}/*.a")
    file(GLOB INSTALL_RUNTIME_LIBS "${INSTALL_LIBS_DIR}/*.so")
    if(NOT EXISTS "${INSTALL_LIBS_DIR}/${CMAKE_STATIC_LIBRARY_PREFIX}Embedding${CMAKE_STATIC_LIBRARY_SUFFIX}")
        message(FATAL_ERROR "The installed Android package does not contain Embedding")
    endif()

    add_executable(TestInstallEmbedding Embedding.cpp)
    target_include_directories(TestInstallEmbedding PRIVATE "${INSTALL_DIR}/include")
    target_link_libraries(TestInstallEmbedding PRIVATE
        -Wl,--start-group ${INSTALL_LIBS} -Wl,--end-group
        ${INSTALL_RUNTIME_LIBS}
        android
        log
        EGL
        GLESv3)
    if(EXISTS "${INSTALL_LIBS_DIR}/${CMAKE_STATIC_LIBRARY_PREFIX}Compression${CMAKE_STATIC_LIBRARY_SUFFIX}")
        target_link_libraries(TestInstallEmbedding PRIVATE z)
    endif()
    return()
endif()

if(WINDOWS_STORE)
    message(STATUS "Install include directory: ${INSTALL_DIR}/include")
    set(INSTALL_LIBS_DIR "${INSTALL_DIR}/lib")
    message(STATUS "Install lib directory: ${INSTALL_LIBS_DIR}")

    file(GLOB INSTALL_LIBS "${INSTALL_LIBS_DIR}/*.lib")
    if(NOT EXISTS "${INSTALL_LIBS_DIR}/${CMAKE_STATIC_LIBRARY_PREFIX}Embedding${CMAKE_STATIC_LIBRARY_SUFFIX}")
        message(FATAL_ERROR "The installed UWP package does not contain Embedding")
    endif()

    add_executable(TestInstallEmbedding Embedding.cpp)
    target_include_directories(TestInstallEmbedding PRIVATE "${INSTALL_DIR}/include")
    target_link_libraries(TestInstallEmbedding PRIVATE
        ${INSTALL_LIBS}
        chakrart
        d3d11
        d3dcompiler
        windowsapp)
    return()
endif()

if(WIN32 AND NOT WINDOWS_STORE)
    set(SOURCE_DIR "../../Apps/UnitTests/Source")
    set(SOURCES
        "${SOURCE_DIR}/App.cpp"
        "${SOURCE_DIR}/App.h"
        "${SOURCE_DIR}/App.Win32.cpp"
        "${SOURCE_DIR}/Tests.Device.D3D11.cpp"
        "${SOURCE_DIR}/Tests.ExternalTexture.cpp"
        "${SOURCE_DIR}/Tests.JavaScript.cpp"
        "${SOURCE_DIR}/Tests.ShaderCache.cpp"
        "${SOURCE_DIR}/Helpers.D3D11.cpp"
        "${SOURCE_DIR}/Helpers.h")
elseif(UNIX AND NOT ANDROID AND NOT APPLE)
    set(SOURCE_DIR "../../Apps/UnitTests/Source")
    set(SOURCES
        "${SOURCE_DIR}/App.cpp"
        "${SOURCE_DIR}/App.h"
        "${SOURCE_DIR}/App.X11.cpp"
        "${SOURCE_DIR}/Tests.ExternalTexture.cpp"
        "${SOURCE_DIR}/Tests.JavaScript.cpp"
        "${SOURCE_DIR}/Tests.ShaderCache.cpp"
        "${SOURCE_DIR}/Helpers.OpenGL.cpp"
        "${SOURCE_DIR}/Helpers.h")
else()
    message(FATAL_ERROR "Unsupported platform: ${CMAKE_SYSTEM_NAME}")
endif()

add_executable(TestInstall ${SOURCES})

message(STATUS "Install include directory: ${INSTALL_DIR}/include")
target_include_directories(TestInstall PRIVATE "${INSTALL_DIR}/include")

message(STATUS "Install lib directory: ${INSTALL_DIR}/lib")
set(INSTALL_LIBS_DIR "${INSTALL_DIR}/lib")
target_link_directories(TestInstall PRIVATE ${INSTALL_LIBS_DIR})
if(WIN32)
    file(GLOB INSTALL_LIBS "${INSTALL_LIBS_DIR}/*.lib")
else()
    file(GLOB INSTALL_LIBS "${INSTALL_LIBS_DIR}/*.a")
endif()
set(INSTALL_LIB_NAMES)
foreach(LIB_PATH ${INSTALL_LIBS})
    get_filename_component(LIB_NAME ${LIB_PATH} NAME_WLE)
    list(APPEND INSTALL_LIB_NAMES ${LIB_NAME})
endforeach()
message(STATUS "Found libs:")
foreach(LIB_NAME ${INSTALL_LIB_NAMES})
    message(STATUS "  ${LIB_NAME}")
endforeach()

if(WIN32 AND NOT WINDOWS_STORE)
    set(INSTALL_TEST_LIBS
        ${INSTALL_LIBS}
        gtest_main
        chakrart
        d3d11
        d3dcompiler
        onecore)
else()
    set(OpenGL_GL_PREFERENCE GLVND)
    find_package(OpenGL REQUIRED)
    find_package(X11 REQUIRED)
    find_package(CURL REQUIRED)
    find_library(JAVASCRIPTCORE_LIBRARY NAMES javascriptcoregtk-4.1 REQUIRED)
    find_library(GLIB_LIBRARY NAMES glib-2.0 REQUIRED)

    # The installed tree is plain archives with no CMake targets describing how they depend on
    # each other, so link them as a group and let the linker resolve the cycles rather than
    # depending on glob order.
    set(INSTALL_TEST_LIBS
        -Wl,--start-group ${INSTALL_LIBS} -Wl,--end-group
        gtest_main
        ${JAVASCRIPTCORE_LIBRARY}
        ${GLIB_LIBRARY}
        OpenGL::OpenGL
        OpenGL::GLX
        X11::X11
        CURL::libcurl
        wayland-egl
        rt
        dl)
endif()

if(EXISTS "${INSTALL_LIBS_DIR}/${CMAKE_STATIC_LIBRARY_PREFIX}Compression${CMAKE_STATIC_LIBRARY_SUFFIX}")
    # When the SDK was built with system zlib, its archive is not installed.
    if(NOT WIN32)
        find_package(ZLIB REQUIRED)
        list(APPEND INSTALL_TEST_LIBS ZLIB::ZLIB)
    endif()
endif()

target_link_libraries(TestInstall ${INSTALL_TEST_LIBS})

# JavaScript.All and ShaderCache.SaveAndLoad load scripts and data from app:///Assets next to
# TestInstall. Stage them the way Apps/UnitTests/CMakeLists.txt does: the Babylon.js bundles come
# from Apps/node_modules, and webpack builds the test scripts from Apps/UnitTests/JavaScript.
set(APPS_DIR "${CMAKE_CURRENT_LIST_DIR}/../../Apps")
set(UNIT_TESTS_DIR "${APPS_DIR}/UnitTests")
set(ASSET_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_CFG_INTDIR}/Assets")

npm(install WORKING_DIRECTORY "${APPS_DIR}")
if(CMAKE_HOST_WIN32)
    find_program(TEST_INSTALL_NPM_EXECUTABLE NAMES npm.cmd REQUIRED)
else()
    find_program(TEST_INSTALL_NPM_EXECUTABLE NAMES npm REQUIRED)
endif()

set(STAGED_ASSETS)
foreach(ASSET
        "${APPS_DIR}/node_modules/babylonjs/babylon.es5.js"
        "${APPS_DIR}/node_modules/babylonjs-materials/babylonjs.materials.es5.js"
        "${APPS_DIR}/Dependencies/Arimo-Regular.ttf"
        "${UNIT_TESTS_DIR}/Assets/image-reload.png")
    get_filename_component(ASSET_NAME "${ASSET}" NAME)
    add_custom_command(
        OUTPUT "${ASSET_DIRECTORY}/${ASSET_NAME}"
        COMMAND "${CMAKE_COMMAND}" -E copy "${ASSET}" "${ASSET_DIRECTORY}/${ASSET_NAME}"
        DEPENDS "${ASSET}"
        VERBATIM)
    list(APPEND STAGED_ASSETS "${ASSET_DIRECTORY}/${ASSET_NAME}")
endforeach()

file(GLOB TEST_SCRIPTS CONFIGURE_DEPENDS "${UNIT_TESTS_DIR}/JavaScript/src/*.ts")
set(TEST_SCRIPT_BUNDLES
    "${ASSET_DIRECTORY}/tests.javaScript.all.js"
    "${ASSET_DIRECTORY}/tests.shaderCache.basicScene.js")
add_custom_command(
    OUTPUT ${TEST_SCRIPT_BUNDLES}
    COMMAND "${TEST_INSTALL_NPM_EXECUTABLE}" run build -- --output-path "${ASSET_DIRECTORY}" --no-output-compare-before-emit
    WORKING_DIRECTORY "${UNIT_TESTS_DIR}/JavaScript"
    DEPENDS ${TEST_SCRIPTS}
        "${UNIT_TESTS_DIR}/JavaScript/webpack.config.js"
        "${UNIT_TESTS_DIR}/JavaScript/.babelrc"
        "${UNIT_TESTS_DIR}/JavaScript/babel-plugin-replace-bigint.js"
        "${UNIT_TESTS_DIR}/JavaScript/package.json"
        "${APPS_DIR}/package.json"
        "${APPS_DIR}/package-lock.json"
    VERBATIM)

add_custom_target(TestInstallAssets DEPENDS ${STAGED_ASSETS} ${TEST_SCRIPT_BUNDLES})
add_dependencies(TestInstall TestInstallAssets)

if(EXISTS "${INSTALL_LIBS_DIR}/${CMAKE_STATIC_LIBRARY_PREFIX}Embedding${CMAKE_STATIC_LIBRARY_SUFFIX}")
    add_executable(TestInstallEmbedding Embedding.cpp)
    target_include_directories(TestInstallEmbedding PRIVATE "${INSTALL_DIR}/include")
    target_link_libraries(TestInstallEmbedding PRIVATE ${INSTALL_TEST_LIBS})
endif()

# See https://gitlab.kitware.com/cmake/cmake/-/issues/23543
# If we can set minimum required to 3.26+, then we can use the `copy -t` syntax instead.
add_custom_command(TARGET TestInstall POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E $<IF:$<BOOL:$<TARGET_RUNTIME_DLLS:TestInstall>>,copy,true> $<TARGET_RUNTIME_DLLS:TestInstall> $<TARGET_FILE_DIR:TestInstall> COMMAND_EXPAND_LISTS)
