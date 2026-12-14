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
        NSURL* documentsDirectory = [[[NSFileManager defaultManager] URLsForDirectory:NSDocumentDirectory
                                                                            inDomains:NSUserDomainMask] firstObject];
        NSURL* resultURL = [documentsDirectory URLByAppendingPathComponent:ResultFileName];
        NSError* error{};
        if (![result writeToURL:resultURL atomically:YES encoding:NSUTF8StringEncoding error:&error])
        {
            std::cerr << "Failed to write test result: " << error.localizedDescription.UTF8String << std::endl;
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
