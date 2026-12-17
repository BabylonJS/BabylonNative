set(SOURCES
    "Include/Babylon/JsRuntime.h"
    "Include/Babylon/JsRuntimeScheduler.h"
    "Source/JsRuntime.cpp")

add_library(JsRuntime ${SOURCES})
warnings_as_errors(JsRuntime)

target_include_directories(JsRuntime PRIVATE "Include/Babylon")
target_include_directories(JsRuntime PUBLIC "Include")

target_link_libraries(JsRuntime
    PUBLIC Foundation
    PUBLIC napi
    PUBLIC napi-extensions
    PRIVATE arcana)

# Expose test-only hooks to test builds; excluded from consumer builds.
if(JSRUNTIMEHOST_TESTS)
    target_compile_definitions(JsRuntime
        PUBLIC JSRUNTIMEHOST_JSRUNTIME_TEST_HOOKS)
endif()

set_property(TARGET JsRuntime PROPERTY FOLDER Core)
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${SOURCES})

add_library(JsRuntimeInternal INTERFACE)
target_include_directories(JsRuntimeInternal INTERFACE "Source")
target_link_libraries(JsRuntimeInternal
    INTERFACE JsRuntime
    INTERFACE arcana)
