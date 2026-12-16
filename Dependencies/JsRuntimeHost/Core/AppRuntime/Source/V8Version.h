#pragma once

#include <v8-version.h>

// Android uses V8 11.0 and Windows 11.9; on Linux the system's or the embedder's V8 can be newer, and its platform
// API changed in 12.2, 12.4, 12.6, 12.9 and 13.0 (see V8Platform.h and V8ForegroundTaskRunner.h).
#define JSRH_V8_AT_LEAST(major, minor) \
    (V8_MAJOR_VERSION > (major) || (V8_MAJOR_VERSION == (major) && V8_MINOR_VERSION >= (minor)))
