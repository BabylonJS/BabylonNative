#include "AppRuntime.h"
#import <Foundation/NSObjCRuntime.h>

namespace Babylon
{
    void AppRuntime::DefaultUnhandledExceptionHandler(const Napi::Error& error)
    {
        NSLog(@"[Uncaught Error] %s", Napi::GetErrorString(error).data());
    }

    void AppRuntime::WriteWarning(const char* message)
    {
        NSLog(@"[Warning] %s", message);
    }

    void AppRuntime::RunPlatformTier()
    {
        RunEnvironmentTier();
    }

    void AppRuntime::Execute(Dispatchable<void()> callback)
    {
        @autoreleasepool
        {
            callback();
        }
    }
}
