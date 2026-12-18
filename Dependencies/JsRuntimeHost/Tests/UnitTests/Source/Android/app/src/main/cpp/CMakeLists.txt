cmake_minimum_required(VERSION 3.18)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

project(UnitTestsJNI)

get_filename_component(UNIT_TESTS_DIR "${CMAKE_CURRENT_LIST_DIR}/../../../../../.." ABSOLUTE)
get_filename_component(TESTS_DIR "${UNIT_TESTS_DIR}/.." ABSOLUTE)
get_filename_component(REPO_ROOT_DIR "${TESTS_DIR}/.." ABSOLUTE)
get_filename_component(BABYLON_NATIVE_DIR "${REPO_ROOT_DIR}/../.." ABSOLUTE)
set(FOUNDATION_DIR "${REPO_ROOT_DIR}/Core/Foundation")

if(UNIT_TEST_COMPONENT STREQUAL "UrlLib")
    set(URLLIB_TESTS ON CACHE BOOL "" FORCE)
    add_subdirectory(
        "${BABYLON_NATIVE_DIR}/Dependencies/UrlLib"
        "${CMAKE_CURRENT_BINARY_DIR}/UrlLib")

    add_library(UnitTestsJNI SHARED
        JNI.UrlLib.cpp
        "${FOUNDATION_DIR}/Source/StandardStreamLogger.cpp"
        "${FOUNDATION_DIR}/Source/StandardStreamLogger_Android.cpp")
    target_include_directories(UnitTestsJNI PRIVATE
        "${FOUNDATION_DIR}/Include"
        "${FOUNDATION_DIR}/Include/Babylon"
        "${FOUNDATION_DIR}/Source")
    target_link_libraries(UnitTestsJNI
        PRIVATE log
        PRIVATE AndroidExtensions
        PRIVATE UrlLibTests
        PRIVATE GTest::gtest)
    return()
endif()

set(JSRUNTIMEHOST_TESTS ON CACHE BOOL "" FORCE)
set(JSRUNTIMEHOST_NODE_API_TESTS ON CACHE BOOL "" FORCE)
add_subdirectory(${REPO_ROOT_DIR} "${CMAKE_CURRENT_BINARY_DIR}/JsRuntimeHost")

FetchContent_MakeAvailable_With_Message(googletest)

npm(install --silent WORKING_DIRECTORY ${TESTS_DIR})

add_library(UnitTestsJNI SHARED
    JNI.cpp
    ${UNIT_TESTS_DIR}/Source/App.cpp
    ${UNIT_TESTS_DIR}/Source/App.h
    ${UNIT_TESTS_DIR}/Source/Tests.AppRuntime.cpp
    ${UNIT_TESTS_DIR}/Source/Tests.Console.cpp
    ${UNIT_TESTS_DIR}/Source/Tests.DelayedTaskScheduler.cpp
    ${UNIT_TESTS_DIR}/Source/Tests.JavaScript.cpp
    ${UNIT_TESTS_DIR}/Source/Tests.NodeApi.cpp
    ${UNIT_TESTS_DIR}/Source/Tests.Scheduling.cpp
    ${UNIT_TESTS_DIR}/Source/Tests.Shutdown.cpp
    ${UNIT_TESTS_DIR}/Source/Tests.StandardStreamLogger.cpp
    ${UNIT_TESTS_DIR}/Source/Tests.TimeoutDispatcher.cpp
    ${UNIT_TESTS_DIR}/Source/TestWebSocketServer.cpp
    ${UNIT_TESTS_DIR}/Source/TestWebSocketServer.h)

if(TARGET NodeApiTestHarness)
    target_link_libraries(UnitTestsJNI PRIVATE NodeApiTestHarness)
endif()

if(JSRUNTIMEHOST_PLUGIN_DYNAMICSCRIPTLOADER)
    target_sources(UnitTestsJNI PRIVATE ${UNIT_TESTS_DIR}/Source/Tests.DynamicScriptLoader.cpp)
    target_link_libraries(UnitTestsJNI PRIVATE DynamicScriptLoader)
endif()

if(NAPI_JAVASCRIPT_ENGINE STREQUAL "V8")
    target_sources(UnitTestsJNI PRIVATE ${UNIT_TESTS_DIR}/Source/Tests.NodeApi.V8.cpp)
    target_sources(UnitTestsJNI PRIVATE ${UNIT_TESTS_DIR}/Source/Tests.V8ForegroundTaskRunner.cpp)
    target_link_libraries(UnitTestsJNI PRIVATE AppRuntimeInternal)
endif()

target_compile_definitions(UnitTestsJNI PRIVATE JSRUNTIMEHOST_PLATFORM="${JSRUNTIMEHOST_PLATFORM}")
target_compile_definitions(UnitTestsJNI PRIVATE NAPI_JAVASCRIPT_ENGINE="${NAPI_JAVASCRIPT_ENGINE}")
target_compile_definitions(UnitTestsJNI PRIVATE ARCANA_TEST_HOOKS)
if(NAPI_JAVASCRIPT_ENGINE STREQUAL "JSI")
    target_compile_definitions(UnitTestsJNI PRIVATE JSRUNTIMEHOST_NAPI_ENGINE_JSI)
endif()

target_include_directories(UnitTestsJNI
    PRIVATE ${UNIT_TESTS_DIR})

target_link_libraries(UnitTestsJNI
    PRIVATE log
    PRIVATE AndroidExtensions
    PRIVATE AppRuntime
    PRIVATE AbortController
    PRIVATE Console
    PRIVATE SchedulingInternal
    PRIVATE FoundationInternal
    PRIVATE ScriptLoader
    PRIVATE URL
    PRIVATE UrlLib
    PRIVATE XMLHttpRequest
    PRIVATE Fetch
    PRIVATE WebSocket
    PRIVATE gtest_main
    PRIVATE Blob
    PRIVATE File
    PRIVATE TextDecoder
    PRIVATE TextEncoder
    PRIVATE Performance)
