#include "FontAtlasCache.h"

#include "../assets/AssetManager.h"
#include "../core/Log.h"
#include "../renderer/Texture.h"
#include "../scene/Scene.h"
#include <chrono>
#include <filesystem>
#include <unordered_map>

namespace MipsyncEngine {

namespace {

struct CacheEntry {
    std::string key;
    FontRenderData data;
    std::chrono::steady_clock::time_point checked{};
    bool valid = false;
};

std::unordered_map<std::string, CacheEntry>& Cache() {
    static std::unordered_map<std::string, CacheEntry> cache;
    return cache;
}

std::string FileStamp(const std::string& absolutePath) {
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(PathUtf8::FromString(absolutePath), ec);
    return ec ? std::string("-") : std::to_string(static_cast<long long>(time.time_since_epoch().count()));
}

} // namespace

const FontRenderData* GetFontRenderData(const std::string& projectRelPath, const std::string& usedText) {
    if (projectRelPath.empty())
        return nullptr;
    CacheEntry& entry = Cache()[projectRelPath];
    const auto now = std::chrono::steady_clock::now();
    // Settings and file stamps are read at most twice a second.
    if (!entry.valid || now - entry.checked > std::chrono::milliseconds(500) ||
        (entry.data.settings.charset == FontCharset::UsedText &&
         entry.key.find(usedText) == std::string::npos)) {
        const std::string absolute = AssetManager::Get().ToAbsolute(projectRelPath);
        const FontImportSettings settings = LoadFontImportSettings(absolute);
        const std::string key = settings.CacheKey() + "|" + FileStamp(absolute) + "|" +
                                (settings.charset == FontCharset::UsedText ? usedText : std::string{});
        entry.checked = now;
        if (!entry.valid || key != entry.key) {
            entry.key = key;
            entry.valid = true;
            entry.data = FontRenderData{};
            entry.data.settings = settings;
            if (!BakeFont(absolute, settings, FontCodepoints(settings, usedText), entry.data.font,
                          entry.data.error)) {
                MIPSYNC_WARN("Font '{}': {}", projectRelPath, entry.data.error);
            }
            TextureParams params;
            params.nearestFilter = true;
            params.clampToEdge = true;
            params.maxSize = kFontAtlasSize;
            params.flipVerticallyOnLoad = false;
            for (const auto& page : entry.data.font.pages) {
                std::vector<unsigned char> rgba(page.size() * 4, 255);
                for (size_t i = 0; i < page.size(); ++i)
                    rgba[i * 4 + 3] = page[i] == 1 ? 255 : (page[i] == 2 ? 128 : 0);
                entry.data.pages.push_back(
                    std::make_shared<Texture>(kFontAtlasSize, kFontAtlasSize, rgba.data(), 4, params));
            }
        }
    }
    return entry.data.error.empty() ? &entry.data : nullptr;
}

void InvalidateFontRenderData(const std::string& projectRelPath) {
    Cache().erase(projectRelPath);
}

std::string CollectFontUsedText(Scene& scene, const std::string& projectRelPath) {
    std::string text;
    for (const auto& entity : scene.GetEntities()) {
        const auto* uiText = entity->GetComponent<UITextComponent>();
        if (uiText && uiText->fontPath == projectRelPath) {
            text += uiText->text;
            text += '\n';
        }
    }
    return text;
}

} // namespace MipsyncEngine
