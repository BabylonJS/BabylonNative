// gtest.h included here and in App.h because of a preprocessor conflict
#include <gtest/gtest.h>
#define XK_MISCELLANY
#define XK_LATIN1
#include <X11/Xlib.h> // will include X11 which #defines None... Don't mess with order of includes.
#include <X11/Xutil.h>
#undef None
#include "App.h"
#include <Babylon/DebugTrace.h>

namespace
{
    constexpr const char* applicationName = "Babylon Native Unit Tests";
    constexpr const int width = 640;
    constexpr const int height = 480;
    constexpr const char* wmDeleteWindowName = "WM_DELETE_WINDOW";
    Display* g_display{};
}

std::filesystem::path GetExecutableDirectory()
{
    return std::filesystem::canonical("/proc/self/exe").parent_path();
}

void RestoreUnitTestDebugTrace()
{
    Babylon::DebugTrace::EnableDebugTrace(true);
    Babylon::DebugTrace::SetTraceOutput([](const char* trace) { printf("%s\n", trace); fflush(stdout); });
}

Babylon::Graphics::WindowT CreateEmbeddingTestWindow()
{
    if (g_display == nullptr)
    {
        throw std::runtime_error{"X11 display is unavailable."};
    }

    const auto window = XCreateSimpleWindow(
        g_display,
        DefaultRootWindow(g_display),
        0,
        0,
        1,
        1,
        0,
        0,
        0);
    XMapWindow(g_display, window);
    XSync(g_display, False);
    return window;
}

void DestroyEmbeddingTestWindow(Babylon::Graphics::WindowT window)
{
    if (g_display != nullptr && window != 0)
    {
        XDestroyWindow(g_display, window);
        XSync(g_display, False);
    }
}

bool ResizeEmbeddingTestWindow(Babylon::Graphics::WindowT window, size_t clientWidth, size_t clientHeight)
{
    if (g_display == nullptr)
    {
        return false;
    }

    XResizeWindow(g_display, window, static_cast<unsigned int>(clientWidth), static_cast<unsigned int>(clientHeight));
    XSync(g_display, False);
    return true;
}

int main(int argc, char* argv[])
{
    XInitThreads();
    Display* display = XOpenDisplay(NULL);
    g_display = display;
    int32_t screen = DefaultScreen(display);
    int32_t depth = DefaultDepth(display, screen);
    Visual* visual = DefaultVisual(display, screen);
    Window root = RootWindow(display, screen);

    XSetWindowAttributes windowAttrs;
    windowAttrs.background_pixel = 0;
    windowAttrs.background_pixmap = 0;
    windowAttrs.border_pixel = 0;
    windowAttrs.event_mask = 0;

    Window window = XCreateWindow(display, root, 0, 0, width, height, 0, depth, InputOutput, visual, CWBorderPixel | CWEventMask, &windowAttrs);
    // Clear window to black.
    XSetWindowAttributes attr;
    memset(&attr, 0, sizeof(attr));
    XChangeWindowAttributes(display, window, CWBackPixel, &attr);

    Atom wmDeleteWindow;
    XInternAtoms(display, (char**)&wmDeleteWindowName, 1, False, &wmDeleteWindow);
    XSetWMProtocols(display, window, &wmDeleteWindow, 1);

    XMapWindow(display, window);
    XStoreName(display, window, applicationName);

    Babylon::Graphics::Configuration config{};
    config.Window = window;
    config.Width = static_cast<size_t>(width);
    config.Height = static_cast<size_t>(height);

    RestoreUnitTestDebugTrace();

    int ret = RunTests(config, argc, argv);
    XCloseDisplay(display);
    g_display = nullptr;
    return ret;
}