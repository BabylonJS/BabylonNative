#pragma once

#include <Babylon/Graphics/Device.h>

#include <filesystem>

int RunTests(const Babylon::Graphics::Configuration& config, int argc, char* argv[]);

std::filesystem::path GetExecutableDirectory();
void RestoreUnitTestDebugTrace();

Babylon::Graphics::WindowT CreateEmbeddingTestWindow();
void DestroyEmbeddingTestWindow(Babylon::Graphics::WindowT window);
bool ResizeEmbeddingTestWindow(Babylon::Graphics::WindowT window, size_t width, size_t height);

#ifdef _WIN32
bool ResizeWindowClientArea(Babylon::Graphics::WindowT window, size_t width, size_t height);
#endif
