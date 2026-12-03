#include "Ps1EditorPrefs.h"
#include "../assets/AssetManager.h"
#include "../core/RuntimePaths.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace MipsyncEngine::Ps1 {
namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

fs::path EditorPrefsPath() {
#ifdef _WIN32
    if (const char* appdata = std::getenv("APPDATA")) {
        return fs::path(appdata) / "MipsyncEngine" / "editor.json";
    }
#elif defined(__APPLE__)
    return GetEngineSettingsDirectory() / "editor.json";
#endif
    return fs::current_path() / ".mipsync" / "editor.json";
}

} // namespace

bool LoadEditorPrefs(EditorPrefs& out, std::string& outError) {
    out = {};
    try {
        const fs::path path = EditorPrefsPath();
        if (!fs::is_regular_file(path))
            return true;
        std::ifstream in(path);
        if (!in.is_open()) {
            outError = "cannot open editor prefs: " + PathUtf8::ToString(path);
            return false;
        }
        json j;
        in >> j;
        if (j.contains("ps1") && j["ps1"].is_object()) {
            const json& p = j["ps1"];
            out.emulatorPath = p.value("emulatorPath", std::string{});
            out.biosPath = p.value("biosPath", std::string{});
            out.extraArgs = p.value("extraArgs", std::string{});
        }
        return true;
    } catch (const std::exception& ex) {
        outError = ex.what();
        return false;
    }
}

bool SaveEditorPrefs(const EditorPrefs& prefs, std::string& outError) {
    try {
        const fs::path path = EditorPrefsPath();
        if (path.has_parent_path())
            fs::create_directories(path.parent_path());

        json j;
        j["ps1"]["emulatorPath"] = prefs.emulatorPath;
        j["ps1"]["biosPath"] = prefs.biosPath;
        j["ps1"]["extraArgs"] = prefs.extraArgs;

        std::ofstream out(path);
        if (!out.is_open()) {
            outError = "cannot write editor prefs: " + PathUtf8::ToString(path);
            return false;
        }
        out << j.dump(2);
        return true;
    } catch (const std::exception& ex) {
        outError = ex.what();
        return false;
    }
}

namespace {

fs::path ExecutableDir() {
#ifdef _WIN32
    wchar_t buf[MAX_PATH * 2] = {};
    const DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (n == 0)
        return {};
    return fs::path(buf).parent_path();
#else
    return GetExeDirectory();
#endif
}

} // namespace

std::string FindBundledEmulator() {
    std::error_code ec;
    const fs::path exeDir = ExecutableDir();
    if (exeDir.empty())
        return {};
    const fs::path emulatorDir = exeDir / "ps1_runtime" / "emulator";
#ifdef __APPLE__
    const fs::path bundled = emulatorDir / "PCSX-Redux.app" / "Contents" / "MacOS" / "PCSX-Redux";
#else
    const fs::path bundled = emulatorDir / (std::string("pcsx-redux") + kExecutableSuffix);
#endif
    if (fs::is_regular_file(bundled, ec))
        return PathUtf8::ToString(bundled);
    return {};
}

std::string FindBundledOpenBios() {
    std::error_code ec;
    const fs::path exeDir = ExecutableDir();
    if (exeDir.empty())
        return {};
    const fs::path bundled = exeDir / "ps1_runtime" / "bios" / "openbios.bin";
    if (fs::is_regular_file(bundled, ec))
        return PathUtf8::ToString(bundled);
    return {};
}

std::string ResolveEmulatorPath(const EditorPrefs& prefs) {
    const auto resolve = [](const std::string& value) -> std::string {
        if (value.empty())
            return {};
        std::error_code ec;
        fs::path path = PathUtf8::FromString(value);
#ifdef __APPLE__
        if (path.extension() == ".app") {
            const fs::path contents = path / "Contents" / "MacOS";
            path = contents / path.stem();
        }
#endif
        return fs::is_regular_file(path, ec) ? PathUtf8::ToString(path) : std::string{};
    };

    if (auto emulator = resolve(prefs.emulatorPath); !emulator.empty())
        return emulator;

    if (const char* env = std::getenv("MIPSYNC_PS1_EMULATOR")) {
        if (auto emulator = resolve(env); !emulator.empty())
            return emulator;
    }

    if (auto bundled = FindBundledEmulator(); !bundled.empty())
        return bundled;

#ifdef _WIN32
    const wchar_t* candidates[] = {
        L"DuckStation.exe",
        L"duckstation-qt-x64-Release.exe",
        L"duckstation-qt-x64-ReleaseLTCG.exe",
    };
    const wchar_t* roots[] = {
        L"C:\\Program Files\\DuckStation",
        L"C:\\Program Files (x86)\\DuckStation",
    };
    for (const wchar_t* root : roots) {
        for (const wchar_t* name : candidates) {
            const fs::path p = fs::path(root) / name;
            std::error_code ec;
            if (fs::is_regular_file(p, ec))
                return PathUtf8::ToString(p);
        }
    }
#elif defined(__APPLE__)
    for (const char* app : {"/Applications/PCSX-Redux.app/Contents/MacOS/PCSX-Redux",
                            "/Applications/DuckStation.app/Contents/MacOS/DuckStation"}) {
        if (auto emulator = resolve(app); !emulator.empty())
            return emulator;
    }
#endif

    return {};
}

} // namespace MipsyncEngine::Ps1
