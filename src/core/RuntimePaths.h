#pragma once

#include <filesystem>
#include <string>

namespace MipsyncEngine {

/// Desktop host naming shared by player builds and editor labels.
#if defined(_WIN32)
inline constexpr const char* kExecutableSuffix = ".exe";
inline constexpr const char* kHostPlatformName = "Windows";
inline constexpr const char* kFileManagerName = "Explorer";
#elif defined(__APPLE__)
inline constexpr const char* kExecutableSuffix = "";
inline constexpr const char* kHostPlatformName = "macOS";
inline constexpr const char* kFileManagerName = "Finder";
#else
inline constexpr const char* kExecutableSuffix = "";
inline constexpr const char* kHostPlatformName = "Linux";
inline constexpr const char* kFileManagerName = "File Manager";
#endif

/// Full path to the running executable.
std::filesystem::path GetExecutablePath();

/// Directory containing the running executable.
std::filesystem::path GetExeDirectory();

/// ``<exeStem>_Data`` next to the exe when ``boot.json`` exists (Unity-style player build).
std::filesystem::path DetectPlayerDataDirectory();

/// Engine fonts/icons: ``<exe>/resources`` or ``<Product>_Data/Resources``.
std::filesystem::path GetBundledResourcesDirectory();

/// Persistent engine-wide settings directory that survives version upgrades.
/// Windows: ``%APPDATA%\MipsyncEngine``  (creates it if needed).
/// macOS: ``~/.config/nostalty``, the directory the Hub already uses.
std::filesystem::path GetEngineSettingsDirectory();

} // namespace MipsyncEngine
