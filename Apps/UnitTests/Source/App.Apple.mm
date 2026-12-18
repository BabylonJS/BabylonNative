#include "App.h"
#include <Babylon/DebugTrace.h>

#import <Foundation/Foundation.h>
#import <QuartzCore/QuartzCore.h>

#include <mach-o/dyld.h>

std::filesystem::path GetExecutableDirectory()
{
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buffer(size, '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) != 0)
    {
        throw std::runtime_error{"_NSGetExecutablePath failed"};
    }
    return std::filesystem::canonical(buffer).parent_path();
}

void RestoreUnitTestDebugTrace()
{
    Babylon::DebugTrace::EnableDebugTrace(true);
    Babylon::DebugTrace::SetTraceOutput([](const char* trace) { NSLog(@"%s", trace); });
}

Babylon::Graphics::WindowT CreateEmbeddingTestWindow()
{
    CAMetalLayer* layer = [[CAMetalLayer alloc] init];
#if __has_feature(objc_arc)
    return static_cast<CA::MetalLayer*>((__bridge_retained void*)layer);
#else
    return reinterpret_cast<CA::MetalLayer*>(layer);
#endif
}

void DestroyEmbeddingTestWindow(Babylon::Graphics::WindowT window)
{
    window->release();
    [CATransaction flush];
}

bool ResizeEmbeddingTestWindow(Babylon::Graphics::WindowT window, size_t width, size_t height)
{
    window->setDrawableSize(CGSizeMake(static_cast<CGFloat>(width), static_cast<CGFloat>(height)));
    return true;
}

int main(int argc, char* argv[])
{
    RestoreUnitTestDebugTrace();

    Babylon::Graphics::Configuration config{};

#ifndef USE_NOOP_METAL_DEVICE
    config.Device = MTL::CreateSystemDefaultDevice();
    config.Width = 600;
    config.Height = 400;
#endif

    return RunTests(config, argc, argv);
}
