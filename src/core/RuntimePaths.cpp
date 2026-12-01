#include "RuntimePaths.h"
#include "../assets/AssetManager.h"
#include <filesystem>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <cstdlib>
#include <mach-o/dyld.h>
#endif

namespace MipsyncEngine {

std::filesystem::path GetExecutablePath() {
#ifdef _WIN32
    wchar_t modulePath[32768]{};
    if (GetModuleFileNameW(nullptr, modulePath, 32768) > 0)
        return std::filesystem::path(modulePath);
#elif defined(__APPLE__)
    char modulePath[4096]{};
    uint32_t length = sizeof(modulePath);
    if (_NSGetExecutablePath(modulePath, &length) == 0)
        return std::filesystem::canonical(modulePath);
#endif
    return std::filesystem::current_path() / "MipsyncEngine.exe";
}

std::filesystem::path GetExeDirectory() {
    return GetExecutablePath().parent_path();
}

std::filesystem::path DetectPlayerDataDirectory() {
    const std::filesystem::path exePath = GetExecutablePath();
    // Without an ".exe" suffix, a dot belongs to the product name.
    const std::filesystem::path product =
        *kExecutableSuffix ? exePath.stem() : exePath.filename();
    const std::filesystem::path dataDir =
        exePath.parent_path() / (product.wstring() + L"_Data");
    std::error_code ec;
    if ((std::filesystem::is_regular_file(dataDir / "boot.json", ec) || std::filesystem::is_regular_file(dataDir / "game.mpak", ec)))
        return dataDir;
    return {};
}

std::filesystem::path GetBundledResourcesDirectory() {
    if (const std::filesystem::path dataDir = DetectPlayerDataDirectory(); !dataDir.empty()) {
        const std::filesystem::path inData = dataDir / "Resources";
        std::error_code ec;
        if (std::filesystem::is_directory(inData, ec))
            return inData;
    }

    const std::filesystem::path nextToExe = GetExeDirectory() / "resources";
    std::error_code ec;
    if (std::filesystem::is_directory(nextToExe, ec))
        return nextToExe;

    return GetExeDirectory() / "resources";
}

std::filesystem::path GetEngineSettingsDirectory() {
#ifdef _WIN32
    wchar_t appDataPath[32768]{};
    if (GetEnvironmentVariableW(L"APPDATA", appDataPath, 32768) > 0) {
        const std::filesystem::path dir =
            std::filesystem::path(appDataPath) / L"MipsyncEngine";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        return dir;
    }
#elif defined(__APPLE__)
    if (const char* home = std::getenv("HOME")) {
        const std::filesystem::path dir = std::filesystem::path(home) / ".config" / "nostalty";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        return dir;
    }
#endif
    // Fallback: directory next to the executable
    const std::filesystem::path dir = GetExeDirectory() / "engine_settings";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

} // namespace MipsyncEngine
