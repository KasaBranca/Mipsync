#pragma once
// Where a PS1 build's output lives and whether it is still current.
#include "Ps1Build.h"
#include <filesystem>
#include <string>

namespace MipsyncEngine::Ps1 {

/// Project entries the build neither copies nor depends on (Builds/, .git,
/// editor layout), relative to the project root.
bool ShouldSkipProjectEntry(const std::filesystem::path& relative);
/// The product name as a folder name under Builds/PS1.
std::string SanitizeProductName(std::string name);
/// templates/ps1 next to (or above) the engine, or empty.
std::filesystem::path ResolveTemplatesRoot(const std::string& engineRoot);

} // namespace MipsyncEngine::Ps1
