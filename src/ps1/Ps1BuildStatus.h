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
/// A fingerprint of everything a build reads: the project files (by content),
/// the engine's PS1 templates and the engine version.
std::string ComputeBuildStamp(const Ps1BuildRequest& request);
/// Records the inputs of a successful build next to its output.
void WriteBuildStamp(const std::filesystem::path& outDir, const std::string& stamp);

} // namespace MipsyncEngine::Ps1
