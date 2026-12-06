#pragma once

// X.h defines Window without Xlib.h's True, False, Bool and Status macros, which break headers
// included after this one, such as V8's. Code that calls Xlib includes it itself.
#include <X11/X.h>
#undef None

namespace Babylon::Graphics
{
    using WindowT = Window;
}
