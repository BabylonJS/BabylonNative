#pragma once

#include <Babylon/Embedding/View.h>

#include <jni.h>

namespace Babylon::Embedding::Android
{
    // View handles own an Android window wrapper, not a raw View.
    // Returns nullptr if handle is 0.
    View* ViewFromHandle(jlong handle);
}
