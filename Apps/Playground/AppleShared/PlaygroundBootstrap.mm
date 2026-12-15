// PlaygroundBootstrap.mm — calls into Apps/Playground/Shared/PlaygroundScripts.cpp
// so the bootstrap script list stays in one place.

#import "PlaygroundBootstrap.h"

#import <Babylon/Embedding/Apple/BNRuntime.h>

#include <Babylon/Embedding/Runtime.h>
#include <Shared/PlaygroundScripts.h>

#if BABYLON_NATIVE_PLAYGROUND_MOBILE_TESTS
#include <napi/napi.h>
#include <string>
#endif

// Re-declare the internal class extension that exposes the C++ Runtime*
// from BNRuntime (implementation lives in Embedding/Apple/Source/BNRuntime.mm).
@interface BNRuntime ()
- (Babylon::Embedding::Runtime*)nativeRuntime;
@end

@implementation PlaygroundBootstrap

+ (void)loadScripts:(BNRuntime*)runtime
{
    if (runtime == nil)
    {
        return;
    }
    Playground::Initialize();
    Playground::LoadBootstrapScripts(*[runtime nativeRuntime]);
}

+ (BOOL)loadMobileTestScripts:(BNRuntime*)runtime
{
#if BABYLON_NATIVE_PLAYGROUND_MOBILE_TESTS
    NSArray<NSString*>* arguments = NSProcessInfo.processInfo.arguments;
    NSUInteger index = [arguments indexOfObject:@"--mobile-test-url"];
    if (index == NSNotFound)
    {
        return NO;
    }
    if (index + 1 >= arguments.count)
    {
        @throw [NSException exceptionWithName:NSInvalidArgumentException
                                      reason:@"--mobile-test-url requires a controller endpoint."
                                    userInfo:nil];
    }
    NSString* endpoint = arguments[index + 1];
    NSInteger port = [NSURLComponents componentsWithString:endpoint].port.integerValue;
    if (port < 1 || port > 65535 ||
        [endpoint rangeOfString:@"\\Ahttp://(?:bs-local\\.com|127\\.0\\.0\\.1):[0-9]{1,5}/device/[a-f0-9-]{36}\\z"
                        options:NSRegularExpressionSearch].location == NSNotFound)
    {
        @throw [NSException exceptionWithName:NSInvalidArgumentException
                                      reason:@"Invalid mobile test controller endpoint."
                                    userInfo:nil];
    }
    if (runtime == nil)
    {
        @throw [NSException exceptionWithName:NSInvalidArgumentException
                                      reason:@"Mobile visual tests require a runtime."
                                    userInfo:nil];
    }
    auto& nativeRuntime = *[runtime nativeRuntime];
    nativeRuntime.RunOnJsThread([endpoint = std::string{endpoint.UTF8String}](Napi::Env env) {
        env.Global().Set("__mobilePlaywrightUrl", Napi::String::New(env, endpoint));
    }, true);
    nativeRuntime.LoadScript("app:///Scripts/mobilePlaywright.js");
    return YES;
#else
    (void)runtime;
    return NO;
#endif
}

@end
