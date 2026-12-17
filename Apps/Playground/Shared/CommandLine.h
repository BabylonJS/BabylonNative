#pragma once

#include <optional>
#include <string>
#include <vector>

struct PlaygroundOptions
{
    bool ParseError = false;
    std::string ErrorMessage;

    bool ShowHelp = false;
    bool ListTests = false;
    bool Headless = false;
    bool BreakOnFail = false;
    bool StopOnFirstFailure = false;
    bool GenerateReferences = false;
    bool RunOnce = false;
    bool IncludeExcluded = false;

    std::optional<bool> SaveResults;
    std::optional<bool> DebugTrace;
    std::optional<std::string> PerfTrace;

    // 1-based frame index at which to call TestUtils.captureNextFrame()
    // (RenderDoc capture trigger). When set, the runner extends each test's
    // render budget so the .rdc finalizes. Requires renderdoc.dll to be
    // injected externally (e.g. via `renderdoccmd capture` or
    // `rdc capture --trigger`); bgfx auto-adopts an already-loaded DLL.
    std::optional<int> CaptureFrame;

    // Overrides the runner's per-test scene-creation and readiness timeouts,
    // and arms a native watchdog that fails the run when the runner stops
    // logging (see --test-timeout).
    std::optional<int> TestTimeoutSeconds;

    // The window's client area (the render surface) in pixels, points on
    // macOS (see --window-size). Both are set or neither is; unset, each
    // Playground keeps its own default size.
    std::optional<int> WindowWidth;
    std::optional<int> WindowHeight;

    std::vector<std::string> TestFilters;
    std::vector<int> TestIndices;

    // Positional script arguments (URLs / paths).
    std::vector<std::string> Scripts;
};

namespace CommandLine
{
    // Parses argv (argv[0] is treated as the program name and ignored).
    // On a parse error, returns an options struct with ParseError == true
    // and ErrorMessage populated.
    PlaygroundOptions Parse(int argc, const char* const* argv);

    // Returns usage / help text. argv0 may be nullptr.
    std::string Usage(const char* argv0);

    // Prints usage / help text to stdout. argv0 may be nullptr.
    void PrintUsage(const char* argv0);
}
