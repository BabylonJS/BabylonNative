#pragma once

#include <stdint.h>

// The configuration of the V8 packages used on Windows and Android, unless the build gives V8's own (see
// NAPI_V8_CONFIG_FROM_BUILD in Core/Node-API/CMakeLists.txt).
#if INTPTR_MAX == INT64_MAX && !defined(NAPI_V8_CONFIG_FROM_BUILD)
#ifndef V8_COMPRESS_POINTERS
#define V8_COMPRESS_POINTERS 1
#endif
#ifndef V8_31BIT_SMIS_ON_64BIT_ARCH
#define V8_31BIT_SMIS_ON_64BIT_ARCH 1
#endif
#if !defined(ANDROID) && !defined(V8_ENABLE_SANDBOX)
#define V8_ENABLE_SANDBOX 1
#endif
#endif

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4100 4267 4127)
#endif

#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-parameter"
#endif

#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
#endif

#include <v8.h>
#include <v8-inspector.h>
#include <libplatform/libplatform.h>

#ifdef _MSC_VER
#pragma warning(pop)
#endif

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif

#ifdef __clang__
#pragma clang diagnostic pop
#endif