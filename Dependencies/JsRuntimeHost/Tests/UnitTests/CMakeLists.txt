set(TEST_BUNDLE "${CMAKE_CURRENT_BINARY_DIR}/Assets/tests.js")
set(SCRIPTS "${TEST_BUNDLE}")

file(GLOB_RECURSE TEST_JAVASCRIPT CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/Source/Scripts/*.ts")
find_program(NPM_EXECUTABLE NAMES npm npm.cmd REQUIRED)
add_custom_command(
    OUTPUT "${TEST_BUNDLE}"
    COMMAND "${NPM_EXECUTABLE}" run build -- --output-path "${CMAKE_CURRENT_BINARY_DIR}/Assets" --no-output-compare-before-emit
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.."
    MAIN_DEPENDENCY "${CMAKE_CURRENT_SOURCE_DIR}/Source/Scripts/tests.javaScript.all.ts"
    DEPENDS ${TEST_JAVASCRIPT}
        "${CMAKE_CURRENT_SOURCE_DIR}/../webpack.config.js"
        "${CMAKE_CURRENT_SOURCE_DIR}/../babel-plugin-replace-bigint.js"
        "${CMAKE_CURRENT_SOURCE_DIR}/../package.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/../package-lock.json"
    VERBATIM)

set_source_files_properties(${TEST_JAVASCRIPT} PROPERTIES HEADER_FILE_ONLY TRUE)

file(GLOB ASSETS LIST_DIRECTORIES false "${CMAKE_CURRENT_SOURCE_DIR}/Assets/*")

set(SOURCES
    "Source/App.cpp"
    "Source/App.h"
    "Source/TestAssetRoot.h"
    "Source/Tests.AppRuntime.cpp"
    "Source/Tests.Compression.cpp"
    "Source/Tests.Console.cpp"
    "Source/Tests.DelayedTaskScheduler.cpp"
    "Source/Tests.Fetch.cpp"
    "Source/Tests.IndexedDB.cpp"
    "Source/Tests.JavaScript.cpp"
    "Source/Tests.JsRuntimeScheduler.cpp"
    "Source/Tests.NodeApi.cpp"
    "Source/Tests.Performance.cpp"
    "Source/Tests.Scheduling.cpp"
    "Source/Tests.Shutdown.cpp"
    "Source/Tests.StandardStreamLogger.cpp"
    "Source/Tests.Streams.cpp"
    "Source/Tests.TimeoutDispatcher.cpp"
    "Source/Tests.Worker.cpp")
list(APPEND SOURCES
    "Source/TestWebSocketServer.cpp"
    "Source/TestWebSocketServer.h")

if(APPLE)
    if(IOS)
        set(SOURCES ${SOURCES}
            "Source/iOS/App.mm")

        set(PLIST_FILE
            "${CMAKE_CURRENT_LIST_DIR}/Source/iOS/Info.plist")

        set(STORYBOARD
            "${CMAKE_CURRENT_LIST_DIR}/Source/iOS/Base.lproj/LaunchScreen.storyboard"
            "${CMAKE_CURRENT_LIST_DIR}/Source/iOS/Base.lproj/Main.storyboard")

        set_source_files_properties(
            ${SCRIPTS}
            PROPERTIES MACOSX_PACKAGE_LOCATION "Assets")

        set_source_files_properties(
            ${ASSETS}
            PROPERTIES MACOSX_PACKAGE_LOCATION "Assets")
    else()
        set(SOURCES ${SOURCES}
            Source/macOS/App.mm)
    endif()
elseif(WIN32)
    set(SOURCES ${SOURCES}
        Source/Win32/App.cpp)
elseif(UNIX AND NOT ANDROID)
    set(SOURCES ${SOURCES}
        Source/Linux/App.cpp)
endif()

if(NAPI_JAVASCRIPT_ENGINE STREQUAL "Chakra")
    set(SOURCES ${SOURCES} "Source/Tests.NodeApi.Chakra.cpp")
elseif(NAPI_JAVASCRIPT_ENGINE STREQUAL "Hermes")
    set(SOURCES ${SOURCES} "Source/Tests.NodeApi.Hermes.cpp")
elseif(NAPI_JAVASCRIPT_ENGINE STREQUAL "JavaScriptCore")
    set(SOURCES ${SOURCES} "Source/Tests.NodeApi.JavaScriptCore.cpp")
elseif(NAPI_JAVASCRIPT_ENGINE STREQUAL "QuickJS")
    set(SOURCES ${SOURCES} "Source/Tests.NodeApi.QuickJS.cpp")
elseif(NAPI_JAVASCRIPT_ENGINE STREQUAL "V8")
    set(SOURCES ${SOURCES} "Source/Tests.NodeApi.V8.cpp")
endif()

# BabylonNative also defines UnitTests; standalone builds retain the original name.
set(_jsruntimehost_unit_tests_target UnitTests)
if(NOT PROJECT_IS_TOP_LEVEL)
    set(_jsruntimehost_unit_tests_target JsRuntimeHostUnitTests)
endif()

add_executable(${_jsruntimehost_unit_tests_target} ${SOURCES} ${TEST_JAVASCRIPT} ${SCRIPTS} ${ASSETS})
if(JSRUNTIMEHOST_PLUGIN_DYNAMICSCRIPTLOADER)
    target_sources(${_jsruntimehost_unit_tests_target} PRIVATE "Source/Tests.DynamicScriptLoader.cpp")
    target_link_libraries(${_jsruntimehost_unit_tests_target} PRIVATE DynamicScriptLoader)
endif()
if(NAPI_JAVASCRIPT_ENGINE STREQUAL "V8")
    target_sources(${_jsruntimehost_unit_tests_target} PRIVATE "Source/Tests.V8ForegroundTaskRunner.cpp")
    target_link_libraries(${_jsruntimehost_unit_tests_target} PRIVATE AppRuntimeInternal)
endif()
target_compile_definitions(${_jsruntimehost_unit_tests_target} PRIVATE JSRUNTIMEHOST_PLATFORM="${JSRUNTIMEHOST_PLATFORM}")
target_compile_definitions(${_jsruntimehost_unit_tests_target} PRIVATE NAPI_JAVASCRIPT_ENGINE="${NAPI_JAVASCRIPT_ENGINE}")

# The V8JSI Node-API shim does not implement napi_create_dataview, so the
# CreateDataViewRejectsOverflowingRange test is compiled out on that backend.
if(NAPI_JAVASCRIPT_ENGINE STREQUAL "JSI")
    target_compile_definitions(${_jsruntimehost_unit_tests_target} PRIVATE JSRUNTIMEHOST_NAPI_ENGINE_JSI)
endif()

# The JavaScriptCore backend follows Node's ToObject coercion of property receivers and its
# reference rules for primitives; other engines diverge (Chakra references any value, some reject
# a primitive receiver outright), so the tests that pin those semantics build for it only.
if(NAPI_JAVASCRIPT_ENGINE STREQUAL "JavaScriptCore")
    target_compile_definitions(${_jsruntimehost_unit_tests_target} PRIVATE JSRUNTIMEHOST_NAPI_ENGINE_JAVASCRIPTCORE)
endif()

if(APPLE AND NAPI_JAVASCRIPT_ENGINE STREQUAL "JavaScriptCore")
    target_compile_definitions(${_jsruntimehost_unit_tests_target} PRIVATE JSRUNTIMEHOST_APPLE_JAVASCRIPTCORE)
endif()

target_link_libraries(${_jsruntimehost_unit_tests_target}
    PRIVATE AppRuntime
    PRIVATE Console
    PRIVATE AbortController
    PRIVATE SchedulingInternal
    PRIVATE ScriptLoader
    PRIVATE URL
    PRIVATE UrlLib
    PRIVATE XMLHttpRequest
    PRIVATE Fetch
    PRIVATE WebSocket
    PRIVATE gtest_main
    PRIVATE FoundationInternal
    PRIVATE Blob
    PRIVATE File
    PRIVATE Performance
    PRIVATE TextDecoder
    PRIVATE TextEncoder
    PRIVATE Streams
    PRIVATE Compression
    PRIVATE IndexedDB
    ${ADDITIONAL_LIBRARIES})
if(WIN32)
    target_link_libraries(${_jsruntimehost_unit_tests_target} PRIVATE ws2_32)
endif()

if(TARGET Worker)
    target_link_libraries(${_jsruntimehost_unit_tests_target} PRIVATE Worker)
    string(TOUPPER "${NAPI_JAVASCRIPT_ENGINE}" _worker_test_engine)
    target_compile_definitions(${_jsruntimehost_unit_tests_target} PRIVATE JSRUNTIMEHOST_TEST_WORKER=1 JSR_NAPI_ENGINE_${_worker_test_engine})
    if(APPLE AND JSRUNTIMEHOST_JSC_PRIVATE_WATCHDOG)
        target_compile_definitions(${_jsruntimehost_unit_tests_target} PRIVATE JSR_ENABLE_JSC_WATCHDOG)
    endif()
endif()

# See https://gitlab.kitware.com/cmake/cmake/-/issues/23543
# If we can set minimum required to 3.26+, then we can use the `copy -t` syntax instead.
add_custom_command(TARGET ${_jsruntimehost_unit_tests_target} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E $<IF:$<BOOL:$<TARGET_RUNTIME_DLLS:${_jsruntimehost_unit_tests_target}>>,copy,true> $<TARGET_RUNTIME_DLLS:${_jsruntimehost_unit_tests_target}> $<TARGET_FILE_DIR:${_jsruntimehost_unit_tests_target}> COMMAND_EXPAND_LISTS)

# The Worker regressions are a script tree (workers load each other by relative path), so they are
# staged as a directory next to the bundled assets rather than through the flat ASSETS list. The
# visualization fixture fetches its cache relative to the worker's location, which the fetch polyfill
# resolves against the app root, hence the second copy.
if(TARGET Worker)
    add_custom_command(TARGET ${_jsruntimehost_unit_tests_target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/Assets/WebPlatformTests"
            "$<TARGET_FILE_DIR:${_jsruntimehost_unit_tests_target}>/Assets/WebPlatformTests"
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:${_jsruntimehost_unit_tests_target}>/workers/support"
        COMMAND ${CMAKE_COMMAND} -E copy
            "${CMAKE_CURRENT_SOURCE_DIR}/Assets/WebPlatformTests/workers/support/visualization-worker-cache.json"
            "$<TARGET_FILE_DIR:${_jsruntimehost_unit_tests_target}>/workers/support/visualization-worker-cache.json"
        COMMENT "Copying focused Worker conformance regressions")
endif()

if(APPLE)
    enable_objc_arc(${_jsruntimehost_unit_tests_target})
endif()

if(IOS)
    set_target_properties(${_jsruntimehost_unit_tests_target} PROPERTIES
        MACOSX_BUNDLE true
        MACOSX_BUNDLE_INFO_PLIST "${PLIST_FILE}"
        RESOURCE "${STORYBOARD}"
        XCODE_ATTRIBUTE_IPHONEOS_DEPLOYMENT_TARGET ${DEPLOYMENT_TARGET}
        XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "com.jsruntimehost.unittests")
else()
    # Incremental builds may still have resources from the former Scripts directory.
    add_custom_command(TARGET ${_jsruntimehost_unit_tests_target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_CFG_INTDIR}/Scripts")

    if(CMAKE_CONFIGURATION_TYPES)
        add_custom_command(TARGET ${_jsruntimehost_unit_tests_target} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:${_jsruntimehost_unit_tests_target}>/Assets"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${TEST_BUNDLE}" "$<TARGET_FILE_DIR:${_jsruntimehost_unit_tests_target}>/Assets/tests.js")
    endif()

    add_custom_command(TARGET ${_jsruntimehost_unit_tests_target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E create_symlink "${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_CFG_INTDIR}/Assets/symlink_target.js" "${CMAKE_CFG_INTDIR}/Assets/symlink_1.js")
    add_custom_command(TARGET ${_jsruntimehost_unit_tests_target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E create_symlink "${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_CFG_INTDIR}/Assets/symlink_1.js" "${CMAKE_CFG_INTDIR}/Assets/symlink_2.js")

    foreach(ASSET ${ASSETS})
        get_filename_component(ASSET_NAME "${ASSET}" NAME)
        add_custom_command(TARGET ${_jsruntimehost_unit_tests_target} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy "${ASSET}" "${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_CFG_INTDIR}/Assets/${ASSET_NAME}")
    endforeach()
endif()

set_property(TARGET ${_jsruntimehost_unit_tests_target} PROPERTY FOLDER Tests)

source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${SOURCES} ${TEST_JAVASCRIPT})
source_group("Assets" FILES ${SCRIPTS} ${ASSETS})
