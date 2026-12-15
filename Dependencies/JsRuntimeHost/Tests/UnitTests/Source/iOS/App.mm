#include "../App.h"
#include "Babylon/DebugTrace.h"
#include <cstdio>
#include <cstdlib>
#include <iostream>
#import <Foundation/Foundation.h>

namespace
{
    NSString* const ResultFileName = @"test-result.txt";

    bool WriteResult(NSString* result)
    {
        NSURL* cachesDirectory = [[[NSFileManager defaultManager] URLsForDirectory:NSCachesDirectory
                                                                         inDomains:NSUserDomainMask] firstObject];
        if (cachesDirectory == nil)
        {
            std::cerr << "Failed to locate the test result cache directory" << std::endl;
            return false;
        }

        NSURL* resultURL = [cachesDirectory URLByAppendingPathComponent:ResultFileName];
        if (resultURL == nil)
        {
            std::cerr << "Failed to create the test result URL" << std::endl;
            return false;
        }

        NSError* error{};
        if (![result writeToURL:resultURL atomically:YES encoding:NSUTF8StringEncoding error:&error])
        {
            const char* errorDescription = error == nil ? nullptr : error.localizedDescription.UTF8String;
            std::cerr << "Failed to write test result: "
                      << (errorDescription == nullptr ? "unknown error" : errorDescription) << std::endl;
            std::cerr.flush();
            return false;
        }

        return true;
    }
}

int main()
{
    @autoreleasepool
    {
        Babylon::DebugTrace::EnableDebugTrace(true);
        Babylon::DebugTrace::SetTraceOutput([](const char* trace) { NSLog(@"%s", trace); });

        if (!WriteResult(@"running\n"))
        {
            return EXIT_FAILURE;
        }

        int exitCode = RunTests();

        std::cout.flush();
        std::cerr.flush();
        std::fflush(nullptr);

        NSString* result = [NSString stringWithFormat:@"%d\n", exitCode];
        if (!WriteResult(result))
        {
            return EXIT_FAILURE;
        }

        return exitCode;
    }
}
