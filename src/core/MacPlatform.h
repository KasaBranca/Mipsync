#pragma once
#ifdef __APPLE__
#include <filesystem>
#include <string>

namespace MipsyncEngine::MacPlatform {
/// Native "open file" panel; UTF-8 path, or empty when cancelled. Choosing an
/// application bundle returns the executable inside it.
std::string OpenFileDialog();
void SetDockIcon(const std::filesystem::path& image);
} // namespace MipsyncEngine::MacPlatform
#endif
