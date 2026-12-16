cmake_minimum_required(VERSION 3.21)
project(NodeApiJsiConfigure LANGUAGES CXX)

# Exercise Node-API-JSI as a consumer that already provides the JSI target.
add_library(jsi INTERFACE)
add_subdirectory(../../Core/Node-API-JSI Node-API-JSI)

get_target_property(napi_include_dirs napi INTERFACE_INCLUDE_DIRECTORIES)
if(NOT napi_include_dirs)
    message(FATAL_ERROR "napi does not export any include directories")
endif()
foreach(include_dir IN LISTS napi_include_dirs)
    if(NOT EXISTS "${include_dir}/napi/napi.h")
        message(FATAL_ERROR "napi exports an include path without napi/napi.h: ${include_dir}")
    endif()
endforeach()
