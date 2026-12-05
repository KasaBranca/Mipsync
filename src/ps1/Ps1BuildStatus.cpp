// The PS1 build's output location and its up-to-date check (Ps1BuildStatus.h,
// FindUpToDateBuild in Ps1Build.h).
#include "Ps1BuildStatus.h"
#include "../assets/AssetManager.h"
#if __has_include("EngineVersion.h")
#include "EngineVersion.h"
#endif
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <vector>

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

constexpr const char* kStampFile = ".mipsync-build";

// FNV-1a, 64-bit: a fingerprint of the build inputs, not a security hash.
struct Fingerprint {
    uint64_t value = 1469598103934665603ull;
    void Add(const void* data, size_t size) {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < size; ++i) {
            value ^= bytes[i];
            value *= 1099511628211ull;
        }
    }
    void Add(const std::string& text) {
        Add(text.data(), text.size());
        Add("\0", 1);
    }
};

// Every file under root, by relative path and content, in a fixed order.
template <typename Skip>
void AddTree(Fingerprint& print, const fs::path& root, Skip skip) {
    std::error_code ec;
    if (!fs::is_directory(root, ec))
        return;
    std::vector<std::pair<std::string, fs::path>> files;
    for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const fs::path relative = it->path().lexically_relative(root);
        if (skip(relative)) {
            if (it->is_directory(ec))
                it.disable_recursion_pending();
            continue;
        }
        if (it->is_regular_file(ec))
            files.emplace_back(relative.generic_string(), it->path());
    }
    std::sort(files.begin(), files.end());
    std::vector<char> buffer(1 << 16);
    for (const auto& [name, path] : files) {
        print.Add(name);
        std::ifstream in(path, std::ios::binary);
        while (in) {
            in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            print.Add(buffer.data(), static_cast<size_t>(in.gcount()));
        }
        print.Add("\0", 1);
    }
}

bool SkipNonInput(const fs::path& relative) {
    if (ShouldSkipProjectEntry(relative))
        return true;
    const std::string name = relative.filename().string();
    // Written by the editor, the OS and the game, not read by the build.
    return name == ".DS_Store" || relative.extension() == ".log";
}

fs::path OutputDirectory(const Ps1BuildRequest& request) {
    return PathUtf8::FromString(request.projectPath) / "Builds" / "PS1" /
           SanitizeProductName(request.settings.productName) / "out";
}

} // namespace

std::string ComputeBuildStamp(const Ps1BuildRequest& request) {
    Fingerprint print;
#ifdef MIPSYNC_ENGINE_VERSION
    print.Add(std::string(MIPSYNC_ENGINE_VERSION));
#endif
    print.Add(request.settings.productName);
    for (const std::string& scene : request.settings.scenesInBuild)
        print.Add(scene);
    AddTree(print, PathUtf8::FromString(request.projectPath), SkipNonInput);
    const fs::path engineDir = request.engineRoot.empty() ? fs::current_path()
                                                          : PathUtf8::FromString(request.engineRoot);
    const fs::path templates = ResolveTemplatesRoot(PathUtf8::ToString(engineDir));
    if (!templates.empty())
        AddTree(print, templates, [](const fs::path& relative) { return relative.filename() == ".DS_Store"; });
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(print.value));
    return text;
}

void WriteBuildStamp(const fs::path& outDir, const std::string& stamp) {
    std::ofstream(outDir / kStampFile, std::ios::binary) << stamp;
}

bool FindUpToDateBuild(const Ps1BuildRequest& request, Ps1BuildResult& outResult) {
    const fs::path outDir = OutputDirectory(request);
    const fs::path exe = outDir / "PSX.EXE";
    const fs::path cue = outDir / "game.cue";
    std::error_code ec;
    if (!fs::is_regular_file(exe, ec) || !fs::is_regular_file(cue, ec))
        return false;
    // Same inputs as the build that produced this output: same content, not
    // newer files, so re-saving or reinstalling unchanged files keeps it.
    std::ifstream in(outDir / kStampFile, std::ios::binary);
    std::string stored;
    if (!in || !std::getline(in, stored) || stored != ComputeBuildStamp(request))
        return false;

    outResult = {};
    outResult.success = true;
    outResult.outputDirectory = PathUtf8::ToString(outDir.parent_path());
    outResult.psxExePath = PathUtf8::ToString(exe);
    outResult.discCuePath = PathUtf8::ToString(cue);
    outResult.message = "PS1 build is up to date: " + outResult.psxExePath;
    return true;
}

} // namespace MipsyncEngine::Ps1
