// Where a PS1 build reads from and writes to (Ps1BuildStatus.h).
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

} // namespace MipsyncEngine::Ps1
