set(SOURCES
    "Include/napi/env.h"
    "Include/napi/napi.h"
    "Include/napi/napi-inl.h"
    "Source/env.cc")

add_library(napi ${SOURCES})

if(NOT TARGET jsi)
    if(WIN32)
        include(utilities.cmake)
        download_nuget()
        set_cpu_platform_arch()
        # 0.71.8, the last UWP package, has no BigInt support, so UWP stays on 0.64.
        set(V8JSI_VERSION "0.79.53")
        set(V8JSI_UWP_VERSION "0.64.33")
        if (WINDOWS_STORE)
            set(V8JSI_PACKAGE_PATH "${NUGET_PATH}/packages/ReactNative.V8Jsi.Windows.UWP.${V8JSI_UWP_VERSION}")
            set(PLATFORM_FOLDER "uwp")
        else()
            set(V8JSI_PACKAGE_PATH "${NUGET_PATH}/packages/ReactNative.V8Jsi.Windows.${V8JSI_VERSION}")
            set(PLATFORM_FOLDER "win32")
        endif()

        set(V8JSI_LIB_PATH_DEBUG "${V8JSI_PACKAGE_PATH}/lib/${PLATFORM_FOLDER}/Debug/${CPU_ARCH}/v8jsi.dll.lib")
        set(V8JSI_LIB_PATH_RELEASE "${V8JSI_PACKAGE_PATH}/lib/${PLATFORM_FOLDER}/Release/${CPU_ARCH}/v8jsi.dll.lib")
        set(V8JSI_DLL_PATH_DEBUG "${V8JSI_PACKAGE_PATH}/lib/${PLATFORM_FOLDER}/Debug/${CPU_ARCH}/v8jsi.dll")
        set(V8JSI_DLL_PATH_RELEASE "${V8JSI_PACKAGE_PATH}/lib/${PLATFORM_FOLDER}/Release/${CPU_ARCH}/v8jsi.dll")

        add_library(v8jsi SHARED IMPORTED)
        set_target_properties(v8jsi PROPERTIES 
            IMPORTED_IMPLIB_DEBUG ${V8JSI_LIB_PATH_DEBUG}
            IMPORTED_IMPLIB_RELEASE ${V8JSI_LIB_PATH_RELEASE}
            IMPORTED_IMPLIB_MINSIZEREL ${V8JSI_LIB_PATH_RELEASE}
            IMPORTED_IMPLIB_RELWITHDEBINFO ${V8JSI_LIB_PATH_RELEASE}
            IMPORTED_LOCATION_DEBUG ${V8JSI_DLL_PATH_DEBUG}
            IMPORTED_LOCATION_RELEASE ${V8JSI_DLL_PATH_RELEASE}
            IMPORTED_LOCATION_MINSIZEREL ${V8JSI_DLL_PATH_RELEASE}
            IMPORTED_LOCATION_RELWITHDEBINFO ${V8JSI_DLL_PATH_RELEASE})

        target_include_directories(v8jsi
            INTERFACE "${V8JSI_PACKAGE_PATH}/build/native/include"
            INTERFACE "${V8JSI_PACKAGE_PATH}/build/native/jsi")

        target_compile_definitions(v8jsi INTERFACE V8JSI_ENABLE_INSPECTOR)

        add_library(jsi "${V8JSI_PACKAGE_PATH}/build/native/jsi/jsi/jsi.cpp")

        target_include_directories(jsi 
            PUBLIC "${V8JSI_PACKAGE_PATH}/build/native/include"
            PUBLIC "${V8JSI_PACKAGE_PATH}/build/native/jsi")

        target_link_libraries(jsi PUBLIC v8jsi)

        set_property(TARGET jsi PROPERTY FOLDER Dependencies)
    else()
        message(FATAL_ERROR "jsi target is required")
    endif()
endif()

target_include_directories(napi
    PUBLIC "Include")

target_link_libraries(napi
    PUBLIC jsi)

# Lets consumers tell this Node-API layer over JSI from the engine-backed ones, which can read
# engine internals such as a typed array's slots.
target_compile_definitions(napi PUBLIC JSRUNTIMEHOST_NAPI_ENGINE_JSI)

if(WIN32)
    target_compile_definitions(napi PUBLIC _SILENCE_CXX17_CODECVT_HEADER_DEPRECATION_WARNING)
endif()

set_property(TARGET napi PROPERTY FOLDER Dependencies)
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${SOURCES})
