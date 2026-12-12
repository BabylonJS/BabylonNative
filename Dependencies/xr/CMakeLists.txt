cmake_minimum_required(VERSION 3.12)

include(FetchContent)

# --------------------------------------------------
# Declarations
# --------------------------------------------------
FetchContent_Declare(ios-cmake
    GIT_REPOSITORY https://github.com/leetal/ios-cmake.git
    GIT_TAG 4.4.1)
# --------------------------------------------------

if(IOS)
    FetchContent_MakeAvailable_With_Message(ios-cmake)
    set(CMAKE_TOOLCHAIN_FILE "${ios-cmake_SOURCE_DIR}/ios.toolchain.cmake" CACHE PATH "")
    set(PLATFORM "OS64COMBINED" CACHE STRING "")
    set(DEPLOYMENT_TARGET "13" CACHE STRING "")
endif()

project(xr)

# Android Quest builds select OpenXR instead of ARCore via -DXR_ANDROID_BACKEND=OpenXR.
if(ANDROID)
    set(XR_ANDROID_BACKEND "ARCore" CACHE STRING "Android XR backend: ARCore or OpenXR")
    set_property(CACHE XR_ANDROID_BACKEND PROPERTY STRINGS ARCore OpenXR)
endif()

set(DYNAMIC_LOADER OFF CACHE BOOL "Build the loader as a .dll library")

set(SOURCES "Include/XR.h"
            "Source/Shared/XRHelpers.h")

if (ANDROID)
    if(XR_ANDROID_BACKEND STREQUAL "OpenXR")
        set(SOURCES ${SOURCES}
            "Source/OpenXR/Android/Include/IXrContextOpenXR.h"
            "Source/OpenXR/Android/XR.cpp")
    else()
        set(SOURCES ${SOURCES}
            "Source/ARCore/Include/IXrContextARCore.h"
            "Source/ARCore/XR.cpp")
    endif()
elseif(IOS OR BABYLON_NATIVE_BUILD_SOURCETREE)
    set(SOURCES ${SOURCES}
        "Source/ARKit/Include/IXrContextARKit.h"
        "Source/ARKit/XR.mm")
endif()

add_library(xr ${SOURCES})
add_library(xrInternal INTERFACE)

target_compile_definitions(xr PRIVATE _CRT_SECURE_NO_WARNINGS)

if (APPLE)
    enable_objc_arc(xr)
endif()

if (ANDROID)
    if(XR_ANDROID_BACKEND STREQUAL "OpenXR")
        # The Android OpenXR backend uses the XR_KHR_opengl_es_enable graphics binding and
        # hands GLES texture names to bgfx, so it only works with the OpenGL renderer.
        if(NOT GRAPHICS_API STREQUAL "OpenGL")
            message(FATAL_ERROR "XR_ANDROID_BACKEND=OpenXR requires GRAPHICS_API=OpenGL (got '${GRAPHICS_API}').")
        endif()

        set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(BUILD_CONFORMANCE_TESTS OFF CACHE BOOL "" FORCE)
        set(BUILD_API_LAYERS OFF CACHE BOOL "" FORCE)
        set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(BUILD_LOADER ON CACHE BOOL "" FORCE)

        FetchContent_Declare(OpenXR-SDK
            GIT_REPOSITORY https://github.com/KhronosGroup/OpenXR-SDK.git
            GIT_TAG release-1.1.47)
        FetchContent_MakeAvailable(OpenXR-SDK)

        target_compile_definitions(xr PRIVATE
            XR_USE_PLATFORM_ANDROID
            XR_USE_GRAPHICS_API_OPENGL_ES)

        target_include_directories(xr PRIVATE "Source/OpenXR/Android")
        target_link_libraries(xr PRIVATE openxr_loader AndroidExtensions EGL GLESv3)
    else()
        add_library(arcore SHARED IMPORTED)
        set_target_properties(arcore PROPERTIES IMPORTED_LOCATION
                              ${ARCORE_LIBPATH}/${ANDROID_ABI}/libarcore_sdk_c.so
                              INTERFACE_INCLUDE_DIRECTORIES ${arcore-android-sdk_SOURCE_DIR}/libraries/include)

        add_library(glm INTERFACE)
        set_target_properties(glm PROPERTIES INTERFACE_INCLUDE_DIRECTORIES ${arcore-android-sdk_SOURCE_DIR}/libraries/glm)

        target_link_libraries(xr PRIVATE glm arcore AndroidExtensions)
    endif()
elseif (IOS)
    target_link_libraries(xr PRIVATE "-framework ARKit")
endif()

target_link_libraries(xr
    PUBLIC arcana)

target_include_directories(xr PUBLIC "Include")
target_include_directories(xr PRIVATE "Source/Shared")

source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${SOURCES})

target_include_directories(xrInternal INTERFACE "Source")
target_link_libraries(xrInternal
    INTERFACE xr)
