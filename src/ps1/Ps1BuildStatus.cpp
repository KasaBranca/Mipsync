// The PS1 build's output location and its up-to-date check (Ps1BuildStatus.h,
// FindUpToDateBuild in Ps1Build.h).
#include "Ps1BuildStatus.h"
#include "../assets/AssetManager.h"
#include <algorithm>

namespace MipsyncEngine::Ps1 {
namespace fs = std::filesystem;

bool ShouldSkipProjectEntry(const fs::path& relative) {
    const std::string rel = PathUtf8::ToString(relative);
    if (rel.empty())
        return false;
    if (rel == "Builds" || rel.rfind("Builds/", 0) == 0 || rel.rfind("Builds\\", 0) == 0)
        return true;
    if (rel == ".git" || rel.rfind(".git/", 0) == 0 || rel.rfind(".git\\", 0) == 0)
        return true;
    if (rel == ".nostalty" || rel.rfind(".nostalty/", 0) == 0 ||
        rel.rfind(".nostalty\\", 0) == 0)
        return true;
    if (rel == "editor_layout.ini")
        return true;
    return false;
}

std::string SanitizeProductName(std::string name) {
    if (name.empty())
        name = "Game";
    for (char& c : name) {
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' ||
            c == '>' || c == '|')
            c = '_';
    }
    return name;
}

fs::path ResolveTemplatesRoot(const std::string& engineRoot) {
    const fs::path engine = PathUtf8::FromString(engineRoot);
    const fs::path candidates[] = {
        engine / "templates" / "ps1",
        engine.parent_path() / "templates" / "ps1",
        engine.parent_path().parent_path() / "templates" / "ps1",
        fs::current_path() / "templates" / "ps1",
    };
    for (const fs::path& c : candidates) {
        std::error_code ec;
        if (fs::is_directory(c / "starter", ec))
            return c;
    }
    return {};
}

namespace {

// True when a file under root (filtered by skip) is newer than stamp.
template <typename Skip>
bool AnyFileNewer(const fs::path& root, fs::file_time_type stamp, Skip skip) {
    std::error_code ec;
    if (!fs::is_directory(root, ec))
        return false;
    for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const fs::path relative = it->path().lexically_relative(root);
        if (skip(relative)) {
            if (it->is_directory(ec))
                it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(ec))
            continue;
        const auto time = it->last_write_time(ec);
        if (!ec && time > stamp)
            return true;
    }
    return false;
}

} // namespace

bool FindUpToDateBuild(const Ps1BuildRequest& request, Ps1BuildResult& outResult) {
    const fs::path projectRoot = PathUtf8::FromString(request.projectPath);
    const fs::path outDir = projectRoot / "Builds" / "PS1" /
                            SanitizeProductName(request.settings.productName) / "out";
    const fs::path exe = outDir / "PSX.EXE";
    const fs::path cue = outDir / "game.cue";
    std::error_code ec;
    if (!fs::is_regular_file(exe, ec) || !fs::is_regular_file(cue, ec))
        return false;
    const auto stamp = std::min(fs::last_write_time(exe, ec), fs::last_write_time(cue, ec));
    if (ec)
        return false;

    const auto skipProject = [](const fs::path& relative) {
        if (ShouldSkipProjectEntry(relative))
            return true;
        const std::string name = PathUtf8::ToString(relative.filename());
        // Written by the editor and the game, not read by the build.
        return name == ".DS_Store" || (relative.has_extension() && relative.extension() == ".log");
    };
    if (AnyFileNewer(projectRoot, stamp, skipProject))
        return false;
    const fs::path engineDir = request.engineRoot.empty() ? fs::current_path()
                                                          : PathUtf8::FromString(request.engineRoot);
    const fs::path templates = ResolveTemplatesRoot(PathUtf8::ToString(engineDir));
    if (!templates.empty() && AnyFileNewer(templates, stamp, [](const fs::path&) { return false; }))
        return false;
    for (const char* name : {"MipsyncEngine", "MipsyncEngine.exe"}) {
        const fs::path engine = engineDir / name;
        if (fs::is_regular_file(engine, ec) && fs::last_write_time(engine, ec) > stamp)
            return false;
    }

    outResult = {};
    outResult.success = true;
    outResult.outputDirectory = PathUtf8::ToString(outDir.parent_path());
    outResult.psxExePath = PathUtf8::ToString(exe);
    outResult.discCuePath = PathUtf8::ToString(cue);
    outResult.message = "PS1 build is up to date: " + outResult.psxExePath;
    return true;
}

} // namespace MipsyncEngine::Ps1
