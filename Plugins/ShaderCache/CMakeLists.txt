set(SOURCES
    "Include/Babylon/Plugins/ShaderCache.h"
    "InternalInclude/Babylon/Plugins/ShaderCacheInternal.h"
    "Source/ShaderCache.cpp"
    "Source/ShaderCacheFingerprint.h.in"
    "Source/ShaderCacheImpl.h"
    "Source/ShaderCacheImpl.cpp"
    "Source/xxhash.h"
    "Source/xxhash.c")

set(SHADER_COMPILER_FINGERPRINT_INPUT
    "schema=1\n"
    "graphics_api=${GRAPHICS_API}\n"
    "disable_webmin=${BABYLON_NATIVE_DISABLE_WEBMIN}\n")

file(GLOB_RECURSE SHADER_COMPILER_FINGERPRINT_FILES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/../ShaderCompiler/InternalInclude/*"
    "${CMAKE_CURRENT_SOURCE_DIR}/../ShaderCompiler/Source/*")
list(APPEND SHADER_COMPILER_FINGERPRINT_FILES
    "${BabylonNative_SOURCE_DIR}/CMakeLists.txt"
    "${BabylonNative_SOURCE_DIR}/Core/Graphics/InternalInclude/Babylon/Graphics/BgfxShaderInfo.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../ShaderCompiler/CMakeLists.txt"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../Dependencies/CMakeLists.txt"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../Dependencies/bgfx.cmake/CMakeLists.txt")
list(SORT SHADER_COMPILER_FINGERPRINT_FILES)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${SHADER_COMPILER_FINGERPRINT_FILES})

foreach(FINGERPRINT_FILE IN LISTS SHADER_COMPILER_FINGERPRINT_FILES)
    file(SHA256 "${FINGERPRINT_FILE}" FINGERPRINT_FILE_HASH)
    file(RELATIVE_PATH FINGERPRINT_FILE_PATH "${BabylonNative_SOURCE_DIR}" "${FINGERPRINT_FILE}")
    string(APPEND SHADER_COMPILER_FINGERPRINT_INPUT
        "${FINGERPRINT_FILE_PATH}=${FINGERPRINT_FILE_HASH}\n")
endforeach()

string(SHA256 SHADER_COMPILER_FINGERPRINT "${SHADER_COMPILER_FINGERPRINT_INPUT}")
set(SHADER_CACHE_GENERATED_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/Generated")
configure_file(
    "Source/ShaderCacheFingerprint.h.in"
    "${SHADER_CACHE_GENERATED_INCLUDE_DIR}/Babylon/Plugins/ShaderCacheFingerprint.h"
    @ONLY)

add_library(ShaderCache ${SOURCES})

warnings_as_errors(ShaderCache)

target_link_libraries(ShaderCache
    PRIVATE GraphicsDeviceContext)

target_include_directories(ShaderCache
    PUBLIC "Include"
    PRIVATE "InternalInclude"
    PRIVATE "${SHADER_CACHE_GENERATED_INCLUDE_DIR}")

set_property(TARGET ShaderCache PROPERTY FOLDER Plugins)
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${SOURCES})

add_library(ShaderCacheInternal INTERFACE)
target_include_directories(ShaderCacheInternal
    INTERFACE "InternalInclude"
    INTERFACE "${SHADER_CACHE_GENERATED_INCLUDE_DIR}")
