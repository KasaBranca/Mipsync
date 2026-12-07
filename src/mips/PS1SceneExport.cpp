#include "PS1SceneExport.h"
#include "../scripting/CScript.h"
#include "SkinnedSurfaceReduction.h"
#include "../scene/SceneChildOrder.h"
#include "../scene/Scene.h"
#include "../core/AssetFiles.h"
#include "../audio/Ps1VagEncoder.h"
#include "PS1TextureExport.h"
#include "MipsRuntime.h"
#include "../assets/AssetManager.h"
#include "../assets/Material.h"
#include "../assets/BuiltinAssets.h"
#include "../animation/AnimatorControllerIO.h"
#include "../animation/AnimationTypes.h"
#include "../animation/SkeletalModel.h"
#include "../core/Log.h"
#include "../renderer/Mesh.h"
#include "../renderer/Texture.h"
#include <stb_image.h>
#include <stb_image_write.h>
#include <ufbx.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <functional>
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/euler_angles.hpp>
#include <glm/gtx/matrix_decompose.hpp>
#include <iomanip>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <CoreText/CoreText.h>
#endif

namespace MipsyncEngine::Mips {
namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

bool ReadVec3(const json& j, float out[3]) {
    if (!j.is_array() || j.size() < 3) return false;
    out[0] = j[0].get<float>();
    out[1] = j[1].get<float>();
    out[2] = j[2].get<float>();
    return true;
}

bool ReadVec2(const json& j, float out[2]) {
    if (!j.is_array() || j.size() < 2) return false;
    out[0] = j[0].get<float>();
    out[1] = j[1].get<float>();
    return true;
}

static float Clamp01(float v) {
    if (v < 0.0f) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}

static uint8_t ToByte01(float v) {
    const float c = Clamp01(v);
    return static_cast<uint8_t>(c * 255.0f + 0.5f);
}

static int16_t ClampI16(int v) {
    if (v < -32768) return -32768;
    if (v > 32767) return 32767;
    return static_cast<int16_t>(v);
}

static int16_t ToQ8(float value) {
    const long scaled = std::lround(static_cast<double>(value) * 256.0);
    if (scaled < -32768l) return -32768;
    if (scaled > 32767l) return 32767;
    return static_cast<int16_t>(scaled);
}

static std::string EscapeCString(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '\\': out += "\\\\"; break;
        case '"': out += "\\\""; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 32 || c >= 127) {
                char buf[5];
                std::snprintf(buf, sizeof(buf), "\\%03o", c);
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

static float Fract01(float v) {
    v -= std::floor(v);
    if (v < 0.0f) v += 1.0f;
    return v;
}

static uint8_t UvToPsxU(float u, int texSize) {
    if (texSize < 2)
        texSize = 2;
    /* Custom mesh polygons use explicit UV vertices, so their last texel is
     * width - 1. Using width samples the next packed VRAM cell at the edge and
     * is especially visible on repeated ProModeler UVs. */
    const int uv = static_cast<int>(
        Fract01(u) * static_cast<float>(texSize - 1) + 0.5f);
    return static_cast<uint8_t>(std::min(uv, 255));
}

static uint8_t UvToPsxV(float v, int texSize) {
    if (texSize < 2)
        texSize = 2;
    const int uv = static_cast<int>(
        Fract01(v) * static_cast<float>(texSize - 1) + 0.5f);
    return static_cast<uint8_t>(std::min(uv, 255));
}

static constexpr float kPs1UiLayoutWidth = 1024.0f;
static constexpr float kPs1UiLayoutHeight = 768.0f;
static constexpr int kPs1UiCjkGlyphSize = 16;
static constexpr float kPs1BakedTextureRepeats = 8.0f;
static constexpr const char* kPs1BakedTexturePrefix = "mipsynctile8://";
/// A terrain blend atlas baked at export: an absolute PNG path, never repeated.
static constexpr const char* kPs1TerrainBakePrefix = "mipsyncterrainbake://";

static bool ProModelerUvCrossesRepeatCell(const Ps1SceneExportResult& data,
                                         const std::string& meshPath,
                                         const float tiling[2],
                                         const float offset[2]) {
    for (const Ps1ProModelerMeshData& mesh : data.proModelerMeshes) {
        if (mesh.key != meshPath || mesh.uvs.size() < 2u)
            continue;
        if (mesh.bakedRepeatUvs)
            return true;
        if (mesh.tileAlignedUvs)
            return false;
        float minU = std::numeric_limits<float>::max();
        float minV = std::numeric_limits<float>::max();
        float maxU = std::numeric_limits<float>::lowest();
        float maxV = std::numeric_limits<float>::lowest();
        for (size_t i = 0; i + 1u < mesh.uvs.size(); i += 2u) {
            const float u = mesh.uvs[i] * tiling[0] + offset[0];
            const float v = mesh.uvs[i + 1u] * tiling[1] + offset[1];
            minU = std::min(minU, u);
            minV = std::min(minV, v);
            maxU = std::max(maxU, u);
            maxV = std::max(maxV, v);
        }
        const int firstU = static_cast<int>(std::floor(minU));
        const int firstV = static_cast<int>(std::floor(minV));
        const int lastU = static_cast<int>(std::floor(maxU - 1e-5f));
        const int lastV = static_cast<int>(std::floor(maxV - 1e-5f));
        return firstU != lastU || firstV != lastV;
    }
    return false;
}

static bool IsBakedRepeatMesh(const Ps1SceneExportResult& data,
                              const Ps1ExportedEntity& entity) {
    const bool authoredRepeats =
        std::abs(entity.textureTiling[0]) > 1.0001f ||
        std::abs(entity.textureTiling[1]) > 1.0001f;
    if (entity.meshKind == 2)
        // Ordinary floor repeats use full-resolution textures and runtime UV
        // boundary splits. Only very dense tiling needs the compact atlas.
        return std::abs(entity.textureTiling[0])>8.f ||
               std::abs(entity.textureTiling[1])>8.f;
    if (entity.meshKind != 4)
        return false;
    for (const Ps1ProModelerMeshData& mesh : data.proModelerMeshes)
        if (mesh.key == entity.meshPath && mesh.tileAlignedUvs)
            return false; // every face's UVs already lie within one repeat
    const bool supportsBakedRepeats =
        entity.meshPath.rfind("promodelerdata://", 0) == 0 ||
        entity.meshPath.rfind("probuilderdata://", 0) == 0 ||
        entity.meshPath.rfind("primitivemesh://", 0) == 0;
    /* ProModeler used to force every material through the eight-repeat atlas,
     * even when its authored tiling was 1 or smaller. That reduced a normal
     * 64x64 PS1 texture to a single 8x8 tile (notably doors and signs). Only
     * transforms which actually repeat need the baked wrapping workaround. */
    return supportsBakedRepeats &&
           (authoredRepeats || ProModelerUvCrossesRepeatCell(
               data, entity.meshPath, entity.textureTiling, entity.textureOffset));
}

static bool EntityUsesBakedRepeatTexture(const Ps1SceneExportResult& data,
                                         const Ps1ExportedEntity& entity) {
    if (entity.textureIndex == 0 || entity.textureIndex > data.texturePaths.size())
        return false;
    return data.texturePaths[entity.textureIndex - 1u].rfind(
        kPs1BakedTexturePrefix, 0) == 0;
}

static bool DecodeUtf8Next(const std::string& text, size_t& index, uint32_t& outCodepoint) {
    if (index >= text.size())
        return false;

    const uint8_t c0 = static_cast<uint8_t>(text[index++]);
    if (c0 < 0x80) {
        outCodepoint = c0;
        return true;
    }

    uint32_t cp = 0;
    int extra = 0;
    if ((c0 & 0xE0u) == 0xC0u) {
        cp = c0 & 0x1Fu;
        extra = 1;
    } else if ((c0 & 0xF0u) == 0xE0u) {
        cp = c0 & 0x0Fu;
        extra = 2;
    } else if ((c0 & 0xF8u) == 0xF0u) {
        cp = c0 & 0x07u;
        extra = 3;
    } else {
        outCodepoint = '?';
        return true;
    }

    if (index + static_cast<size_t>(extra) > text.size()) {
        outCodepoint = '?';
        return true;
    }

    for (int i = 0; i < extra; ++i) {
        const uint8_t cx = static_cast<uint8_t>(text[index++]);
        if ((cx & 0xC0u) != 0x80u) {
            outCodepoint = '?';
            return true;
        }
        cp = (cp << 6) | (cx & 0x3Fu);
    }

    outCodepoint = cp;
    return true;
}

static std::wstring CodepointToUtf16(uint32_t cp) {
    std::wstring out;
    if (cp <= 0xFFFFu) {
        out.push_back(static_cast<wchar_t>(cp));
    } else if (cp <= 0x10FFFFu) {
        cp -= 0x10000u;
        out.push_back(static_cast<wchar_t>(0xD800u + (cp >> 10)));
        out.push_back(static_cast<wchar_t>(0xDC00u + (cp & 0x3FFu)));
    }
    return out;
}

static bool RenderUiGlyphBitmap(uint32_t cp, std::vector<uint16_t>& rows) {
    rows.assign(kPs1UiCjkGlyphSize, 0);

#ifdef _WIN32
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = kPs1UiCjkGlyphSize;
    bmi.bmiHeader.biHeight = -kPs1UiCjkGlyphSize;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC hdc = CreateCompatibleDC(nullptr);
    if (!hdc)
        return false;
    HBITMAP bitmap = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap || !bits) {
        if (bitmap) DeleteObject(bitmap);
        DeleteDC(hdc);
        return false;
    }

    HGDIOBJ oldBitmap = SelectObject(hdc, bitmap);
    HFONT font = CreateFontW(-kPs1UiCjkGlyphSize, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             NONANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Meiryo");
    HGDIOBJ oldFont = font ? SelectObject(hdc, font) : nullptr;

    RECT rect{ 0, 0, kPs1UiCjkGlyphSize, kPs1UiCjkGlyphSize };
    HBRUSH black = CreateSolidBrush(RGB(0, 0, 0));
    FillRect(hdc, &rect, black);
    DeleteObject(black);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 255));
    const std::wstring text = CodepointToUtf16(cp);
    if (!text.empty()) {
        DrawTextW(hdc, text.c_str(), static_cast<int>(text.size()), &rect,
                  DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOCLIP);
    }
    GdiFlush();

    const uint32_t* px = static_cast<const uint32_t*>(bits);
    for (int y = 0; y < kPs1UiCjkGlyphSize; ++y) {
        uint16_t row = 0;
        for (int x = 0; x < kPs1UiCjkGlyphSize; ++x) {
            const uint32_t p = px[y * kPs1UiCjkGlyphSize + x];
            const uint8_t b = static_cast<uint8_t>(p & 0xFFu);
            const uint8_t g = static_cast<uint8_t>((p >> 8) & 0xFFu);
            const uint8_t r = static_cast<uint8_t>((p >> 16) & 0xFFu);
            if (static_cast<int>(r) + static_cast<int>(g) + static_cast<int>(b) > 96)
                row |= static_cast<uint16_t>(1u << (kPs1UiCjkGlyphSize - 1 - x));
        }
        rows[y] = row;
    }

    if (oldFont) SelectObject(hdc, oldFont);
    if (font) DeleteObject(font);
    SelectObject(hdc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(hdc);
    return true;
#elif defined(__APPLE__)
    UniChar text[2];
    const CFIndex length = CFStringGetSurrogatePairForLongCharacter(cp, text) ? 2 : 1;
    if (length == 1) text[0] = static_cast<UniChar>(cp);
    CFStringRef string = CFStringCreateWithCharacters(nullptr, text, length);
    CTFontRef base = CTFontCreateWithName(CFSTR("HiraginoSans-W3"), kPs1UiCjkGlyphSize, nullptr);
    CTFontRef font = CTFontCreateForString(base, string, CFRangeMake(0, length));
    const void* keys[] = {kCTFontAttributeName, kCTForegroundColorFromContextAttributeName};
    const void* values[] = {font, kCFBooleanTrue};
    CFDictionaryRef attributes = CFDictionaryCreate(nullptr, keys, values, 2,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFAttributedStringRef styled = CFAttributedStringCreate(nullptr, string, attributes);
    CTLineRef line = CTLineCreateWithAttributedString(styled);

    uint8_t pixels[kPs1UiCjkGlyphSize * kPs1UiCjkGlyphSize]{};
    CGColorSpaceRef gray = CGColorSpaceCreateDeviceGray();
    CGContextRef context = CGBitmapContextCreate(pixels, kPs1UiCjkGlyphSize, kPs1UiCjkGlyphSize, 8,
                                                 kPs1UiCjkGlyphSize, gray, kCGImageAlphaNone);
    CGContextSetShouldAntialias(context, false);
    CGContextSetGrayFillColor(context, 1.0, 1.0);
    CGFloat ascent = 0.0, descent = 0.0;
    const double width = CTLineGetTypographicBounds(line, &ascent, &descent, nullptr);
    CGContextSetTextPosition(context, std::round((kPs1UiCjkGlyphSize - width) * 0.5),
                             std::round((kPs1UiCjkGlyphSize - ascent - descent) * 0.5 + descent));
    CTLineDraw(line, context);
    for (int y = 0; y < kPs1UiCjkGlyphSize; ++y)
        for (int x = 0; x < kPs1UiCjkGlyphSize; ++x)
            if (pixels[y * kPs1UiCjkGlyphSize + x] > 32)
                rows[y] |= static_cast<uint16_t>(1u << (kPs1UiCjkGlyphSize - 1 - x));

    CGContextRelease(context);
    CGColorSpaceRelease(gray);
    for (CFTypeRef object : {CFTypeRef(line), CFTypeRef(styled), CFTypeRef(attributes),
                             CFTypeRef(font), CFTypeRef(base), CFTypeRef(string)})
        CFRelease(object);
    return true;
#else
    (void)cp;
    return false;
#endif
}

static uint8_t RegisterTexturePath(std::vector<std::string>& texturePaths,
                                   std::unordered_map<std::string, uint8_t>& texIndexByPath,
                                   const std::string& texPath) {
    if (texPath.empty())
        return 0;

    auto it = texIndexByPath.find(texPath);
    if (it != texIndexByPath.end())
        return it->second;

    const uint8_t idx = static_cast<uint8_t>(texturePaths.size() + 1u);
    if (idx == 0 || texturePaths.size() >= 255) {
        MIPSYNC_WARN("PS1 texture table full; skipping {}", texPath);
        return 0;
    }
    texturePaths.push_back(texPath);
    texIndexByPath[texPath] = idx;
    return idx;
}

static bool ResolvePrerenderedBackgroundPath(const fs::path& projectRoot, const fs::path& scenePath,
                                             const std::string& rawPathUtf8, std::string& outProjectRel);

static bool IsSkinnedAnimMeshKey(const std::string& key);
static bool SameSkinnedAnimSequence(const std::string& a, const std::string& b);

void ResolveEntityAppearances(const std::string& projectRoot, const fs::path& scenePath,
                              Ps1SceneExportResult& data) {
    const fs::path root = PathUtf8::FromString(projectRoot);
    std::unordered_map<std::string, uint8_t> texIndexByPath;
    const std::string requestedSceneBackground = data.backgroundImagePath;
    data.texturePaths.clear();
    data.textureMaxSizes.clear();
    auto requestTextureSize = [&](uint8_t index, int size) {
        data.textureMaxSizes.resize(data.texturePaths.size(), 64);
        if (index > 0 && index <= data.textureMaxSizes.size())
            data.textureMaxSizes[index - 1u] = std::max(data.textureMaxSizes[index - 1u], size);
    };
    data.backgroundImagePath.clear();
    data.backgroundImagePaths.clear();

    for (auto& e : data.entities) {
        std::string texPath;
        Material mat;
        if (!e.materialPath.empty()) {
            std::string err;
            const fs::path matAbs = BuiltinAssets::ResolveAssetPath(root, e.materialPath);
            if (Material::Load(PathUtf8::ToString(matAbs), mat, err)) {
                e.renderUnlit = mat.renderUnlit.value_or(e.renderUnlit);
                e.color[0] = ToByte01(mat.color.r);
                e.color[1] = ToByte01(mat.color.g);
                e.color[2] = ToByte01(mat.color.b);
                texPath = mat.texturePath;
                e.textureTiling[0] = mat.mainTextureTiling.x;
                e.textureTiling[1] = mat.mainTextureTiling.y;
                e.textureOffset[0] = mat.mainTextureOffset.x;
                e.textureOffset[1] = mat.mainTextureOffset.y;
            } else {
                MIPSYNC_WARN("PS1 material load failed '{}': {}", e.materialPath, err);
                e.color[0] = 255; e.color[1] = 0; e.color[2] = 255;
            }
        } else {
            // Read-only compatibility for scenes saved before renderers became
            // material-only. The editor migrates these bindings to .nmat files.
            texPath = e.texturePath;
        }

        /* PS1 UVs are 8-bit and cannot express an arbitrary number of wraps
         * inside one polygon. Materials which actually repeat use a texture
         * with eight repeats pre-baked into it; non-repeating ProModeler
         * materials retain the full texture cell and therefore full detail. */
        if (!texPath.empty() && IsBakedRepeatMesh(data, e))
            texPath = std::string(kPs1BakedTexturePrefix) + texPath;

        e.textureIndex = 0;
        e.textureIndex = RegisterTexturePath(data.texturePaths, texIndexByPath, texPath);
        // Legacy texture bindings have no material and keep the 64 default.
        if (!e.materialPath.empty())
            requestTextureSize(e.textureIndex, mat.ps1TextureMaxSize);
    }

    // ProModeler supports material overrides per logical face. Register those
    // textures independently; local material slots are carried through mesh
    // subdivision in vertex alpha and emitted per triangle below.
    for (auto& mesh : data.proModelerMeshes) {
        mesh.faceMaterialTextureIndices.clear();
        mesh.faceMaterialTextureIndices.reserve(mesh.faceMaterialPaths.size());
        const float identityTiling[2] = { 1.0f, 1.0f };
        const float zeroOffset[2] = { 0.0f, 0.0f };
        const bool meshUvsRepeat = ProModelerUvCrossesRepeatCell(
            data, mesh.key, identityTiling, zeroOffset);
        for (const std::string& materialPath : mesh.faceMaterialPaths) {
            if (materialPath.rfind(kPs1TerrainBakePrefix, 0) == 0) {
                // A baked terrain atlas: its own texture, at full resolution.
                mesh.faceMaterialTextureIndices.push_back(
                    RegisterTexturePath(data.texturePaths, texIndexByPath, materialPath));
                requestTextureSize(mesh.faceMaterialTextureIndices.back(), 256); // keep the page's own size
                continue;
            }
            Material material;
            std::string error;
            std::string texturePath;
            bool authoredRepeats = false;
            if (Material::Load(AssetManager::Get().ToAbsolute(materialPath), material, error)) {
                texturePath = material.texturePath;
                authoredRepeats =
                    std::abs(material.mainTextureTiling.x) > 1.0001f ||
                    std::abs(material.mainTextureTiling.y) > 1.0001f;
            } else {
                MIPSYNC_WARN("PS1 ProModeler face material load failed '{}': {}",
                             materialPath, error);
            }
            if (!texturePath.empty() && (authoredRepeats || meshUvsRepeat) && !mesh.tileAlignedUvs)
                texturePath = std::string(kPs1BakedTexturePrefix) + texturePath;
            mesh.faceMaterialTextureIndices.push_back(
                RegisterTexturePath(data.texturePaths, texIndexByPath, texturePath));
            requestTextureSize(mesh.faceMaterialTextureIndices.back(), material.ps1TextureMaxSize);
        }
    }

    for (auto& ui : data.uiElements) {
        ui.textureIndex = RegisterTexturePath(data.texturePaths, texIndexByPath,
            ui.texturePath.empty() ? std::string{} : "mipsyncui://" + ui.texturePath);
    }
    // TTF/OTF fonts: bake each with the characters its texts use, as the
    // editor does, and register the atlas pages as 4-bit textures.
    data.uiFonts.clear();
    data.indexedTexturePages.clear();
    // Texts without a font use the built-in default, baked at their size.
    auto effectivePath = [](const Ps1ExportedUiElement& ui) {
        return ui.fontPath.empty() ? std::string(BuiltinAssets::kDefaultFont) : ui.fontPath;
    };
    for (auto& ui : data.uiElements) {
        ui.fontIndex = 0;
        if (ui.kind != 2)
            continue;
        const std::string fontPath = effectivePath(ui);
        const int sizeOverride = ui.fontPath.empty() ? std::clamp(int(ui.fontSize), 8, kFontMaxSize) : 0;
        auto found = std::find_if(data.uiFonts.begin(), data.uiFonts.end(), [&](const Ps1ExportedUiFont& f) {
            return f.path == fontPath && f.sizeOverride == sizeOverride;
        });
        if (found == data.uiFonts.end()) {
            std::string usedText;
            for (const auto& other : data.uiElements)
                if (other.kind == 2 && effectivePath(other) == fontPath)
                    usedText += data.uiTextBlob.substr(other.textOffset, other.textLength) + "\n";
            const std::string abs = PathUtf8::ToString(BuiltinAssets::ResolveAssetPath(root, fontPath));
            FontImportSettings settings = LoadFontImportSettings(abs);
            if (sizeOverride > 0)
                settings.size = sizeOverride;
            Ps1ExportedUiFont font;
            font.path = fontPath;
            font.sizeOverride = sizeOverride;
            std::string error;
            if (!BakeFont(abs, settings, FontCodepoints(settings, usedText), font.font, error)) {
                MIPSYNC_WARN("PS1 UI font '{}': {}; using the PS1 pixel font", fontPath, error);
                continue;
            }
            bool full = false;
            for (size_t page = 0; page < font.font.pages.size(); ++page) {
                const std::string key = "mipsyncfont://" + fontPath + "@" + std::to_string(sizeOverride) +
                                        "#" + std::to_string(page);
                const uint8_t index = RegisterTexturePath(data.texturePaths, texIndexByPath, key);
                if (!index) { full = true; break; }
                data.indexedTexturePages[key] = font.font.pages[page];
                font.pageTextureIndices.push_back(index);
            }
            if (full || data.uiFonts.size() >= 255)
                continue;
            if (!font.font.missing.empty())
                MIPSYNC_WARN("PS1 UI font '{}': {} characters are not in the font", fontPath,
                             font.font.missing.size());
            MIPSYNC_INFO("PS1 UI font '{}': {} px, {} glyphs, {} atlas page(s)", fontPath,
                         font.font.size, font.font.glyphs.size(), font.font.pages.size());
            data.uiFonts.push_back(std::move(font));
            found = data.uiFonts.end() - 1;
        }
        ui.fontIndex = static_cast<uint8_t>(found - data.uiFonts.begin() + 1);
    }
    for (auto& group : data.uiButtonGroups) {
        group.cursorTextureIndex =
            RegisterTexturePath(data.texturePaths, texIndexByPath,
                group.cursorTexturePath.empty() ? std::string{} : "mipsyncui://" + group.cursorTexturePath);
    }

    data.backgroundTextureIndex = 0;
    for (auto& e : data.entities) {
        e.cameraBackgroundTextureIndex = 0;
        if (!e.hasCamera || e.prerenderedBackgroundPath.empty())
            continue;

        std::string resolvedBackground;
        if (!ResolvePrerenderedBackgroundPath(root, scenePath, e.prerenderedBackgroundPath,
                                              resolvedBackground)) {
            MIPSYNC_WARN("PS1 pre-rendered background not found '{}'; using draw-env clear",
                         e.prerenderedBackgroundPath);
            continue;
        }

        e.cameraBackgroundTextureIndex =
            RegisterTexturePath(data.texturePaths, texIndexByPath, resolvedBackground);
        if (std::find(data.backgroundImagePaths.begin(), data.backgroundImagePaths.end(),
                      resolvedBackground) == data.backgroundImagePaths.end()) {
            data.backgroundImagePaths.push_back(resolvedBackground);
        }
        if (data.backgroundTextureIndex == 0 &&
            data.cameraEntityIndex >= 0 &&
            static_cast<size_t>(data.cameraEntityIndex) < data.entities.size() &&
            data.entities[static_cast<size_t>(data.cameraEntityIndex)].id == e.id) {
            data.backgroundImagePath = resolvedBackground;
            data.backgroundTextureIndex = e.cameraBackgroundTextureIndex;
        }
    }

    if (data.backgroundTextureIndex == 0 && !requestedSceneBackground.empty()) {
        std::string resolvedBackground;
        if (ResolvePrerenderedBackgroundPath(root, scenePath, requestedSceneBackground,
                                             resolvedBackground)) {
            data.backgroundTextureIndex =
                RegisterTexturePath(data.texturePaths, texIndexByPath, resolvedBackground);
            if (data.backgroundTextureIndex != 0) {
                data.backgroundImagePath = resolvedBackground;
                if (std::find(data.backgroundImagePaths.begin(), data.backgroundImagePaths.end(),
                              resolvedBackground) == data.backgroundImagePaths.end()) {
                    data.backgroundImagePaths.push_back(resolvedBackground);
                }
            }
        } else {
            MIPSYNC_WARN("PS1 scene background not found '{}'; using draw-env clear",
                         requestedSceneBackground);
        }
    }
}

bool FindMeshUvTransform(const Ps1SceneExportResult& data, const std::string& meshPath,
                         float tiling[2], float offset[2], bool& outExportUvs,
                         bool* outBakedRepeats = nullptr) {
    outExportUvs = false;
    if (outBakedRepeats)
        *outBakedRepeats = false;
    tiling[0] = 1.0f;
    tiling[1] = 1.0f;
    offset[0] = 0.0f;
    offset[1] = 0.0f;
    for (const auto& e : data.entities) {
        if (e.meshKind != 4 || e.textureIndex == 0)
            continue;
        if (e.meshPath != meshPath && !SameSkinnedAnimSequence(e.meshPath, meshPath) &&
            !SameSkinnedAnimSequence(e.vertexIdleMeshPath, meshPath) &&
            !SameSkinnedAnimSequence(e.vertexWalkMeshPath, meshPath) &&
            !SameSkinnedAnimSequence(e.vertexAimMeshPath, meshPath) &&
            !SameSkinnedAnimSequence(e.vertexTriggerMeshPath, meshPath))
            continue;
        tiling[0] = e.textureTiling[0];
        tiling[1] = e.textureTiling[1];
        offset[0] = e.textureOffset[0];
        offset[1] = e.textureOffset[1];
        outExportUvs = true;
        if (outBakedRepeats)
            *outBakedRepeats = EntityUsesBakedRepeatTexture(data, e);
        return true;
    }
    for (const Ps1ProModelerMeshData& mesh : data.proModelerMeshes) {
        if (mesh.key != meshPath)
            continue;
        if (std::any_of(mesh.faceMaterialTextureIndices.begin(),
                        mesh.faceMaterialTextureIndices.end(),
                        [](uint8_t textureIndex) { return textureIndex != 0; })) {
            // Per-face material transforms were already baked into mesh UVs.
            outExportUvs = true;
            if (outBakedRepeats) {
                *outBakedRepeats = std::any_of(
                    mesh.faceMaterialTextureIndices.begin(),
                    mesh.faceMaterialTextureIndices.end(),
                    [&](uint8_t textureIndex) {
                        return textureIndex > 0 && textureIndex <= data.texturePaths.size() &&
                               (data.texturePaths[textureIndex - 1u].rfind(kPs1BakedTexturePrefix, 0) == 0 ||
                                data.texturePaths[textureIndex - 1u].rfind(kPs1TerrainBakePrefix, 0) == 0);
                    });
            }
            return true;
        }
        break;
    }
    return false;
}

/// Size of a registered texture as EmitTexturesDataC writes it (eight-repeat
/// textures included), for turning UVs into texels. False if unknown.
static bool ExportedTextureSize(const Ps1SceneExportResult& data, uint8_t textureIndex,
                                int& outWidth, int& outHeight) {
    if (textureIndex == 0 || textureIndex > data.texturePaths.size())
        return false;
    std::string path = data.texturePaths[textureIndex - 1u];
    int maxSize = textureIndex <= data.textureMaxSizes.size()
        ? std::clamp(data.textureMaxSizes[textureIndex - 1u], 64, 256) : 64;
    int repeats = 1;
    std::string absPath;
    if (path.rfind(kPs1BakedTexturePrefix, 0) == 0) {
        path.erase(0, std::char_traits<char>::length(kPs1BakedTexturePrefix));
        repeats = static_cast<int>(kPs1BakedTextureRepeats);
        maxSize /= repeats;
    }
    if (path.rfind(kPs1TerrainBakePrefix, 0) == 0)
        absPath = path.substr(std::char_traits<char>::length(kPs1TerrainBakePrefix));
    else
        absPath = AssetManager::Get().ToAbsolute(path);
    int w = 0, h = 0, comp = 0;
    const auto bytes = AssetFiles::Exists(PathUtf8::FromString(absPath))
        ? AssetFiles::Read(PathUtf8::FromString(absPath)) : AssetFiles::Bytes{};
    if (!stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &comp))
        return false;
    if (w > maxSize || h > maxSize) {
        const float scale = static_cast<float>(maxSize) / static_cast<float>(std::max(w, h));
        w = std::max(1, static_cast<int>(std::lround(static_cast<float>(w) * scale)));
        h = std::max(1, static_cast<int>(std::lround(static_cast<float>(h) * scale)));
    }
    w = (w < 2) ? 2 : ((w + 1) & ~1);
    h = (h < 2) ? 2 : ((h + 1) & ~1);
    outWidth = w * repeats;
    outHeight = h * repeats;
    return true;
}

uint8_t ProModelerFaceTextureIndex(const Ps1SceneExportResult& data,
                                   const std::string& meshPath,
                                   uint8_t localMaterialSlot) {
    if (localMaterialSlot == 0)
        return 0;
    for (const Ps1ProModelerMeshData& mesh : data.proModelerMeshes) {
        if (mesh.key != meshPath)
            continue;
        const size_t slotIndex = static_cast<size_t>(localMaterialSlot - 1u);
        return slotIndex < mesh.faceMaterialTextureIndices.size()
            ? mesh.faceMaterialTextureIndices[slotIndex] : 0;
    }
    return 0;
}

static void EulerToForwardUnity(const float eulerDeg[3], float outForward[3]) {
    // Matches TransformComponent::RotationMatrixFromEuler * (0,0,-1).
    const float pitch = eulerDeg[0] * 3.14159265f / 180.0f;
    const float yaw   = eulerDeg[1] * 3.14159265f / 180.0f;
    const float sp = std::sin(pitch);
    const float cp = std::cos(pitch);
    const float sy = std::sin(yaw);
    const float cy = std::cos(yaw);
    outForward[0] = -(cp * sy);
    outForward[1] = sp;
    outForward[2] = -(cp * cy);
}

static void Normalize3(float v[3]) {
    const float len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (len < 1e-6f) { v[0] = 0; v[1] = -1; v[2] = 0; return; }
    v[0] /= len; v[1] /= len; v[2] /= len;
}

static float Dot3(const float a[3], const float b[3]) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static void Cross3(const float a[3], const float b[3], float out[3]) {
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

int MeshKindFromJson(const json& mr, const std::string& entityName) {
    std::string prim = mr.value("primitive", std::string{"Cube"});
    if (prim == "sphere" || prim == "Sphere") return 3;
    if (prim == "plane" || prim == "Plane") return 2;
    if (prim == "cube"  || prim == "Cube")  return 1;
    if (prim == "terrain" || prim == "Terrain") return 4;
    if (prim == "probuilder" || prim == "ProBuilder" || prim == "promodeler" || prim == "ProModeler") return 4;
    if (entityName == "Sphere") return 3;
    if (entityName == "Plane" || entityName == "Floor") return 2;
    if (entityName == "Cube") return 1;
    if (mr.contains("mesh") && mr["mesh"].is_string()) return 4; // file mesh → custom mesh
    return 0;
}

static std::string TerrainMeshKeyFromJson(const json& terrain) {
    const float size = terrain.value("size", 32.0f);
    const int subdivisions = std::clamp(terrain.value("subdivisions", 32), 1, 128);
    const float heightScale = terrain.value("heightScale", 2.0f);
    const float noiseScale = terrain.value("noiseScale", 0.18f);
    const int seed = terrain.value("seed", 1337);
    const int flat = terrain.value("flat", false) ? 1 : 0;
    char buf[160];
    std::snprintf(buf, sizeof(buf), "terrain://%.4f|%d|%.4f|%.5f|%d|%d",
                  size, subdivisions, heightScale, noiseScale, seed, flat);
    return buf;
}

static glm::vec4 TerrainPackedColorToVec4(uint32_t color) {
    constexpr float inv = 1.0f / 255.0f;
    return {
        static_cast<float>((color >> 24u) & 0xFFu) * inv,
        static_cast<float>((color >> 16u) & 0xFFu) * inv,
        static_cast<float>((color >> 8u) & 0xFFu) * inv,
        static_cast<float>(color & 0xFFu) * inv,
    };
}

static std::string RegisterTerrainMeshFromJson(const json& terrain, Ps1SceneExportResult& result,
                                               const std::string& baseMaterialPath,
                                               const std::string& baseTexturePath) {
    Ps1TerrainMeshData data;
    data.key = "terraindata://" + std::to_string(result.terrainMeshes.size());
    data.size = terrain.value("size", 32.0f);
    data.subdivisions = std::clamp(terrain.value("subdivisions", 32), 1, 128);
    data.heightScale = terrain.value("heightScale", 2.0f);
    data.noiseScale = terrain.value("noiseScale", 0.18f);
    data.seed = terrain.value("seed", 1337);
    data.flat = terrain.value("flat", false);

    int exportSubdivisions = std::clamp(data.subdivisions, 1, 24);
    const int sourceRow = data.subdivisions + 1;
    const int exportRow = exportSubdivisions + 1;
    const size_t sourceExpected = static_cast<size_t>(sourceRow * sourceRow);

    if (terrain.contains("heights") && terrain["heights"].is_array() &&
        terrain["heights"].size() == sourceExpected) {
        std::vector<float> sourceHeights;
        sourceHeights.reserve(sourceExpected);
        for (const auto& h : terrain["heights"])
            sourceHeights.push_back(h.is_number() ? h.get<float>() : 0.0f);

        data.heights.assign(static_cast<size_t>(exportRow * exportRow), 0.0f);
        for (int z = 0; z < exportRow; ++z) {
            const int sz = std::clamp(static_cast<int>(std::lround(
                                      (static_cast<float>(z) / exportSubdivisions) * data.subdivisions)),
                                      0, data.subdivisions);
            for (int x = 0; x < exportRow; ++x) {
                const int sx = std::clamp(static_cast<int>(std::lround(
                                          (static_cast<float>(x) / exportSubdivisions) * data.subdivisions)),
                                          0, data.subdivisions);
                data.heights[static_cast<size_t>(z * exportRow + x)] =
                    sourceHeights[static_cast<size_t>(sz * sourceRow + sx)];
            }
        }
    }
    if (data.heights.empty())
        data.heights.assign(static_cast<size_t>(exportRow * exportRow), 0.0f);

    if (terrain.contains("colors") && terrain["colors"].is_array() &&
        terrain["colors"].size() == sourceExpected) {
        std::vector<uint32_t> sourceColors;
        sourceColors.reserve(sourceExpected);
        for (const auto& c : terrain["colors"]) {
            if (c.is_number_unsigned())
                sourceColors.push_back(c.get<uint32_t>());
            else if (c.is_number_integer())
                sourceColors.push_back(static_cast<uint32_t>(c.get<int64_t>()));
            else
                sourceColors.push_back(0xFFFFFFFFu);
        }

        data.colors.assign(static_cast<size_t>(exportRow * exportRow), 0xFFFFFFFFu);
        for (int z = 0; z < exportRow; ++z) {
            const int sz = std::clamp(static_cast<int>(std::lround(
                                      (static_cast<float>(z) / exportSubdivisions) * data.subdivisions)),
                                      0, data.subdivisions);
            for (int x = 0; x < exportRow; ++x) {
                const int sx = std::clamp(static_cast<int>(std::lround(
                                          (static_cast<float>(x) / exportSubdivisions) * data.subdivisions)),
                                          0, data.subdivisions);
                data.colors[static_cast<size_t>(z * exportRow + x)] =
                    sourceColors[static_cast<size_t>(sz * sourceRow + sx)];
            }
        }
    }
    if (data.colors.empty())
        data.colors.assign(static_cast<size_t>(exportRow * exportRow), 0xFFFFFFFFu);

    data.subdivisions = exportSubdivisions;

    // Painted texture layers: export as a mesh with per-face materials (the
    // ProModeler path). A PS1 polygon carries one texture, so each triangle
    // takes one layer, chosen by ordered dither from the blended weights:
    // where layers fade into each other the triangles mix in proportion.
    const int sourceSub = std::clamp(terrain.value("subdivisions", 32), 1, 128);
    if (terrain.contains("textureLayers") && terrain["textureLayers"].is_array()) {
        struct LayerInfo {
            std::string material; float tileSize = 4.0f; Material loaded; bool valid = false; uint8_t slot = 0;
            std::vector<float> weights; // source grid, (sourceSub + 1)^2
        };
        std::vector<LayerInfo> layers;
        Ps1ProModelerMeshData mesh;
        const size_t sourceWeights = static_cast<size_t>((sourceSub + 1) * (sourceSub + 1));
        bool anyWeights = false;
        for (const json& layer : terrain["textureLayers"]) {
            LayerInfo info;
            if (layer.is_object()) {
                info.material = layer.value("material", std::string{});
                info.tileSize = std::max(0.05f, layer.value("tileSize", 4.0f));
                if (layer.contains("weights") && layer["weights"].is_array() && layer["weights"].size() == sourceWeights) {
                    info.weights.reserve(sourceWeights);
                    for (const auto& v : layer["weights"])
                        info.weights.push_back(std::clamp(v.is_number() ? v.get<float>() / 255.0f : 0.0f, 0.0f, 1.0f));
                }
            }
            std::string error;
            if (!info.weights.empty() && !info.material.empty() &&
                Material::Load(AssetManager::Get().ToAbsolute(info.material), info.loaded, error)) {
                const auto found = std::find(mesh.faceMaterialPaths.begin(), mesh.faceMaterialPaths.end(), info.material);
                if (found != mesh.faceMaterialPaths.end()) {
                    info.slot = static_cast<uint8_t>(found - mesh.faceMaterialPaths.begin() + 1);
                } else if (mesh.faceMaterialPaths.size() < 254u) {
                    mesh.faceMaterialPaths.push_back(info.material);
                    info.slot = static_cast<uint8_t>(mesh.faceMaterialPaths.size());
                }
                info.valid = info.slot != 0;
                anyWeights |= info.valid;
            } else if (!info.weights.empty() && !info.material.empty()) {
                MIPSYNC_WARN("PS1 terrain layer material load failed '{}': {}", info.material, error);
            }
            layers.push_back(std::move(info));
        }
        // Scenes saved with one layer id per cell: convert like the Editor does.
        if (!anyWeights && terrain.contains("cellLayers") && terrain["cellLayers"].is_array()) {
            TerrainComponent legacy;
            legacy.subdivisions = sourceSub;
            legacy.textureLayers.resize(layers.size());
            std::vector<uint8_t> cells;
            for (const auto& v : terrain["cellLayers"])
                cells.push_back(static_cast<uint8_t>(std::clamp(v.is_number_integer() ? v.get<int>() : 0, 0, 255)));
            legacy.ImportCellLayers(cells);
            for (size_t i = 0; i < layers.size(); ++i) {
                LayerInfo& info = layers[i];
                const auto& weights = legacy.textureLayers[i].weights;
                if (weights.empty() || info.material.empty())
                    continue;
                info.weights.clear();
                for (uint8_t w : weights)
                    info.weights.push_back(w / 255.0f);
                std::string error;
                if (!Material::Load(AssetManager::Get().ToAbsolute(info.material), info.loaded, error))
                    continue;
                const auto found = std::find(mesh.faceMaterialPaths.begin(), mesh.faceMaterialPaths.end(), info.material);
                if (found != mesh.faceMaterialPaths.end()) {
                    info.slot = static_cast<uint8_t>(found - mesh.faceMaterialPaths.begin() + 1);
                } else if (mesh.faceMaterialPaths.size() < 254u) {
                    mesh.faceMaterialPaths.push_back(info.material);
                    info.slot = static_cast<uint8_t>(mesh.faceMaterialPaths.size());
                }
                info.valid = info.slot != 0;
                anyWeights |= info.valid;
            }
        }

        // Weight of `layer` at a 0..1 terrain position, bilinear on the source grid.
        auto weightAt = [&](const LayerInfo& info, float u, float v) {
            const float fx = std::clamp(u, 0.0f, 1.0f) * sourceSub, fz = std::clamp(v, 0.0f, 1.0f) * sourceSub;
            const int x0 = std::min(static_cast<int>(fx), sourceSub - 1), z0 = std::min(static_cast<int>(fz), sourceSub - 1);
            const float tx = fx - x0, tz = fz - z0;
            const int row = sourceSub + 1;
            auto w = [&](int x, int z) { return info.weights[static_cast<size_t>(z * row + x)]; };
            return glm::mix(glm::mix(w(x0, z0), w(x0 + 1, z0), tx), glm::mix(w(x0, z0 + 1), w(x0 + 1, z0 + 1), tx), tz);
        };
        static constexpr float kBayer[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };

        // The MeshRenderer's material: the base under every layer.
        Material baseMaterial;
        {
            std::string error;
            if (baseMaterialPath.empty() ||
                !Material::Load(AssetManager::Get().ToAbsolute(baseMaterialPath), baseMaterial, error))
                baseMaterial.texturePath = baseTexturePath;
        }

        // Like PS1 games, give each terrain cell whole texture repeats where the
        // tile sizes allow it: every face then maps the full texture once, at
        // its full PS1 size, instead of packing eight repeats into one texture.
        std::vector<std::array<float, 4>> repeats;
        repeats.push_back({ baseMaterial.mainTextureTiling.x, baseMaterial.mainTextureTiling.y,
                            baseMaterial.mainTextureOffset.x, baseMaterial.mainTextureOffset.y });
        for (const LayerInfo& info : layers)
            if (info.valid)
                repeats.push_back({ data.size / info.tileSize * info.loaded.mainTextureTiling.x,
                                    data.size / info.tileSize * info.loaded.mainTextureTiling.y,
                                    info.loaded.mainTextureOffset.x, info.loaded.mainTextureOffset.y });
        const int tileGrid = anyWeights ? Ps1TerrainTileAlignedGrid(repeats) : 0;
        const bool tileAligned = tileGrid > 0;
        if (tileAligned && tileGrid != exportSubdivisions) {
            // Resample heights and paint colours onto the aligned grid (bilinear).
            const int sourceRow = sourceSub + 1;
            auto resample = [&](const json& source, auto read, auto& out, auto fallback) {
                const bool valid = source.is_array() && source.size() == static_cast<size_t>(sourceRow * sourceRow);
                const int row = tileGrid + 1;
                out.assign(static_cast<size_t>(row * row), fallback);
                if (!valid) return;
                for (int z = 0; z < row; ++z) {
                    for (int x = 0; x < row; ++x) {
                        const float fx = static_cast<float>(x) / tileGrid * sourceSub;
                        const float fz = static_cast<float>(z) / tileGrid * sourceSub;
                        const int x0 = std::min(static_cast<int>(fx), sourceSub - 1);
                        const int z0 = std::min(static_cast<int>(fz), sourceSub - 1);
                        const float tx = fx - x0, tz = fz - z0;
                        auto at = [&](int sx, int sz) { return read(source[static_cast<size_t>(sz * sourceRow + sx)]); };
                        out[static_cast<size_t>(z * row + x)] =
                            (at(x0, z0) * (1 - tx) + at(x0 + 1, z0) * tx) * (1 - tz) +
                            (at(x0, z0 + 1) * (1 - tx) + at(x0 + 1, z0 + 1) * tx) * tz;
                    }
                }
            };
            resample(terrain.value("heights", json::array()),
                     [](const json& v) { return v.is_number() ? v.get<float>() : 0.0f; }, data.heights, 0.0f);
            std::vector<glm::vec4> colors;
            resample(terrain.value("colors", json::array()),
                     [](const json& v) {
                         return TerrainPackedColorToVec4(v.is_number_unsigned() ? v.get<uint32_t>()
                             : v.is_number_integer() ? static_cast<uint32_t>(v.get<int64_t>()) : 0xFFFFFFFFu);
                     }, colors, glm::vec4(1.0f));
            data.colors.clear();
            for (const glm::vec4& c : colors)
                data.colors.push_back((static_cast<uint32_t>(ToByte01(c.r)) << 24) | (static_cast<uint32_t>(ToByte01(c.g)) << 16) |
                                      (static_cast<uint32_t>(ToByte01(c.b)) << 8) | 0xFFu);
            exportSubdivisions = tileGrid;
            data.subdivisions = tileGrid;
        }
        // Texels in one repeat of a texture as the PS1 will show it.
        const float repeatDivisor = tileAligned ? 1.0f : kPs1BakedTextureRepeats;

        // Share of the base (index 0) and of each layer at a 0..1 terrain
        // position: the Editor's order, each layer blended over the ones below.
        auto coverage = [&](float u, float v, std::vector<float>& out) {
            out.assign(layers.size() + 1u, 0.0f);
            out[0] = 1.0f;
            for (size_t layer = 0; layer < layers.size(); ++layer) {
                if (!layers[layer].valid) continue;
                const float w = weightAt(layers[layer], u, v);
                if (w <= 0.0f) continue;
                for (size_t below = 0; below <= layer; ++below) out[below] *= 1.0f - w;
                out[layer + 1u] = w;
            }
        };

        // A cell fully covered by one layer keeps that layer's tiled texture;
        // a cell where layers blend gets its own baked texture in an atlas,
        // so PS1 shows the same smooth blend as the Editor.
        const int cellCount = exportSubdivisions * exportSubdivisions;
        std::vector<int> pureLayer(static_cast<size_t>(cellCount), 0); // -1 = blended
        std::vector<int> blendedCells;
        bool painted = false;
        if (anyWeights) {
            std::vector<float> share;
            constexpr int kProbe = 6;
            for (int z = 0; z < exportSubdivisions; ++z) {
                for (int x = 0; x < exportSubdivisions; ++x) {
                    int pure = -2;
                    for (int j = 0; j < kProbe && pure != -1; ++j) {
                        for (int i = 0; i < kProbe && pure != -1; ++i) {
                            coverage((x + i / float(kProbe - 1)) / exportSubdivisions,
                                     (z + j / float(kProbe - 1)) / exportSubdivisions, share);
                            const auto top = std::max_element(share.begin(), share.end());
                            const int k = *top >= 0.985f ? static_cast<int>(top - share.begin()) : -1;
                            pure = k < 0 ? -1 : (pure == -2 || pure == k ? k : -1);
                        }
                    }
                    pureLayer[static_cast<size_t>(z * exportSubdivisions + x)] = pure;
                    if (pure < 0) blendedCells.push_back(z * exportSubdivisions + x);
                    painted |= pure != 0;
                }
            }
        }

        // Atlas pages of 128x128, at most four (128 KB of VRAM). A cell gets
        // about as many texels as the finest tiled texture has over the same
        // distance (8 to 32), fewer when many cells blend. Faces convert UVs
        // with their own texture's size, so pages need not match the base.
        constexpr int kAtlasSize = 128;
        constexpr int kMaxAtlases = 4;
        float finestTexel = std::numeric_limits<float>::max(); // world units per texel
        if (!baseMaterial.texturePath.empty()) {
            const float baseRepeat = data.size / std::max(0.01f, std::max(std::abs(baseMaterial.mainTextureTiling.x),
                                                                          std::abs(baseMaterial.mainTextureTiling.y)));
            finestTexel = baseRepeat / (std::clamp(baseMaterial.ps1TextureMaxSize, 64, 256) / repeatDivisor);
        }
        for (const LayerInfo& info : layers) {
            if (!info.valid) continue;
            const float tiling = std::max(0.01f, std::max(std::abs(info.loaded.mainTextureTiling.x),
                                                          std::abs(info.loaded.mainTextureTiling.y)));
            const float texels = std::clamp(info.loaded.ps1TextureMaxSize, 64, 256) / repeatDivisor;
            finestTexel = std::min(finestTexel, info.tileSize / tiling / texels);
        }
        const float wantedPx = (data.size / exportSubdivisions) / std::max(1e-4f, finestTexel);
        int cellPx = 8;
        while (cellPx < 32 && cellPx * 1.5f < wantedPx)
            cellPx *= 2;
        while (cellPx > 8 && blendedCells.size() >
               static_cast<size_t>(kMaxAtlases * (kAtlasSize / cellPx) * (kAtlasSize / cellPx)))
            cellPx /= 2;
        const int cellsPerRow = kAtlasSize / cellPx;
        const int cellsPerAtlas = cellsPerRow * cellsPerRow;
        struct AtlasCell { int atlas = -1; int slot = 0; };
        std::vector<AtlasCell> atlasCells(static_cast<size_t>(cellCount));
        std::vector<uint8_t> atlasMaterialSlots;
        if (painted && !blendedCells.empty()) {
            // Bake from the textures as the PS1 will show them: the tiled base
            // and layers are eight-repeat textures, one repeat being
            // ps1TextureMaxSize / 8 texels. Sampling those keeps baked cells
            // the same texel size and colours as the tiled cells beside them.
            using Image = PsxExportedTexture;
            auto loadImage = [&](const std::string& texturePath, int ps1MaxSize, Image& image) {
                if (texturePath.empty()) return;
                const int repeatSize = static_cast<int>(std::clamp(ps1MaxSize, 64, 256) / repeatDivisor);
                std::string error;
                if (!LoadPsxTextureFromFile(AssetManager::Get().ToAbsolute(texturePath), repeatSize, image, error))
                    MIPSYNC_WARN("PS1 terrain bake could not load texture '{}': {}", texturePath, error);
            };
            // Rows are flipped on load, so row 0 is v = 0 as on the PS1.
            auto sample = [](const Image& image, glm::vec2 uv) {
                if (image.width <= 0 || image.pixels565.empty()) return glm::vec3(1.0f);
                const float fu = uv.x - std::floor(uv.x), fv = uv.y - std::floor(uv.y);
                const int px = std::clamp(static_cast<int>(fu * image.width), 0, image.width - 1);
                const int py = std::clamp(static_cast<int>(fv * image.height), 0, image.height - 1);
                const uint16_t c = image.pixels565[static_cast<size_t>(py) * image.width + px];
                return glm::vec3(c & 31u, (c >> 5) & 31u, (c >> 10) & 31u) / 31.0f;
            };
            // A texture mapped `uv * scale + offset`, as the PS1 draws it on the
            // cell at `uv`: aligned cells get integer UVs at their corners
            // (UvToPsxU) that the GPU steps between, so sample the same texels
            // and baked cells line up with the plain cells beside them.
            auto sampleCell = [&](const Image& image, glm::vec2 scale, glm::vec2 offset, glm::vec2 uv) {
                if (!tileAligned || image.width <= 0)
                    return sample(image, uv * scale + offset);
                glm::vec2 texel;
                for (int axis = 0; axis < 2; ++axis) {
                    const int size = axis == 0 ? image.width : image.height;
                    const float cell = std::min(std::floor(uv[axis] * exportSubdivisions), exportSubdivisions - 1.0f);
                    const float t = uv[axis] * exportSubdivisions - cell;
                    const float start = cell / exportSubdivisions * scale[axis] + offset[axis];
                    const float end = (cell + 1.0f) / exportSubdivisions * scale[axis] + offset[axis];
                    const float base = std::floor((start + end) * 0.5f);
                    const float q0 = std::floor(std::clamp(start - base, 0.0f, 0.99999f) * (size - 1) + 0.5f);
                    const float q1 = std::floor(std::clamp(end - base, 0.0f, 0.99999f) * (size - 1) + 0.5f);
                    texel[axis] = std::clamp(std::floor(q0 + t * (q1 - q0)), 0.0f, size - 1.0f);
                }
                const uint16_t c = image.pixels565[static_cast<size_t>(texel.y) * image.width + static_cast<size_t>(texel.x)];
                return glm::vec3(c & 31u, (c >> 5) & 31u, (c >> 10) & 31u) / 31.0f;
            };

            Image baseImage;
            const glm::vec2 baseTiling = baseMaterial.mainTextureTiling, baseOffset = baseMaterial.mainTextureOffset;
            loadImage(baseMaterial.texturePath, baseMaterial.ps1TextureMaxSize, baseImage);
            std::vector<Image> layerImages(layers.size());
            for (size_t layer = 0; layer < layers.size(); ++layer)
                if (layers[layer].valid)
                    loadImage(layers[layer].loaded.texturePath, layers[layer].loaded.ps1TextureMaxSize, layerImages[layer]);

            const int atlasCount = std::min(kMaxAtlases,
                static_cast<int>((blendedCells.size() + cellsPerAtlas - 1) / cellsPerAtlas));
            std::vector<std::vector<uint8_t>> atlases(static_cast<size_t>(atlasCount),
                std::vector<uint8_t>(static_cast<size_t>(kAtlasSize * kAtlasSize * 4), 255));
            std::vector<float> share;
            constexpr int kSuper = 3; // supersamples per axis and texel
            for (size_t n = 0; n < blendedCells.size(); ++n) {
                const int atlas = static_cast<int>(n) / cellsPerAtlas;
                if (atlas >= atlasCount) {
                    MIPSYNC_WARN("PS1 terrain: {} blended cells exceed the bake atlas; the rest are dithered",
                                 blendedCells.size() - n);
                    break;
                }
                const int cell = blendedCells[n];
                const int slot = static_cast<int>(n) % cellsPerAtlas;
                atlasCells[static_cast<size_t>(cell)] = { atlas, slot };
                const int cx = cell % exportSubdivisions, cz = cell / exportSubdivisions;
                const int ax = (slot % cellsPerRow) * cellPx, ay = (slot / cellsPerRow) * cellPx;
                for (int ty = 0; ty < cellPx; ++ty) {
                    for (int tx = 0; tx < cellPx; ++tx) {
                        glm::vec3 sum(0.0f);
                        for (int sy = 0; sy < kSuper; ++sy) {
                            for (int sx = 0; sx < kSuper; ++sx) {
                                const glm::vec2 uv((cx + (tx + (sx + 0.5f) / kSuper) / cellPx) / exportSubdivisions,
                                                   (cz + (ty + (sy + 0.5f) / kSuper) / cellPx) / exportSubdivisions);
                                coverage(uv.x, uv.y, share);
                                glm::vec3 color = share[0] * sampleCell(baseImage, baseTiling, baseOffset, uv);
                                for (size_t layer = 0; layer < layers.size(); ++layer) {
                                    if (share[layer + 1u] <= 0.0f) continue;
                                    const LayerInfo& info = layers[layer];
                                    color += share[layer + 1u] *
                                             sampleCell(layerImages[layer], (data.size / info.tileSize) * info.loaded.mainTextureTiling,
                                                        info.loaded.mainTextureOffset, uv) *
                                             glm::vec3(info.loaded.color);
                                }
                                sum += color;
                            }
                        }
                        sum /= static_cast<float>(kSuper * kSuper);
                        const int row = kAtlasSize - 1 - (ay + ty); // file rows run top-down
                        uint8_t* out = &atlases[static_cast<size_t>(atlas)][(static_cast<size_t>(row) * kAtlasSize + ax + tx) * 4u];
                        for (int c = 0; c < 3; ++c)
                            out[c] = static_cast<uint8_t>(std::clamp(sum[c] * 255.0f + 0.5f, 0.0f, 255.0f));
                    }
                }
            }
            // Write each page beside the other export temporaries, named by content.
            std::error_code ec;
            const fs::path bakeDir = fs::temp_directory_path(ec) / "mipsync-terrain-bake";
            fs::create_directories(bakeDir, ec);
            for (const auto& pixels : atlases) {
                uint64_t hash = 1469598103934665603ull;
                for (uint8_t b : pixels) hash = (hash ^ b) * 1099511628211ull;
                char name[48];
                std::snprintf(name, sizeof(name), "terrain_%016llx.png", static_cast<unsigned long long>(hash));
                const fs::path file = bakeDir / name;
                if (!fs::exists(file, ec) &&
                    !stbi_write_png(PathUtf8::ToString(file).c_str(), kAtlasSize, kAtlasSize, 4, pixels.data(), kAtlasSize * 4)) {
                    MIPSYNC_WARN("PS1 terrain bake could not write '{}'", PathUtf8::ToString(file));
                    atlasMaterialSlots.push_back(0);
                    continue;
                }
                if (mesh.faceMaterialPaths.size() >= 254u) {
                    atlasMaterialSlots.push_back(0);
                    continue;
                }
                mesh.faceMaterialPaths.push_back(std::string(kPs1TerrainBakePrefix) + PathUtf8::ToString(file));
                atlasMaterialSlots.push_back(static_cast<uint8_t>(mesh.faceMaterialPaths.size()));
            }
            // Without aligned cells, atlas UVs share the eight-repeat UV space.
            mesh.bakedRepeatUvs = !tileAligned;
        }
        mesh.tileAlignedUvs = tileAligned;
        mesh.terrainVertexLight = true;

        // Layer per triangle (0 = base material, N = layers[N - 1]) for cells
        // not baked: pure cells take their layer; blended cells that did not
        // fit the atlas fall back to an ordered dither.
        std::vector<int> triLayers(static_cast<size_t>(cellCount * 2), 0);
        for (int z = 0; z < exportSubdivisions && painted; ++z) {
            for (int x = 0; x < exportSubdivisions; ++x) {
                const int cell = z * exportSubdivisions + x;
                for (int k = 0; k < 2; ++k) {
                    int chosen = pureLayer[static_cast<size_t>(cell)];
                    if (chosen < 0) {
                        // Centroids of tl-bl-tr and tr-bl-br.
                        const float cu = (x + (k == 0 ? 1.0f / 3.0f : 2.0f / 3.0f)) / exportSubdivisions;
                        const float cv = (z + (k == 0 ? 1.0f / 3.0f : 2.0f / 3.0f)) / exportSubdivisions;
                        const float threshold = (kBayer[(z & 3) * 4 + ((x * 2 + k) & 3)] + 0.5f) / 16.0f;
                        chosen = 0;
                        for (int layer = static_cast<int>(layers.size()) - 1; layer >= 0; --layer) {
                            const LayerInfo& info = layers[static_cast<size_t>(layer)];
                            if (!info.valid) continue;
                            // Offset each layer's threshold so stacked fades don't share a pattern.
                            const float t = std::fmod(threshold + 0.618034f * static_cast<float>(layer), 1.0f);
                            if (weightAt(info, cu, cv) > t) { chosen = layer + 1; break; }
                        }
                    }
                    triLayers[static_cast<size_t>(cell * 2 + k)] = chosen;
                }
            }
        }
        if (painted) {
            const int row = exportSubdivisions + 1;
            const float size = std::max(data.size, 0.01f);
            const float half = size * 0.5f, step = size / exportSubdivisions;
            auto h = [&](int x, int z) {
                x = std::clamp(x, 0, exportSubdivisions);
                z = std::clamp(z, 0, exportSubdivisions);
                return data.heights[static_cast<size_t>(z * row + x)];
            };
            // The entity's material transform is applied to every mesh UV on
            // export; faces with their own texture pre-apply its inverse.
            glm::vec2 entityTiling = baseMaterial.mainTextureTiling, entityOffset = baseMaterial.mainTextureOffset;
            for (int axis = 0; axis < 2; ++axis)
                if (std::abs(entityTiling[axis]) < 1e-4f) entityTiling[axis] = 1.0f;
            // Aligned cells: the repeat a face sits in is chosen at the cell
            // centre, and its UVs are made local to it (0 to just under 1, so
            // the far edge stays on the last texel).
            auto cellLocal = [&](glm::vec2 uv, glm::vec2 centerUv) {
                uv -= glm::floor(centerUv);
                return glm::clamp(uv, glm::vec2(0.0f), glm::vec2(0.99999f));
            };
            const float repeatSpan = mesh.bakedRepeatUvs ? kPs1BakedTextureRepeats : 1.0f;
            // Unshared vertices per triangle: each has its own UVs and material slot.
            for (int z = 0; z < exportSubdivisions; ++z) {
                for (int x = 0; x < exportSubdivisions; ++x) {
                    const int cell = z * exportSubdivisions + x;
                    const AtlasCell& baked = atlasCells[static_cast<size_t>(cell)];
                    const uint8_t bakedSlot = baked.atlas >= 0 ? atlasMaterialSlots[static_cast<size_t>(baked.atlas)] : 0;
                    // Same winding as Mesh::CreateTerrainFromData: tl, bl, tr, then tr, bl, br.
                    const int tris[2][3][2] = { { { x, z }, { x, z + 1 }, { x + 1, z } },
                                                { { x + 1, z }, { x, z + 1 }, { x + 1, z + 1 } } };
                    for (int k = 0; k < 2; ++k) {
                        const int layer = triLayers[static_cast<size_t>(cell * 2 + k)];
                        const LayerInfo* info = !bakedSlot && layer > 0 ? &layers[static_cast<size_t>(layer - 1)] : nullptr;
                        const uint32_t base = static_cast<uint32_t>(mesh.colors.size());
                        for (const auto& c : tris[k]) {
                            const float px = -half + c[0] * step, pz = -half + c[1] * step;
                            glm::vec3 n(h(c[0] - 1, c[1]) - h(c[0] + 1, c[1]), step * 2.0f, h(c[0], c[1] - 1) - h(c[0], c[1] + 1));
                            n = glm::length(n) > 0.0f ? glm::normalize(n) : glm::vec3(0, 1, 0);
                            glm::vec2 uv(static_cast<float>(c[0]) / exportSubdivisions, static_cast<float>(c[1]) / exportSubdivisions);
                            uint32_t color = data.colors[static_cast<size_t>(c[1] * row + c[0])] & 0xFFFFFF00u;
                            const glm::vec2 centerUv((x + 0.5f) / exportSubdivisions, (z + 0.5f) / exportSubdivisions);
                            if (bakedSlot) {
                                // The cell's square in its atlas page, inset half a texel.
                                const int ax = (baked.slot % cellsPerRow) * cellPx, ay = (baked.slot / cellsPerRow) * cellPx;
                                const glm::vec2 atlasUv(
                                    (ax + 0.5f + (c[0] - x) * (cellPx - 1.0f)) / kAtlasSize,
                                    (ay + 0.5f + (c[1] - z) * (cellPx - 1.0f)) / kAtlasSize);
                                uv = (atlasUv * repeatSpan - entityOffset) / entityTiling;
                                color |= bakedSlot;
                            } else if (info) {
                                const glm::vec2 scale = (size / info->tileSize) * info->loaded.mainTextureTiling;
                                uv = uv * scale + info->loaded.mainTextureOffset;
                                if (tileAligned)
                                    uv = cellLocal(uv, centerUv * scale + info->loaded.mainTextureOffset);
                                uv = (uv - entityOffset) / entityTiling;
                                auto mul = [](uint32_t a, float b) { return static_cast<uint32_t>(std::clamp(a * b + 0.5f, 0.0f, 255.0f)); };
                                color = (mul((color >> 24) & 0xFFu, info->loaded.color.r) << 24) |
                                        (mul((color >> 16) & 0xFFu, info->loaded.color.g) << 16) |
                                        (mul((color >> 8) & 0xFFu, info->loaded.color.b) << 8);
                                color |= info->slot;
                            } else if (tileAligned) {
                                // Base material: the exporter applies its tiling to every UV.
                                const glm::vec2 local = cellLocal(uv * entityTiling + entityOffset,
                                                                  centerUv * entityTiling + entityOffset);
                                uv = (local - entityOffset) / entityTiling;
                            }
                            mesh.positions.insert(mesh.positions.end(), { px, h(c[0], c[1]), pz });
                            mesh.normals.insert(mesh.normals.end(), { n.x, n.y, n.z });
                            mesh.uvs.insert(mesh.uvs.end(), { uv.x, uv.y });
                            mesh.colors.push_back(color);
                        }
                        mesh.indices.insert(mesh.indices.end(), { base, base + 1, base + 2 });
                    }
                }
            }
            mesh.key = "promodelerdata://" + std::to_string(result.proModelerMeshes.size());
            result.proModelerMeshes.push_back(std::move(mesh));
            return result.proModelerMeshes.back().key;
        }
    }

    result.terrainMeshes.push_back(std::move(data));
    return result.terrainMeshes.back().key;
}

static uint32_t PackedColorFromJson(const json& color) {
    if (color.is_number_unsigned())
        return color.get<uint32_t>();
    if (color.is_number_integer())
        return static_cast<uint32_t>(color.get<int64_t>());
    if (color.is_array() && color.size() >= 3) {
        const uint32_t r = ToByte01(color[0].get<float>());
        const uint32_t g = ToByte01(color[1].get<float>());
        const uint32_t b = ToByte01(color[2].get<float>());
        const uint32_t a = color.size() >= 4 ? ToByte01(color[3].get<float>()) : 255u;
        return (r << 24u) | (g << 16u) | (b << 8u) | a;
    }
    return 0xFFFFFFFFu;
}

static bool IsPrerenderOccluderEntity(const json& ent, const std::string& name) {
    if (ent.contains("meshRenderer") && ent["meshRenderer"].is_object() &&
        ent["meshRenderer"].value("prerenderOccluder", false))
        return true;

    static constexpr const char* kMarker = "_PrerenderOccluder";
    return name.find(kMarker) != std::string::npos;
}

static std::string LowerAscii(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}
static uint8_t RenderPresetFromJson(const json& meshRenderer, uint8_t defaultPreset = 0u) {
    if (!meshRenderer.contains("typePreset"))
        return meshRenderer.value("viewModel", false) ? 3u : defaultPreset;
    if (meshRenderer["typePreset"].is_number_integer())
        return static_cast<uint8_t>(std::clamp(meshRenderer["typePreset"].get<int>(), 0, 4));
    std::string preset = meshRenderer.value("typePreset", std::string{"Prop"});
    std::transform(preset.begin(), preset.end(), preset.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (preset == "corridor") return 1u;
    if (preset == "character") return 2u;
    if (preset == "viewmodel" || preset == "view-model") return 3u;
    if (preset == "floor") return 4u;
    return defaultPreset;
}

static std::string RegisterProModelerMeshFromJson(const json& proModeler, Ps1SceneExportResult& result) {
    Ps1ProModelerMeshData data;
    data.key = "promodelerdata://" + std::to_string(result.proModelerMeshes.size());
    if (proModeler.contains("vertices") && proModeler["vertices"].is_array()) {
        for (const json& vj : proModeler["vertices"]) {
            float pos[3] = { 0.0f, 0.0f, 0.0f };
            float nrm[3] = { 0.0f, 1.0f, 0.0f };
            float uv[2] = { 0.0f, 0.0f };
            if (vj.contains("position")) ReadVec3(vj["position"], pos);
            if (vj.contains("normal")) ReadVec3(vj["normal"], nrm);
            if (vj.contains("uv")) ReadVec2(vj["uv"], uv);
            data.positions.insert(data.positions.end(), { pos[0], pos[1], pos[2] });
            data.normals.insert(data.normals.end(), { nrm[0], nrm[1], nrm[2] });
            data.uvs.insert(data.uvs.end(), { uv[0], uv[1] });
            data.colors.push_back(PackedColorFromJson(vj.value("color", json::array({ 1, 1, 1, 1 }))));
        }
    }
    if (proModeler.contains("indices") && proModeler["indices"].is_array()) {
        for (const json& index : proModeler["indices"]) {
            if (index.is_number_unsigned())
                data.indices.push_back(index.get<uint32_t>());
            else if (index.is_number_integer())
                data.indices.push_back(static_cast<uint32_t>(std::max<int64_t>(0, index.get<int64_t>())));
        }
    }
    // ProModeler stores material assignments per logical face instead of on
    // the MeshRenderer. Bake each face material colour into the vertex stream.
    // Split vertices at colour boundaries so adjacent faces cannot overwrite
    // each other's material.
    std::unordered_map<uint32_t, uint32_t> faceColors;
    std::unordered_map<uint32_t, uint8_t> faceMaterialSlots;
    std::unordered_map<uint32_t, glm::vec2> faceTilings;
    std::unordered_map<uint32_t, glm::vec2> faceOffsets;
    std::unordered_map<std::string, uint8_t> materialSlots;
    if (proModeler.contains("faceMaterials") && proModeler["faceMaterials"].is_array()) {
        for (const json& assignment : proModeler["faceMaterials"]) {
            if (!assignment.is_object())
                continue;
            const uint32_t faceId = assignment.value("faceId", 0u);
            const std::string materialPath = assignment.value("material", std::string{});
            if (faceId == 0u || materialPath.empty())
                continue;
            Material material;
            std::string error;
            if (Material::Load(AssetManager::Get().ToAbsolute(materialPath), material, error)) {
                uint8_t materialSlot = 0;
                const auto existingSlot = materialSlots.find(materialPath);
                if (existingSlot != materialSlots.end()) {
                    materialSlot = existingSlot->second;
                } else if (data.faceMaterialPaths.size() < 254u) {
                    materialSlot = static_cast<uint8_t>(data.faceMaterialPaths.size() + 1u);
                    materialSlots.emplace(materialPath, materialSlot);
                    data.faceMaterialPaths.push_back(materialPath);
                }
                faceColors[faceId] =
                    (static_cast<uint32_t>(ToByte01(material.color.r)) << 24u) |
                    (static_cast<uint32_t>(ToByte01(material.color.g)) << 16u) |
                    (static_cast<uint32_t>(ToByte01(material.color.b)) << 8u);
                faceMaterialSlots[faceId] = materialSlot;
                faceTilings[faceId] = material.mainTextureTiling;
                faceOffsets[faceId] = material.mainTextureOffset;
            } else {
                MIPSYNC_WARN("PS1 ProModeler face material load failed '{}': {}",
                             materialPath, error);
            }
        }
    }
    if (!faceColors.empty() &&
        proModeler.contains("faceIds") && proModeler["faceIds"].is_array()) {
        const json& faceIds = proModeler["faceIds"];
        Ps1ProModelerMeshData colored;
        colored.key = data.key;
        colored.positions.reserve(data.positions.size());
        colored.normals.reserve(data.normals.size());
        colored.uvs.reserve(data.uvs.size());
        colored.colors.reserve(data.colors.size());
        colored.indices.reserve(data.indices.size());
        colored.faceMaterialPaths = data.faceMaterialPaths;
        std::unordered_map<uint64_t, uint32_t> remap;
        remap.reserve(data.indices.size());

        auto appendVertex = [&](uint32_t sourceIndex, uint32_t faceColor,
                                uint8_t materialSlot, const glm::vec2& tiling,
                                const glm::vec2& offset) -> uint32_t {
            const uint64_t key = (static_cast<uint64_t>(materialSlot) << 32u) | sourceIndex;
            const auto found = remap.find(key);
            if (found != remap.end())
                return found->second;
            if (sourceIndex * 3u + 2u >= data.positions.size())
                return UINT32_MAX;
            const uint32_t newIndex = static_cast<uint32_t>(colored.colors.size());
            remap.emplace(key, newIndex);
            colored.positions.insert(colored.positions.end(), {
                data.positions[sourceIndex * 3u + 0u],
                data.positions[sourceIndex * 3u + 1u],
                data.positions[sourceIndex * 3u + 2u],
            });
            if (sourceIndex * 3u + 2u < data.normals.size()) {
                colored.normals.insert(colored.normals.end(), {
                    data.normals[sourceIndex * 3u + 0u],
                    data.normals[sourceIndex * 3u + 1u],
                    data.normals[sourceIndex * 3u + 2u],
                });
            } else {
                colored.normals.insert(colored.normals.end(), { 0.0f, 1.0f, 0.0f });
            }
            if (sourceIndex * 2u + 1u < data.uvs.size()) {
                colored.uvs.insert(colored.uvs.end(), {
                    data.uvs[sourceIndex * 2u + 0u] * tiling.x + offset.x,
                    data.uvs[sourceIndex * 2u + 1u] * tiling.y + offset.y,
                });
            } else {
                colored.uvs.insert(colored.uvs.end(), { 0.0f, 0.0f });
            }
            const uint32_t sourceColor = sourceIndex < data.colors.size()
                ? data.colors[sourceIndex] : 0xFFFFFFFFu;
            auto multiplyChannel = [](uint32_t a, uint32_t b) {
                return (a * b + 127u) / 255u;
            };
            colored.colors.push_back(
                (multiplyChannel((sourceColor >> 24u) & 0xFFu, (faceColor >> 24u) & 0xFFu) << 24u) |
                (multiplyChannel((sourceColor >> 16u) & 0xFFu, (faceColor >> 16u) & 0xFFu) << 16u) |
                (multiplyChannel((sourceColor >> 8u) & 0xFFu, (faceColor >> 8u) & 0xFFu) << 8u) |
                static_cast<uint32_t>(materialSlot));
            return newIndex;
        };

        const size_t triangleCount = data.indices.size() / 3u;
        for (size_t triangle = 0; triangle < triangleCount; ++triangle) {
            uint32_t faceColor = 0xFFFFFFFFu;
            uint8_t materialSlot = 0;
            glm::vec2 tiling(1.0f);
            glm::vec2 offset(0.0f);
            if (triangle < faceIds.size() && faceIds[triangle].is_number_integer()) {
                const uint32_t faceId = static_cast<uint32_t>(
                    std::max<int64_t>(0, faceIds[triangle].get<int64_t>()));
                const auto colorIt = faceColors.find(faceId);
                if (colorIt != faceColors.end())
                    faceColor = colorIt->second;
                if (const auto slotIt = faceMaterialSlots.find(faceId);
                    slotIt != faceMaterialSlots.end())
                    materialSlot = slotIt->second;
                if (const auto tilingIt = faceTilings.find(faceId);
                    tilingIt != faceTilings.end())
                    tiling = tilingIt->second;
                if (const auto offsetIt = faceOffsets.find(faceId);
                    offsetIt != faceOffsets.end())
                    offset = offsetIt->second;
            }
            const uint32_t i0 = appendVertex(
                data.indices[triangle * 3u + 0u], faceColor, materialSlot, tiling, offset);
            const uint32_t i1 = appendVertex(
                data.indices[triangle * 3u + 1u], faceColor, materialSlot, tiling, offset);
            const uint32_t i2 = appendVertex(
                data.indices[triangle * 3u + 2u], faceColor, materialSlot, tiling, offset);
            if (i0 != UINT32_MAX && i1 != UINT32_MAX && i2 != UINT32_MAX)
                colored.indices.insert(colored.indices.end(), { i0, i1, i2 });
        }
        data = std::move(colored);
    }
    /* Duplicating a ProModeler object preserves the exact authored streams.
     * Reuse that immutable geometry instead of exporting another render and
     * collision mesh for every transformed copy. */
    for (const Ps1ProModelerMeshData& existing : result.proModelerMeshes) {
        if (existing.positions == data.positions &&
            existing.normals == data.normals &&
            existing.uvs == data.uvs &&
            existing.colors == data.colors &&
            existing.indices == data.indices &&
            existing.faceMaterialPaths == data.faceMaterialPaths)
            return existing.key;
    }
    data.key = "promodelerdata://" +
        std::to_string(result.proModelerMeshes.size());
    result.proModelerMeshes.push_back(std::move(data));
    return result.proModelerMeshes.back().key;
}

static std::string RegisterPrimitiveSphereMesh(float size, Ps1SceneExportResult& result) {
    const float radius = std::max(size * 0.5f, 0.001f);
    constexpr int sectors = 18;
    constexpr int stacks = 12;
    char keyBuf[96];
    std::snprintf(keyBuf, sizeof(keyBuf), "primitivesphere://%.5f/%d/%d", radius, sectors, stacks);
    const std::string key = keyBuf;
    for (const Ps1ProModelerMeshData& existing : result.proModelerMeshes) {
        if (existing.key == key)
            return key;
    }

    constexpr float pi = 3.14159265358979323846f;
    Ps1ProModelerMeshData data;
    data.key = key;
    data.positions.reserve(static_cast<size_t>((stacks + 1) * (sectors + 1)) * 3u);
    data.normals.reserve(data.positions.capacity());
    data.uvs.reserve(static_cast<size_t>((stacks + 1) * (sectors + 1)) * 2u);
    data.colors.reserve(static_cast<size_t>((stacks + 1) * (sectors + 1)));
    for (int i = 0; i <= stacks; ++i) {
        const float stackAngle = pi * 0.5f - static_cast<float>(i) * pi / static_cast<float>(stacks);
        const float xz = radius * std::cos(stackAngle);
        const float y = radius * std::sin(stackAngle);
        for (int j = 0; j <= sectors; ++j) {
            const float sectorAngle = static_cast<float>(j) * 2.0f * pi / static_cast<float>(sectors);
            const float x = xz * std::cos(sectorAngle);
            const float z = xz * std::sin(sectorAngle);
            glm::vec3 normal = glm::normalize(glm::vec3(x, y, z));
            if (!std::isfinite(normal.x) || !std::isfinite(normal.y) || !std::isfinite(normal.z))
                normal = glm::vec3(0.0f, 1.0f, 0.0f);
            data.positions.insert(data.positions.end(), { x, y, z });
            data.normals.insert(data.normals.end(), { normal.x, normal.y, normal.z });
            data.uvs.insert(data.uvs.end(), {
                static_cast<float>(j) / static_cast<float>(sectors),
                static_cast<float>(i) / static_cast<float>(stacks),
            });
            data.colors.push_back(0xFFFFFFFFu);
        }
    }
    for (int i = 0; i < stacks; ++i) {
        int k1 = i * (sectors + 1);
        int k2 = k1 + sectors + 1;
        for (int j = 0; j < sectors; ++j, ++k1, ++k2) {
            if (i != 0) {
                data.indices.push_back(static_cast<uint32_t>(k1));
                data.indices.push_back(static_cast<uint32_t>(k1 + 1));
                data.indices.push_back(static_cast<uint32_t>(k2));
            }
            if (i != stacks - 1) {
                data.indices.push_back(static_cast<uint32_t>(k1 + 1));
                data.indices.push_back(static_cast<uint32_t>(k2 + 1));
                data.indices.push_back(static_cast<uint32_t>(k2));
            }
        }
    }
    result.proModelerMeshes.push_back(std::move(data));
    return key;
}

static uint32_t StableVariantHash(const std::string& value) {
    uint32_t hash = 2166136261u;
    for (unsigned char byte : value) {
        hash ^= byte;
        hash *= 16777619u;
    }
    return hash;
}

static std::string RegisterSubdividablePrimitiveMesh(
        const std::string& primitive, float size, const std::string& materialVariant,
        Ps1SceneExportResult& result) {
    char keyBuf[112];
    std::snprintf(keyBuf, sizeof(keyBuf), "primitivemesh://%s/%.5f/%08x",
                  primitive.c_str(), size, StableVariantHash(materialVariant));
    const std::string key = keyBuf;
    for (const Ps1ProModelerMeshData& existing : result.proModelerMeshes) {
        if (existing.key == key)
            return key;
    }

    const Mesh source = primitive == "Plane"
        // Match MeshRendererComponent::RebuildMesh(). Starting from two faces
        // discarded the editor's base grid before applying Mesh Subdivider.
        ? Mesh::CreatePlane(size, 10, true)
        : Mesh::CreateCube(size, true);
    Ps1ProModelerMeshData data;
    data.key = key;
    data.positions.reserve(source.GetVertexCount() * 3u);
    data.normals.reserve(source.GetVertexCount() * 3u);
    data.uvs.reserve(source.GetVertexCount() * 2u);
    data.colors.reserve(source.GetVertexCount());
    for (const Vertex& vertex : source.GetVertices()) {
        data.positions.insert(data.positions.end(), {
            vertex.position.x, vertex.position.y, vertex.position.z });
        data.normals.insert(data.normals.end(), {
            vertex.normal.x, vertex.normal.y, vertex.normal.z });
        data.uvs.insert(data.uvs.end(), { vertex.uv.x, vertex.uv.y });
        const auto channel = [](float value) -> uint32_t {
            return static_cast<uint32_t>(std::clamp(
                static_cast<int>(std::lround(value * 255.0f)), 0, 255));
        };
        data.colors.push_back(
            (channel(vertex.color.r) << 24u) |
            (channel(vertex.color.g) << 16u) |
            (channel(vertex.color.b) << 8u) |
            channel(vertex.color.a));
    }
    data.indices = source.GetIndices();
    result.proModelerMeshes.push_back(std::move(data));
    return result.proModelerMeshes.back().key;
}

static std::string RegisterImportedMeshPart(const std::string& path, int partIndex,
                                           const std::string& materialVariant,
                                           Ps1SceneExportResult& result) {
    const std::string key = "primitivemesh://ModelPart/" + std::to_string(partIndex) + "/" +
                            std::to_string(StableVariantHash(path + "\n" + materialVariant));
    for (const auto& existing : result.proModelerMeshes)
        if (existing.key == key) return key;
    const Mesh whole = Mesh::LoadFromFileCpu(AssetManager::Get().ToAbsolute(path));
    const Mesh part = Mesh::ExtractPart(whole, partIndex, true);
    if (!part.GetVertexCount()) throw std::runtime_error("Invalid imported mesh part: " + path);
    Ps1ProModelerMeshData data;
    data.key = key;
    for (const auto& vertex : part.GetVertices()) {
        data.positions.insert(data.positions.end(), {vertex.position.x, vertex.position.y, vertex.position.z});
        data.normals.insert(data.normals.end(), {vertex.normal.x, vertex.normal.y, vertex.normal.z});
        data.uvs.insert(data.uvs.end(), {vertex.uv.x, vertex.uv.y});
        data.colors.push_back(0xffffffffu);
    }
    data.indices = part.GetIndices();
    result.proModelerMeshes.push_back(std::move(data));
    return key;
}

static uint32_t ColorToPackedFromVec4(const glm::vec4& c) {
    return (static_cast<uint32_t>(ToByte01(c.r)) << 24u) |
           (static_cast<uint32_t>(ToByte01(c.g)) << 16u) |
           (static_cast<uint32_t>(ToByte01(c.b)) << 8u) |
           static_cast<uint32_t>(ToByte01(c.a));
}

static glm::vec3 Ps1SkinPositionInGeometry(const SkinnedVertex& sv, const glm::mat4 bones[kMaxBones],
                                           int maxBoneIndex) {
    glm::vec4 pos(0.0f);
    for (int i = 0; i < 4; ++i) {
        const float weight = sv.boneWeights[i];
        if (weight < 1e-6f)
            continue;
        const int boneIndex = std::clamp(static_cast<int>(sv.boneIndices[i] + 0.5f), 0, maxBoneIndex);
        pos += weight * (bones[boneIndex] * glm::vec4(sv.position, 1.0f));
    }
    return glm::vec3(pos);
}

static glm::vec3 Ps1SkinNormalInGeometry(const SkinnedVertex& sv, const glm::mat4 bones[kMaxBones],
                                         int maxBoneIndex) {
    glm::vec3 normal(0.0f);
    for (int i = 0; i < 4; ++i) {
        const float weight = sv.boneWeights[i];
        if (weight < 1e-6f)
            continue;
        const int boneIndex = std::clamp(static_cast<int>(sv.boneIndices[i] + 0.5f), 0, maxBoneIndex);
        const glm::mat3 normalMatrix = glm::mat3(glm::transpose(glm::inverse(bones[boneIndex])));
        normal += weight * (normalMatrix * sv.normal);
    }
    const float len = glm::length(normal);
    return len > 1e-6f ? (normal / len) : glm::vec3(0.0f, 1.0f, 0.0f);
}

static Vertex BakeSkinnedVertexForPs1(const SkeletalModelAsset& model, uint32_t sourceVertexIndex,
                                      const glm::mat4 bones[kMaxBones]) {
    if (sourceVertexIndex >= model.sourceVertices.size())
        return Vertex{ glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec2(0.0f), glm::vec4(1.0f) };

    const SkinnedVertex& sv = model.sourceVertices[sourceVertexIndex];
    const int maxBoneIndex = static_cast<int>(model.bones.size()) - 1;
    const glm::mat4 geometryToWorld =
        sourceVertexIndex < model.vertexGeometryToWorld.size()
        ? model.vertexGeometryToWorld[sourceVertexIndex]
        : model.meshGeometryToWorld;
    const glm::mat3 normalGeometry =
        sourceVertexIndex < model.vertexNormalGeo.size()
        ? model.vertexNormalGeo[sourceVertexIndex]
        : glm::transpose(glm::inverse(glm::mat3(geometryToWorld)));

    const float weightSum = sv.boneWeights.x + sv.boneWeights.y + sv.boneWeights.z + sv.boneWeights.w;
    const glm::vec3 geometryPos = weightSum > 1e-6f && maxBoneIndex >= 0
        ? Ps1SkinPositionInGeometry(sv, bones, maxBoneIndex)
        : sv.position;
    const glm::vec3 geometryNormal = weightSum > 1e-6f && maxBoneIndex >= 0
        ? Ps1SkinNormalInGeometry(sv, bones, maxBoneIndex)
        : sv.normal;

    const glm::vec3 worldPos = glm::vec3(geometryToWorld * glm::vec4(geometryPos, 1.0f));
    const glm::vec3 worldNormal = glm::normalize(normalGeometry * geometryNormal);
    const glm::vec3 displayPos = (worldPos - model.displayCenter) * model.displayScale;
    return Vertex{ displayPos, worldNormal, sv.uv, sv.color };
}

static int DominantBoneIndex(const SkinnedVertex& sv, int maxBoneIndex);

static void ReduceSkinnedTopologyForPs1(const std::vector<Vertex>& sampleVerts,
                                        std::vector<uint32_t>& usedVertices,
                                        std::vector<uint32_t>& compactIndices,
                                        size_t maxTris,
                                        size_t maxVerts,
                                        std::vector<std::vector<uint32_t>>* outClusterSourceVertices = nullptr,
                                        const SkeletalModelAsset* skinModel = nullptr) {
    if (outClusterSourceVertices)
        outClusterSourceVertices->clear();
    const size_t triCount = compactIndices.size() / 3;
    if (triCount == 0)
        return;
    if (triCount <= maxTris && usedVertices.size() <= maxVerts)
        return;

    glm::vec3 bmin = sampleVerts[compactIndices[0]].position;
    glm::vec3 bmax = bmin;
    for (uint32_t idx : compactIndices) {
        if (idx >= sampleVerts.size())
            continue;
        bmin = glm::min(bmin, sampleVerts[idx].position);
        bmax = glm::max(bmax, sampleVerts[idx].position);
    }
    const glm::vec3 ext = glm::max(bmax - bmin, glm::vec3(1e-6f));
    std::vector<uint64_t> vertexRegions(usedVertices.size(), 0u);
    std::vector<glm::vec3> regionMin, regionMax;
    if (skinModel && !skinModel->bones.empty()) {
        regionMin.assign(skinModel->bones.size() + 1, glm::vec3(std::numeric_limits<float>::max()));
        regionMax.assign(regionMin.size(), glm::vec3(std::numeric_limits<float>::lowest()));
        for (size_t vi = 0; vi < usedVertices.size(); ++vi) {
            const auto region = static_cast<uint64_t>(1 + DominantBoneIndex(
                skinModel->sourceVertices[usedVertices[vi]], static_cast<int>(skinModel->bones.size()) - 1));
            vertexRegions[vi] = region;
            regionMin[region] = glm::min(regionMin[region], sampleVerts[vi].position);
            regionMax[region] = glm::max(regionMax[region], sampleVerts[vi].position);
        }
    }
    const int grid = 18;
    auto packCell = [](int x, int y, int z) -> uint64_t {
        return (static_cast<uint64_t>(x & 0x3ff) << 20u) |
               (static_cast<uint64_t>(y & 0x3ff) << 10u) |
               static_cast<uint64_t>(z & 0x3ff);
    };

    auto buildClusteredTopology = [&](int grid,
                                      std::vector<uint32_t>& outUsedVertices,
                                      std::vector<uint32_t>& outIndices,
                                      std::vector<std::vector<uint32_t>>& outSourceVerticesByCluster,
                                      const std::vector<int>* regionGrids = nullptr) -> bool {
        struct SkinnedCluster {
            glm::vec3 posSum{ 0.0f };
            glm::vec3 centroid{ 0.0f };
            uint32_t count = 0;
            uint32_t representative = UINT32_MAX;
            float representativeDist2 = std::numeric_limits<float>::max();
        };

        std::unordered_map<uint64_t, uint32_t> cellToCluster;
        cellToCluster.reserve(maxVerts * 2);
        std::vector<SkinnedCluster> clusters;
        clusters.reserve(maxVerts);
        std::vector<uint32_t> vertexToCluster(usedVertices.size(), UINT32_MAX);

        for (size_t vi = 0; vi < usedVertices.size(); ++vi) {
            const glm::vec3& p = sampleVerts[vi].position;
            // Nearby surfaces in one pose may belong to independent limbs.
            // Do not weld a hand to the head or the two legs together merely
            // because they happen to occupy the same spatial cell.
            const uint64_t region = vertexRegions[vi];
            // A cell sized to the entire body's span erases limb thickness.
            // Fit each bone region separately, so a thin calf keeps distinct
            // front/back and left/right surface samples at a small budget.
            const glm::vec3 origin = region ? regionMin[region] : bmin;
            const glm::vec3 cellExtent = region
                ? glm::max(regionMax[region] - origin, glm::vec3(1e-6f)) : ext;
            const int resolution = regionGrids && region ? (*regionGrids)[region] : grid;
            glm::ivec3 dimensions(resolution);
            if (region) {
                const int longAxis = cellExtent.x >= cellExtent.y && cellExtent.x >= cellExtent.z
                    ? 0 : (cellExtent.y >= cellExtent.z ? 1 : 2);
                for (int axis = 0; axis < 3; ++axis)
                    if (axis != longAxis) dimensions[axis] = std::max(resolution, 2);
            }
            const int ix = std::clamp(static_cast<int>((p.x - origin.x) / cellExtent.x * dimensions.x), 0, dimensions.x - 1);
            const int iy = std::clamp(static_cast<int>((p.y - origin.y) / cellExtent.y * dimensions.y), 0, dimensions.y - 1);
            const int iz = std::clamp(static_cast<int>((p.z - origin.z) / cellExtent.z * dimensions.z), 0, dimensions.z - 1);
            const uint64_t key = packCell(ix, iy, iz) | (region << 30u);
            auto it = cellToCluster.find(key);
            if (it == cellToCluster.end()) {
                const uint32_t clusterIndex = static_cast<uint32_t>(clusters.size());
                it = cellToCluster.emplace(key, clusterIndex).first;
                clusters.push_back({});
            }
            SkinnedCluster& cluster = clusters[it->second];
            cluster.posSum += p;
            ++cluster.count;
            vertexToCluster[vi] = it->second;
        }

        if (clusters.empty() || clusters.size() > maxVerts)
            return false;

        for (SkinnedCluster& cluster : clusters)
            cluster.centroid = cluster.count > 0 ? (cluster.posSum / static_cast<float>(cluster.count)) : glm::vec3(0.0f);

        for (size_t vi = 0; vi < usedVertices.size(); ++vi) {
            const uint32_t clusterIndex = vertexToCluster[vi];
            if (clusterIndex >= clusters.size())
                continue;
            SkinnedCluster& cluster = clusters[clusterIndex];
            const glm::vec3 delta = sampleVerts[vi].position - cluster.centroid;
            const float dist2 = glm::dot(delta, delta);
            if (dist2 < cluster.representativeDist2) {
                cluster.representativeDist2 = dist2;
                cluster.representative = static_cast<uint32_t>(vi);
            }
        }

        std::vector<uint32_t> reducedIndices;
        reducedIndices.reserve(compactIndices.size());
        std::unordered_set<uint64_t> emittedTriangles;
        emittedTriangles.reserve(maxTris * 2);
        auto triKey = [](uint32_t a, uint32_t b, uint32_t c) -> uint64_t {
            uint32_t s0 = a, s1 = b, s2 = c;
            if (s1 < s0) std::swap(s0, s1);
            if (s2 < s1) std::swap(s1, s2);
            if (s1 < s0) std::swap(s0, s1);
            return (static_cast<uint64_t>(s0 & 0x1fffff) << 42u) |
                   (static_cast<uint64_t>(s1 & 0x1fffff) << 21u) |
                   static_cast<uint64_t>(s2 & 0x1fffff);
        };

        for (size_t ti = 0; ti + 2 < compactIndices.size(); ti += 3) {
            const uint32_t originalA = compactIndices[ti + 0];
            const uint32_t originalB = compactIndices[ti + 1];
            const uint32_t originalC = compactIndices[ti + 2];
            if (originalA >= vertexToCluster.size() || originalB >= vertexToCluster.size() || originalC >= vertexToCluster.size())
                continue;
            const uint32_t a = vertexToCluster[originalA];
            const uint32_t b = vertexToCluster[originalB];
            const uint32_t c = vertexToCluster[originalC];
            if (a == b || b == c || a == c)
                continue;
            const uint64_t key = triKey(a, b, c);
            if (!emittedTriangles.insert(key).second)
                continue;
            reducedIndices.push_back(a);
            reducedIndices.push_back(b);
            reducedIndices.push_back(c);
        }

        if (reducedIndices.size() < 3 || (reducedIndices.size() / 3) > maxTris)
            return false;

        std::vector<std::vector<uint32_t>> sourceVerticesByCluster(clusters.size());
        for (size_t vi = 0; vi < usedVertices.size(); ++vi) {
            const uint32_t clusterIndex = vertexToCluster[vi];
            if (clusterIndex < sourceVerticesByCluster.size())
                sourceVerticesByCluster[clusterIndex].push_back(usedVertices[vi]);
        }

        outUsedVertices.resize(clusters.size());
        for (size_t ci = 0; ci < clusters.size(); ++ci) {
            const uint32_t representative = clusters[ci].representative;
            if (representative == UINT32_MAX || representative >= usedVertices.size() || sourceVerticesByCluster[ci].empty())
                return false;
            outUsedVertices[ci] = usedVertices[representative];
        }
        outIndices = std::move(reducedIndices);
        outSourceVerticesByCluster = std::move(sourceVerticesByCluster);
        return true;
    };

    std::vector<uint32_t> bestClusteredUsedVertices;
    std::vector<uint32_t> bestClusteredIndices;
    std::vector<std::vector<uint32_t>> bestClusteredSourceVertices;
    int bestGrid = 0;
    for (int gridCandidate = skinModel ? 1 : 3; gridCandidate <= 32; ++gridCandidate) {
        std::vector<uint32_t> candidateUsedVertices;
        std::vector<uint32_t> candidateIndices;
        std::vector<std::vector<uint32_t>> candidateSourceVertices;
        if (!buildClusteredTopology(gridCandidate, candidateUsedVertices, candidateIndices, candidateSourceVertices))
            continue;
        const size_t candidateTris = candidateIndices.size() / 3;
        const size_t bestTris = bestClusteredIndices.size() / 3;
        if (candidateTris > bestTris ||
            (candidateTris == bestTris && candidateUsedVertices.size() > bestClusteredUsedVertices.size())) {
            bestClusteredUsedVertices = std::move(candidateUsedVertices);
            bestClusteredIndices = std::move(candidateIndices);
            bestClusteredSourceVertices = std::move(candidateSourceVertices);
            bestGrid = gridCandidate;
        }
    }
    if (skinModel && bestGrid > 0 && !regionMin.empty()) {
        // Spend the remaining faces on the largest body regions instead of
        // dropping to an entire coarser grid when one fine grid exceeds budget.
        // The minimum grid retains two samples across a limb's thickness.
        std::vector<size_t> regions;
        for (size_t region = 1; region < regionMin.size(); ++region)
            if (regionMin[region].x != std::numeric_limits<float>::max()) regions.push_back(region);
        auto area = [&](size_t region) {
            const glm::vec3 e = regionMax[region] - regionMin[region];
            return e.x * e.y + e.y * e.z + e.z * e.x;
        };
        std::sort(regions.begin(), regions.end(), [&](size_t a, size_t b) {
            return area(a) != area(b) ? area(a) > area(b) : a < b;
        });
        std::vector<int> regionGrids(regionMin.size(), bestGrid);
        for (int resolution = bestGrid + 1; resolution <= 32; ++resolution) {
            bool improved = false;
            for (size_t region : regions) {
                const int previous = regionGrids[region];
                regionGrids[region] = resolution;
                std::vector<uint32_t> candidateUsedVertices, candidateIndices;
                std::vector<std::vector<uint32_t>> candidateSourceVertices;
                if (buildClusteredTopology(bestGrid, candidateUsedVertices, candidateIndices,
                                           candidateSourceVertices, &regionGrids) &&
                    candidateIndices.size() > bestClusteredIndices.size()) {
                    bestClusteredUsedVertices = std::move(candidateUsedVertices);
                    bestClusteredIndices = std::move(candidateIndices);
                    bestClusteredSourceVertices = std::move(candidateSourceVertices);
                    improved = true;
                } else {
                    regionGrids[region] = previous;
                }
            }
            if (!improved) break;
        }
    }
    if (!bestClusteredUsedVertices.empty() && bestClusteredIndices.size() >= 3) {
        usedVertices = std::move(bestClusteredUsedVertices);
        compactIndices = std::move(bestClusteredIndices);
        if (outClusterSourceVertices)
            *outClusterSourceVertices = std::move(bestClusteredSourceVertices);
        return;
    }

    struct RankedTri {
        size_t triIndex = 0;
        float area = 0.0f;
    };
    std::vector<RankedTri> ranked;
    ranked.reserve(triCount);
    std::unordered_map<uint64_t, RankedTri> bestPerCell;
    bestPerCell.reserve(maxTris * 2);

    for (size_t ti = 0; ti < triCount; ++ti) {
        const uint32_t i0 = compactIndices[ti * 3 + 0];
        const uint32_t i1 = compactIndices[ti * 3 + 1];
        const uint32_t i2 = compactIndices[ti * 3 + 2];
        if (i0 >= sampleVerts.size() || i1 >= sampleVerts.size() || i2 >= sampleVerts.size())
            continue;
        const glm::vec3& a = sampleVerts[i0].position;
        const glm::vec3& b = sampleVerts[i1].position;
        const glm::vec3& c = sampleVerts[i2].position;
        const float area = glm::length(glm::cross(b - a, c - a)) * 0.5f;
        if (!(area > 1e-12f))
            continue;
        ranked.push_back({ ti, area });

        const glm::vec3 center = (a + b + c) * (1.0f / 3.0f);
        const int ix = std::clamp(static_cast<int>((center.x - bmin.x) / ext.x * grid), 0, grid - 1);
        const int iy = std::clamp(static_cast<int>((center.y - bmin.y) / ext.y * grid), 0, grid - 1);
        const int iz = std::clamp(static_cast<int>((center.z - bmin.z) / ext.z * grid), 0, grid - 1);
        const uint64_t key = packCell(ix, iy, iz);
        auto it = bestPerCell.find(key);
        if (it == bestPerCell.end() || area > it->second.area)
            bestPerCell[key] = { ti, area };
    }

    std::sort(ranked.begin(), ranked.end(), [](const RankedTri& a, const RankedTri& b) {
        return a.area > b.area;
    });

    std::vector<size_t> candidateTris;
    candidateTris.reserve(ranked.size());
    std::unordered_set<size_t> chosen;
    chosen.reserve(maxTris * 2);
    for (const auto& [key, tri] : bestPerCell) {
        (void)key;
        if (chosen.insert(tri.triIndex).second)
            candidateTris.push_back(tri.triIndex);
    }
    for (const RankedTri& tri : ranked) {
        if (chosen.insert(tri.triIndex).second)
            candidateTris.push_back(tri.triIndex);
    }

    std::vector<size_t> selectedTris;
    selectedTris.reserve(maxTris);
    std::vector<uint8_t> selectedVert(usedVertices.size(), 0);
    size_t selectedVertCount = 0;
    for (size_t ti : candidateTris) {
        if (selectedTris.size() >= maxTris)
            break;
        uint32_t tri[3] = {
            compactIndices[ti * 3 + 0],
            compactIndices[ti * 3 + 1],
            compactIndices[ti * 3 + 2],
        };
        if (tri[0] >= usedVertices.size() || tri[1] >= usedVertices.size() || tri[2] >= usedVertices.size())
            continue;
        size_t newVerts = 0;
        for (uint32_t idx : tri)
            newVerts += selectedVert[idx] ? 0 : 1;
        if (selectedVertCount + newVerts > maxVerts)
            continue;
        selectedTris.push_back(ti);
        for (uint32_t idx : tri) {
            if (!selectedVert[idx]) {
                selectedVert[idx] = 1;
                ++selectedVertCount;
            }
        }
    }

    if (selectedTris.empty())
        return;

    std::vector<uint32_t> remap(usedVertices.size(), UINT32_MAX);
    std::vector<uint32_t> reducedUsedVertices;
    std::vector<uint32_t> reducedIndices;
    reducedUsedVertices.reserve(selectedVertCount);
    reducedIndices.reserve(selectedTris.size() * 3);
    for (size_t ti : selectedTris) {
        for (int corner = 0; corner < 3; ++corner) {
            const uint32_t oldCompact = compactIndices[ti * 3 + static_cast<size_t>(corner)];
            uint32_t& mapped = remap[oldCompact];
            if (mapped == UINT32_MAX) {
                mapped = static_cast<uint32_t>(reducedUsedVertices.size());
                reducedUsedVertices.push_back(usedVertices[oldCompact]);
            }
            reducedIndices.push_back(mapped);
        }
    }

    usedVertices = std::move(reducedUsedVertices);
    compactIndices = std::move(reducedIndices);
}

struct Ps1AnimatorClipSelection {
    std::shared_ptr<SkeletalModelAsset> clipModel;
    int stackIndex = -1;
    double duration = 0.0;
    float speed = 1.0f;
    float startOffset = 0.0f;
    std::string stateName;
    std::string clipName;
    std::string clipModelPath;
};

static void ReduceCharacterSurfaceForPs1(
    const SkeletalModelAsset& model, const SkeletalModelAsset* clipModel,
    int stackIndex, double duration, const std::vector<Vertex>& bindVertices,
    std::vector<uint32_t>& usedVertices, std::vector<uint32_t>& indices, size_t targetTris) {
    if (bindVertices.empty()) return;
    glm::vec3 minimum = bindVertices.front().position, maximum = minimum;
    for (const Vertex& vertex : bindVertices) {
        minimum = glm::min(minimum, vertex.position);
        maximum = glm::max(maximum, vertex.position);
    }
    const glm::vec3 extent = maximum - minimum;
    const float scale = std::max({extent.x, extent.y, extent.z, 1e-6f});
    std::vector<SkinnedSurfaceVertex> surface(bindVertices.size());
    for (size_t i = 0; i < surface.size(); ++i) {
        const Vertex& vertex = bindVertices[i];
        surface[i].position = {vertex.position.x, vertex.position.y, vertex.position.z};
        surface[i].attributes[0] = vertex.uv.x;
        surface[i].attributes[1] = vertex.uv.y;
    }
    // Motion attributes prevent an edge that looks harmless in bind pose from
    // collapsing an elbow/knee or joining surfaces with different skinning.
    glm::mat4 bones[kMaxBones];
    for (size_t pose = 0; pose < 8; ++pose) {
        if (clipModel && stackIndex >= 0 && duration > 0.0)
            EvaluateRetargetedBoneMatrices(model, *clipModel, stackIndex,
                duration * static_cast<double>(pose) / 8.0, bones);
        else model.EvaluateBoneMatrices({}, 0.0, bones);
        for (size_t i = 0; i < surface.size(); ++i) {
            const glm::vec3 offset = (BakeSkinnedVertexForPs1(model, usedVertices[i], bones).position
                - bindVertices[i].position) / scale;
            for (size_t axis = 0; axis < 3; ++axis)
                surface[i].attributes[2 + pose * 3 + axis] = offset[axis];
        }
    }
    auto reduced = ReduceSkinnedSurface(surface, indices, targetTris);
    if (reduced.indices.empty()) return;
    std::vector<uint32_t> retained;
    retained.reserve(reduced.sourceVertices.size());
    for (uint32_t source : reduced.sourceVertices) retained.push_back(usedVertices[source]);
    usedVertices = std::move(retained);
    indices = std::move(reduced.indices);
}

static std::string RegisterSkinnedAnimMeshesFromJson(
    const json& skinned, Ps1SceneExportResult& result,
    uint16_t& outFrameCount, uint8_t& outFps,
    const Ps1AnimatorClipSelection* selectedClip = nullptr) {
    outFrameCount = 0;
    outFps = 0;

    const std::string modelPath = skinned.value("model", std::string{});
    if (modelPath.empty())
        return {};

    const int ps1Mode = std::clamp(skinned.value("ps1ExportMode", 0), 0, 2);
    if (ps1Mode <= 0)
        return {};

    const fs::path modelAbs = PathUtf8::FromString(AssetManager::Get().ToAbsolute(modelPath));
    std::error_code sizeEc;
    const uintmax_t modelFileSize = fs::file_size(modelAbs, sizeEc);
    const float maxSourceMb = std::clamp(skinned.value("ps1VertexAnimMaxSourceMB", 4.0f), 0.25f, 64.0f);
    const uintmax_t warnSourceBytes =
        static_cast<uintmax_t>(maxSourceMb * 1024.0f * 1024.0f);
    if (!sizeEc && modelFileSize > warnSourceBytes) {
        static std::unordered_set<std::string> warnedLargeSkinnedModels;
        if (warnedLargeSkinnedModels.insert(modelPath).second) {
            MIPSYNC_WARN(
                "PS1 vertex animation source '{}' is large ({:.2f} MB FBX); "
                "export will bake only the configured low-poly PS1 budget.",
                modelPath, static_cast<double>(modelFileSize) / (1024.0 * 1024.0));
        }
    }

    auto model = AssetManager::Get().GetSkeletalModel(modelPath);
    if (!model || model->sourceVertices.empty() || model->sourceIndices.empty()) {
        MIPSYNC_WARN("PS1 vertex animation: skeletal model unavailable '{}'", modelPath);
        return {};
    }
    if (model->sourceVertices.size() > 5000 || (model->sourceIndices.size() / 3) > 2500) {
        MIPSYNC_WARN(
            "PS1 vertex animation source '{}' is high-poly ({} verts / {} tris); "
            "export will decimate to the configured PS1 target.",
            modelPath, model->sourceVertices.size(), model->sourceIndices.size() / 3);
    }

    // The small view-model budget is for short first-person arm clips. Applying
    // it to a long character clip leaves seconds between poses and collapses
    // articulated limbs during linear interpolation. Honour the character
    // settings while retaining the established arm memory budget.
    const bool viewModel = RenderPresetFromJson(skinned, 2u) == 3u;
    const int ps1Fps = ps1Mode == 2
        ? std::clamp(skinned.value("ps1VertexAnimFps", 30), 1, viewModel ? 10 : 30)
        : 1;
    const int ps1MaxFrames = ps1Mode == 2
        ? std::clamp(skinned.value("ps1VertexAnimMaxFrames", 96), 1, viewModel ? 15 : 120)
        : 1;
    const std::shared_ptr<SkeletalModelAsset> clipModel =
        selectedClip && selectedClip->clipModel ? selectedClip->clipModel : model;
    const int stackIndex = ps1Mode == 2
        ? (selectedClip
            ? selectedClip->stackIndex
            : (!model->animationStackIndices.empty()
                ? static_cast<int>(model->animationStackIndices[0]) : -1))
        : -1;
    const double duration = stackIndex >= 0
        ? (selectedClip ? selectedClip->duration
                        : model->GetClipDurationByStackIndex(stackIndex))
        : 0.0;
    const float playbackSpeed = selectedClip ? selectedClip->speed : 1.0f;
    const double playbackStart = selectedClip
        ? static_cast<double>(selectedClip->startOffset) * duration
        : 0.0;
    const int requestedFrames = duration > 0.0
        ? static_cast<int>(std::ceil(duration * static_cast<double>(ps1Fps)))
        : 1;
    const int frameCount = std::clamp(requestedFrames, 1, ps1MaxFrames);
    const bool cappedFrames = duration > 0.0 && requestedFrames > frameCount;
    const int playbackFps = cappedFrames
        ? std::clamp(static_cast<int>(std::lround(static_cast<double>(frameCount) / duration)), 1, ps1Fps)
        : ps1Fps;

    const int meshPartIndex = skinned.value("meshPart", -1);
    uint32_t indexOffset = 0;
    uint32_t indexCount = static_cast<uint32_t>(model->sourceIndices.size());
    if (meshPartIndex >= 0 && static_cast<size_t>(meshPartIndex) < model->meshParts.size()) {
        const auto& part = model->meshParts[static_cast<size_t>(meshPartIndex)];
        indexOffset = part.indexOffset;
        indexCount = part.indexCount;
    }
    if (indexOffset >= model->sourceIndices.size())
        return {};
    indexCount = std::min<uint32_t>(indexCount, static_cast<uint32_t>(model->sourceIndices.size() - indexOffset));
    if (indexCount < 3)
        return {};

    std::vector<uint32_t> remap(model->sourceVertices.size(), UINT32_MAX);
    std::vector<uint32_t> usedVertices;
    usedVertices.reserve(std::min<size_t>(model->sourceVertices.size(), indexCount));
    std::vector<uint32_t> compactIndices;
    compactIndices.reserve(indexCount);
    for (uint32_t ii = 0; ii < indexCount; ++ii) {
        const uint32_t oldIndex = model->sourceIndices[indexOffset + ii];
        if (oldIndex >= remap.size())
            continue;
        if (remap[oldIndex] == UINT32_MAX) {
            remap[oldIndex] = static_cast<uint32_t>(usedVertices.size());
            usedVertices.push_back(oldIndex);
        }
        compactIndices.push_back(remap[oldIndex]);
    }
    if (usedVertices.empty() || compactIndices.size() < 3)
        return {};

    std::vector<std::vector<uint32_t>> clusteredSourceVertices;
    {
        glm::mat4 sampleBones[kMaxBones];
        if (viewModel && stackIndex >= 0 && duration > 0.0 && clipModel)
            EvaluateRetargetedBoneMatrices(*model, *clipModel, stackIndex, 0.0, sampleBones);
        else
            model->EvaluateBoneMatrices({}, 0.0, sampleBones);

        std::vector<Vertex> sampleVerts;
        sampleVerts.reserve(usedVertices.size());
        for (uint32_t oldIndex : usedVertices)
            sampleVerts.push_back(BakeSkinnedVertexForPs1(*model, oldIndex, sampleBones));

        const size_t configuredTargetTris =
            static_cast<size_t>(std::clamp(skinned.value("ps1VertexAnimTargetTris", 320), 32, 4000));
        const size_t configuredTargetVerts =
            static_cast<size_t>(std::clamp(skinned.value("ps1VertexAnimTargetVerts", 1000), 64, 5000));
        size_t targetTris = configuredTargetTris;
        size_t targetVerts = configuredTargetVerts;
        if (meshPartIndex >= 0 && model->meshParts.size() > 1) {
            const size_t partCount = std::max<size_t>(model->meshParts.size(), 1);
            targetTris = std::clamp<size_t>(
                (configuredTargetTris * 4 + partCount - 1) / partCount,
                96,
                configuredTargetTris);
            targetVerts = std::clamp<size_t>(
                targetTris * 3,
                64,
                configuredTargetVerts);
        }
        const size_t beforeVerts = usedVertices.size();
        const size_t beforeTris = compactIndices.size() / 3;
        if (viewModel)
            ReduceSkinnedTopologyForPs1(sampleVerts, usedVertices, compactIndices, targetTris, targetVerts,
                                       &clusteredSourceVertices);
        else
            ReduceCharacterSurfaceForPs1(*model, clipModel.get(), stackIndex, duration,
                sampleVerts, usedVertices, compactIndices, targetTris);
        MIPSYNC_INFO("PS1 vertex animation topology: {}v/{}t -> {}v/{}t (stable across frames, budget {}v/{}t)",
                     beforeVerts, beforeTris, usedVertices.size(), compactIndices.size() / 3,
                     targetVerts, targetTris);
    }

    const size_t sequenceStart = result.skinnedAnimMeshes.size();
    const std::string baseKey = "skinnedanim://" + std::to_string(sequenceStart);
    glm::mat4 bones[kMaxBones];
    for (int frame = 0; frame < frameCount; ++frame) {
        const double time = frameCount > 1
            ? (cappedFrames
                ? (duration * static_cast<double>(frame) / static_cast<double>(frameCount))
                : (static_cast<double>(frame) / static_cast<double>(ps1Fps)))
            : 0.0;
        if (stackIndex >= 0 && duration > 0.0 && clipModel)
            EvaluateRetargetedBoneMatrices(
                *model, *clipModel, stackIndex,
                std::fmod(time * static_cast<double>(playbackSpeed) + playbackStart, duration),
                bones);
        else
            model->EvaluateBoneMatrices({}, 0.0, bones);

        Ps1SkinnedAnimMeshData mesh;
        mesh.key = baseKey + "#" + std::to_string(frame);
        const size_t bakedVertexCount = !clusteredSourceVertices.empty()
            ? clusteredSourceVertices.size()
            : usedVertices.size();
        mesh.positions.reserve(bakedVertexCount * 3);
        mesh.normals.reserve(bakedVertexCount * 3);
        mesh.uvs.reserve(bakedVertexCount * 2);
        mesh.colors.reserve(bakedVertexCount);

        auto appendVertex = [&](const Vertex& v) {
            mesh.positions.insert(mesh.positions.end(), { v.position.x, v.position.y, v.position.z });
            mesh.normals.insert(mesh.normals.end(), { v.normal.x, v.normal.y, v.normal.z });
            mesh.uvs.insert(mesh.uvs.end(), { v.uv.x, v.uv.y });
            mesh.colors.push_back(ColorToPackedFromVec4(v.color));
        };

        if (!clusteredSourceVertices.empty()) {
            for (const auto& sourceCluster : clusteredSourceVertices) {
                glm::vec3 positionSum(0.0f);
                glm::vec3 normalSum(0.0f);
                glm::vec2 uvSum(0.0f);
                glm::vec4 colorSum(0.0f);
                uint32_t count = 0;
                for (uint32_t oldIndex : sourceCluster) {
                    if (oldIndex >= model->sourceVertices.size())
                        continue;
                    const Vertex v = BakeSkinnedVertexForPs1(*model, oldIndex, bones);
                    positionSum += v.position;
                    normalSum += v.normal;
                    uvSum += v.uv;
                    colorSum += v.color;
                    ++count;
                }
                if (count == 0) {
                    appendVertex(Vertex{});
                    continue;
                }
                const float invCount = 1.0f / static_cast<float>(count);
                Vertex averaged{};
                averaged.position = positionSum * invCount;
                const float normalLen2 = glm::dot(normalSum, normalSum);
                averaged.normal = normalLen2 > 1e-8f
                    ? glm::normalize(normalSum)
                    : glm::vec3(0.0f, 1.0f, 0.0f);
                averaged.uv = uvSum * invCount;
                averaged.color = colorSum * invCount;
                appendVertex(averaged);
            }
        } else {
            for (uint32_t oldIndex : usedVertices) {
                const Vertex v = BakeSkinnedVertexForPs1(*model, oldIndex, bones);
                appendVertex(v);
            }
        }
        mesh.indices = compactIndices;

        result.skinnedAnimMeshes.push_back(std::move(mesh));
    }

    const size_t generated = result.skinnedAnimMeshes.size() - sequenceStart;
    if (generated == 0)
        return {};
    outFrameCount = static_cast<uint16_t>(std::min<size_t>(generated, 65535));
    outFps = static_cast<uint8_t>(playbackFps);
    MIPSYNC_INFO("PS1 vertex animation export: {} -> {} frames @ {}fps{}{}",
                 modelPath, outFrameCount, static_cast<int>(outFps),
                 selectedClip && !selectedClip->stateName.empty() ? " from state " : "",
                 selectedClip ? selectedClip->stateName : std::string{});
    return baseKey + "#0";
}

static int DominantBoneIndex(const SkinnedVertex& sv, int maxBoneIndex) {
    int best = 0;
    float bestWeight = sv.boneWeights.x;
    for (int i = 1; i < 4; ++i) {
        if (sv.boneWeights[i] > bestWeight) {
            bestWeight = sv.boneWeights[i];
            best = i;
        }
    }
    return std::clamp(static_cast<int>(sv.boneIndices[best] + 0.5f), 0, maxBoneIndex);
}

static glm::mat4 DisplayBoneMatrixForPs1(const SkeletalModelAsset& model, int boneIndex,
                                         const glm::mat4& geometryToWorld,
                                         const glm::mat4 bones[kMaxBones]) {
    const int safeBone = std::clamp(boneIndex, 0, kMaxBones - 1);
    const glm::mat4 boneToGeometry =
        static_cast<size_t>(safeBone) < model.bones.size()
        ? glm::inverse(model.bones[static_cast<size_t>(safeBone)].bindGeometryToBone)
        : glm::mat4(1.0f);
    glm::mat4 out = geometryToWorld * bones[safeBone] * boneToGeometry;
    out[3] = glm::vec4((glm::vec3(out[3]) - model.displayCenter) * model.displayScale, 1.0f);
    return out;
}

static int16_t ToMatrix12_4(float v) {
    return ClampI16(static_cast<int>(std::lround(v * 4096.0f)));
}

static glm::mat3 ExtractOrthonormalBasis(const glm::mat4& m) {
    glm::vec3 x(m[0]);
    glm::vec3 y(m[1]);
    glm::vec3 z(m[2]);

    if (!std::isfinite(glm::dot(x, x)) || glm::length(x) <= 1e-8f)
        x = glm::vec3(1.0f, 0.0f, 0.0f);
    else
        x = glm::normalize(x);

    y -= x * glm::dot(y, x);
    if (!std::isfinite(glm::dot(y, y)) || glm::length(y) <= 1e-8f) {
        const glm::vec3 fallback = std::abs(x.y) < 0.9f
            ? glm::vec3(0.0f, 1.0f, 0.0f)
            : glm::vec3(0.0f, 0.0f, 1.0f);
        y = glm::normalize(fallback - x * glm::dot(fallback, x));
    } else {
        y = glm::normalize(y);
    }

    z = glm::cross(x, y);
    if (!std::isfinite(glm::dot(z, z)) || glm::length(z) <= 1e-8f)
        z = glm::vec3(0.0f, 0.0f, 1.0f);
    else
        z = glm::normalize(z);

    return glm::mat3(x, y, z);
}

static glm::mat3 Ps1RotationMatrixFromEuler(const glm::vec3& eulerDegrees) {
    const glm::mat4 rot =
        glm::rotate(glm::mat4(1.0f), glm::radians(eulerDegrees.y), glm::vec3(0.0f, 1.0f, 0.0f)) *
        glm::rotate(glm::mat4(1.0f), glm::radians(eulerDegrees.x), glm::vec3(1.0f, 0.0f, 0.0f)) *
        glm::rotate(glm::mat4(1.0f), glm::radians(eulerDegrees.z), glm::vec3(0.0f, 0.0f, 1.0f));
    return glm::mat3(rot);
}

static Ps1RigidAnimFrame RigidAnimFrameFromMatrix(const glm::mat4& m,
                                                  const glm::vec3& rootPos,
                                                  const glm::vec3& rootRotation,
                                                  const glm::vec3& rootScale,
                                                  const glm::vec3& localPivot,
                                                  const glm::vec3& axisScale,
                                                  float displayScale) {
    Ps1RigidAnimFrame out;

    const glm::mat3 rootBasis = Ps1RotationMatrixFromEuler(rootRotation);
    const glm::mat3 localBasis = ExtractOrthonormalBasis(m);
    const glm::mat3 basis = rootBasis * localBasis;
    const glm::vec3 pivotDisplay = localPivot * axisScale * displayScale;
    const glm::vec3 localPos = glm::vec3(m[3]) + localBasis * pivotDisplay;
    const glm::vec3 pos = rootPos + rootBasis * (localPos * rootScale);
    out.position[0] = pos.x; out.position[1] = pos.y; out.position[2] = pos.z;
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col)
            out.matrix[row][col] = ToMatrix12_4(basis[col][row] * rootScale[row]);
    }
    return out;
}

static int GetParentBoneIndex(const SkeletalModelAsset& model, int boneIndex) {
    if (boneIndex < 0 || static_cast<size_t>(boneIndex) >= model.bones.size())
        return -1;
    ufbx_node* parentNode = model.bones[boneIndex].node ? model.bones[boneIndex].node->parent : nullptr;
    if (!parentNode)
        return -1;
    for (size_t i = 0; i < model.bones.size(); ++i) {
        if (model.bones[i].node == parentNode) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

static bool BoneNameContains(const SkeletalModelAsset& model, int boneIndex,
                             const char* needle) {
    if (boneIndex < 0 || static_cast<size_t>(boneIndex) >= model.bones.size())
        return false;
    std::string name = model.bones[static_cast<size_t>(boneIndex)].name;
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return name.find(needle) != std::string::npos;
}

// A Mixamo shoulder is a short helper joint inside the torso silhouette.
// Attaching its surface weights to UpperArm makes the collar rotate with the
// arm and protrude above the shoulder. Fold it into the nearest torso ancestor;
// the subsequent triangle split creates a clean torso/upper-arm boundary.
static int CollapseShoulderToTorso(const SkeletalModelAsset& model, int boneIndex) {
    if (!BoneNameContains(model, boneIndex, "shoulder"))
        return boneIndex;

    int current = GetParentBoneIndex(model, boneIndex);
    int nearestParent = current;
    while (current >= 0) {
        if (BoneNameContains(model, current, "spine") ||
            BoneNameContains(model, current, "chest"))
            return current;
        current = GetParentBoneIndex(model, current);
    }
    return nearestParent >= 0 ? nearestParent : boneIndex;
}

// Toe helper joints are useful for smooth desktop skinning, but turning them
// into independent rigid PS1 parts breaks an otherwise solid low-poly shoe
// into small pieces. Keep the complete shoe attached to its Foot ancestor.
static int CollapseToeToFoot(const SkeletalModelAsset& model, int boneIndex) {
    if (!BoneNameContains(model, boneIndex, "toe"))
        return boneIndex;

    int current = GetParentBoneIndex(model, boneIndex);
    int nearestParent = current;
    while (current >= 0) {
        if (BoneNameContains(model, current, "foot"))
            return current;
        current = GetParentBoneIndex(model, current);
    }
    return nearestParent >= 0 ? nearestParent : boneIndex;
}

static int CanonicalRigidBone(const SkeletalModelAsset& model, int boneIndex) {
    boneIndex = CollapseShoulderToTorso(model, boneIndex);
    boneIndex = CollapseToeToFoot(model, boneIndex);
    if (!BoneNameContains(model, boneIndex, "spine"))
        return boneIndex;

    // A classic segmented character uses one rigid torso shell. Mapping the
    // short Spine/Spine1/Spine2 helper chain to its middle joint prevents the
    // jacket/chest from being cut into several unrelated rigid fragments.
    int firstSpine = -1;
    int middleSpine = -1;
    for (size_t i = 0; i < model.bones.size(); ++i) {
        if (!BoneNameContains(model, static_cast<int>(i), "spine"))
            continue;
        if (firstSpine < 0)
            firstSpine = static_cast<int>(i);
        std::string name = model.bones[i].name;
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        if (name.find("spine1") != std::string::npos)
            middleSpine = static_cast<int>(i);
    }
    return middleSpine >= 0 ? middleSpine : (firstSpine >= 0 ? firstSpine : boneIndex);
}

static int AccessoryHeadBone(const SkeletalModelAsset& model,
                             const std::string& meshName) {
    std::string lower = meshName;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    if (lower.find("hat") == std::string::npos &&
        lower.find("helmet") == std::string::npos &&
        lower.find("headwear") == std::string::npos &&
        lower.find("headdress") == std::string::npos)
        return -1;

    int fallback = -1;
    for (size_t i = 0; i < model.bones.size(); ++i) {
        std::string boneName = model.bones[i].name;
        std::transform(boneName.begin(), boneName.end(), boneName.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (boneName == "head" || boneName.ends_with(":head") ||
            boneName.ends_with("_head"))
            return static_cast<int>(i);
        if (fallback < 0 && boneName.find("head") != std::string::npos &&
            boneName.find("headtop") == std::string::npos)
            fallback = static_cast<int>(i);
    }
    return fallback;
}

static int DominantCanonicalRigidBone(const SkeletalModelAsset& model,
                                      const SkinnedVertex& vertex,
                                      int maxBoneIndex) {
    float weights[kMaxBones] = { 0.0f };
    for (int i = 0; i < 4; ++i) {
        if (vertex.boneWeights[i] <= 0.0f)
            continue;
        int bone = std::clamp(
            static_cast<int>(vertex.boneIndices[i] + 0.5f), 0, maxBoneIndex);
        bone = CanonicalRigidBone(model, bone);
        weights[bone] += vertex.boneWeights[i];
    }
    int bestBone = 0;
    float bestWeight = -1.0f;
    for (int bone = 0; bone <= maxBoneIndex; ++bone) {
        if (weights[bone] > bestWeight) {
            bestWeight = weights[bone];
            bestBone = bone;
        }
    }
    return bestBone;
}

struct RigidSplitGeometry {
    std::vector<SkinnedVertex> vertices;
    std::vector<glm::mat4> geometryToWorld;
    std::unordered_map<int, std::vector<uint32_t>> triangles;
    size_t mixedTriangleCount = 0;
};

static RigidSplitGeometry BuildRigidSplitGeometry(const SkeletalModelAsset& model,
                                                   uint32_t indexOffset,
                                                   uint32_t indexCount,
                                                   int maxBoneIndex,
                                                   bool seamFill,
                                                   int forcedBone = -1) {
    RigidSplitGeometry out;
    out.vertices = model.sourceVertices;
    out.geometryToWorld = model.vertexGeometryToWorld;
    if (out.geometryToWorld.size() < out.vertices.size())
        out.geometryToWorld.resize(out.vertices.size(), model.meshGeometryToWorld);

    // Keep every authored face intact. A previous implementation subdivided
    // mixed arm faces into several triangles and assigned each fragment to a
    // different rigid bone. Those artificial cuts cannot remain watertight
    // once the bones move independently, so low-poly characters visibly tore
    // into triangular shards on PS1 even though the source FBX was sound.
    auto dominantTriangleBone = [&](const uint32_t indices[3]) {
        float scores[kMaxBones] = { 0.0f };
        for (int corner = 0; corner < 3; ++corner) {
            const SkinnedVertex& vertex = model.sourceVertices[indices[corner]];
            for (int influence = 0; influence < 4; ++influence) {
                const float weight = vertex.boneWeights[influence];
                if (weight <= 0.0f)
                    continue;
                int bone = std::clamp(
                    static_cast<int>(vertex.boneIndices[influence] + 0.5f),
                    0, maxBoneIndex);
                bone = CanonicalRigidBone(model, bone);
                scores[bone] += weight;
            }
        }
        int bestBone = 0;
        float bestScore = -1.0f;
        for (int bone = 0; bone <= maxBoneIndex; ++bone) {
            if (scores[bone] > bestScore) {
                bestScore = scores[bone];
                bestBone = bone;
            }
        }
        return bestBone;
    };

    for (uint32_t ii = 0; ii + 2 < indexCount; ii += 3) {
        const uint32_t original[3] = {
            model.sourceIndices[indexOffset + ii + 0],
            model.sourceIndices[indexOffset + ii + 1],
            model.sourceIndices[indexOffset + ii + 2],
        };
        if (original[0] >= model.sourceVertices.size() ||
            original[1] >= model.sourceVertices.size() ||
            original[2] >= model.sourceVertices.size())
            continue;

        // A hat/helmet is a rigid shell around the head. Splitting blended
        // weights between Head and Spine makes part of that shell follow the
        // torso and exposes the skull during animation. Keep every authored
        // face intact and attach the whole accessory to Head on PS1.
        if (forcedBone >= 0 && forcedBone <= maxBoneIndex) {
            auto& dst = out.triangles[forcedBone];
            dst.insert(dst.end(), { original[0], original[1], original[2] });
            continue;
        }

        const int bone[3] = {
            DominantCanonicalRigidBone(model, model.sourceVertices[original[0]], maxBoneIndex),
            DominantCanonicalRigidBone(model, model.sourceVertices[original[1]], maxBoneIndex),
            DominantCanonicalRigidBone(model, model.sourceVertices[original[2]], maxBoneIndex),
        };
        const bool mixed = bone[0] != bone[1] || bone[1] != bone[2];
        if (mixed)
            ++out.mixedTriangleCount;
        const int groupBone = dominantTriangleBone(original);
        auto& dst = out.triangles[groupBone];
        dst.insert(dst.end(), { original[0], original[1], original[2] });
    }
    (void)seamFill;
    return out;
}

static const AnimatorStateDef* FindAnimatorStateForPs1(const AnimatorControllerAsset& controller,
                                                       const std::string& stateName) {
    if (!stateName.empty()) {
        for (const AnimatorStateDef& state : controller.states) {
            if (state.name == stateName)
                return &state;
        }
    }
    if (!controller.defaultState.empty()) {
        for (const AnimatorStateDef& state : controller.states) {
            if (state.name == controller.defaultState)
                return &state;
        }
    }
    return controller.states.empty() ? nullptr : &controller.states[0];
}

static Ps1AnimatorClipSelection ResolvePs1AnimatorClip(const std::string& meshModelPath,
                                                       const std::shared_ptr<SkeletalModelAsset>& meshModel,
                                                       const json* animator) {
    Ps1AnimatorClipSelection out;
    out.clipModel = meshModel;
    out.clipModelPath = meshModelPath;
    if (meshModel && !meshModel->animationStackIndices.empty()) {
        out.stackIndex = static_cast<int>(meshModel->animationStackIndices[0]);
        out.duration = meshModel->GetClipDurationByStackIndex(out.stackIndex);
    }

    if (!animator || !animator->value("enabled", true))
        return out;

    const std::string controllerPath = animator->value("controller", std::string{});
    if (controllerPath.empty())
        return out;

    std::string error;
    auto controller = AssetManager::Get().GetAnimatorController(controllerPath, error);
    if (!controller) {
        MIPSYNC_WARN("PS1 rigid bone export: animator controller '{}' unavailable: {}",
                     controllerPath, error);
        return out;
    }

    const AnimatorStateDef* state =
        FindAnimatorStateForPs1(*controller, animator->value("state", std::string{}));
    if (!state)
        return out;

    const std::string animatorModelPath = animator->value("model", std::string{});
    std::string clipModelPath = !state->clipSourceModelPath.empty()
        ? state->clipSourceModelPath
        : (!controller->sourceModelPath.empty()
            ? controller->sourceModelPath
            : (!animatorModelPath.empty() ? animatorModelPath : meshModelPath));

    auto clipModel = (clipModelPath == meshModelPath)
        ? meshModel
        : AssetManager::Get().GetSkeletalModel(clipModelPath);
    if (!clipModel) {
        MIPSYNC_WARN("PS1 rigid bone export: state '{}' clip model '{}' unavailable; using mesh model clip",
                     state->name, clipModelPath);
        return out;
    }

    const int stackIndex = clipModel->ResolveClipStackIndex(state->clipName, state->clipStackIndex);
    if (stackIndex < 0) {
        MIPSYNC_WARN("PS1 rigid bone export: state '{}' clip '{}' has no stack; using mesh model clip",
                     state->name, state->clipName);
        return out;
    }

    out.clipModel = clipModel;
    out.clipModelPath = clipModelPath;
    out.stackIndex = stackIndex;
    out.duration = clipModel->GetClipDurationByStackIndex(stackIndex);
    out.speed = std::isfinite(state->speed) && state->speed > 0.001f ? state->speed : 1.0f;
    out.startOffset = std::isfinite(state->startOffset)
        ? std::clamp(state->startOffset, 0.0f, 1.0f)
        : 0.0f;
    out.stateName = state->name;
    out.clipName = state->clipName;
    MIPSYNC_INFO("PS1 rigid bone export: animator state '{}' clip '{}' model '{}' stack {}",
                 out.stateName, out.clipName, out.clipModelPath, out.stackIndex);
    return out;
}

static Ps1AnimatorClipSelection ResolvePs1AnimatorStateClip(
    const std::string& meshModelPath,
    const std::shared_ptr<SkeletalModelAsset>& meshModel,
    const json* animator,
    const AnimatorControllerAsset& controller,
    const AnimatorStateDef* state) {
    Ps1AnimatorClipSelection out;
    if (!state)
        return out;

    const std::string animatorModelPath =
        animator ? animator->value("model", std::string{}) : std::string{};
    const std::string clipModelPath = !state->clipSourceModelPath.empty()
        ? state->clipSourceModelPath
        : (!controller.sourceModelPath.empty()
            ? controller.sourceModelPath
            : (!animatorModelPath.empty() ? animatorModelPath : meshModelPath));
    auto clipModel = clipModelPath == meshModelPath
        ? meshModel
        : AssetManager::Get().GetSkeletalModel(clipModelPath);
    if (!clipModel)
        return out;

    const int stackIndex =
        clipModel->ResolveClipStackIndex(state->clipName, state->clipStackIndex);
    if (stackIndex < 0)
        return out;

    out.clipModel = clipModel;
    out.clipModelPath = clipModelPath;
    out.stackIndex = stackIndex;
    out.duration = clipModel->GetClipDurationByStackIndex(stackIndex);
    out.speed = std::isfinite(state->speed) && state->speed > 0.001f
        ? state->speed
        : 1.0f;
    out.startOffset = std::isfinite(state->startOffset)
        ? std::clamp(state->startOffset, 0.0f, 1.0f)
        : 0.0f;
    out.stateName = state->name;
    out.clipName = state->clipName;
    return out;
}

struct Ps1AnimatorClipSet {
    Ps1AnimatorClipSelection idle;
    Ps1AnimatorClipSelection walk;
    Ps1AnimatorClipSelection aim;
    Ps1AnimatorClipSelection trigger;
    uint16_t triggerParameterHash = 0;
    uint8_t actionCondition = 0;
    float actionThreshold = 0.0f;
    uint16_t triggerExitDurationQ8 = 0;
    uint16_t triggerTransitionDurationQ8 = 0;
};

static uint16_t AnimatorParameterHash(const std::string& name) {
    uint32_t hash = 2166136261u;
    for (unsigned char c : name) {
        hash ^= c;
        hash *= 16777619u;
    }
    hash ^= hash >> 16u;
    const uint16_t folded = static_cast<uint16_t>(hash & 0xFFFFu);
    return folded != 0 ? folded : 1u;
}

static Ps1AnimatorClipSet ResolvePs1AnimatorClips(
    const std::string& meshModelPath,
    const std::shared_ptr<SkeletalModelAsset>& meshModel,
    const json* animator) {
    Ps1AnimatorClipSet clips;
    // The serialized Animator state is the editor's current preview state. It
    // may legitimately be "Run" when the scene is saved, but that must not
    // redefine the PS1 runtime's idle clip. Start with the mesh's own default
    // clip, then resolve idle/walk/aim from the controller graph below.
    clips.idle = ResolvePs1AnimatorClip(meshModelPath, meshModel, nullptr);
    if (!animator || !animator->value("enabled", true))
        return clips;

    const std::string controllerPath = animator->value("controller", std::string{});
    if (controllerPath.empty())
        return clips;

    std::string error;
    auto controller = AssetManager::Get().GetAnimatorController(controllerPath, error);
    if (!controller)
        return clips;

    const AnimatorStateDef* idleState =
        FindAnimatorStateForPs1(*controller, controller->defaultState);
    const AnimatorStateDef* walkState = nullptr;
    const AnimatorStateDef* aimState = nullptr;
    const AnimatorStateDef* triggerState = nullptr;
    const AnimatorTransitionDef* triggerExitTransition = nullptr;
    std::string triggerParameter;
    for (const AnimatorTransitionDef& transition : controller->transitions) {
        for (const AnimatorTransitionCondition& condition : transition.conditions) {
            const bool positiveCondition =
                condition.mode == AnimatorConditionMode::Greater ||
                condition.mode == AnimatorConditionMode::IfTrue ||
                (condition.mode == AnimatorConditionMode::Equals && condition.threshold > 0.5f);
            const bool negativeCondition =
                condition.mode == AnimatorConditionMode::Less ||
                condition.mode == AnimatorConditionMode::IfFalse ||
                (condition.mode == AnimatorConditionMode::Equals && condition.threshold <= 0.5f);
            if (condition.parameter == "Speed" || condition.parameter == "Moving") {
                if (positiveCondition && !walkState)
                    walkState = FindAnimatorStateForPs1(*controller, transition.toState);
                else if (negativeCondition)
                    idleState = FindAnimatorStateForPs1(*controller, transition.toState);
            } else if (positiveCondition && !aimState &&
                       (condition.parameter == "Aim" || condition.parameter == "Aiming")) {
                aimState = FindAnimatorStateForPs1(*controller, transition.toState);
            } else if (!triggerState && (positiveCondition ||
                        transition.fromState == controller->defaultState ||
                        transition.fromState == kAnimatorAnyStateName)) {
                const auto parameter = std::find_if(
                    controller->parameters.begin(), controller->parameters.end(),
                    [&](const AnimatorParameterDef& value) {
                        return value.name == condition.parameter &&
                               (value.type == AnimatorParamType::Trigger ||
                                transition.fromState == controller->defaultState ||
                                transition.fromState == kAnimatorAnyStateName);
                    });
                if (parameter != controller->parameters.end()) {
                    triggerState = FindAnimatorStateForPs1(*controller, transition.toState);
                    triggerParameter = condition.parameter;
                    if (parameter->type != AnimatorParamType::Trigger) {
                        clips.actionCondition = static_cast<uint8_t>(condition.mode) + 1u;
                        clips.actionThreshold = condition.threshold;
                    }
                }
            }
        }
    }

    const Ps1AnimatorClipSelection resolvedIdle = ResolvePs1AnimatorStateClip(
        meshModelPath, meshModel, animator, *controller, idleState);
    if (resolvedIdle.stackIndex >= 0)
        clips.idle = resolvedIdle;
    clips.walk = ResolvePs1AnimatorStateClip(
        meshModelPath, meshModel, animator, *controller, walkState);
    clips.aim = ResolvePs1AnimatorStateClip(
        meshModelPath, meshModel, animator, *controller, aimState);
    clips.trigger = ResolvePs1AnimatorStateClip(
        meshModelPath, meshModel, animator, *controller, triggerState);
    if (triggerState) {
        for (const AnimatorTransitionDef& transition : controller->transitions) {
            if (transition.fromState == triggerState->name && transition.hasExitTime) {
                triggerExitTransition = &transition;
                break;
            }
        }
    }
    if (clips.trigger.stackIndex >= 0 && !triggerParameter.empty()) {
        clips.triggerParameterHash = AnimatorParameterHash(triggerParameter);
        if (triggerExitTransition && clips.trigger.duration > 0.0 &&
            clips.trigger.speed > 0.001f) {
            /* Exit Time is elapsed normalized state time. Start Offset only
             * selects the source pose at state entry; subtracting it here
             * makes a state with Start Offset 0.29 / Exit Time 0.30 disappear
             * in less than one PS1 frame. */
            const double exitTime = static_cast<double>(triggerExitTransition->exitTime);
            if (std::isfinite(exitTime) && exitTime <= 1.0) {
                const double elapsedNormalized = std::max(0.0, exitTime);
                const double seconds = elapsedNormalized * clips.trigger.duration /
                                       static_cast<double>(clips.trigger.speed);
                clips.triggerExitDurationQ8 = static_cast<uint16_t>(std::clamp(
                    static_cast<int>(std::ceil(seconds * 256.0)), 1, 65535));
            }
            const double transitionSeconds =
                static_cast<double>(triggerExitTransition->duration);
            if (std::isfinite(transitionSeconds) && transitionSeconds > 0.0) {
                clips.triggerTransitionDurationQ8 = static_cast<uint16_t>(std::clamp(
                    static_cast<int>(std::ceil(transitionSeconds * 256.0)), 1, 65535));
            }
        }
    }
    MIPSYNC_INFO("PS1 rigid animator clips: idle='{}', walk='{}', aim='{}', trigger='{}'",
                 clips.idle.stateName,
                 clips.walk.stateName,
                 clips.aim.stateName,
                 clips.trigger.stateName);
    return clips;
}

static bool RegisterRigidBonePartsFromJson(const json& skinned, Ps1SceneExportResult& result,
                                           uint32_t& nextId,
                                           const Ps1ExportedEntity& baseEntity,
                                           const glm::vec3& rootPosition,
                                           const glm::vec3& rootRotation,
                                           const glm::vec3& rootScale,
                                           uint32_t controlRootEntityId,
                                           const json* animator) {
    const std::string modelPath = skinned.value("model", std::string{});
    if (modelPath.empty())
        return false;

    auto model = AssetManager::Get().GetSkeletalModel(modelPath);
    if (!model || model->sourceVertices.empty() || model->sourceIndices.empty() || model->bones.empty())
        return false;

    const int ps1ExportMode = std::clamp(skinned.value("ps1ExportMode", 0), 0, 2);
    const Ps1AnimatorClipSet clips = ResolvePs1AnimatorClips(modelPath, model, animator);
    const Ps1AnimatorClipSelection& clip = clips.idle;
    const int stackIndex = ps1ExportMode == 2 ? clip.stackIndex : -1;
    const double duration = stackIndex >= 0 ? clip.duration : 0.0;
    const int requestedRigidFps =
        skinned.value("ps1RigidAnimFps", skinned.value("ps1VertexAnimFps", 30));
    const int animFps = std::clamp(requestedRigidFps <= 12 ? 30 : requestedRigidFps, 12, 30);
    const int maxFrames = std::clamp(
        std::max(skinned.value("ps1VertexAnimMaxFrames", 96), 96),
        1,
        240);
    const int frameCount = (ps1ExportMode == 2 && duration > 0.0)
        ? std::clamp(static_cast<int>(std::ceil(duration * static_cast<double>(animFps))), 1, maxFrames)
        : 1;

    const int meshPartIndex = skinned.value("meshPart", -1);
    uint32_t indexOffset = 0;
    uint32_t indexCount = static_cast<uint32_t>(model->sourceIndices.size());
    if (meshPartIndex >= 0 && static_cast<size_t>(meshPartIndex) < model->meshParts.size()) {
        const auto& part = model->meshParts[static_cast<size_t>(meshPartIndex)];
        indexOffset = part.indexOffset;
        indexCount = part.indexCount;
    }
    if (indexOffset >= model->sourceIndices.size())
        return false;
    indexCount = std::min<uint32_t>(indexCount, static_cast<uint32_t>(model->sourceIndices.size() - indexOffset));
    if (indexCount < 3)
        return false;

    const int maxBoneIndex = static_cast<int>(std::min<size_t>(model->bones.size(), kMaxBones)) - 1;
    if (maxBoneIndex < 0)
        return false;

    const int accessoryBone = AccessoryHeadBone(*model, baseEntity.name);
    RigidSplitGeometry splitGeometry =
        BuildRigidSplitGeometry(*model, indexOffset, indexCount, maxBoneIndex,
                                baseEntity.seamFill, accessoryBone);
    std::unordered_map<int, std::vector<uint32_t>> initialTriangles =
        std::move(splitGeometry.triangles);
    MIPSYNC_INFO(
        "PS1 rigid partition: {} mixed-weight triangles, authored topology preserved (Seam FX {})",
        splitGeometry.mixedTriangleCount,
        baseEntity.seamFill ? "ON" : "OFF");
    if (accessoryBone >= 0) {
        MIPSYNC_INFO("PS1 rigid accessory: '{}' attached wholly to bone '{}'",
                     baseEntity.name,
                     model->bones[static_cast<size_t>(accessoryBone)].name);
    }

    struct TempBoneCount {
        int bone = 0;
        size_t triCount = 0;
    };
    std::vector<TempBoneCount> activeBones;
    for (auto& [b, tris] : initialTriangles) {
        if (!tris.empty()) {
            activeBones.push_back({ b, tris.size() / 3 });
        }
    }
    std::sort(activeBones.begin(), activeBones.end(), [](const TempBoneCount& a, const TempBoneCount& b) {
        return a.triCount > b.triCount;
    });

    // A standard Mixamo body needs enough rigid parts to retain the major
    // spine, upper/lower arm, hand, upper/lower leg and foot bones. Shoulder
    // helper weights are folded into UpperArm before this budget is applied;
    // fingers and toes still collapse into their nearest retained parent.
    const size_t maxRigidPartsPerSkinnedMesh =
        static_cast<size_t>(std::clamp(skinned.value("ps1RigidBoneMaxParts", 20), 1, 32));
    std::unordered_set<int> keptBones;
    auto lowerBoneName = [](std::string text) {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        return text;
    };
    auto contains = [](const std::string& text, const char* needle) {
        return text.find(needle) != std::string::npos;
    };
    auto rigidBonePriority = [&](int bone) {
        if (bone < 0 || static_cast<size_t>(bone) >= model->bones.size())
            return 0;
        const std::string name = lowerBoneName(model->bones[static_cast<size_t>(bone)].name);
        if (contains(name, "thumb") || contains(name, "index") || contains(name, "middle") ||
            contains(name, "ring") || contains(name, "pinky"))
            return 0;
        if (contains(name, "leftarm") || contains(name, "rightarm"))
            return 9000;
        if (contains(name, "forearm") || contains(name, "lowerarm"))
            return 8900;
        if (contains(name, "lefthand") || contains(name, "righthand") ||
            contains(name, "wrist"))
            return 8800;
        if (contains(name, "hips") || contains(name, "pelvis"))
            return 8600;
        if (contains(name, "spine"))
            return 8500;
        if (contains(name, "neck") || contains(name, "head"))
            return 8400;
        if (contains(name, "upleg") || contains(name, "thigh"))
            return 8200;
        if (contains(name, "leftleg") || contains(name, "rightleg") ||
            contains(name, "calf") || contains(name, "shin"))
            return 8100;
        if (contains(name, "foot"))
            return 8000;
        if (contains(name, "shoulder"))
            return 7600;
        return 0;
    };
    std::vector<TempBoneCount> selectedBones = activeBones;
    std::sort(selectedBones.begin(), selectedBones.end(), [&](const TempBoneCount& a, const TempBoneCount& b) {
        const int pa = rigidBonePriority(a.bone);
        const int pb = rigidBonePriority(b.bone);
        if (pa != pb)
            return pa > pb;
        return a.triCount > b.triCount;
    });
    const size_t numKept = std::min<size_t>(selectedBones.size(), maxRigidPartsPerSkinnedMesh);
    for (size_t i = 0; i < numKept; ++i) {
        keptBones.insert(selectedBones[i].bone);
    }

    // Redirect discarded bone triangles recursively up the parent hierarchy to their closest kept ancestor
    std::unordered_map<int, int> boneRedirect;
    for (int b = 0; b <= maxBoneIndex; ++b) {
        if (keptBones.count(b)) {
            boneRedirect[b] = b;
        } else {
            int curr = b;
            int redirect = -1;
            while (curr >= 0) {
                int parent = GetParentBoneIndex(*model, curr);
                if (parent < 0)
                    break;
                if (keptBones.count(parent)) {
                    redirect = parent;
                    break;
                }
                curr = parent;
            }
            if (redirect < 0) {
                redirect = activeBones.empty() ? 0 : activeBones[0].bone;
            }
            boneRedirect[b] = redirect;
        }
    }

    struct BoneGroup {
        int bone = 0;
        uint32_t triCount = 0;
        uint16_t targetTris = 64;
        uint16_t targetVerts = 192;
        std::vector<uint32_t> indices;
    };
    std::unordered_map<int, BoneGroup> groups;
    for (auto& [b, tris] : initialTriangles) {
        if (tris.empty())
            continue;
        int redirect = boneRedirect[b];
        BoneGroup& group = groups[redirect];
        group.bone = redirect;
        group.triCount += static_cast<uint32_t>(tris.size() / 3);
        group.indices.insert(group.indices.end(), tris.begin(), tris.end());
    }

    std::vector<BoneGroup> ordered;
    ordered.reserve(groups.size());
    for (auto& [_, group] : groups) {
        if (group.triCount >= 1)
            ordered.push_back(std::move(group));
    }
    std::sort(ordered.begin(), ordered.end(), [](const BoneGroup& a, const BoneGroup& b) {
        return a.triCount > b.triCount;
    });

    if (ordered.empty())
        return false;

    const size_t configuredTargetTris =
        static_cast<size_t>(std::clamp(skinned.value("ps1VertexAnimTargetTris", 320), 32, 2000));
    const size_t totalSourceTris = std::accumulate(
        ordered.begin(), ordered.end(), size_t{0},
        [](size_t sum, const BoneGroup& group) { return sum + static_cast<size_t>(group.triCount); });
    const size_t originalSourceTris = indexCount / 3u;
    // Clean cuts are limited to moving limbs, so a low-poly source stays well
    // below the former all-bones split. Preserve that topology; simplifying
    // separate rigid parts opens holes at UV islands and joint boundaries.
    const bool preserveLowPolyRigidMesh =
        totalSourceTris <= 1000u ||
        (originalSourceTris <= 1200u && totalSourceTris <= 1600u);
    const size_t performanceBudget = std::clamp<size_t>(
        std::min<size_t>(configuredTargetTris, std::max<size_t>(originalSourceTris, 480u)),
        480u, 1000u);
    const size_t rigidTotalTargetTris = preserveLowPolyRigidMesh
        ? totalSourceTris
        : performanceBudget;
    size_t assignedTargetTris = 0;
    for (BoneGroup& group : ordered) {
        size_t targetTris = group.triCount;
        if (!preserveLowPolyRigidMesh) {
            const double weight = totalSourceTris > 0
                ? static_cast<double>(group.triCount) / static_cast<double>(totalSourceTris)
                : 1.0 / static_cast<double>(ordered.size());
            const size_t weightedTarget = static_cast<size_t>(
                std::lround(static_cast<double>(rigidTotalTargetTris) * weight));
            targetTris = std::min<size_t>(
                group.triCount,
                std::clamp<size_t>(weightedTarget, 8, 320));
        }
        group.targetTris = static_cast<uint16_t>(targetTris);
        group.targetVerts = static_cast<uint16_t>(std::clamp<size_t>(targetTris * 3, 36, 2048));
        assignedTargetTris += targetTris;
    }
    MIPSYNC_INFO("PS1 rigid bone budget: {} generated tris ({} original) -> {} target tris across {} parts{}",
                 totalSourceTris, originalSourceTris, assignedTargetTris, ordered.size(),
                 preserveLowPolyRigidMesh ? " (preserve low-poly)" : "");

    size_t generated = 0;
    for (const BoneGroup& group : ordered) {
        const glm::mat4 geometryToWorld =
            group.indices[0] < splitGeometry.geometryToWorld.size()
            ? splitGeometry.geometryToWorld[group.indices[0]]
            : model->meshGeometryToWorld;

        glm::mat4 firstBones[kMaxBones];
        if (stackIndex >= 0 && duration > 0.0 && clip.clipModel)
            EvaluateRetargetedBoneMatrices(
                *model, *clip.clipModel, stackIndex, 0.0, firstBones);
        else
            model->EvaluateBoneMatrices({}, 0.0, firstBones);
        const glm::mat4 firstBoneDisplay =
            DisplayBoneMatrixForPs1(*model, group.bone, geometryToWorld, firstBones);
        const glm::mat3 firstBoneBasis = ExtractOrthonormalBasis(firstBoneDisplay);
        const glm::mat3 displayToBoneBasis = glm::transpose(firstBoneBasis);
        const glm::vec3 firstBoneOrigin = glm::vec3(firstBoneDisplay[3]);

        struct RigidLocalVertex {
            uint32_t sourceIndex = 0;
            glm::vec3 position{ 0.0f };
            glm::vec3 normal{ 0.0f, 1.0f, 0.0f };
        };
        std::vector<RigidLocalVertex> localVertices;
        localVertices.reserve(group.indices.size());

        std::unordered_map<uint32_t, uint32_t> remap;
        remap.reserve(group.indices.size());
        Ps1RigidBoneMeshData mesh;
        mesh.key = "rigidbone://" + std::to_string(result.rigidBoneMeshes.size());

        for (uint32_t oldIndex : group.indices) {
            auto remapIt = remap.find(oldIndex);
            if (remapIt != remap.end()) {
                mesh.indices.push_back(remapIt->second);
                continue;
            }
            const SkinnedVertex& sv = splitGeometry.vertices[oldIndex];
            const uint32_t newIndex = static_cast<uint32_t>(mesh.positions.size() / 3);
            remap[oldIndex] = newIndex;
            mesh.indices.push_back(newIndex);
            // Fit the rigid part to the exact first exported animation pose,
            // not to the FBX bind pose. This guarantees all authored faces
            // meet in the same place at frame zero even when a blended vertex
            // is assigned to only one PS1 bone.
            const Vertex reference =
                BakeSkinnedVertexForPs1(*model, oldIndex, firstBones);
            const glm::vec3 localPos =
                displayToBoneBasis * (reference.position - firstBoneOrigin);
            glm::vec3 localNormal = displayToBoneBasis * reference.normal;
            if (glm::dot(localNormal, localNormal) > 1e-8f)
                localNormal = glm::normalize(localNormal);
            else
                localNormal = glm::vec3(0.0f, 1.0f, 0.0f);
            localVertices.push_back(RigidLocalVertex{ oldIndex, localPos, localNormal });
            mesh.positions.insert(mesh.positions.end(), { 0.0f, 0.0f, 0.0f });
            mesh.normals.insert(mesh.normals.end(), { localNormal.x, localNormal.y, localNormal.z });
            mesh.uvs.insert(mesh.uvs.end(), { sv.uv.x, sv.uv.y });
            mesh.colors.push_back(ColorToPackedFromVec4(sv.color));
        }
        if (mesh.positions.empty() || mesh.indices.size() < 3)
            continue;

        glm::vec3 localMin(0.0f);
        glm::vec3 localMax(0.0f);
        bool firstLocal = true;
        for (const RigidLocalVertex& lv : localVertices) {
            if (firstLocal) {
                localMin = localMax = lv.position;
                firstLocal = false;
            } else {
                localMin = glm::min(localMin, lv.position);
                localMax = glm::max(localMax, lv.position);
            }
        }
        const glm::vec3 localPivot = (localMin + localMax) * 0.5f;
        const float seamScale = baseEntity.seamFill ? 1.025f : 1.0f;
        for (size_t vi = 0; vi < localVertices.size(); ++vi) {
            const glm::vec3 p =
                (localVertices[vi].position - localPivot) * seamScale;
            mesh.positions[vi * 3 + 0] = p.x;
            mesh.positions[vi * 3 + 1] = p.y;
            mesh.positions[vi * 3 + 2] = p.z;
        }

        Ps1ExportedEntity part = baseEntity;
        // Rigid parts already carry baked world transforms and follow their
        // animation control root through rigid_root_entity_index.
        part.sourceEntityId = 0;
        part.parentEntityId = 0;
        part.parentEntityIndex = -1;
        const std::string boneName =
            static_cast<size_t>(group.bone) < model->bones.size()
            ? model->bones[static_cast<size_t>(group.bone)].name
            : std::string("Bone");
        part.id = nextId++;
        part.name = baseEntity.name + "_" + boneName;
        part.meshEnabled = true;
        part.meshKind = 4;
        part.meshPath = mesh.key;
        part.meshIndex = 0;
        part.vertexAnimFirstMeshIndex = 0;
        part.vertexAnimFrameCount = 0;
        part.vertexAnimFps = 0;
        part.vertexAnimTargetTris = group.targetTris;
        part.vertexAnimTargetVerts = group.targetVerts;
        part.rigidRootEntityId =
            controlRootEntityId != 0 ? controlRootEntityId : baseEntity.id;

        glm::mat4 bones[kMaxBones];
        auto appendClipFrames = [&](const Ps1AnimatorClipSelection& selected,
                                    uint16_t& firstOut,
                                    uint16_t& countOut,
                                    uint8_t& fpsOut) {
            if (ps1ExportMode != 2 || selected.stackIndex < 0 ||
                selected.duration <= 0.0 || !selected.clipModel) {
                firstOut = 0;
                countOut = 0;
                fpsOut = 0;
                return;
            }
            const int selectedFrameCount = std::clamp(
                static_cast<int>(std::ceil(
                    selected.duration * static_cast<double>(animFps))),
                1,
                maxFrames);
            if (result.rigidAnimFrames.size() >= 65535u) {
                firstOut = 0;
                countOut = 0;
                fpsOut = 0;
                return;
            }
            firstOut = static_cast<uint16_t>(result.rigidAnimFrames.size());
            countOut = static_cast<uint16_t>(std::min<int>(
                selectedFrameCount,
                65535 - static_cast<int>(result.rigidAnimFrames.size())));
            fpsOut = static_cast<uint8_t>(animFps);
            for (int frame = 0; frame < static_cast<int>(countOut); ++frame) {
                const double time = countOut > 1
                    ? selected.duration * static_cast<double>(frame) /
                        static_cast<double>(countOut)
                    : 0.0;
                EvaluateRetargetedBoneMatrices(
                    *model, *selected.clipModel, selected.stackIndex,
                    std::fmod(
                        time * static_cast<double>(selected.speed) +
                            static_cast<double>(selected.startOffset) * selected.duration,
                        selected.duration),
                    bones);
                const glm::mat4 boneDisplay =
                    DisplayBoneMatrixForPs1(*model, group.bone, geometryToWorld, bones);
                result.rigidAnimFrames.push_back(
                    RigidAnimFrameFromMatrix(
                        boneDisplay, rootPosition, rootRotation, rootScale,
                        localPivot, glm::vec3(1.0f), 1.0f));
            }
        };

        appendClipFrames(
            clips.idle,
            part.rigidIdleFirstFrame,
            part.rigidIdleFrameCount,
            part.rigidIdleFps);
        appendClipFrames(
            clips.walk,
            part.rigidWalkFirstFrame,
            part.rigidWalkFrameCount,
            part.rigidWalkFps);
        appendClipFrames(
            clips.aim,
            part.rigidAimFirstFrame,
            part.rigidAimFrameCount,
            part.rigidAimFps);
        appendClipFrames(
            clips.trigger,
            part.rigidTriggerFirstFrame,
            part.rigidTriggerFrameCount,
            part.rigidTriggerFps);
        part.animatorStateHashes[0] = AnimatorParameterHash(clips.idle.stateName);
        part.animatorStateHashes[1] = AnimatorParameterHash(clips.walk.stateName);
        part.animatorStateHashes[2] = AnimatorParameterHash(clips.aim.stateName);
        part.animatorStateHashes[3] = AnimatorParameterHash(clips.trigger.stateName);
        part.animatorTriggerParameterHash = clips.triggerParameterHash;
        part.animatorActionCondition = clips.actionCondition;
        part.animatorActionThreshold = clips.actionThreshold;
        part.animatorTriggerExitDurationQ8 = clips.triggerExitDurationQ8;
        part.animatorTriggerTransitionDurationQ8 = clips.triggerTransitionDurationQ8;

        if (part.rigidIdleFrameCount == 0) {
            part.rigidIdleFirstFrame =
                static_cast<uint16_t>(std::min<size_t>(result.rigidAnimFrames.size(), 65535));
            part.rigidIdleFrameCount = static_cast<uint16_t>(frameCount);
            part.rigidIdleFps = static_cast<uint8_t>(animFps);
            for (int frame = 0; frame < frameCount; ++frame) {
                const double time = (frameCount > 1 && duration > 0.0)
                    ? (duration * static_cast<double>(frame) /
                        static_cast<double>(frameCount))
                    : 0.0;
                if (stackIndex >= 0 && duration > 0.0 && clip.clipModel) {
                    EvaluateRetargetedBoneMatrices(
                        *model, *clip.clipModel, stackIndex,
                        std::fmod(time * static_cast<double>(clip.speed) +
                                     static_cast<double>(clip.startOffset) * duration,
                                 duration),
                        bones);
                } else {
                    model->EvaluateBoneMatrices({}, 0.0, bones);
                }
                const glm::mat4 boneDisplay =
                    DisplayBoneMatrixForPs1(*model, group.bone, geometryToWorld, bones);
                result.rigidAnimFrames.push_back(
                    RigidAnimFrameFromMatrix(
                        boneDisplay, rootPosition, rootRotation, rootScale,
                        localPivot, glm::vec3(1.0f), 1.0f));
            }
        }
        part.rigidAnimFirstFrame = part.rigidIdleFirstFrame;
        part.rigidAnimFrameCount = part.rigidIdleFrameCount;
        part.rigidAnimFps = part.rigidIdleFps;

        const Ps1RigidAnimFrame& first = result.rigidAnimFrames[part.rigidAnimFirstFrame];
        part.position[0] = first.position[0];
        part.position[1] = first.position[1];
        part.position[2] = first.position[2];
        part.rotation[0] = 0.0f;
        part.rotation[1] = 0.0f;
        part.rotation[2] = 0.0f;
        part.scale[0] = 1.0f;
        part.scale[1] = 1.0f;
        part.scale[2] = 1.0f;

        result.rigidBoneMeshes.push_back(std::move(mesh));
        result.entities.push_back(std::move(part));
        ++generated;
    }

    if (generated > 0) {
        MIPSYNC_INFO("PS1 rigid bone export: {} -> {} rigid parts, {} transform keys @ {}fps{}{}",
                     modelPath, generated, generated * static_cast<size_t>(frameCount), animFps,
                     clip.stateName.empty() ? "" : " from state ",
                     clip.stateName.empty() ? "" : clip.stateName);
    }
    return generated > 0;
}

static void ApplySkinnedPartMaterialFromModel(const json& skinned, Ps1ExportedEntity& entity) {
    const std::string modelPath = skinned.value("model", std::string{});
    if (modelPath.empty())
        return;
    const int meshPartIndex = skinned.value("meshPart", -1);
    auto model = AssetManager::Get().GetSkeletalModel(modelPath);
    if (!model || model->materials.empty())
        return;

    uint32_t materialIndex = 0;
    bool foundMaterial = false;
    if (meshPartIndex >= 0 && static_cast<size_t>(meshPartIndex) < model->meshParts.size()) {
        const SkeletalModelMeshPart& part = model->meshParts[static_cast<size_t>(meshPartIndex)];
        auto lower = [](std::string text) {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            return text;
        };
        std::string partKey = lower(part.name);
        if (!partKey.empty() && partKey.back() == 's')
            partKey.pop_back();
        for (size_t mi = 0; mi < model->materials.size(); ++mi) {
            const std::string materialName = lower(model->materials[mi].name);
            if (!partKey.empty() && materialName.find(partKey) != std::string::npos) {
                materialIndex = static_cast<uint32_t>(mi);
                foundMaterial = true;
                break;
            }
        }
        if (!foundMaterial) {
            uint32_t bestOverlap = 0;
            for (const SkeletalModelSubmesh& sub : model->submeshes) {
                const uint32_t subBegin = sub.indexOffset;
                const uint32_t subEnd = sub.indexOffset + sub.indexCount;
                const uint32_t partBegin = part.indexOffset;
                const uint32_t partEnd = part.indexOffset + part.indexCount;
                const uint32_t overlapBegin = std::max(subBegin, partBegin);
                const uint32_t overlapEnd = std::min(subEnd, partEnd);
                if (overlapEnd <= overlapBegin || sub.materialIndex >= model->materials.size())
                    continue;
                const uint32_t overlap = overlapEnd - overlapBegin;
                if (overlap > bestOverlap) {
                    bestOverlap = overlap;
                    materialIndex = sub.materialIndex;
                    foundMaterial = true;
                }
            }
        }
        if (!foundMaterial)
            materialIndex = part.defaultMaterialIndex;
    }
    if (materialIndex >= model->materials.size())
        materialIndex = 0;

    const SkeletalModelMaterial& material = model->materials[materialIndex];
    if (entity.texturePath.empty() && !material.texturePath.empty())
        entity.texturePath = material.texturePath;
    if (entity.materialPath.empty()) {
        entity.color[0] = ToByte01(material.color.r);
        entity.color[1] = ToByte01(material.color.g);
        entity.color[2] = ToByte01(material.color.b);
        entity.textureTiling[0] = material.textureTiling.x;
        entity.textureTiling[1] = material.textureTiling.y;
        entity.textureOffset[0] = material.textureOffset.x;
        entity.textureOffset[1] = material.textureOffset.y;
    }
}

static bool IsTerrainMeshKey(const std::string& key) {
    return key.rfind("terrain://", 0) == 0 || key.rfind("terraindata://", 0) == 0;
}

static bool IsProModelerMeshKey(const std::string& key) {
    return key.rfind("promodelerdata://", 0) == 0 ||
           key.rfind("probuilderdata://", 0) == 0 ||
           key.rfind("primitivesphere://", 0) == 0 ||
           key.rfind("primitivemesh://", 0) == 0;
}

/// Painted terrains are lit per vertex and drawn Gouraud shaded, so slopes
/// shade smoothly instead of facet by facet.
static bool IsVertexLitTerrain(const Ps1SceneExportResult& data, const std::string& key) {
    for (const Ps1ProModelerMeshData& mesh : data.proModelerMeshes)
        if (mesh.key == key)
            return mesh.terrainVertexLight;
    return false;
}


static bool IsCollisionMeshKey(const std::string& key) {
    static constexpr const char* suffix = "#collision";
    return key.size() >= 10u && key.compare(key.size() - 10u, 10u, suffix) == 0;
}

static std::string CollisionMeshSourceKey(const std::string& key) {
    return IsCollisionMeshKey(key) ? key.substr(0, key.size() - 10u) : key;
}

static bool IsSkinnedAnimMeshKey(const std::string& key) {
    return key.rfind("skinnedanim://", 0) == 0;
}

static bool IsRigidBoneMeshKey(const std::string& key) {
    return key.rfind("rigidbone://", 0) == 0;
}

static uint8_t RigidLightDirectionBin(glm::vec3 normal) {
    const float length2 = glm::dot(normal, normal);
    int x;
    int y;
    int z;
    if (length2 > 1e-8f)
        normal /= std::sqrt(length2);
    else
        normal = glm::vec3(0.0f, 1.0f, 0.0f);

    const auto quantize = [](float value) {
        if (value > 0.35f) return 1;
        if (value < -0.35f) return -1;
        return 0;
    };
    x = quantize(normal.x);
    y = quantize(normal.y);
    z = quantize(normal.z);
    if (x == 0 && y == 0 && z == 0) {
        const glm::vec3 absolute = glm::abs(normal);
        if (absolute.x >= absolute.y && absolute.x >= absolute.z)
            x = normal.x >= 0.0f ? 1 : -1;
        else if (absolute.y >= absolute.z)
            y = normal.y >= 0.0f ? 1 : -1;
        else
            z = normal.z >= 0.0f ? 1 : -1;
    }
    return static_cast<uint8_t>((x + 1) * 9 + (y + 1) * 3 + (z + 1));
}

static bool SameSkinnedAnimSequence(const std::string& a, const std::string& b) {
    if (!IsSkinnedAnimMeshKey(a) || !IsSkinnedAnimMeshKey(b))
        return false;
    const size_t ah = a.find('#');
    const size_t bh = b.find('#');
    return a.substr(0, ah) == b.substr(0, bh);
}

static void FindSkinnedAnimBudget(const Ps1SceneExportResult& data, const std::string& meshPath,
                                  size_t& outMaxTris, size_t& outMaxVerts) {
    outMaxTris = 320;
    outMaxVerts = 1000;
    for (const Ps1ExportedEntity& entity : data.entities) {
        if (entity.meshKind != 4 ||
            (!SameSkinnedAnimSequence(entity.meshPath, meshPath) &&
             !SameSkinnedAnimSequence(entity.vertexIdleMeshPath, meshPath) &&
             !SameSkinnedAnimSequence(entity.vertexWalkMeshPath, meshPath) &&
             !SameSkinnedAnimSequence(entity.vertexAimMeshPath, meshPath) &&
             !SameSkinnedAnimSequence(entity.vertexTriggerMeshPath, meshPath)))
            continue;
        outMaxTris = std::clamp<size_t>(entity.vertexAnimTargetTris, 32, 2000);
        outMaxVerts = std::clamp<size_t>(entity.vertexAnimTargetVerts, 64, 2600);
        return;
    }
}

static void FindRigidBoneBudget(const Ps1SceneExportResult& data, const std::string& meshPath,
                                size_t& outMaxTris, size_t& outMaxVerts) {
    outMaxTris = 64;
    outMaxVerts = 220;
    for (const Ps1ExportedEntity& entity : data.entities) {
        if (entity.meshKind != 4 || entity.meshPath != meshPath)
            continue;
        outMaxTris = std::clamp<size_t>(entity.vertexAnimTargetTris, 8, 320);
        outMaxVerts = std::clamp<size_t>(entity.vertexAnimTargetVerts, 24, 2048);
        return;
    }
}

static Mesh MeshFromProModelerKey(const std::string& key, const Ps1SceneExportResult& data) {
    const std::string sourceKey = CollisionMeshSourceKey(key);
    for (const Ps1ProModelerMeshData& pb : data.proModelerMeshes) {
        if (pb.key != sourceKey)
            continue;
        std::vector<Vertex> vertices;
        const size_t vertexCount = pb.positions.size() / 3;
        vertices.reserve(vertexCount);
        for (size_t i = 0; i < vertexCount; ++i) {
            Vertex v{};
            v.position = {
                pb.positions[i * 3 + 0],
                pb.positions[i * 3 + 1],
                pb.positions[i * 3 + 2],
            };
            if (pb.normals.size() >= (i + 1) * 3) {
                v.normal = {
                    pb.normals[i * 3 + 0],
                    pb.normals[i * 3 + 1],
                    pb.normals[i * 3 + 2],
                };
            } else {
                v.normal = { 0.0f, 1.0f, 0.0f };
            }
            if (pb.uvs.size() >= (i + 1) * 2)
                v.uv = { pb.uvs[i * 2 + 0], pb.uvs[i * 2 + 1] };
            else
                v.uv = { 0.0f, 0.0f };
            if (pb.colors.size() > i)
                v.color = TerrainPackedColorToVec4(pb.colors[i]);
            else
                v.color = glm::vec4(1.0f);
            vertices.push_back(v);
        }
        return Mesh(vertices, pb.indices, false, true);
    }
    return Mesh::CreateCube(1.0f);
}

static Mesh MeshFromSkinnedAnimKey(const std::string& key, const Ps1SceneExportResult& data) {
    for (const Ps1SkinnedAnimMeshData& anim : data.skinnedAnimMeshes) {
        if (anim.key != key)
            continue;
        std::vector<Vertex> vertices;
        const size_t vertexCount = anim.positions.size() / 3;
        vertices.reserve(vertexCount);
        for (size_t i = 0; i < vertexCount; ++i) {
            Vertex v{};
            v.position = {
                anim.positions[i * 3 + 0],
                anim.positions[i * 3 + 1],
                anim.positions[i * 3 + 2],
            };
            if (anim.normals.size() >= (i + 1) * 3) {
                v.normal = {
                    anim.normals[i * 3 + 0],
                    anim.normals[i * 3 + 1],
                    anim.normals[i * 3 + 2],
                };
            } else {
                v.normal = { 0.0f, 1.0f, 0.0f };
            }
            if (anim.uvs.size() >= (i + 1) * 2)
                v.uv = { anim.uvs[i * 2 + 0], anim.uvs[i * 2 + 1] };
            else
                v.uv = { 0.0f, 0.0f };
            if (anim.colors.size() > i)
                v.color = TerrainPackedColorToVec4(anim.colors[i]);
            else
                v.color = glm::vec4(1.0f);
            vertices.push_back(v);
        }
        return Mesh(vertices, anim.indices, false, true);
    }
    return Mesh::CreateCube(1.0f);
}

static Mesh MeshFromRigidBoneKey(const std::string& key, const Ps1SceneExportResult& data) {
    for (const Ps1RigidBoneMeshData& rigid : data.rigidBoneMeshes) {
        if (rigid.key != key)
            continue;
        std::vector<Vertex> vertices;
        const size_t vertexCount = rigid.positions.size() / 3;
        vertices.reserve(vertexCount);
        for (size_t i = 0; i < vertexCount; ++i) {
            Vertex v{};
            v.position = {
                rigid.positions[i * 3 + 0],
                rigid.positions[i * 3 + 1],
                rigid.positions[i * 3 + 2],
            };
            if (rigid.normals.size() >= (i + 1) * 3) {
                v.normal = {
                    rigid.normals[i * 3 + 0],
                    rigid.normals[i * 3 + 1],
                    rigid.normals[i * 3 + 2],
                };
            } else {
                v.normal = { 0.0f, 1.0f, 0.0f };
            }
            if (rigid.uvs.size() >= (i + 1) * 2)
                v.uv = { rigid.uvs[i * 2 + 0], rigid.uvs[i * 2 + 1] };
            else
                v.uv = { 0.0f, 0.0f };
            if (rigid.colors.size() > i)
                v.color = TerrainPackedColorToVec4(rigid.colors[i]);
            else
                v.color = glm::vec4(1.0f);
            vertices.push_back(v);
        }
        return Mesh(vertices, rigid.indices, false, true);
    }
    return Mesh::CreateCube(1.0f);
}

static Mesh MeshFromTerrainKey(const std::string& key, const Ps1SceneExportResult& data) {
    if (key.rfind("terraindata://", 0) == 0) {
        for (const Ps1TerrainMeshData& terrain : data.terrainMeshes) {
            if (terrain.key != key)
                continue;
            std::vector<glm::vec4> colors;
            colors.reserve(terrain.colors.size());
            for (uint32_t color : terrain.colors)
                colors.push_back(TerrainPackedColorToVec4(color));
            if (!terrain.heights.empty())
                return Mesh::CreateTerrainFromData(
                    terrain.size, terrain.subdivisions, terrain.heights, colors, true);
            return Mesh::CreateTerrain(terrain.size, terrain.subdivisions,
                                       terrain.heightScale, terrain.noiseScale,
                                       terrain.seed, terrain.flat, true);
        }
    }

    float size = 32.0f;
    int subdivisions = 32;
    float heightScale = 2.0f;
    float noiseScale = 0.18f;
    int seed = 1337;
    int flat = 0;
    std::sscanf(key.c_str(), "terrain://%f|%d|%f|%f|%d|%d",
                &size, &subdivisions, &heightScale, &noiseScale, &seed, &flat);
    subdivisions = std::clamp(subdivisions, 1, 24);
    return Mesh::CreateTerrain(size, subdivisions, heightScale, noiseScale, seed, flat != 0, true);
}

static uint8_t TerrainTriShade(const glm::vec3& normal, const glm::vec3& center,
                               float minY, float maxY) {
    glm::vec3 n = normal;
    const float len = glm::length(n);
    if (len > 1e-6f) n /= len;
    else n = { 0.0f, 1.0f, 0.0f };
    if (n.y < 0.0f)
        n = -n;

    const glm::vec3 lightDir = glm::normalize(glm::vec3(-0.58f, 0.58f, -0.58f));
    const float diffuse = std::max(0.0f, glm::dot(n, lightDir));
    const float slope = 1.0f - std::clamp(n.y, 0.0f, 1.0f);
    const float slopeContrast = slope * slope * 135.0f;
    float heightContrast = 0.0f;
    if (maxY > minY + 1e-5f) {
        const float ht = std::clamp((center.y - minY) / (maxY - minY), 0.0f, 1.0f);
        heightContrast = (ht - 0.5f) * 52.0f;
    }

    const int shade = static_cast<int>(std::lround(38.0f + diffuse * 88.0f + slopeContrast + heightContrast));
    return static_cast<uint8_t>(std::clamp(shade, 34, 190));
}

// Mirrors SceneIO's MeshRenderer material rules so PS1 output matches the
// editor: a missing "material" key (pre-reference scenes) means the built-in
// default material unless legacy renderer appearance is present, and an
// explicit "" is "None (Material)", drawn in the error color.
void ResolveExportMaterialReference(const json& mr, Ps1ExportedEntity& e) {
    if (mr.contains("material")) {
        if (e.materialPath.empty() && e.texturePath.empty()) {
            e.color[0] = 255; e.color[1] = 0; e.color[2] = 255;
        }
        return;
    }
    glm::vec4 color{ 1.0f };
    glm::vec2 tiling{ 1.0f };
    glm::vec2 offset{ 0.0f };
    auto readFloats = [&](const char* key, float* out, size_t count) {
        const auto it = mr.find(key);
        if (it == mr.end() || !it->is_array() || it->size() < count) return;
        for (size_t i = 0; i < count; ++i)
            if ((*it)[i].is_number()) out[i] = (*it)[i].get<float>();
    };
    readFloats("color", &color.x, 4);
    readFloats("tiling", &tiling.x, 2);
    readFloats("offset", &offset.x, 2);
    if (!BuiltinAssets::LegacyAppearanceNeedsMaterial(e.texturePath, color, tiling, offset))
        e.materialPath = BuiltinAssets::kDefaultMaterial;
}

void ExtractColor(const json& mr, uint8_t out[3]) {
    if (mr.contains("color") && mr["color"].is_array() && mr["color"].size() >= 3) {
        auto clampByte = [](float v) {
            if (v <= 0.0f) return static_cast<uint8_t>(0);
            if (v >= 1.0f) return static_cast<uint8_t>(255);
            return static_cast<uint8_t>(v * 255.0f);
        };
        out[0] = clampByte(mr["color"][0].get<float>());
        out[1] = clampByte(mr["color"][1].get<float>());
        out[2] = clampByte(mr["color"][2].get<float>());
    }
}

struct Ps1ResolvedTransform {
    glm::vec3 position{ 0.0f };
    glm::vec3 rotation{ 0.0f };
    glm::vec3 scale{ 1.0f };
    glm::mat4 matrix{ 1.0f };
};

struct Ps1LocalTransform {
    uint32_t parent = 0;
    Ps1ResolvedTransform transform;
};

struct Ps1ResolvedAnimator {
    bool has = false;
    json animator;
};

struct Ps1LocalAnimator {
    uint32_t parent = 0;
    bool has = false;
    json animator;
};

struct Ps1LocalActiveState {
    uint32_t parent = 0;
    bool selfActive = true;
};

static json FilterActivePs1Entities(
    const json& entities,
    std::unordered_set<uint32_t>& outInactiveSourceIds) {
    std::unordered_map<uint32_t, Ps1LocalActiveState> states;
    states.reserve(entities.size());
    for (const json& ent : entities) {
        if (!ent.is_object())
            continue;
        const uint32_t id = ent.value("id", 0u);
        if (id == 0)
            continue;
        states[id] = {
            ent.value("parent", 0u),
            ent.value("active", true),
        };
    }

    std::unordered_map<uint32_t, bool> resolved;
    std::unordered_set<uint32_t> resolving;
    std::function<bool(uint32_t)> isActive = [&](uint32_t id) -> bool {
        if (const auto cached = resolved.find(id); cached != resolved.end())
            return cached->second;
        const auto stateIt = states.find(id);
        if (stateIt == states.end())
            return true;
        if (!resolving.insert(id).second)
            return false;
        const Ps1LocalActiveState& state = stateIt->second;
        const bool parentActive = state.parent == 0 || isActive(state.parent);
        resolving.erase(id);
        const bool active = state.selfActive && parentActive;
        resolved[id] = active;
        if (!active)
            outInactiveSourceIds.insert(id);
        return active;
    };
    for (const auto& [id, state] : states) {
        (void)state;
        isActive(id);
    }

    std::function<bool(const json&, bool, json&)> filterNested =
        [&](const json& source, bool parentActive, json& output) -> bool {
            if (!source.is_object())
                return false;
            const uint32_t id = source.value("id", 0u);
            bool active = parentActive && source.value("active", true);
            if (id != 0) {
                const auto activeIt = resolved.find(id);
                if (activeIt != resolved.end())
                    active = activeIt->second;
            }
            // Inactive UI stays in the build, starting hidden, so scripts can
            // show it with SetActive as on PC. Other inactive entities are omitted.
            const bool ui = source.contains("rectTransform") || source.contains("canvas");
            if (!active && !ui) {
                if (id != 0)
                    outInactiveSourceIds.insert(id);
                return false;
            }

            output = source;
            if (source.contains("children") && source["children"].is_array()) {
                json children = json::array();
                for (const json& child : source["children"]) {
                    json filteredChild;
                    if (filterNested(child, true, filteredChild))
                        children.push_back(std::move(filteredChild));
                }
                output["children"] = std::move(children);
            }
            return true;
        };

    json filtered = json::array();
    for (const json& ent : entities) {
        json activeEntity;
        if (filterNested(ent, true, activeEntity))
            filtered.push_back(std::move(activeEntity));
    }
    return filtered;
}

static Ps1ResolvedTransform ReadEntityLocalTransform(const json& ent) {
    Ps1ResolvedTransform transform;
    if (ent.contains("transform")) {
        float values[3];
        if (ReadVec3(ent["transform"].value("position", json::array({ 0, 0, 0 })), values))
            transform.position = { values[0], values[1], values[2] };
        if (ReadVec3(ent["transform"].value("rotation", json::array({ 0, 0, 0 })), values))
            transform.rotation = { values[0], values[1], values[2] };
        if (ReadVec3(ent["transform"].value("scale", json::array({ 1, 1, 1 })), values))
            transform.scale = { values[0], values[1], values[2] };
    }
    return transform;
}

static glm::mat4 Ps1TransformMatrix(const Ps1ResolvedTransform& transform) {
    const glm::vec3 radians = glm::radians(transform.rotation);
    const glm::mat4 rotation =
        glm::rotate(glm::mat4(1.0f), radians.y, glm::vec3(0.0f, 1.0f, 0.0f)) *
        glm::rotate(glm::mat4(1.0f), radians.x, glm::vec3(1.0f, 0.0f, 0.0f)) *
        glm::rotate(glm::mat4(1.0f), radians.z, glm::vec3(0.0f, 0.0f, 1.0f));
    return glm::translate(glm::mat4(1.0f), transform.position) *
           rotation *
           glm::scale(glm::mat4(1.0f), transform.scale);
}

static Ps1ResolvedTransform DecomposePs1Transform(const glm::mat4& matrix) {
    Ps1ResolvedTransform transform;
    glm::vec3 skew;
    glm::vec4 perspective;
    glm::quat orientation;
    if (!glm::decompose(matrix, transform.scale, orientation, transform.position,
                        skew, perspective)) {
        transform.matrix = matrix;
        transform.position = glm::vec3(matrix[3]);
        return transform;
    }

    orientation = glm::normalize(orientation);
    float yaw = 0.0f;
    float pitch = 0.0f;
    float roll = 0.0f;
    glm::extractEulerAngleYXZ(glm::mat4_cast(orientation), yaw, pitch, roll);
    transform.rotation = glm::degrees(glm::vec3(pitch, yaw, roll));
    transform.matrix = matrix;
    return transform;
}

static void BuildFlatWorldTransforms(const json& entities,
                                     std::unordered_map<uint32_t, Ps1ResolvedTransform>& outTransforms) {
    std::unordered_map<uint32_t, Ps1LocalTransform> locals;
    locals.reserve(entities.size());
    for (const json& ent : entities) {
        const uint32_t id = ent.value("id", 0u);
        if (id == 0)
            continue;
        Ps1LocalTransform local;
        local.parent = ent.value("parent", 0u);
        local.transform = ReadEntityLocalTransform(ent);
        local.transform.matrix = Ps1TransformMatrix(local.transform);
        locals[id] = local;
    }

    std::unordered_set<uint32_t> resolving;
    std::function<Ps1ResolvedTransform(uint32_t)> resolve = [&](uint32_t id) -> Ps1ResolvedTransform {
        auto cached = outTransforms.find(id);
        if (cached != outTransforms.end())
            return cached->second;
        auto localIt = locals.find(id);
        if (localIt == locals.end() || !resolving.insert(id).second)
            return {};

        const Ps1LocalTransform& local = localIt->second;
        const glm::mat4 parentMatrix =
            local.parent != 0 ? resolve(local.parent).matrix : glm::mat4(1.0f);
        resolving.erase(id);

        Ps1ResolvedTransform world =
            DecomposePs1Transform(parentMatrix * local.transform.matrix);
        outTransforms[id] = world;
        return world;
    };

    for (const auto& [id, local] : locals) {
        (void)local;
        resolve(id);
    }
}

static void BuildFlatAnimatorContexts(const json& entities,
                                      std::unordered_map<uint32_t, Ps1ResolvedAnimator>& outAnimators) {
    std::unordered_map<uint32_t, Ps1LocalAnimator> locals;
    locals.reserve(entities.size());
    for (const json& ent : entities) {
        const uint32_t id = ent.value("id", 0u);
        if (id == 0)
            continue;
        Ps1LocalAnimator local;
        local.parent = ent.value("parent", 0u);
        if (ent.contains("animator") && ent["animator"].is_object()) {
            local.has = true;
            local.animator = ent["animator"];
        }
        locals[id] = std::move(local);
    }

    std::unordered_set<uint32_t> resolving;
    std::function<Ps1ResolvedAnimator(uint32_t)> resolve = [&](uint32_t id) -> Ps1ResolvedAnimator {
        auto cached = outAnimators.find(id);
        if (cached != outAnimators.end())
            return cached->second;
        auto localIt = locals.find(id);
        if (localIt == locals.end() || !resolving.insert(id).second)
            return {};

        const Ps1LocalAnimator& local = localIt->second;
        Ps1ResolvedAnimator inherited =
            local.parent != 0 ? resolve(local.parent) : Ps1ResolvedAnimator{};
        resolving.erase(id);

        if (local.has) {
            inherited.has = true;
            inherited.animator = local.animator;
        }
        outAnimators[id] = inherited;
        return inherited;
    };

    for (const auto& [id, local] : locals) {
        (void)local;
        resolve(id);
    }
}

static bool RegisterTransformAnimationFromAnimator(const json& animator,
                                                   const glm::mat4& parentMatrix,
                                                   Ps1ExportedEntity& entity,
                                                   Ps1SceneExportResult& result) {
    if (!animator.value("enabled", true))
        return false;

    const std::string controllerPath = animator.value("controller", std::string{});
    if (controllerPath.empty())
        return false;

    std::string controllerError;
    const auto controller =
        AssetManager::Get().GetAnimatorController(controllerPath, controllerError);
    if (!controller) {
        MIPSYNC_WARN("PS1 transform animation: controller '{}' unavailable: {}",
                     controllerPath, controllerError);
        return false;
    }

    const AnimatorStateDef* state =
        FindAnimatorStateForPs1(*controller, animator.value("state", std::string{}));
    if (!state)
        return false;

    std::string clipPath = state->clipSourceModelPath;
    if (clipPath.empty())
        clipPath = controller->sourceModelPath;
    if (clipPath.empty())
        clipPath = animator.value("model", std::string{});

    std::string extension = PathUtf8::ToString(PathUtf8::FromString(clipPath).extension());
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (extension != ".nanim")
        return false;

    std::ifstream file(PathUtf8::FromString(AssetManager::Get().ToAbsolute(clipPath)));
    if (!file.is_open()) {
        MIPSYNC_WARN("PS1 transform animation: cannot open '{}'", clipPath);
        return false;
    }

    json clipJson;
    try {
        file >> clipJson;
    } catch (const std::exception& ex) {
        MIPSYNC_WARN("PS1 transform animation: invalid '{}': {}", clipPath, ex.what());
        return false;
    }
    if (!clipJson.contains("keys") || !clipJson["keys"].is_array() ||
        clipJson["keys"].empty()) {
        MIPSYNC_WARN("PS1 transform animation: '{}' has no keys", clipPath);
        return false;
    }

    std::vector<Ps1TransformAnimKey> keys;
    keys.reserve(clipJson["keys"].size());
    for (const json& keyJson : clipJson["keys"]) {
        if (!keyJson.is_object())
            continue;

        Ps1ResolvedTransform local;
        float values[3];
        if (ReadVec3(keyJson.value("position", json::array({ 0, 0, 0 })), values))
            local.position = { values[0], values[1], values[2] };
        if (ReadVec3(keyJson.value("rotation", json::array({ 0, 0, 0 })), values))
            local.rotation = { values[0], values[1], values[2] };
        if (ReadVec3(keyJson.value("scale", json::array({ 1, 1, 1 })), values))
            local.scale = { values[0], values[1], values[2] };

        const Ps1ResolvedTransform world =
            DecomposePs1Transform(parentMatrix * Ps1TransformMatrix(local));
        Ps1TransformAnimKey key;
        key.frame = static_cast<uint16_t>(std::clamp(keyJson.value("frame", 0), 0, 65535));
        for (int axis = 0; axis < 3; ++axis) {
            key.position[axis] = world.position[axis];
            key.rotation[axis] = world.rotation[axis];
            key.scale[axis] = world.scale[axis];
        }
        keys.push_back(key);
    }
    if (keys.empty())
        return false;

    std::sort(keys.begin(), keys.end(), [](const auto& a, const auto& b) {
        return a.frame < b.frame;
    });
    if (result.transformAnimKeys.size() + keys.size() > 65535u) {
        MIPSYNC_WARN("PS1 transform animation: key table limit exceeded by '{}'", clipPath);
        return false;
    }

    entity.transformAnimFirstKey =
        static_cast<uint16_t>(result.transformAnimKeys.size());
    entity.transformAnimKeyCount = static_cast<uint16_t>(keys.size());
    const int declaredLength = std::max(1, clipJson.value("lengthFrames", 1));
    entity.transformAnimLengthFrames = static_cast<uint16_t>(
        std::clamp(std::max(declaredLength, static_cast<int>(keys.back().frame)), 1, 65535));
    entity.transformAnimStartFrame = static_cast<uint16_t>(std::clamp(
        static_cast<int>(std::lround(
            static_cast<double>(entity.transformAnimLengthFrames) *
            static_cast<double>(std::isfinite(state->startOffset)
                ? std::clamp(state->startOffset, 0.0f, 1.0f)
                : 0.0f))),
        0, static_cast<int>(entity.transformAnimLengthFrames)));
    const float effectiveFps = static_cast<float>(std::max(1, clipJson.value("fps", 30))) *
                               std::max(0.0f, state->speed) *
                               std::max(0.0f, animator.value("speed", 1.0f));
    entity.transformAnimFps = static_cast<uint8_t>(
        std::clamp(static_cast<int>(std::lround(effectiveFps)), 0, 255));
    entity.transformAnimLoop = state->loop;
    result.transformAnimKeys.insert(result.transformAnimKeys.end(), keys.begin(), keys.end());

    MIPSYNC_INFO("PS1 transform animation: '{}' state '{}' -> {} keys, {} frames @ {} fps",
                 clipPath, state->name, keys.size(), entity.transformAnimLengthFrames,
                 static_cast<int>(entity.transformAnimFps));
    return true;
}

void FlattenEntityJson(const json& ent, Ps1SceneExportResult& result, uint32_t& nextId,
                       const glm::vec3& inheritedPosition = glm::vec3(0.0f),
                       const glm::vec3& inheritedRotation = glm::vec3(0.0f),
                       const glm::vec3& inheritedScale = glm::vec3(1.0f),
                       const std::unordered_map<uint32_t, Ps1ResolvedTransform>* flatWorldTransforms = nullptr,
                       const std::unordered_map<uint32_t, Ps1ResolvedAnimator>* flatAnimatorContexts = nullptr,
                       const json* inheritedAnimator = nullptr,
                       uint32_t inheritedControlRootEntityId = 0,
                       std::unordered_map<uint32_t, uint32_t>* flatControlRoots = nullptr,
                       uint32_t parentSourceEntityId = 0) {
    Ps1ExportedEntity e;
    e.id = nextId++;
    e.name = ent.value("name", std::string{"Entity"});
    e.active = ent.value("active", true);
    const uint32_t sourceId = ent.value("id", 0u);
    e.sourceEntityId = sourceId;
    e.parentEntityId = ent.value("parent", parentSourceEntityId);
    uint32_t controlRootEntityId = inheritedControlRootEntityId;
    if (controlRootEntityId == 0 && flatControlRoots) {
        const uint32_t sourceParentId = ent.value("parent", 0u);
        auto parentIt = flatControlRoots->find(sourceParentId);
        if (parentIt != flatControlRoots->end())
            controlRootEntityId = parentIt->second;
    }
    const bool hasEnabledScripts =
        (ent.contains("mipsScripts") && ent["mipsScripts"].is_array() &&
         std::any_of(ent["mipsScripts"].begin(), ent["mipsScripts"].end(),
                     [](const json& script) { return script.is_object() && script.value("enabled", true); })) ||
        (ent.contains("mipsScript") && ent["mipsScript"].is_object() &&
         ent["mipsScript"].value("enabled", true));
    if (hasEnabledScripts) {
        controlRootEntityId = e.id;
    }
    if (sourceId != 0 && flatControlRoots)
        (*flatControlRoots)[sourceId] = controlRootEntityId;

    glm::vec3 localPosition(0.0f);
    glm::vec3 localRotation(0.0f);
    glm::vec3 localScale(1.0f);
    if (ent.contains("transform")) {
        ReadVec3(ent["transform"].value("position", json::array({ 0, 0, 0 })), e.position);
        ReadVec3(ent["transform"].value("rotation", json::array({ 0, 0, 0 })), e.rotation);
        ReadVec3(ent["transform"].value("scale",    json::array({ 1, 1, 1 })), e.scale);
        localPosition = { e.position[0], e.position[1], e.position[2] };
        localRotation = { e.rotation[0], e.rotation[1], e.rotation[2] };
        localScale = { e.scale[0], e.scale[1], e.scale[2] };
    }

    glm::vec3 worldPosition = inheritedPosition + localPosition * inheritedScale;
    glm::vec3 worldRotation = inheritedRotation + localRotation;
    glm::vec3 worldScale = inheritedScale * localScale;
    if (flatWorldTransforms && sourceId != 0) {
        auto worldIt = flatWorldTransforms->find(sourceId);
        if (worldIt != flatWorldTransforms->end()) {
            worldPosition = worldIt->second.position;
            worldRotation = worldIt->second.rotation;
            worldScale = worldIt->second.scale;
        }
    }
    e.position[0] = worldPosition.x;
    e.position[1] = worldPosition.y;
    e.position[2] = worldPosition.z;
    e.rotation[0] = worldRotation.x;
    e.rotation[1] = worldRotation.y;
    e.rotation[2] = worldRotation.z;
    e.scale[0] = worldScale.x;
    e.scale[1] = worldScale.y;
    e.scale[2] = worldScale.z;

    // Transform clips animate the entity that owns the Animator. Animator
    // inheritance below exists for rigid skinned-mesh children and must not
    // accidentally attach the parent's .nanim clip to every descendant.
    if (ent.contains("animator") && ent["animator"].is_object()) {
        glm::mat4 parentMatrix(1.0f);
        if (flatWorldTransforms && sourceId != 0) {
            const auto worldIt = flatWorldTransforms->find(sourceId);
            if (worldIt != flatWorldTransforms->end()) {
                const glm::mat4 localMatrix = Ps1TransformMatrix({
                    localPosition, localRotation, localScale, glm::mat4(1.0f)
                });
                parentMatrix = worldIt->second.matrix * glm::inverse(localMatrix);
            }
        } else {
            Ps1ResolvedTransform parentTransform;
            parentTransform.position = inheritedPosition;
            parentTransform.rotation = inheritedRotation;
            parentTransform.scale = inheritedScale;
            parentMatrix = Ps1TransformMatrix(parentTransform);
        }
        RegisterTransformAnimationFromAnimator(
            ent["animator"], parentMatrix, e, result);
    }

    const json* currentAnimator = inheritedAnimator;
    if (ent.contains("animator") && ent["animator"].is_object())
        currentAnimator = &ent["animator"];
    if (flatAnimatorContexts && sourceId != 0) {
        auto animIt = flatAnimatorContexts->find(sourceId);
        if (animIt != flatAnimatorContexts->end() && animIt->second.has)
            currentAnimator = &animIt->second.animator;
    }

    if (ent.contains("meshRenderer")) {
        const json& mr = ent["meshRenderer"];
        e.prerenderOccluder = IsPrerenderOccluderEntity(ent, e.name);
        if (!mr.value("editorOnly", false) || e.prerenderOccluder) {
            e.meshEnabled = mr.value("enabled", true);
            e.meshKind = MeshKindFromJson(mr, e.name);
            e.meshSize = mr.value("size", 1.0f);
            ExtractColor(mr, e.color);
            e.materialPath = mr.value("material", std::string{});
            e.texturePath = mr.value("texture", std::string{});
            ResolveExportMaterialReference(mr, e);
            e.renderPreset = RenderPresetFromJson(mr);
            e.renderUnlit = LowerAscii(mr.value("renderType", std::string{"Lit"})) == "unlit";
            // Runtime OT index = camera depth / 2 PSX units; 64 PSX units per
            // metre gives 32 slots per metre.
            e.depthBiasOt = static_cast<int16_t>(std::lround(
                std::clamp(mr.value("ps1DepthBias", 0.0f), -32.0f, 32.0f) * 32.0f));
            e.seamFill = mr.value("ps1SeamFill", false);
            if (ent.contains("meshSubdivider") && ent["meshSubdivider"].is_object()) {
                e.meshSubdivisionExplicit = true;
                const json& subdivision = ent["meshSubdivider"];
                if (subdivision.value("enabled", true)) {
                    e.meshSubdivisionLevels = static_cast<uint8_t>(std::clamp(
                        subdivision.value("maxLevels", 1), 0, 4));
                    e.meshSubdivisionMaxEdgeLength = std::max(
                        0.0f, subdivision.value("maxEdgeLength", 1.0f));
                }
            }
            // Preserve authored topology by default. Export subdivision is an
            // opt-in operation: it runs only while an attached Mesh Subdivider
            // component is enabled. Render presets, including Floor, must not
            // silently multiply geometry behind the user's back.
            if (mr.contains("tiling"))
                ReadVec2(mr["tiling"], e.textureTiling);
            if (mr.contains("offset"))
                ReadVec2(mr["offset"], e.textureOffset);
            if (e.meshSubdivisionLevels > 0 && (e.meshKind == 1 || e.meshKind == 2)) {
                const std::string primitiveName = e.meshKind == 2 ? "Plane" : "Cube";
                const std::string materialVariant =
                    e.materialPath + "|" + e.texturePath + "|" +
                    std::to_string(e.textureTiling[0]) + "," +
                    std::to_string(e.textureTiling[1]) + "," +
                    std::to_string(e.textureOffset[0]) + "," +
                    std::to_string(e.textureOffset[1]);
                e.meshKind = 4;
                e.meshPath = RegisterSubdividablePrimitiveMesh(
                    primitiveName, e.meshSize, materialVariant, result);
            } else if (e.meshKind == 3) {
                e.meshKind = 4;
                e.meshPath = RegisterPrimitiveSphereMesh(e.meshSize, result);
            } else if (e.meshKind == 4 && mr.contains("mesh") && mr["mesh"].is_string()) {
                e.meshPath = mr["mesh"].get<std::string>();
                if (mr.value("meshPart", -1) >= 0)
                    e.meshPath = RegisterImportedMeshPart(e.meshPath, mr["meshPart"].get<int>(),
                        e.materialPath + "|" + e.texturePath, result);
            } else if (e.meshKind == 4 && ent.contains("terrain"))
                e.meshPath = RegisterTerrainMeshFromJson(ent["terrain"], result, e.materialPath, e.texturePath);
            else if (e.meshKind == 4 && (ent.contains("proModeler") || ent.contains("proBuilder"))) {
                const std::string pmKey = ent.contains("proModeler") ? "proModeler" : "proBuilder";
                e.meshPath = RegisterProModelerMeshFromJson(ent[pmKey], result);
                // Face materials already carry their own colour. Do not tint
                // them with the legacy renderer fallback grey.
                if (!mr.contains("color") && e.materialPath.empty() &&
                    ent[pmKey].contains("faceMaterials") && ent[pmKey]["faceMaterials"].is_array() &&
                    !ent[pmKey]["faceMaterials"].empty()) {
                    e.color[0] = 255;
                    e.color[1] = 255;
                    e.color[2] = 255;
                }
            }
        }
    }

    if (!e.meshEnabled && ent.contains("skinnedMeshRenderer")) {
        const json& sm = ent["skinnedMeshRenderer"];
        e.meshEnabled = sm.value("enabled", true);
        const int ps1ExportMode = std::clamp(sm.value("ps1ExportMode", 0), 0, 2);
        if (e.meshEnabled && ps1ExportMode > 0) {
            e.meshKind = 4;
            e.meshSize = 1.0f;
            ExtractColor(sm, e.color);
            e.materialPath = sm.value("material", std::string{});
            e.texturePath = sm.value("texture", std::string{});
            // Legacy skinned renderers had no authored preset and are dynamic
            // characters by definition. Preserve that default in direct PS1
            // exports while still honoring legacy viewModel scenes.
            e.renderPreset = RenderPresetFromJson(sm, 2u);
            e.renderUnlit = LowerAscii(sm.value("renderType", std::string{"Lit"})) == "unlit";
            if (sm.contains("tiling"))
                ReadVec2(sm["tiling"], e.textureTiling);
            if (sm.contains("offset"))
                ReadVec2(sm["offset"], e.textureOffset);
            ApplySkinnedPartMaterialFromModel(sm, e);
            e.seamFill = sm.value("ps1SeamFill", false);
            e.vertexAnimTargetTris =
                static_cast<uint16_t>(std::clamp(sm.value("ps1VertexAnimTargetTris", 320), 32, 4000));
            e.vertexAnimTargetVerts =
                static_cast<uint16_t>(std::clamp(sm.value("ps1VertexAnimTargetVerts", 1000), 64, 5000));

            bool vertexOk = false;
            if (ps1ExportMode == 2) {
                const std::string modelPath = sm.value("model", std::string{});
                auto model = AssetManager::Get().GetSkeletalModel(modelPath);
                if (model) {
                    const Ps1AnimatorClipSet clips =
                        ResolvePs1AnimatorClips(modelPath, model, currentAnimator);
                    auto bakeClip = [&](const Ps1AnimatorClipSelection& clip,
                                        std::string& pathOut,
                                        uint16_t& countOut,
                                        uint8_t& fpsOut) {
                        if (clip.stackIndex < 0 || clip.duration <= 0.0 || !clip.clipModel)
                            return;
                        pathOut = RegisterSkinnedAnimMeshesFromJson(
                            sm, result, countOut, fpsOut, &clip);
                    };
                    bakeClip(clips.idle, e.vertexIdleMeshPath,
                             e.vertexIdleFrameCount, e.vertexIdleFps);
                    bakeClip(clips.walk, e.vertexWalkMeshPath,
                             e.vertexWalkFrameCount, e.vertexWalkFps);
                    bakeClip(clips.aim, e.vertexAimMeshPath,
                             e.vertexAimFrameCount, e.vertexAimFps);
                    bakeClip(clips.trigger, e.vertexTriggerMeshPath,
                             e.vertexTriggerFrameCount, e.vertexTriggerFps);
                    e.animatorStateHashes[0] = AnimatorParameterHash(clips.idle.stateName);
                    e.animatorStateHashes[1] = AnimatorParameterHash(clips.walk.stateName);
                    e.animatorStateHashes[2] = AnimatorParameterHash(clips.aim.stateName);
                    e.animatorStateHashes[3] = AnimatorParameterHash(clips.trigger.stateName);
                    e.animatorTriggerParameterHash = clips.triggerParameterHash;
                    e.animatorActionCondition = clips.actionCondition;
                    e.animatorActionThreshold = clips.actionThreshold;
                    e.animatorTriggerExitDurationQ8 = clips.triggerExitDurationQ8;
                    e.animatorTriggerTransitionDurationQ8 =
                        clips.triggerTransitionDurationQ8;
                }
            } else {
                e.vertexIdleMeshPath = RegisterSkinnedAnimMeshesFromJson(
                    sm, result, e.vertexIdleFrameCount, e.vertexIdleFps);
            }

            if (e.vertexIdleMeshPath.empty() &&
                e.vertexWalkMeshPath.empty() && e.vertexAimMeshPath.empty() &&
                e.vertexTriggerMeshPath.empty()) {
                // Missing controllers/clips still get a correct one-frame bind
                // pose instead of falling back to a visibly torn rigid split.
                e.vertexIdleMeshPath = RegisterSkinnedAnimMeshesFromJson(
                    sm, result, e.vertexIdleFrameCount, e.vertexIdleFps);
            }
            if (!e.vertexIdleMeshPath.empty()) {
                e.meshPath = e.vertexIdleMeshPath;
                e.vertexAnimFrameCount = e.vertexIdleFrameCount;
                e.vertexAnimFps = e.vertexIdleFps;
                e.rigidRootEntityId =
                    controlRootEntityId != 0 ? controlRootEntityId : e.id;
                vertexOk = true;
            } else if (!e.vertexWalkMeshPath.empty()) {
                e.meshPath = e.vertexWalkMeshPath;
                e.vertexAnimFrameCount = e.vertexWalkFrameCount;
                e.vertexAnimFps = e.vertexWalkFps;
                e.rigidRootEntityId =
                    controlRootEntityId != 0 ? controlRootEntityId : e.id;
                vertexOk = true;
            }
            if (!vertexOk) {
                MIPSYNC_WARN("PS1 vertex animation export failed for '{}'; skipping mesh", e.name);
                e.meshEnabled = false;
                e.meshKind = 0;
            }
        } else if (e.meshEnabled) {
            e.meshEnabled = false;
        }
    }

    // Terrains collide with their grid as edited (the render mesh may be
    // resampled for texturing), exactly as the editor's physics does.
    auto useTerrainGridCollision = [&](const json& terrain) {
        Ps1TerrainMeshData grid;
        grid.key = "terraindata://collision" + std::to_string(result.terrainMeshes.size());
        grid.size = std::max(terrain.value("size", 32.0f), 0.01f);
        const int subdivisions = std::clamp(terrain.value("subdivisions", 32), 1, 128);
        const size_t row = static_cast<size_t>(subdivisions + 1);
        std::vector<float> heights(row * row, 0.0f);
        if (terrain.contains("heights") && terrain["heights"].is_array() &&
            terrain["heights"].size() == row * row) {
            for (size_t i = 0; i < row * row; ++i)
                heights[i] = terrain["heights"][i].is_number() ? terrain["heights"][i].get<float>() : 0.0f;
        }
        grid.subdivisions = subdivisions;
        grid.heights = std::move(heights);
        e.colliderMeshPath = grid.key;
        result.terrainMeshes.push_back(std::move(grid));
    };
    if (ent.contains("collider") && ent["collider"].is_object()) {
        const json& col = ent["collider"];
        e.colliderShape = col.value("shape", -1);
        if (col.contains("center"))
            ReadVec3(col["center"], e.colliderCenter);
        if (col.contains("halfExtents"))
            ReadVec3(col["halfExtents"], e.colliderHalfExtents);
        e.colliderRadius = col.value("radius", 0.0f);
        e.colliderCapsuleHeight = col.value("capsuleHeight", 0.0f);
        e.colliderIsTrigger = col.value("isTrigger", false);
        e.colliderConvex = col.value("convex", true);
        if (e.colliderShape == 3 && !e.colliderConvex && ent.contains("terrain") && ent["terrain"].is_object())
            useTerrainGridCollision(ent["terrain"]);
    } else if (ent.contains("terrain") &&
               !(ent.contains("terrainCollider") && ent["terrainCollider"].is_object() &&
                 !ent["terrainCollider"].value("enabled", true))) {
        // Terrain Collider (implied for scenes saved before it existed): the
        // terrain surface as a static concave mesh.
        // The runtime rejects colliders by their box before testing triangles,
        // so give it the terrain's bounds.
        const json& terrain = ent["terrain"];
        const float half = std::max(0.01f, terrain.value("size", 32.0f)) * 0.5f;
        float minY = 0.0f, maxY = 0.0f;
        bool anyHeight = false;
        if (terrain.contains("heights") && terrain["heights"].is_array()) {
            for (const json& h : terrain["heights"]) {
                if (!h.is_number())
                    continue;
                const float y = h.get<float>();
                minY = anyHeight ? std::min(minY, y) : y;
                maxY = anyHeight ? std::max(maxY, y) : y;
                anyHeight = true;
            }
        }
        if (!anyHeight) { // procedural noise stays within +/- heightScale
            const float scale = std::abs(terrain.value("heightScale", 2.0f));
            minY = -scale;
            maxY = scale;
        }
        minY -= 0.05f;
        maxY += 0.05f;
        useTerrainGridCollision(terrain);
        e.colliderShape = 3;
        e.colliderConvex = false;
        e.colliderCenter[0] = 0.0f;
        e.colliderCenter[1] = (minY + maxY) * 0.5f;
        e.colliderCenter[2] = 0.0f;
        e.colliderHalfExtents[0] = half;
        e.colliderHalfExtents[1] = (maxY - minY) * 0.5f;
        e.colliderHalfExtents[2] = half;
        e.colliderIsTrigger = false;
    }

    if (ent.contains("camera")) {
        const json& cam = ent["camera"];
        e.hasCamera = cam.value("enabled", true);
        e.cameraPrimary = cam.value("primary", false);
        e.cameraFov = cam.value("fov", 60.0f);
        e.cameraNear = cam.value("nearClip", 0.1f);
        e.cameraFar = cam.value("farClip", 100.0f);
        if (ent.contains("distanceCull") && ent["distanceCull"].is_object()) {
            const json& dc = ent["distanceCull"];
            e.cameraDistanceCullEnabled = dc.value("enabled", true);
            e.cameraDistanceCullDistance = std::max(
                0.0f, dc.value("cullDistance", e.cameraFar));
            e.cameraDistanceCullMeshes =
                dc.value("cullMeshRenderers", true);
            e.cameraDistanceCullSkinned =
                dc.value("cullSkinnedMeshes", true);
        }
        if (ent.contains("frustumCull") && ent["frustumCull"].is_object()) {
            const json& fc = ent["frustumCull"];
            e.cameraFrustumCullEnabled = fc.value("enabled", true);
            e.cameraFrustumCullMargin =
                std::max(0.0f, fc.value("margin", 1.5f));
            e.cameraFrustumCullMeshes =
                fc.value("cullMeshRenderers", true);
            e.cameraFrustumCullSkinned =
                fc.value("cullSkinnedMeshes", true);
        }
        e.prerenderedBackgroundPath = cam.value("prerenderedBackground", std::string{});
    }

    if (ent.contains("audioSource") && ent["audioSource"].is_object()) {
        const json& audio = ent["audioSource"];
        e.audioEnabled = audio.value("enabled", true);
        e.audioClipPath = audio.value("clip", std::string{});
        e.audioSfx = audio.value("type", 0) != 0;
        e.audioSample = audio.value("type", 0) == 2;
        e.audioPlayOnAwake = audio.value("playOnAwake", true);
        e.audioLoop = audio.value("loop", false);
        e.audioMute = audio.value("mute", false);
        e.audioVolume = std::clamp(audio.value("volume", 1.0f), 0.0f, 1.0f);
    }

    auto appendScript = [&](const json& sc) {
        if (sc.value("enabled", true)) {
            Ps1ExportedScript script;
            script.path = sc.value("path", std::string{});
            if (sc.contains("fields") && sc["fields"].is_object()) {
                for (auto it = sc["fields"].begin(); it != sc["fields"].end(); ++it) {
                    if (it.value().is_number())
                        script.fieldOverrides[it.key()] = it.value().get<double>();
                    else if (it.value().is_string())
                        script.assetFieldOverrides[it.key()] = it.value().get<std::string>();
                }
            }
            if (!script.path.empty()) e.scripts.push_back(std::move(script));
        }
    };
    if (ent.contains("mipsScripts") && ent["mipsScripts"].is_array()) {
        for (const auto& sc : ent["mipsScripts"])
            if (sc.is_object()) appendScript(sc);
    } else if (ent.contains("mipsScript") && ent["mipsScript"].is_object()) {
        appendScript(ent["mipsScript"]);
    }

    result.entities.push_back(e);

    if (ent.contains("children") && ent["children"].is_array()) {
        for (const json& child : ent["children"])
            FlattenEntityJson(child, result, nextId, worldPosition, worldRotation, worldScale,
                              flatWorldTransforms, flatAnimatorContexts, currentAnimator,
                              controlRootEntityId, flatControlRoots, sourceId);
    }
}

struct Ps1UiRect {
    float minX = 0.0f;
    float minY = 0.0f;
    float maxX = 0.0f;
    float maxY = 0.0f;
};

struct Ps1RectTransformJson {
    glm::vec2 anchorMin{ 0.5f, 0.5f };
    glm::vec2 anchorMax{ 0.5f, 0.5f };
    glm::vec2 pivot{ 0.5f, 0.5f };
    glm::vec2 anchoredPosition{ 0.0f, 0.0f };
    glm::vec2 sizeDelta{ 100.0f, 100.0f };
};

struct Ps1UiNode {
    bool textEnabled = true;
    bool imageEnabled = true;
    uint32_t id = 0;
    uint32_t parent = 0;
    int sortOrder = 0;
    int renderMode = 0;
    glm::vec2 referenceResolution{ 1920.0f, 1080.0f };
    bool hasCanvas = false;
    bool hasRect = false;
    Ps1RectTransformJson rect;
    float rotationZDegrees = 0.0f;
    bool hasImage = false;
    glm::vec4 imageColor{ 1.0f };
    std::string imageTexturePath;
    bool imagePreserveAspect = false;
    bool hasButton = false;
    bool buttonInteractable = true;
    glm::vec4 buttonColor{ 1.0f };
    std::string buttonTexturePath;
    bool buttonPreserveAspect = false;
    std::vector<Ps1ExportedUiButtonAction> buttonActions;
    bool hasButtonGroup = false;
    uint32_t navigationAudioSourceId = 0, confirmAudioSourceId = 0;
    int buttonGroupSelectedIndex = 0;
    bool buttonGroupWrapNavigation = true;
    bool buttonGroupGamepadNavigation = true;
    bool buttonGroupGamepadConfirm = true;
    uint8_t buttonGroupConfirmButton = 0;
    std::string cursorTexturePath;
    glm::vec2 cursorOffset{ -28.0f, 0.0f };
    glm::vec2 cursorSize{ 24.0f, 24.0f };
    bool hasText = false;
    std::string text;
    glm::vec4 textColor{ 1.0f };
    float fontSize = 18.0f;
    uint8_t alignment = 1;
    std::string fontPath;
    bool hasSpectrum = false;
    glm::vec4 spectrumColor{ 0.1f, 0.9f, 0.65f, 1.0f };
    glm::vec4 spectrumBackground{ 0.02f, 0.03f, 0.04f, 0.65f };
    uint8_t spectrumBars = 16;
    float spectrumGap = 4.0f;
    float spectrumSensitivity = 1.4f;
    std::vector<uint32_t> children;
    json childOrder;
};

static bool ReadVec2Json(const json& j, glm::vec2& out) {
    if (!j.is_array() || j.size() < 2)
        return false;
    out.x = j[0].get<float>();
    out.y = j[1].get<float>();
    return true;
}

static bool ReadVec4Json(const json& j, glm::vec4& out) {
    if (!j.is_array() || j.size() < 4)
        return false;
    out.r = j[0].get<float>();
    out.g = j[1].get<float>();
    out.b = j[2].get<float>();
    out.a = j[3].get<float>();
    return true;
}

static Ps1UiRect CalcUiRectInParent(const Ps1UiRect& parent, const Ps1RectTransformJson& rect) {
    const glm::vec2 parentSize{ parent.maxX - parent.minX, parent.maxY - parent.minY };
    const glm::vec2 anchorMinPos{ parent.minX + parentSize.x * rect.anchorMin.x,
                                  parent.minY + parentSize.y * rect.anchorMin.y };
    const glm::vec2 anchorMaxPos{ parent.minX + parentSize.x * rect.anchorMax.x,
                                  parent.minY + parentSize.y * rect.anchorMax.y };
    const glm::vec2 anchorCenter = (anchorMinPos + anchorMaxPos) * 0.5f;
    const glm::vec2 size{ parentSize.x * (rect.anchorMax.x - rect.anchorMin.x) + rect.sizeDelta.x,
                          parentSize.y * (rect.anchorMax.y - rect.anchorMin.y) + rect.sizeDelta.y };
    const glm::vec2 pivotPos = anchorCenter + rect.anchoredPosition;
    const glm::vec2 rectMin = pivotPos - glm::vec2(size.x * rect.pivot.x, size.y * rect.pivot.y);
    return { rectMin.x, rectMin.y, rectMin.x + size.x, rectMin.y + size.y };
}

static void AddUiNodeFromJson(const json& ent, uint32_t inheritedParent,
                              std::unordered_map<uint32_t, Ps1UiNode>& nodes,
                              std::vector<uint32_t>& order) {
    if (!ent.is_object())
        return;

    Ps1UiNode node;
    node.id = ent.value("id", 0u);
    if (node.id == 0)
        return;
    node.parent = ent.value("parent", inheritedParent);
    node.childOrder = ent.value("childOrder", json{});

    if (ent.contains("canvas") && ent["canvas"].is_object()) {
        const json& c = ent["canvas"];
        node.hasCanvas = true;
        node.renderMode = c.value("renderMode", 0);
        node.sortOrder = c.value("sortOrder", 0);
        ReadVec2Json(c.value("referenceResolution", json::array({ 1920.0f, 1080.0f })),
                     node.referenceResolution);
    }

    if (ent.contains("rectTransform") && ent["rectTransform"].is_object()) {
        const json& rt = ent["rectTransform"];
        node.hasRect = true;
        ReadVec2Json(rt.value("anchorMin", json::array({ 0.5f, 0.5f })), node.rect.anchorMin);
        ReadVec2Json(rt.value("anchorMax", json::array({ 0.5f, 0.5f })), node.rect.anchorMax);
        ReadVec2Json(rt.value("pivot", json::array({ 0.5f, 0.5f })), node.rect.pivot);
        ReadVec2Json(rt.value("anchoredPosition", json::array({ 0.0f, 0.0f })),
                     node.rect.anchoredPosition);
        ReadVec2Json(rt.value("sizeDelta", json::array({ 100.0f, 100.0f })), node.rect.sizeDelta);
    }
    if (ent.contains("transform") && ent["transform"].is_object()) {
        float values[3] = { 0.0f, 0.0f, 0.0f };
        if (ReadVec3(ent["transform"].value("rotation", json::array({ 0, 0, 0 })), values))
            node.rotationZDegrees = values[2];
    }

    if (ent.contains("uiImage") && ent["uiImage"].is_object()) {
        const json& im = ent["uiImage"];
        node.hasImage = true;
        node.imageEnabled = im.value("enabled", true);
        ReadVec4Json(im.value("color", json::array({ 1.0f, 1.0f, 1.0f, 1.0f })), node.imageColor);
        node.imageTexturePath = im.value("texture", std::string{});
        node.imagePreserveAspect = im.value("preserveAspect", false);
    }

    if (ent.contains("uiButton") && ent["uiButton"].is_object()) {
        const json& bt = ent["uiButton"];
        node.hasButton = bt.value("enabled", true);
        node.buttonInteractable = bt.value("interactable", true);
        ReadVec4Json(bt.value("normalColor", json::array({ 1.0f, 1.0f, 1.0f, 1.0f })), node.buttonColor);
        node.buttonTexturePath = bt.value("backgroundTexture", std::string{});
        node.buttonPreserveAspect = bt.value("preserveAspect", false);
        if (bt.contains("onClick") && bt["onClick"].is_array()) {
            for (const json& actionJson : bt["onClick"]) {
                if (!actionJson.is_object() || !actionJson.value("enabled", true))
                    continue;
                Ps1ExportedUiButtonAction action;
                action.targetSourceEntityId = actionJson.value("targetEntity", 0u);
                action.scriptPath = actionJson.value("script", std::string{});
                action.methodName = actionJson.value("method", std::string{});
                if (action.targetSourceEntityId != 0 && !action.scriptPath.empty() &&
                    !action.methodName.empty())
                    node.buttonActions.push_back(std::move(action));
            }
        }
    }

    if (ent.contains("uiButtonGroup") && ent["uiButtonGroup"].is_object()) {
        const json& bg = ent["uiButtonGroup"];
        node.hasButtonGroup = true;
        node.buttonGroupSelectedIndex = bg.value("selectedIndex", 0);
        node.navigationAudioSourceId = bg.value("navigationAudioSource", 0u);
        node.confirmAudioSourceId = bg.value("confirmAudioSource", 0u);
        node.buttonGroupWrapNavigation = bg.value("wrapNavigation", true);
        node.buttonGroupGamepadNavigation = bg.value("gamepadNavigation", true);
        node.buttonGroupGamepadConfirm = bg.value("gamepadConfirm", true);
        node.buttonGroupConfirmButton = static_cast<uint8_t>(
            std::clamp(bg.value("confirmButton", 0), 0, 4));
        node.cursorTexturePath = bg.value("cursorTexture", std::string{});
        ReadVec2Json(bg.value("cursorOffset", json::array({ -28.0f, 0.0f })), node.cursorOffset);
        ReadVec2Json(bg.value("cursorSize", json::array({ 24.0f, 24.0f })), node.cursorSize);
    }

    if (ent.contains("uiText") && ent["uiText"].is_object()) {
        const json& tx = ent["uiText"];
        node.hasText = true;
        node.textEnabled = tx.value("enabled", true);
        node.text = tx.value("text", std::string{});
        ReadVec4Json(tx.value("color", json::array({ 1.0f, 1.0f, 1.0f, 1.0f })), node.textColor);
        node.fontSize = tx.value("fontSize", 18.0f);
        node.alignment = static_cast<uint8_t>(std::clamp(tx.value("alignment", 1), 0, 2));
        node.fontPath = tx.value("font", std::string{});
    }

    if (ent.contains("uiAudioSpectrum") && ent["uiAudioSpectrum"].is_object()) {
        const json& sp = ent["uiAudioSpectrum"];
        node.hasSpectrum = sp.value("enabled", true);
        ReadVec4Json(sp.value("color", json::array({ 0.1f, 0.9f, 0.65f, 1.0f })), node.spectrumColor);
        ReadVec4Json(sp.value("backgroundColor", json::array({ 0.02f, 0.03f, 0.04f, 0.65f })),
                     node.spectrumBackground);
        node.spectrumBars = static_cast<uint8_t>(std::clamp(sp.value("barCount", 16), 4, 32));
        node.spectrumGap = sp.value("barGap", 4.0f);
        node.spectrumSensitivity = sp.value("sensitivity", 1.4f);
    }

    order.push_back(node.id);
    nodes[node.id] = std::move(node);

    if (ent.contains("children") && ent["children"].is_array()) {
        for (const json& child : ent["children"])
            AddUiNodeFromJson(child, node.id, nodes, order);
    }
}

static bool ConvertPs1UiRect(const Ps1UiRect& rect, float layoutW, float layoutH,
                             int16_t& outX, int16_t& outY, int16_t& outW, int16_t& outH) {
    const float safeW = std::max(layoutW, 1.0f);
    const float safeH = std::max(layoutH, 1.0f);
    const int x0 = static_cast<int>(std::floor((rect.minX / safeW) * 320.0f + 0.5f));
    const int x1 = static_cast<int>(std::floor((rect.maxX / safeW) * 320.0f + 0.5f));
    const int y0 = static_cast<int>(std::floor((1.0f - rect.maxY / safeH) * 240.0f + 0.5f));
    const int y1 = static_cast<int>(std::floor((1.0f - rect.minY / safeH) * 240.0f + 0.5f));
    const int w = x1 - x0;
    const int h = y1 - y0;
    if (w <= 0 || h <= 0)
        return false;
    outX = ClampI16(x0);
    outY = ClampI16(y0);
    outW = ClampI16(w);
    outH = ClampI16(h);
    return true;
}

static void AppendPs1UiElement(Ps1SceneExportResult& outResult, const Ps1UiNode& node,
                               const Ps1UiRect& rect, float layoutW, float layoutH, uint8_t kind) {
    const float safeW = std::max(layoutW, 1.0f);
    const float safeH = std::max(layoutH, 1.0f);

    Ps1ExportedUiElement elem;
    if (!ConvertPs1UiRect(rect, layoutW, layoutH, elem.x, elem.y, elem.w, elem.h))
        return;
    elem.kind = kind;
    elem.entityId = node.id;
    elem.visible = kind == 2 ? node.textEnabled : (kind != 1 || node.imageEnabled);
    elem.rotationDegrees = ClampI16(static_cast<int>(std::round(node.rotationZDegrees)));

    const glm::vec4& c = (kind == 1) ? node.imageColor :
                         (kind == 3 ? node.spectrumColor : node.textColor);
    elem.color[0] = ToByte01(c.r);
    elem.color[1] = ToByte01(c.g);
    elem.color[2] = ToByte01(c.b);
    elem.color[3] = ToByte01(c.a);

    if (kind == 1) {
        elem.texturePath = node.imageTexturePath;
        elem.preserveAspect = node.imagePreserveAspect ? 1 : 0;
    } else if (kind == 2) {
        elem.alignment = node.alignment;
        elem.fontPath = node.fontPath;
        elem.fontSize = static_cast<uint8_t>(std::clamp(static_cast<int>(std::round(node.fontSize * 240.0f / safeH)),
                                                       4, 64));
        elem.textOffset = static_cast<uint16_t>(std::min<size_t>(outResult.uiTextBlob.size(), 65535));
        const size_t remaining = 65535u - elem.textOffset;
        const size_t len = std::min(node.text.size(), remaining);
        outResult.uiTextBlob.append(node.text.data(), len);
        elem.textLength = static_cast<uint16_t>(len);
    } else if (kind == 3) {
        for (int i = 0; i < 4; ++i)
            elem.spectrumBackground[i] = ToByte01(node.spectrumBackground[i]);
        elem.spectrumBars = node.spectrumBars;
        elem.spectrumGap = static_cast<uint8_t>(std::clamp(
            static_cast<int>(std::round(node.spectrumGap * 320.0f / safeW)), 0, 32));
        elem.spectrumSensitivityQ8 = static_cast<uint16_t>(std::clamp(
            static_cast<int>(std::round(node.spectrumSensitivity * 256.0f)), 1, 4095));
    }

    outResult.uiElements.push_back(std::move(elem));
}

static void ExtractUiElements(const json& root, Ps1SceneExportResult& outResult) {
    std::unordered_map<uint32_t, Ps1UiNode> nodes;
    std::vector<uint32_t> order;
    if (!root.contains("entities") || !root["entities"].is_array())
        return;

    for (const json& ent : root["entities"])
        AddUiNodeFromJson(ent, 0, nodes, order);

    for (uint32_t id : order) {
        auto nodeIt = nodes.find(id);
        if (nodeIt != nodes.end() && nodeIt->second.parent != 0) {
            auto parentIt = nodes.find(nodeIt->second.parent);
            if (parentIt != nodes.end())
                parentIt->second.children.push_back(id);
        }
    }

    for (auto& [id, node] : nodes)
        ApplySceneChildOrder(node.children, node.childOrder);

    std::vector<uint32_t> canvases;
    for (uint32_t id : order) {
        auto it = nodes.find(id);
        if (it != nodes.end() && it->second.hasCanvas && it->second.renderMode == 0)
            canvases.push_back(id);
    }
    std::stable_sort(canvases.begin(), canvases.end(), [&](uint32_t a, uint32_t b) {
        return nodes[a].sortOrder < nodes[b].sortOrder;
    });

    for (uint32_t canvasId : canvases) {
        const Ps1UiNode& canvas = nodes[canvasId];
        const float layoutW = kPs1UiLayoutWidth;
        const float layoutH = kPs1UiLayoutHeight;
        Ps1UiRect rootRect{ 0.0f, 0.0f, layoutW, layoutH };
        if (canvas.hasRect)
            rootRect = CalcUiRectInParent(rootRect, canvas.rect);

        std::function<void(uint32_t, Ps1UiRect)> visit = [&](uint32_t id, Ps1UiRect parentRect) {
            size_t buttonGroupIndex = outResult.uiButtonGroups.size();
            bool appendedButtonGroup = false;
            const Ps1UiNode& node = nodes[id];
            Ps1UiRect rect = parentRect;
            if (node.hasRect)
                rect = CalcUiRectInParent(parentRect, node.rect);
            if (node.hasButtonGroup) {
                std::vector<std::pair<uint32_t, Ps1UiRect>> buttonChildren;
                for (uint32_t child : node.children) {
                    const Ps1UiNode& childNode = nodes[child];
                    if (!childNode.hasButton)
                        continue;
                    Ps1UiRect childRect = rect;
                    if (childNode.hasRect)
                        childRect = CalcUiRectInParent(rect, childNode.rect);
                    buttonChildren.push_back({ child, childRect });
                }
                if (!buttonChildren.empty()) {
                    Ps1ExportedUiButtonGroup group;
                    group.selectedIndex = static_cast<uint8_t>(std::clamp(
                        node.buttonGroupSelectedIndex, 0,
                        static_cast<int>(buttonChildren.size()) - 1));
                    group.wrapNavigation = node.buttonGroupWrapNavigation ? 1 : 0;
                    group.gamepadNavigation = node.buttonGroupGamepadNavigation ? 1 : 0;
                    group.gamepadConfirm = node.buttonGroupGamepadConfirm ? 1 : 0;
                    group.confirmButton = node.buttonGroupConfirmButton;
                    group.navigationAudioSourceId = node.navigationAudioSourceId;
                    group.confirmAudioSourceId = node.confirmAudioSourceId;
                    group.buttonRectOffset = static_cast<uint16_t>(
                        std::min<size_t>(outResult.uiButtonRects.size(), 65535));
                    group.buttonCount = static_cast<uint8_t>(
                        std::min<size_t>(buttonChildren.size(), 255));
                    group.cursorOffsetX = ClampI16(static_cast<int>(std::round(
                        node.cursorOffset.x * 320.0f / layoutW)));
                    group.cursorOffsetY = ClampI16(static_cast<int>(std::round(
                        -node.cursorOffset.y * 240.0f / layoutH)));
                    group.cursorW = ClampI16(static_cast<int>(std::round(
                        std::max(node.cursorSize.x, 1.0f) * 320.0f / layoutW)));
                    group.cursorH = ClampI16(static_cast<int>(std::round(
                        std::max(node.cursorSize.y, 1.0f) * 240.0f / layoutH)));
                    group.cursorTexturePath = node.cursorTexturePath;
                    for (size_t bi = 0; bi < buttonChildren.size() && bi < 255; ++bi) {
                        Ps1ExportedUiButtonRect rr;
                        const Ps1UiNode& buttonNode = nodes[buttonChildren[bi].first];
                        if (ConvertPs1UiRect(buttonChildren[bi].second, layoutW, layoutH,
                                             rr.x, rr.y, rr.w, rr.h)) {
                            rr.interactable = buttonNode.buttonInteractable ? 1 : 0;
                            rr.sourceEntityId = buttonNode.id;
                            rr.actionOffset = static_cast<uint16_t>(
                                std::min<size_t>(outResult.uiButtonActions.size(), 65535));
                            rr.actionCount = static_cast<uint8_t>(
                                std::min<size_t>(buttonNode.buttonActions.size(), 255));
                            for (size_t ai = 0; ai < buttonNode.buttonActions.size() && ai < 255; ++ai)
                                outResult.uiButtonActions.push_back(buttonNode.buttonActions[ai]);
                            outResult.uiButtonRects.push_back(rr);
                        } else if (group.buttonCount > 0) {
                            --group.buttonCount;
                        }
                    }
                    if (group.buttonCount > 0) {
                        outResult.uiButtonGroups.push_back(std::move(group));
                        appendedButtonGroup = true;
                    }
                }
            }
            if (node.hasImage)
                AppendPs1UiElement(outResult, node, rect, layoutW, layoutH, 1);
            if (node.hasButton) {
                Ps1UiNode buttonImage = node;
                buttonImage.imageColor = node.buttonColor;
                buttonImage.imageTexturePath = node.buttonTexturePath;
                buttonImage.imagePreserveAspect = node.buttonPreserveAspect;
                AppendPs1UiElement(outResult, buttonImage, rect, layoutW, layoutH, 1);
            }
            if (node.hasText && !node.text.empty())
                AppendPs1UiElement(outResult, node, rect, layoutW, layoutH, 2);
            if (node.hasSpectrum)
                AppendPs1UiElement(outResult, node, rect, layoutW, layoutH, 3);
            for (uint32_t child : node.children)
                visit(child, rect);
            if (appendedButtonGroup)
                outResult.uiButtonGroups[buttonGroupIndex].cursorUiOffset =
                    static_cast<uint16_t>(std::min<size_t>(outResult.uiElements.size(), 65535));
        };

        if (canvas.hasImage)
            AppendPs1UiElement(outResult, canvas, rootRect, layoutW, layoutH, 1);
        if (canvas.hasButton) {
            Ps1UiNode buttonImage = canvas;
            buttonImage.imageColor = canvas.buttonColor;
            buttonImage.imageTexturePath = canvas.buttonTexturePath;
            buttonImage.imagePreserveAspect = canvas.buttonPreserveAspect;
            AppendPs1UiElement(outResult, buttonImage, rootRect, layoutW, layoutH, 1);
        }
        if (canvas.hasText && !canvas.text.empty())
            AppendPs1UiElement(outResult, canvas, rootRect, layoutW, layoutH, 2);
        if (canvas.hasSpectrum)
            AppendPs1UiElement(outResult, canvas, rootRect, layoutW, layoutH, 3);
        for (uint32_t child : canvas.children)
            visit(child, rootRect);
    }
}

static void ExtractPostProcessFog(const json& root, Ps1SceneExportResult& outResult) {
    int bestPriority = std::numeric_limits<int>::min();
    bool found = false;
    if (!root.contains("entities") || !root["entities"].is_array())
        return;

    auto scan = [&](auto&& self, const json& ent) -> void {
        if (ent.is_object() && ent.contains("postProcessVolume") &&
            ent["postProcessVolume"].is_object()) {
            const json& pp = ent["postProcessVolume"];
            const bool componentEnabled = pp.value("enabled", true) && ent.value("active", true);
            const int priority = pp.value("priority", 0);
            if (componentEnabled && priority >= bestPriority) {
                bestPriority = priority;
                found = true;
                outResult.fogEnabled = pp.value("fogEnabled", true);
                outResult.colorGrading.enabled = pp.value("colorGradingEnabled", false);
                outResult.colorGrading.exposure = pp.value("exposure", 0.f);
                outResult.colorGrading.contrast = pp.value("contrast", 1.f);
                outResult.colorGrading.saturation = pp.value("saturation", 1.f);
                if (pp.contains("colorFilter") && pp["colorFilter"].is_array() && pp["colorFilter"].size() >= 3)
                    for (int c = 0; c < 3; ++c) outResult.colorGrading.filter[c] = pp["colorFilter"][c].get<float>();
                outResult.fogStart = std::max(0.0f, pp.value("fogStart", 10.0f));
                outResult.fogEnd = std::max(outResult.fogStart + 0.1f,
                                            pp.value("fogEnd", 40.0f));
                if (pp.contains("fogColor") && pp["fogColor"].is_array() &&
                    pp["fogColor"].size() >= 3) {
                    outResult.fogColor[0] = ToByte01(pp["fogColor"][0].get<float>());
                    outResult.fogColor[1] = ToByte01(pp["fogColor"][1].get<float>());
                    outResult.fogColor[2] = ToByte01(pp["fogColor"][2].get<float>());
                }
                // Matches PostProcessVolumeComponent's defaults when keys are absent.
                outResult.skyEnabled = pp.value("skyboxEnabled", true);
                const auto skyColor = [&](const char* key, uint8_t out[3]) {
                    if (pp.contains(key) && pp[key].is_array() && pp[key].size() >= 3)
                        for (int c = 0; c < 3; ++c) out[c] = ToByte01(pp[key][c].get<float>());
                };
                skyColor("skyTopColor", outResult.skyTop);
                skyColor("skyHorizonColor", outResult.skyHorizon);
                skyColor("skyGroundColor", outResult.skyGround);
            }
        }
        if (ent.is_object() && ent.contains("children") && ent["children"].is_array()) {
            for (const json& child : ent["children"])
                self(self, child);
        }
    };

    for (const json& ent : root["entities"])
        scan(scan, ent);
    // With no authored volume, retain the same defaults as PS1Settings in
    // the editor instead of silently disabling the game's distance fog.
}

static bool ResolveTexturePathForBake(const fs::path& projectRoot, const fs::path& scenePath,
                                      const std::string& rawPathUtf8, fs::path& outAbs) {
    outAbs.clear();
    if (rawPathUtf8.empty())
        return false;
    const fs::path rawPath = PathUtf8::FromString(rawPathUtf8);
    std::vector<fs::path> candidates;
    if (rawPath.is_absolute()) {
        candidates.push_back(rawPath);
    } else {
        candidates.push_back(scenePath.parent_path() / rawPath);
        candidates.push_back(projectRoot / rawPath);
        candidates.push_back(projectRoot / "assets" / rawPath);
    }
    for (const fs::path& candidate : candidates) {
        std::error_code ec;
        if (fs::is_regular_file(candidate, ec)) {
            outAbs = candidate;
            return true;
        }
    }
    return false;
}

static void BuildUiGlyphs(Ps1SceneExportResult& outResult) {
    std::vector<uint32_t> codepoints;
    std::unordered_set<uint32_t> seen;

    // Texts draw from TTF/OTF atlases; the default font covers those
    // without one. These bitmaps only back an install missing that font.
    std::error_code fontEc;
    if (fs::exists(BuiltinAssets::Resolve(BuiltinAssets::kDefaultFont), fontEc))
        return;
    for (const Ps1ExportedUiElement& ui : outResult.uiElements) {
        // Only a text whose font cannot be read falls back to these; the
        // default font covers texts without one.
        if (ui.kind != 2 || !ui.fontPath.empty())
            continue;
        const std::string text = outResult.uiTextBlob.substr(ui.textOffset, ui.textLength);
        size_t index = 0;
        while (index < text.size()) {
            uint32_t cp = 0;
            if (!DecodeUtf8Next(text, index, cp))
                break;
            if (cp < 0x80u)
                continue;
            if (seen.insert(cp).second)
                codepoints.push_back(cp);
        }
    }

    std::sort(codepoints.begin(), codepoints.end());
    outResult.uiGlyphs.clear();
    outResult.uiGlyphRows.clear();

    for (uint32_t cp : codepoints) {
        std::vector<uint16_t> rows;
        if (!RenderUiGlyphBitmap(cp, rows)) {
            MIPSYNC_WARN("PS1 UI font: failed to rasterize U+{:04X}", cp);
            continue;
        }

        Ps1ExportedUiGlyph glyph;
        glyph.codepoint = cp;
        glyph.width = static_cast<uint8_t>(kPs1UiCjkGlyphSize);
        glyph.height = static_cast<uint8_t>(kPs1UiCjkGlyphSize);
        glyph.advance = static_cast<uint8_t>(kPs1UiCjkGlyphSize);
        glyph.rowOffset = static_cast<uint16_t>(std::min<size_t>(outResult.uiGlyphRows.size(), 65535));

        outResult.uiGlyphRows.insert(outResult.uiGlyphRows.end(), rows.begin(), rows.end());
        outResult.uiGlyphs.push_back(glyph);
    }

    if (!outResult.uiGlyphs.empty()) {
        MIPSYNC_INFO("PS1 UI font export: {} glyphs, {} rows",
                     outResult.uiGlyphs.size(), outResult.uiGlyphRows.size());
    }
}

std::string SanitizeSymbol(const std::string& name) {
    std::string out;
    for (char c : name) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '_')
            out.push_back(c);
        else
            out.push_back('_');
    }
    if (out.empty() || (out[0] >= '0' && out[0] <= '9'))
        out.insert(out.begin(), '_');
    return out;
}

static bool ResolvePrerenderedBackgroundPath(const fs::path& projectRoot, const fs::path& scenePath,
                                             const std::string& rawPathUtf8, std::string& outProjectRel) {
    outProjectRel.clear();
    if (rawPathUtf8.empty())
        return false;

    const fs::path rawPath = PathUtf8::FromString(rawPathUtf8);
    std::vector<fs::path> candidates;
    if (rawPath.is_absolute()) {
        candidates.push_back(rawPath);
    } else {
        candidates.push_back(scenePath.parent_path() / rawPath);
        candidates.push_back(projectRoot / rawPath);
        candidates.push_back(projectRoot / "assets" / rawPath);
    }

    for (const fs::path& candidate : candidates) {
        std::error_code existsEc;
        if (!fs::is_regular_file(candidate, existsEc))
            continue;

        std::error_code relEc;
        const fs::path rel = fs::relative(candidate, projectRoot, relEc);
        outProjectRel = PathUtf8::ToString(relEc ? candidate : rel);
        return true;
    }

    return false;
}

bool EmitSceneDataC(const Ps1SceneExportResult& data, const std::string& outCFile,
                    std::string& outError) {
    try {
        const fs::path cPath = PathUtf8::FromString(outCFile);
        if (cPath.has_parent_path())
            fs::create_directories(cPath.parent_path());

        std::ofstream out(cPath, std::ios::trunc);
        if (!out.is_open()) {
            outError = "cannot open scene_data.c: " + outCFile;
            return false;
        }

        out << "/* Auto-generated by Mipsync PS1SceneExport. Do not edit. */\n"
               "#include \"../runtime/scene.h\"\n\n"
               "/* Customized runtimes whose scene.h predates ps1_entity.depth_bias_ot\n"
               " * keep compiling: the trailing initializer then expands to nothing. */\n"
               "#ifndef PS1_ENTITY_DEPTH_BIAS\n"
               "#define PS1_ENTITY_DEPTH_BIAS(x)\n"
               "#endif\n"
               "#ifndef PS1_SCENE_SKY\n"
               "#define PS1_SCENE_SKY(...)\n"
               "#endif\n\n";

        out << "static const ps1_entity k_ps1_entities[] = {\n";
        for (size_t i = 0; i < data.entities.size(); ++i) {
            const auto& e = data.entities[i];
            float runtimeTilingU = e.textureTiling[0];
            float runtimeTilingV = e.textureTiling[1];
            float runtimeOffsetU = e.textureOffset[0];
            float runtimeOffsetV = e.textureOffset[1];
            /* Primitive Plane is generated at runtime rather than through
             * mesh_data.c. When its texture contains eight pre-baked repeats,
             * address that larger tile in baked-texture units so 100x remains
             * 100 authored repeats without overflowing one PS1 polygon's UVs. */
            if (e.meshKind == 2 && EntityUsesBakedRepeatTexture(data, e)) {
                runtimeTilingU /= kPs1BakedTextureRepeats;
                runtimeTilingV /= kPs1BakedTextureRepeats;
                runtimeOffsetU /= kPs1BakedTextureRepeats;
                runtimeOffsetV /= kPs1BakedTextureRepeats;
            }
            out << "    { " << e.id << "u, "
                << "\"" << e.name << "\", "
                << e.parentEntityIndex << ", "
                << "{" << ToFixed16(e.position[0]) << ", "
                << ToFixed16(e.position[1]) << ", "
                << ToFixed16(e.position[2]) << "}, "
                << "{" << ToFixed16(e.rotation[0]) << ", "
                << ToFixed16(e.rotation[1]) << ", "
                << ToFixed16(e.rotation[2]) << "}, "
                << "{" << ToFixed16(e.scale[0]) << ", "
                << ToFixed16(e.scale[1]) << ", "
                << ToFixed16(e.scale[2]) << "}, "
                << static_cast<int>(e.meshKind) << ", "
                << static_cast<int>(e.meshIndex) << "u, "
                << ToFixed16(e.meshSize) << ", "
                << static_cast<int>(e.color[0]) << ", "
                << static_cast<int>(e.color[1]) << ", "
                << static_cast<int>(e.color[2]) << ", "
                << static_cast<int>(e.textureIndex) << ", "
                << ToQ8(runtimeTilingU) << ", "
                << ToQ8(runtimeTilingV) << ", "
                << ToQ8(runtimeOffsetU) << ", "
                << ToQ8(runtimeOffsetV) << ", "
                << (e.meshEnabled ? 1 : 0) << ", "
                << static_cast<int>(e.renderPreset) << ", "
                << (e.prerenderOccluder ? 1 : 0) << ", "
                << (e.seamFill ? 1 : 0) << ", "
                << static_cast<int>(e.meshSubdivisionLevels) << ", "
                << e.vertexAnimFirstMeshIndex << "u, "
                << e.vertexAnimFrameCount << "u, "
                << static_cast<int>(e.vertexAnimFps) << ", "
                << "0u, 0, "
                << e.vertexIdleFirstMeshIndex << "u, "
                << e.vertexIdleFrameCount << "u, "
                << static_cast<int>(e.vertexIdleFps) << ", "
                << e.vertexWalkFirstMeshIndex << "u, "
                << e.vertexWalkFrameCount << "u, "
                << static_cast<int>(e.vertexWalkFps) << ", "
                << e.vertexAimFirstMeshIndex << "u, "
                << e.vertexAimFrameCount << "u, "
                << static_cast<int>(e.vertexAimFps) << ", "
                << e.vertexTriggerFirstMeshIndex << "u, "
                << e.vertexTriggerFrameCount << "u, "
                << static_cast<int>(e.vertexTriggerFps) << ", "
                << e.rigidAnimFirstFrame << "u, "
                << e.rigidAnimFrameCount << "u, "
                << static_cast<int>(e.rigidAnimFps) << ", "
                << "0u, 0u, 0, 0u, "
                << e.rigidIdleFirstFrame << "u, "
                << e.rigidIdleFrameCount << "u, "
                << static_cast<int>(e.rigidIdleFps) << ", "
                << e.rigidWalkFirstFrame << "u, "
                << e.rigidWalkFrameCount << "u, "
                << static_cast<int>(e.rigidWalkFps) << ", "
                << e.rigidAimFirstFrame << "u, "
                << e.rigidAimFrameCount << "u, "
                << static_cast<int>(e.rigidAimFps) << ", "
                << e.rigidTriggerFirstFrame << "u, "
                << e.rigidTriggerFrameCount << "u, "
                << static_cast<int>(e.rigidTriggerFps) << ", "
                << e.animatorTriggerParameterHash << "u, 0u, "
                << e.animatorTriggerExitDurationQ8 << "u, "
                << e.animatorTriggerTransitionDurationQ8 << "u, "
                << e.rigidRootEntityIndex << ", "
                << "0, 0, "
                << e.transformAnimFirstKey << "u, "
                << e.transformAnimKeyCount << "u, "
                << e.transformAnimLengthFrames << "u, "
                << e.transformAnimStartFrame << "u, "
                << static_cast<int>(e.transformAnimFps) << ", "
                << (e.transformAnimLoop ? 1 : 0) << ", "
                << (e.hasCamera ? 1 : 0) << ", "
                << (e.cameraPrimary ? 1 : 0) << ", "
                << ToFixed16(e.cameraFov) << ", "
                << ToFixed16(e.cameraNear) << ", "
                << ToFixed16(e.cameraFar) << ", "
                << static_cast<int>(e.cameraBackgroundTextureIndex) << ", "
                << e.colliderShape << ", "
                << "{" << ToFixed16(e.colliderCenter[0]) << ", "
                << ToFixed16(e.colliderCenter[1]) << ", "
                << ToFixed16(e.colliderCenter[2]) << "}, "
                << "{" << ToFixed16(e.colliderHalfExtents[0]) << ", "
                << ToFixed16(e.colliderHalfExtents[1]) << ", "
                << ToFixed16(e.colliderHalfExtents[2]) << "}, "
                << ToFixed16(e.colliderRadius) << ", "
                << ToFixed16(e.colliderCapsuleHeight) << ", "
                << (e.colliderIsTrigger ? 1 : 0) << ", "
                << (e.colliderConvex ? 1 : 0) << ", "
                << e.colliderMeshIndex << "u, "
                << static_cast<int>(e.audioClipIndex) << ", "
                << (e.audioEnabled ? 1 : 0) << ", "
                << (e.audioPlayOnAwake ? 1 : 0) << ", "
                << (e.audioLoop ? 1 : 0) << ", "
                << (e.audioMute ? 1 : 0) << ", "
                << std::clamp(static_cast<int>(std::lround(e.audioVolume * 255.0f)), 0, 255) << ", "
                << (e.cameraDistanceCullEnabled ? 1 : 0) << ", "
                << ToFixed16(e.cameraDistanceCullDistance) << ", "
                << (e.cameraDistanceCullMeshes ? 1 : 0) << ", "
                << (e.cameraDistanceCullSkinned ? 1 : 0) << ", "
                << (e.cameraFrustumCullEnabled ? 1 : 0) << ", "
                << ToFixed16(e.cameraFrustumCullMargin) << ", "
                << (e.cameraFrustumCullMeshes ? 1 : 0) << ", "
                << (e.cameraFrustumCullSkinned ? 1 : 0)
                << ", {" << e.animatorStateHashes[0] << "," << e.animatorStateHashes[1]
                << "," << e.animatorStateHashes[2] << "," << e.animatorStateHashes[3] << "}"
                << ", " << unsigned(e.animatorActionCondition) << ", " << ToFixed16(e.animatorActionThreshold)
                << ", " << (e.renderUnlit ? 1 : 0)
                << ", " << e.sourceEntityId << "u"
                << ", " << (e.active ? 0 : 1)
                << " PS1_ENTITY_DEPTH_BIAS(" << e.depthBiasOt << ")"
                << " },\n";
        }
        out << "};\n\n";

        out << "static const ps1_rigid_anim_frame k_ps1_rigid_anim_frames[] = {\n";
        for (const auto& f : data.rigidAnimFrames) {
            out << "    { { "
                << ToFixed16(f.position[0]) << ", "
                << ToFixed16(f.position[1]) << ", "
                << ToFixed16(f.position[2]) << " }, { "
                << "{ " << f.matrix[0][0] << ", " << f.matrix[0][1] << ", " << f.matrix[0][2] << " }, "
                << "{ " << f.matrix[1][0] << ", " << f.matrix[1][1] << ", " << f.matrix[1][2] << " }, "
                << "{ " << f.matrix[2][0] << ", " << f.matrix[2][1] << ", " << f.matrix[2][2] << " }"
                << " } },\n";
        }
        out << "};\n\n";

        out << "static const ps1_transform_anim_key k_ps1_transform_anim_keys[] = {\n";
        for (const auto& key : data.transformAnimKeys) {
            out << "    { " << key.frame << "u, { "
                << ToFixed16(key.position[0]) << ", "
                << ToFixed16(key.position[1]) << ", "
                << ToFixed16(key.position[2]) << " }, { "
                << ToFixed16(key.rotation[0]) << ", "
                << ToFixed16(key.rotation[1]) << ", "
                << ToFixed16(key.rotation[2]) << " }, { "
                << ToFixed16(key.scale[0]) << ", "
                << ToFixed16(key.scale[1]) << ", "
                << ToFixed16(key.scale[2]) << " } },\n";
        }
        out << "};\n\n";

        std::unordered_map<std::string, int> classToModule;
        for (size_t i = 0; i < data.moduleClassNames.size(); ++i)
            classToModule[data.moduleClassNames[i]] = static_cast<int>(i);

        std::vector<std::pair<size_t, const Ps1ExportedScript*>> bindings;
        for (size_t ei = 0; ei < data.entities.size(); ++ei) {
            const auto& e = data.entities[ei];
            for (const auto& script : e.scripts) {
                if (script.className.empty()) continue;
                if (classToModule.find(script.className) == classToModule.end()) continue;
                bindings.emplace_back(ei, &script);
            }
        }
        for (size_t bindingIndex = 0; bindingIndex < bindings.size(); ++bindingIndex) {
            const Ps1ExportedScript& script = *bindings[bindingIndex].second;
            const bool hasAssets = std::any_of(script.assetFieldPaths.begin(),
                script.assetFieldPaths.end(),
                [](const std::string& path) { return !path.empty(); });
            if (!hasAssets) continue;
            out << "static const char* const k_ps1_binding_assets_"
                << bindingIndex << "[] = { ";
            for (size_t fi = 0; fi < script.assetFieldPaths.size(); ++fi) {
                if (fi) out << ", ";
                out << json(script.assetFieldPaths[fi]).dump();
            }
            if (script.assetFieldPaths.empty()) out << "0";
            out << " };\n";
        }
        out << "static const ps1_script_binding k_ps1_bindings[] = {\n";
        for (size_t bindingIndex = 0; bindingIndex < bindings.size(); ++bindingIndex) {
            const auto [ei, scriptPtr] = bindings[bindingIndex];
            const Ps1ExportedScript& script = *scriptPtr;
            auto it = classToModule.find(script.className);
            out << "    { " << ei << "u, " << it->second << "u, "
                << static_cast<int>(script.fieldValuesQ16.size()) << "u, { ";
            for (size_t fi = 0; fi < script.fieldValuesQ16.size(); ++fi) {
                out << script.fieldValuesQ16[fi];
                if (fi + 1 < script.fieldValuesQ16.size()) out << ", ";
            }
            const bool hasAssets = std::any_of(script.assetFieldPaths.begin(),
                script.assetFieldPaths.end(),
                [](const std::string& path) { return !path.empty(); });
            out << " }, " << (hasAssets
                ? "k_ps1_binding_assets_" + std::to_string(bindingIndex)
                : std::string("0")) << " },\n";
        }
        out << "};\n\n";

        out << "static const ps1_prefab_entry k_ps1_prefabs[] = {\n";
        for (const auto& prefab : data.prefabs) {
            out << "    { \"" << EscapeCString(prefab.path) << "\", "
                << static_cast<unsigned>(prefab.rootIndices.size()) << "u, { ";
            for (size_t i = 0; i < prefab.rootIndices.size(); ++i) {
                out << prefab.rootIndices[i] << "u";
                if (i + 1 < prefab.rootIndices.size()) out << ", ";
            }
            out << " } },\n";
        }
        if (data.prefabs.empty())
            out << "    { 0, 0u, { 0 } },\n";
        out << "};\n\n";

        out << "static const char k_ps1_ui_text[] = \""
            << EscapeCString(data.uiTextBlob) << "\";\n\n";

        out << "static const ps1_ui_element k_ps1_ui_elements[] = {\n";
        for (const auto& ui : data.uiElements) {
            out << "    { "
                << static_cast<int>(ui.kind) << ", "
                << ui.x << ", " << ui.y << ", " << ui.w << ", " << ui.h << ", "
                << static_cast<int>(ui.color[0]) << ", "
                << static_cast<int>(ui.color[1]) << ", "
                << static_cast<int>(ui.color[2]) << ", "
                << static_cast<int>(ui.color[3]) << ", "
                << static_cast<int>(ui.textureIndex) << ", "
                << static_cast<int>(ui.preserveAspect) << ", "
                << static_cast<int>(ui.alignment) << ", "
                << static_cast<int>(ui.fontSize) << ", "
                << ui.textOffset << "u, "
                << ui.textLength << "u, { "
                << static_cast<int>(ui.spectrumBackground[0]) << ", "
                << static_cast<int>(ui.spectrumBackground[1]) << ", "
                << static_cast<int>(ui.spectrumBackground[2]) << ", "
                << static_cast<int>(ui.spectrumBackground[3]) << " }, "
                << static_cast<int>(ui.spectrumBars) << ", "
                << static_cast<int>(ui.spectrumGap) << ", "
                << ui.spectrumSensitivityQ8 << "u, "
                << ui.rotationDegrees << ", " << ui.entityId << "u, "
                << (ui.visible ? 1 : 0) << " },\n";
        }
        out << "};\n\n";

        out << "static const ps1_ui_glyph k_ps1_ui_glyphs[] = {\n";
        for (const auto& glyph : data.uiGlyphs) {
            out << "    { 0x" << std::hex << glyph.codepoint << std::dec << "u, "
                << static_cast<int>(glyph.width) << ", "
                << static_cast<int>(glyph.height) << ", "
                << static_cast<int>(glyph.advance) << ", "
                << glyph.rowOffset << "u },\n";
        }
        out << "};\n\n";

        out << "static const uint16_t k_ps1_ui_glyph_rows[] = {\n";
        for (size_t i = 0; i < data.uiGlyphRows.size(); ++i) {
            if (i % 8 == 0)
                out << "    ";
            out << "0x" << std::hex << data.uiGlyphRows[i] << std::dec;
            if (i + 1 < data.uiGlyphRows.size())
                out << ", ";
            if (i % 8 == 7 || i + 1 == data.uiGlyphRows.size())
                out << "\n";
        }
        out << "};\n\n";

        // TTF/OTF fonts. Separate tables keep older scene.h layouts valid.
        out << "#ifdef PS1_UI_FONTS\n";
        {
            size_t glyphTotal = 0;
            out << "const ps1_ui_font g_ps1_ui_fonts[] = {\n";
            for (const auto& f : data.uiFonts) {
                out << "    { " << glyphTotal << "u, " << f.font.glyphs.size() << "u, "
                    << f.font.size << ", " << f.font.ascent << ", " << f.font.lineHeight << ", "
                    << f.font.MissingAdvance() << ", " << (f.font.smooth ? 1 : 0) << " },\n";
                glyphTotal += f.font.glyphs.size();
            }
            if (data.uiFonts.empty())
                out << "    { 0u, 0u, 0, 0, 0, 0, 0 },\n";
            out << "};\nconst unsigned int g_ps1_ui_font_count = " << data.uiFonts.size() << "u;\n";
            out << "const ps1_ui_font_glyph g_ps1_ui_font_glyphs[] = {\n";
            for (const auto& f : data.uiFonts) {
                for (const BakedGlyph& g : f.font.glyphs) {
                    const int texture = g.page < f.pageTextureIndices.size() ? f.pageTextureIndices[g.page] : 0;
                    out << "    { 0x" << std::hex << g.codepoint << std::dec << "u, " << texture << ", "
                        << int(g.x) << ", " << int(g.y) << ", " << int(g.w) << ", " << int(g.h) << ", "
                        << int(g.xoff) << ", " << int(g.yoff) << ", " << int(g.advance) << " },\n";
                }
            }
            if (glyphTotal == 0)
                out << "    { 0u, 0, 0, 0, 0, 0, 0, 0, 0 },\n";
            out << "};\n";
            out << "const uint8_t g_ps1_ui_element_fonts[] = {";
            for (size_t i = 0; i < data.uiElements.size(); ++i)
                out << (i % 32 == 0 ? "\n    " : " ") << int(data.uiElements[i].fontIndex) << ",";
            if (data.uiElements.empty())
                out << " 0";
            out << "\n};\n";
        }
        out << "#endif\n\n";

        out << "static const ps1_ui_button_rect k_ps1_ui_button_rects[] = {\n";
        for (const auto& rect : data.uiButtonRects) {
            out << "    { " << rect.x << ", " << rect.y << ", "
                << rect.w << ", " << rect.h << ", " << rect.actionOffset << "u, "
                << static_cast<int>(rect.actionCount) << ", "
                << static_cast<int>(rect.interactable) << ", " << rect.sourceEntityId << "u },\n";
        }
        out << "};\n\n";

        out << "static const ps1_ui_button_action k_ps1_ui_button_actions[] = {\n";
        for (const auto& action : data.uiButtonActions) {
            out << "    { " << action.targetEntityIndex << "u, "
                << static_cast<int>(action.moduleIndex) << "u, \""
                << EscapeCString(action.methodName) << "\" },\n";
        }
        out << "};\n\n";

        out << "static const ps1_ui_button_group k_ps1_ui_button_groups[] = {\n";
        for (const auto& group : data.uiButtonGroups) {
            out << "    { "
                << static_cast<int>(group.selectedIndex) << ", "
                << static_cast<int>(group.wrapNavigation) << ", "
                << static_cast<int>(group.gamepadNavigation) << ", "
                << static_cast<int>(group.gamepadConfirm) << ", "
                << static_cast<int>(group.confirmButton) << ", "
                << group.buttonRectOffset << "u, "
                << static_cast<int>(group.buttonCount) << ", "
                << group.cursorOffsetX << ", "
                << group.cursorOffsetY << ", "
                << group.cursorW << ", "
                << group.cursorH << ", "
                << static_cast<int>(group.cursorTextureIndex) << ", "
                << group.cursorUiOffset << "u, " << group.navigationAudioSourceIndex << "u, "
                << group.confirmAudioSourceIndex << "u },\n";
        }
        out << "};\n\n";

        out << "static const ps1_scene_light k_ps1_scene_lights[] = {\n";
        for (const auto& light : data.lights) {
            out << "    { " << light.entityIndex << ", " << static_cast<int>(light.type) << ", { "
                << ToFixed16(light.position[0]) << ", " << ToFixed16(light.position[1]) << ", "
                << ToFixed16(light.position[2]) << " }, { " << light.direction[0] << ", "
                << light.direction[1] << ", " << light.direction[2] << " }, { "
                << light.colorQ12[0] << ", " << light.colorQ12[1] << ", " << light.colorQ12[2]
                << " }, " << ToFixed16(light.range) << ", " << light.cosOuter << ", "
                << light.cosInner << " },\n";
        }
        out << "};\n\n";

        if (Ps1::NeedsColorGrading(data.colorGrading)) {
            out << "/* Final-frame exposure, contrast, saturation and filter. */\n"
                   "static const uint16_t k_ps1_color_grading_lut[32768] = {\n";
            for (uint32_t color = 0; color < 32768; ++color) {
                if (color % 16 == 0) out << "    ";
                out << Ps1::GradeRgb555(static_cast<uint16_t>(color), data.colorGrading) << "u,";
                out << (color % 16 == 15 ? "\n" : " ");
            }
            out << "};\n\n";
        }
        out << "const ps1_scene g_ps1_scene = {\n"
               "    k_ps1_entities,\n"
               "    " << data.entities.size() << "u,\n"
               "    " << data.cameraEntityIndex << ",\n"
               "    k_ps1_bindings,\n"
               "    " << data.bindingCount << "u,\n"
               "    { "
            << (data.hasLight ? 1 : 0) << ", "
            << data.lightDirXYZ12_4[0] << ", " << data.lightDirXYZ12_4[1] << ", " << data.lightDirXYZ12_4[2] << ", "
            << static_cast<int>(data.lightColor[0]) << ", "
            << static_cast<int>(data.lightColor[1]) << ", "
            << static_cast<int>(data.lightColor[2]) << ", "
            << static_cast<int>(data.ambientColor[0]) << ", "
            << static_cast<int>(data.ambientColor[1]) << ", "
            << static_cast<int>(data.ambientColor[2])
            << " },\n"
               "    " << (data.fogEnabled ? 1 : 0) << ", "
            << static_cast<int>(data.fogColor[0]) << ", "
            << static_cast<int>(data.fogColor[1]) << ", "
            << static_cast<int>(data.fogColor[2]) << ",\n"
               "    " << ToFixed16(data.fogStart) << ", "
            << ToFixed16(data.fogEnd) << ",\n"
               "    g_ps1_meshes,\n"
               "    " << data.meshPaths.size() << "u,\n"
               "    k_ps1_rigid_anim_frames,\n"
               "    " << data.rigidAnimFrames.size() << "u,\n"
               "    k_ps1_transform_anim_keys,\n"
               "    " << data.transformAnimKeys.size() << "u,\n"
               "    k_ps1_ui_elements,\n"
               "    " << data.uiElements.size() << "u,\n"
               "    k_ps1_ui_text,\n"
               "    " << data.uiTextBlob.size() << "u,\n"
               "    k_ps1_ui_glyphs,\n"
               "    " << data.uiGlyphs.size() << "u,\n"
               "    k_ps1_ui_glyph_rows,\n"
               "    " << data.uiGlyphRows.size() << "u,\n"
               "    k_ps1_ui_button_groups,\n"
               "    " << data.uiButtonGroups.size() << "u,\n"
               "    k_ps1_ui_button_rects,\n"
               "    " << data.uiButtonRects.size() << "u,\n"
               "    k_ps1_ui_button_actions,\n"
               "    " << data.uiButtonActions.size() << "u,\n"
               "    " << static_cast<int>(data.backgroundTextureIndex) << "u,\n"
               "    k_ps1_scene_lights,\n"
               "    " << data.lights.size() << "u,\n"
               "    k_ps1_prefabs,\n"
               "    " << data.prefabs.size() << "u,\n"
               "    " << (Ps1::NeedsColorGrading(data.colorGrading) ? "k_ps1_color_grading_lut" : "0") << "\n"
               "    PS1_SCENE_SKY(" << (data.skyEnabled ? 1 : 0) << ", "
            << int(data.skyTop[0]) << ", " << int(data.skyTop[1]) << ", " << int(data.skyTop[2]) << ", "
            << int(data.skyHorizon[0]) << ", " << int(data.skyHorizon[1]) << ", " << int(data.skyHorizon[2]) << ", "
            << int(data.skyGround[0]) << ", " << int(data.skyGround[1]) << ", " << int(data.skyGround[2]) << ")\n"
               "};\n";
        return out.good();
    } catch (const std::exception& ex) {
        outError = ex.what();
        return false;
    }
}

// Unit normals must keep the same length as the editor's normalized normals.
static constexpr int kNorm12_4One = 4096;

static int16_t float_to_norm12_4(float v) {
    const float c = std::clamp(v, -1.0f, 1.0f);
    const int iv = static_cast<int>(std::round(c * static_cast<float>(kNorm12_4One)));
    return static_cast<int16_t>(std::clamp(iv, -kNorm12_4One, kNorm12_4One));
}

static void NormalizeNormals(std::vector<Vertex>& verts) {
    for (auto& v : verts) {
        const float len = std::sqrt(v.normal.x * v.normal.x + v.normal.y * v.normal.y + v.normal.z * v.normal.z);
        if (!(len > 1e-6f))
            v.normal = glm::vec3(0.0f, 1.0f, 0.0f);
        else
            v.normal /= len;
    }
}

static void ComputeTriNormal(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, glm::vec3& out) {
    const glm::vec3 ab = b - a;
    const glm::vec3 ac = c - a;
    out = glm::normalize(glm::cross(ab, ac));
    if (!std::isfinite(out.x) || !std::isfinite(out.y) || !std::isfinite(out.z))
        out = glm::vec3(0.0f, 1.0f, 0.0f);
}

/// Max |component| from origin (legacy; prefer bbox half for export scale).
static float MeshLocalHalfExtent(const std::vector<Vertex>& verts) {
    float half = 0.0f;
    for (const auto& v : verts) {
        half = std::max(half, std::abs(v.position.x));
        half = std::max(half, std::abs(v.position.y));
        half = std::max(half, std::abs(v.position.z));
    }
    return half;
}

/// Longest axis of the mesh AABB / 2 (matches cube template sizing).
static float MeshBBoxHalfExtent(const std::vector<Vertex>& verts) {
    if (verts.empty())
        return 0.0f;
    glm::vec3 bmin = verts[0].position;
    glm::vec3 bmax = verts[0].position;
    for (const auto& v : verts) {
        bmin = glm::min(bmin, v.position);
        bmax = glm::max(bmax, v.position);
    }
    const glm::vec3 ext = bmax - bmin;
    return 0.5f * std::max({ ext.x, ext.y, ext.z });
}

static uint64_t PackQ(int xi, int yi, int zi) {
    auto pack21 = [](int v) -> uint64_t {
        const uint64_t u = static_cast<uint64_t>(static_cast<uint32_t>(v) & 0x1FFFFFu);
        return u;
    };
    return (pack21(xi) << 42) | (pack21(yi) << 21) | pack21(zi);
}

struct PosUvWeldKey {
    uint64_t pos = 0;
    uint64_t uv = 0;
    uint32_t color = 0;
    bool operator==(const PosUvWeldKey& o) const {
        return pos == o.pos && uv == o.uv && color == o.color;
    }
};

struct PosUvWeldKeyHash {
    size_t operator()(const PosUvWeldKey& k) const {
        return std::hash<uint64_t>()(k.pos) ^
               (std::hash<uint64_t>()(k.uv) << 1) ^
               (std::hash<uint32_t>()(k.color) << 2);
    }
};

/// FBX import keeps 3 unique verts per triangle; weld before decimation/export.
/// When `separateUvSeams` is true, only merge verts with the same position AND UV.
static void WeldMeshVerts(std::vector<Vertex>& verts, std::vector<uint32_t>& indices,
                          float eps = 1e-5f, bool separateUvSeams = true,
                          bool separateColors = true) {
    if (verts.empty() || indices.empty() || !(eps > 0.0f))
        return;

    const float inv = 1.0f / eps;
    std::unordered_map<PosUvWeldKey, uint32_t, PosUvWeldKeyHash> keyToIndex;
    keyToIndex.reserve(std::min<size_t>(verts.size(), 16384u));

    std::vector<Vertex> welded;
    welded.reserve(verts.size() / 3);
    std::vector<uint32_t> newIndices;
    newIndices.reserve(indices.size());

    auto makeKey = [&](const Vertex& v) -> PosUvWeldKey {
        PosUvWeldKey k;
        const int xi = static_cast<int>(std::lround(v.position.x * inv));
        const int yi = static_cast<int>(std::lround(v.position.y * inv));
        const int zi = static_cast<int>(std::lround(v.position.z * inv));
        k.pos = PackQ(xi, yi, zi);
        if (separateUvSeams) {
            /* Preserve the authored UV itself, not only its fractional part.
             * ProModeler uses planar UVs in world-sized units; vertices at
             * UV 0 and UV 1 address the same texel after wrapping but are on
             * opposite sides of a repeat boundary. Welding them here turns
             * checker faces into long stripes before repeat splitting. */
            const int32_t ui = static_cast<int32_t>(
                std::lround(static_cast<double>(v.uv.x) * 4096.0));
            const int32_t vi = static_cast<int32_t>(
                std::lround(static_cast<double>(v.uv.y) * 4096.0));
            k.uv = (static_cast<uint64_t>(static_cast<uint32_t>(ui)) << 32u) |
                   static_cast<uint32_t>(vi);
        }
        if (separateColors)
            k.color = ColorToPackedFromVec4(v.color);
        return k;
    };

    auto weldIndex = [&](uint32_t oldIdx) -> uint32_t {
        if (oldIdx >= verts.size())
            return UINT32_MAX;
        const PosUvWeldKey k = makeKey(verts[oldIdx]);
        auto it = keyToIndex.find(k);
        if (it != keyToIndex.end())
            return it->second;
        const uint32_t ni = static_cast<uint32_t>(welded.size());
        keyToIndex.emplace(k, ni);
        welded.push_back(verts[oldIdx]);
        return ni;
    };

    for (uint32_t oldIdx : indices) {
        const uint32_t ni = weldIndex(oldIdx);
        if (ni != UINT32_MAX)
            newIndices.push_back(ni);
    }

    verts = std::move(welded);
    indices = std::move(newIndices);
}

/// Sit mesh on local y=0 (bottom-center pivot). Avoids floor plane eating the base in OT.
static void AlignMeshBottom(std::vector<Vertex>& verts) {
    if (verts.empty())
        return;
    float minY = verts[0].position.y;
    for (const auto& v : verts)
        minY = std::min(minY, v.position.y);
    for (auto& v : verts)
        v.position.y -= minY;
}

/// Restore AABB size after decimation (stride can shrink the bbox).
static void RefitMeshHalfExtent(std::vector<Vertex>& verts, float targetHalf) {
    if (targetHalf < 1e-6f || verts.empty())
        return;
    const float current = MeshBBoxHalfExtent(verts);
    if (current < 1e-6f)
        return;
    const float s = targetHalf / current;
    if (std::abs(s - 1.0f) < 1e-5f)
        return;
    for (auto& v : verts)
        v.position *= s;
}

struct SimplifiedMesh {
    std::vector<Vertex> verts;
    std::vector<uint32_t> indices; // tri list
};

/* Put compatible triangle pairs next to each other so the PS1 runtime can
 * submit them as one native quad. Subdivision emits small triangles in scan
 * order, where the matching neighbour is often several entries away; merely
 * checking consecutive triangles therefore leaves much of the GPU/packet
 * saving unused. This changes submission order only, never geometry. */
static size_t ReorderTrianglesForPs1Quads(SimplifiedMesh& mesh) {
    const size_t triangleCount = mesh.indices.size() / 3u;
    if (triangleCount < 2u)
        return 0;

    auto triangleNormal = [&](size_t triangle) {
        glm::vec3 normal;
        const size_t base = triangle * 3u;
        ComputeTriNormal(mesh.verts[mesh.indices[base + 0u]].position,
                         mesh.verts[mesh.indices[base + 1u]].position,
                         mesh.verts[mesh.indices[base + 2u]].position,
                         normal);
        return normal;
    };
    auto triangleColor = [&](size_t triangle) {
        const size_t base = triangle * 3u;
        return (mesh.verts[mesh.indices[base + 0u]].color +
                mesh.verts[mesh.indices[base + 1u]].color +
                mesh.verts[mesh.indices[base + 2u]].color) / 3.0f;
    };
    auto compatiblePair = [&](size_t aTriangle, size_t bTriangle,
                              uint32_t outQuad[4]) {
        const size_t aBase = aTriangle * 3u;
        const size_t bBase = bTriangle * 3u;
        const uint32_t a[3] = {
            mesh.indices[aBase + 0u], mesh.indices[aBase + 1u],
            mesh.indices[aBase + 2u]
        };
        const uint32_t b[3] = {
            mesh.indices[bBase + 0u], mesh.indices[bBase + 1u],
            mesh.indices[bBase + 2u]
        };
        const glm::vec3 an = triangleNormal(aTriangle);
        const glm::vec3 bn = triangleNormal(bTriangle);
        const glm::vec4 ac = triangleColor(aTriangle);
        const glm::vec4 bc = triangleColor(bTriangle);
        int ae;
        int be;

        if (float_to_norm12_4(an.x) != float_to_norm12_4(bn.x) ||
            float_to_norm12_4(an.y) != float_to_norm12_4(bn.y) ||
            float_to_norm12_4(an.z) != float_to_norm12_4(bn.z) ||
            ToByte01(ac.r) != ToByte01(bc.r) ||
            ToByte01(ac.g) != ToByte01(bc.g) ||
            ToByte01(ac.b) != ToByte01(bc.b) ||
            ToByte01(ac.a) != ToByte01(bc.a))
            return false;

        for (ae = 0; ae < 3; ++ae) {
            const uint32_t edge0 = a[ae];
            const uint32_t edge1 = a[(ae + 1) % 3];
            for (be = 0; be < 3; ++be) {
                uint32_t quad[4];
                glm::vec2 uvError;
                if (b[be] != edge1 || b[(be + 1) % 3] != edge0)
                    continue;
                quad[0] = a[(ae + 2) % 3];
                quad[1] = edge0;
                quad[2] = edge1;
                quad[3] = b[(be + 2) % 3];
                if (quad[0] == quad[3])
                    continue;
                uvError = mesh.verts[quad[0]].uv + mesh.verts[quad[3]].uv -
                          mesh.verts[quad[1]].uv - mesh.verts[quad[2]].uv;
                /* Runtime performs the final check after 8-bit UV
                 * quantisation. This generous source-space gate only rejects
                 * clearly non-rectangular UV pairs. */
                if (std::abs(uvError.x) > 0.04f ||
                    std::abs(uvError.y) > 0.04f)
                    continue;
                outQuad[0] = quad[0];
                outQuad[1] = quad[1];
                outQuad[2] = quad[2];
                outQuad[3] = quad[3];
                return true;
            }
        }
        return false;
    };

    std::vector<uint8_t> used(triangleCount, 0u);
    std::vector<uint32_t> reordered;
    size_t pairCount = 0;
    reordered.reserve(mesh.indices.size());
    for (size_t ti = 0; ti < triangleCount; ++ti) {
        size_t partner = triangleCount;
        uint32_t pairQuad[4] = {};
        if (used[ti])
            continue;
        for (size_t tj = ti + 1u; tj < triangleCount; ++tj) {
            if (!used[tj] && compatiblePair(ti, tj, pairQuad)) {
                partner = tj;
                break;
            }
        }
        used[ti] = 1u;
        if (partner < triangleCount) {
            /* Canonical cyclic winding lets runtime recover q0..q3 from the
             * two faces without storing a 32 KiB quad-index side table. */
            reordered.push_back(pairQuad[0]);
            reordered.push_back(pairQuad[1]);
            reordered.push_back(pairQuad[2]);
            reordered.push_back(pairQuad[2]);
            reordered.push_back(pairQuad[1]);
            reordered.push_back(pairQuad[3]);
            used[partner] = 1u;
            ++pairCount;
        } else {
            for (int corner = 0; corner < 3; ++corner)
                reordered.push_back(mesh.indices[ti * 3u + corner]);
        }
    }
    mesh.indices = std::move(reordered);
    return pairCount;
}

static Vertex InterpolateUvClipVertex(const Vertex& a, const Vertex& b, float t) {
    Vertex out{};
    t = std::clamp(t, 0.0f, 1.0f);
    out.position = glm::mix(a.position, b.position, t);
    out.normal = glm::mix(a.normal, b.normal, t);
    out.uv = glm::mix(a.uv, b.uv, t);
    out.color = glm::mix(a.color, b.color, t);
    return out;
}

static std::vector<Vertex> ClipUvPolygon(const std::vector<Vertex>& input,
                                         int axis, float boundary,
                                         bool keepGreater) {
    std::vector<Vertex> output;
    if (input.empty())
        return output;
    output.reserve(input.size() + 1u);
    auto coordinate = [axis](const Vertex& vertex) {
        return axis == 0 ? vertex.uv.x : vertex.uv.y;
    };
    auto inside = [&](const Vertex& vertex) {
        const float value = coordinate(vertex);
        return keepGreater ? value >= boundary - 1e-5f
                           : value <= boundary + 1e-5f;
    };
    Vertex previous = input.back();
    bool previousInside = inside(previous);
    for (const Vertex& current : input) {
        const bool currentInside = inside(current);
        if (currentInside != previousInside) {
            const float a = coordinate(previous);
            const float b = coordinate(current);
            const float denominator = b - a;
            const float t = std::abs(denominator) > 1e-8f
                ? (boundary - a) / denominator : 0.0f;
            output.push_back(InterpolateUvClipVertex(previous, current, t));
        }
        if (currentInside)
            output.push_back(current);
        previous = current;
        previousInside = currentInside;
    }
    return output;
}

// PS1 polygon UVs are 8-bit and cannot wrap inside a triangle like desktop
// GL_REPEAT. Split ProModeler faces at every integer UV boundary, then each
// emitted triangle occupies one texture repeat without stretching across it.
static bool SplitProModelerUvRepeats(SimplifiedMesh& mesh,
                                     const float tiling[2],
                                     const float offset[2],
                                     size_t maxTriangles,
                                     size_t maxVertices) {
    SimplifiedMesh tiled;
    tiled.verts.reserve(mesh.verts.size());
    tiled.indices.reserve(std::min(maxTriangles * 3u, mesh.indices.size() * 4u));

    for (size_t triangle = 0; triangle + 2u < mesh.indices.size(); triangle += 3u) {
        Vertex source[3];
        for (int corner = 0; corner < 3; ++corner) {
            const uint32_t index = mesh.indices[triangle + static_cast<size_t>(corner)];
            if (index >= mesh.verts.size())
                return false;
            source[corner] = mesh.verts[index];
            source[corner].uv.x = source[corner].uv.x * tiling[0] + offset[0];
            source[corner].uv.y = source[corner].uv.y * tiling[1] + offset[1];
        }
        const float minU = std::min({ source[0].uv.x, source[1].uv.x, source[2].uv.x });
        const float maxU = std::max({ source[0].uv.x, source[1].uv.x, source[2].uv.x });
        const float minV = std::min({ source[0].uv.y, source[1].uv.y, source[2].uv.y });
        const float maxV = std::max({ source[0].uv.y, source[1].uv.y, source[2].uv.y });
        const int firstU = static_cast<int>(std::floor(minU));
        const int lastU = static_cast<int>(std::floor(maxU - 1e-5f));
        const int firstV = static_cast<int>(std::floor(minV));
        const int lastV = static_cast<int>(std::floor(maxV - 1e-5f));
        if (lastU - firstU > 31 || lastV - firstV > 31)
            return false;

        for (int cellV = firstV; cellV <= std::max(firstV, lastV); ++cellV) {
            for (int cellU = firstU; cellU <= std::max(firstU, lastU); ++cellU) {
                std::vector<Vertex> polygon{ source[0], source[1], source[2] };
                polygon = ClipUvPolygon(polygon, 0, static_cast<float>(cellU), true);
                polygon = ClipUvPolygon(polygon, 0, static_cast<float>(cellU + 1), false);
                polygon = ClipUvPolygon(polygon, 1, static_cast<float>(cellV), true);
                polygon = ClipUvPolygon(polygon, 1, static_cast<float>(cellV + 1), false);
                if (polygon.size() < 3u)
                    continue;
                const size_t addedTriangles = polygon.size() - 2u;
                if (tiled.indices.size() / 3u + addedTriangles > maxTriangles)
                    return false;
                const uint32_t base = static_cast<uint32_t>(tiled.verts.size());
                for (Vertex& vertex : polygon) {
                    vertex.uv.x -= static_cast<float>(cellU);
                    vertex.uv.y -= static_cast<float>(cellV);
                    vertex.uv.x = std::clamp(vertex.uv.x, 0.0f, 1.0f);
                    vertex.uv.y = std::clamp(vertex.uv.y, 0.0f, 1.0f);
                    if (vertex.uv.x > 0.99999f) vertex.uv.x = 0.999999f;
                    if (vertex.uv.y > 0.99999f) vertex.uv.y = 0.999999f;
                    tiled.verts.push_back(vertex);
                }
                for (uint32_t fan = 1; fan + 1u < polygon.size(); ++fan) {
                    tiled.indices.push_back(base);
                    tiled.indices.push_back(base + fan);
                    tiled.indices.push_back(base + fan + 1u);
                }
            }
        }
    }
    if (tiled.indices.empty())
        return false;
    /* Clipping emits a private polygon vertex list per source triangle, so
     * checking that temporary count rejects otherwise compact meshes and
     * falls back to UV wrapping across 63->0. Weld first, preserving UV seams,
     * then apply the actual exported-vertex budget. */
    WeldMeshVerts(tiled.verts, tiled.indices, 1e-5f, true, true);
    if (tiled.verts.size() > maxVertices ||
        tiled.indices.size() / 3u > maxTriangles)
        return false;
    mesh = std::move(tiled);
    return true;
}

struct ClusterAccum {
    glm::vec3 posSum{ 0.0f };
    glm::vec3 nrmSum{ 0.0f };
    glm::vec2 uvSum{ 0.0f };
    glm::vec4 colorSum{ 0.0f };
    int count = 0;
};

static float TriangleArea(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
    return glm::length(glm::cross(b - a, c - a)) * 0.5f;
}

static void CompactMeshVertices(SimplifiedMesh& mesh) {
    if (mesh.indices.empty())
        return;

    std::vector<uint32_t> remap(mesh.verts.size(), UINT32_MAX);
    std::vector<Vertex> compact;
    compact.reserve(mesh.verts.size());

    auto mapIndex = [&](uint32_t oldIdx) -> uint32_t {
        if (oldIdx >= mesh.verts.size())
            return UINT32_MAX;
        uint32_t& slot = remap[oldIdx];
        if (slot == UINT32_MAX) {
            slot = static_cast<uint32_t>(compact.size());
            compact.push_back(mesh.verts[oldIdx]);
        }
        return slot;
    };

    size_t write = 0;
    for (size_t i = 0; i < mesh.indices.size(); ++i) {
        const uint32_t ni = mapIndex(mesh.indices[i]);
        if (ni == UINT32_MAX)
            continue;
        mesh.indices[write++] = ni;
    }
    mesh.indices.resize(write);
    mesh.verts = std::move(compact);
}

static void CullDegenerateTriangles(SimplifiedMesh& mesh) {
    if (mesh.indices.size() < 3)
        return;

    std::vector<uint32_t> kept;
    kept.reserve(mesh.indices.size());
    for (size_t ti = 0; ti + 2 < mesh.indices.size(); ti += 3) {
        const uint32_t i0 = mesh.indices[ti + 0];
        const uint32_t i1 = mesh.indices[ti + 1];
        const uint32_t i2 = mesh.indices[ti + 2];
        if (i0 >= mesh.verts.size() || i1 >= mesh.verts.size() || i2 >= mesh.verts.size())
            continue;
        if (i0 == i1 || i1 == i2 || i0 == i2)
            continue;
        const glm::vec3& a = mesh.verts[i0].position;
        const glm::vec3& b = mesh.verts[i1].position;
        const glm::vec3& c = mesh.verts[i2].position;
        if (a == b || b == c || a == c)
            continue;
        const glm::vec3 ab = b - a;
        const glm::vec3 ac = c - a;
        if (glm::length(glm::cross(ab, ac)) < 1e-10f)
            continue;
        kept.push_back(i0);
        kept.push_back(i1);
        kept.push_back(i2);
    }
    mesh.indices = std::move(kept);
    CompactMeshVertices(mesh);
}

/// Keep the largest triangles by area (solid coverage on curved surfaces).
static SimplifiedMesh TopAreaDecimateTriangles(const std::vector<Vertex>& inVerts,
                                               const std::vector<uint32_t>& inIndices,
                                               size_t maxTris) {
    SimplifiedMesh out;
    const size_t triCount = inIndices.size() / 3;
    if (triCount == 0)
        return out;
    if (triCount <= maxTris) {
        out.verts = inVerts;
        out.indices = inIndices;
        return out;
    }

    std::vector<std::pair<float, size_t>> ranked;
    ranked.reserve(triCount);
    for (size_t ti = 0; ti < triCount; ++ti) {
        const uint32_t i0 = inIndices[ti * 3 + 0];
        const uint32_t i1 = inIndices[ti * 3 + 1];
        const uint32_t i2 = inIndices[ti * 3 + 2];
        if (i0 >= inVerts.size() || i1 >= inVerts.size() || i2 >= inVerts.size())
            continue;
        const float area = TriangleArea(inVerts[i0].position, inVerts[i1].position, inVerts[i2].position);
        if (area > 1e-12f)
            ranked.emplace_back(area, ti);
    }
    std::sort(ranked.begin(), ranked.end(),
              [](const auto& a, const auto& b) { return a.first > b.first; });
    const size_t keep = std::min(maxTris, ranked.size());

    out.verts = inVerts;
    out.indices.reserve(keep * 3);
    for (size_t i = 0; i < keep; ++i) {
        const size_t ti = ranked[i].second;
        out.indices.push_back(inIndices[ti * 3 + 0]);
        out.indices.push_back(inIndices[ti * 3 + 1]);
        out.indices.push_back(inIndices[ti * 3 + 2]);
    }
    return out;
}

/// Keep the largest triangle per spatial cell so decimation covers the whole mesh.
/// Does NOT compact vertices — indices keep welded connectivity.
static SimplifiedMesh SpatialDecimateTriangles(const std::vector<Vertex>& inVerts,
                                               const std::vector<uint32_t>& inIndices,
                                               size_t maxTris) {
    SimplifiedMesh out;
    const size_t triCount = inIndices.size() / 3;
    if (triCount == 0)
        return out;
    if (triCount <= maxTris) {
        out.verts = inVerts;
        out.indices = inIndices;
        return out;
    }

    glm::vec3 bmin = inVerts[inIndices[0]].position;
    glm::vec3 bmax = bmin;
    for (uint32_t idx : inIndices) {
        if (idx >= inVerts.size())
            continue;
        bmin = glm::min(bmin, inVerts[idx].position);
        bmax = glm::max(bmax, inVerts[idx].position);
    }
    const glm::vec3 ext = glm::max(bmax - bmin, glm::vec3(1e-6f));
    const int grid = 28;

    struct TriPick {
        size_t ti;
        float area;
    };
    std::unordered_map<uint64_t, TriPick> bestPerCell;
    bestPerCell.reserve(maxTris * 2);

    std::vector<float> triArea(triCount, 0.0f);
    std::vector<std::pair<float, size_t>> ranked;
    ranked.reserve(triCount);

    for (size_t ti = 0; ti < triCount; ++ti) {
        const uint32_t i0 = inIndices[ti * 3 + 0];
        const uint32_t i1 = inIndices[ti * 3 + 1];
        const uint32_t i2 = inIndices[ti * 3 + 2];
        if (i0 >= inVerts.size() || i1 >= inVerts.size() || i2 >= inVerts.size())
            continue;
        const glm::vec3& a = inVerts[i0].position;
        const glm::vec3& b = inVerts[i1].position;
        const glm::vec3& c = inVerts[i2].position;
        const float area = TriangleArea(a, b, c);
        if (!(area > 1e-12f))
            continue;
        triArea[ti] = area;
        ranked.emplace_back(area, ti);

        const glm::vec3 cen = (a + b + c) * (1.0f / 3.0f);
        const int ix = std::clamp(static_cast<int>((cen.x - bmin.x) / ext.x * grid), 0, grid - 1);
        const int iy = std::clamp(static_cast<int>((cen.y - bmin.y) / ext.y * grid), 0, grid - 1);
        const int iz = std::clamp(static_cast<int>((cen.z - bmin.z) / ext.z * grid), 0, grid - 1);
        const uint64_t key = PackQ(ix, iy, iz);
        auto it = bestPerCell.find(key);
        if (it == bestPerCell.end() || area > it->second.area)
            bestPerCell[key] = { ti, area };
    }

    std::unordered_set<size_t> chosen;
    chosen.reserve(maxTris * 2);
    std::vector<size_t> picked;
    picked.reserve(maxTris);
    for (const auto& [k, pick] : bestPerCell) {
        (void)k;
        if (chosen.insert(pick.ti).second)
            picked.push_back(pick.ti);
    }

    if (picked.size() > maxTris) {
        std::sort(picked.begin(), picked.end(), [&](size_t a, size_t b) {
            return triArea[a] > triArea[b];
        });
        picked.resize(maxTris);
        chosen.clear();
        for (size_t ti : picked)
            chosen.insert(ti);
    }

    if (picked.size() < maxTris) {
        std::sort(ranked.begin(), ranked.end(),
                  [](const auto& a, const auto& b) { return a.first > b.first; });
        for (const auto& [area, ti] : ranked) {
            (void)area;
            if (chosen.size() >= maxTris)
                break;
            if (chosen.insert(ti).second)
                picked.push_back(ti);
        }
    }

    out.verts = inVerts;
    out.indices.reserve(picked.size() * 3);
    for (size_t ti : picked) {
        out.indices.push_back(inIndices[ti * 3 + 0]);
        out.indices.push_back(inIndices[ti * 3 + 1]);
        out.indices.push_back(inIndices[ti * 3 + 2]);
    }
    return out;
}

/// Legacy stride decimation (kept for fallback only).
static SimplifiedMesh StrideCullTriangles(const std::vector<Vertex>& inVerts,
                                          const std::vector<uint32_t>& inIndices,
                                          size_t maxTris) {
    SimplifiedMesh out;
    const size_t triCount = inIndices.size() / 3;
    if (triCount == 0)
        return out;
    if (triCount <= maxTris) {
        out.verts = inVerts;
        out.indices = inIndices;
        return out;
    }

    const size_t step = (triCount + maxTris - 1) / maxTris;
    out.verts = inVerts;
    out.indices.reserve(maxTris * 3);
    for (size_t ti = 0; ti < triCount && out.indices.size() / 3 < maxTris; ti += step) {
        const uint32_t i0 = inIndices[ti * 3 + 0];
        const uint32_t i1 = inIndices[ti * 3 + 1];
        const uint32_t i2 = inIndices[ti * 3 + 2];
        if (i0 >= inVerts.size() || i1 >= inVerts.size() || i2 >= inVerts.size())
            continue;
        out.indices.push_back(i0);
        out.indices.push_back(i1);
        out.indices.push_back(i2);
    }
    return out;
}

static bool BuildClusteredMesh(const std::vector<Vertex>& inVerts,
                               const std::vector<uint32_t>& inIndices,
                               float cellSize,
                               SimplifiedMesh& out) {
    if (inVerts.empty() || inIndices.size() < 3 || !(cellSize > 0.0f))
        return false;

    out.verts.clear();
    out.indices.clear();

    /* Finer Y cells avoid horizontal "shelf" artifacts from welding a model layer. */
    const float cellY = cellSize * 0.25f;
    const float invCellX = 1.0f / cellSize;
    const float invCellY = 1.0f / cellY;
    const float invCellZ = 1.0f / cellSize;
    auto quantKey = [&](const glm::vec3& p) -> uint64_t {
        const int xi = static_cast<int>(std::floor(p.x * invCellX + 0.5f));
        const int yi = static_cast<int>(std::floor(p.y * invCellY + 0.5f));
        const int zi = static_cast<int>(std::floor(p.z * invCellZ + 0.5f));
        return PackQ(xi, yi, zi);
    };

    std::unordered_map<uint64_t, ClusterAccum> clusters;
    clusters.reserve(std::min<size_t>(inVerts.size(), 8192u));

    struct TriKeys { uint64_t a, b, c; };
    std::vector<TriKeys> triKeys;
    triKeys.reserve(inIndices.size() / 3);

    auto accumulate = [&](uint32_t oldIndex) -> uint64_t {
        const Vertex& src = inVerts[oldIndex];
        const uint64_t k = quantKey(src.position);
        ClusterAccum& c = clusters[k];
        c.posSum += src.position;
        c.nrmSum += src.normal;
        c.uvSum += src.uv;
        c.colorSum += src.color;
        ++c.count;
        return k;
    };

    for (size_t ti = 0; ti + 2 < inIndices.size(); ti += 3) {
        const uint32_t i0 = inIndices[ti + 0];
        const uint32_t i1 = inIndices[ti + 1];
        const uint32_t i2 = inIndices[ti + 2];
        if (i0 >= inVerts.size() || i1 >= inVerts.size() || i2 >= inVerts.size())
            continue;
        triKeys.push_back({ accumulate(i0), accumulate(i1), accumulate(i2) });
    }

    if (triKeys.empty() || clusters.empty())
        return false;

    std::unordered_map<uint64_t, uint32_t> keyToIndex;
    keyToIndex.reserve(clusters.size());
    out.verts.reserve(clusters.size());

    for (const auto& [k, acc] : clusters) {
        if (acc.count <= 0)
            continue;
        const float inv = 1.0f / static_cast<float>(acc.count);
        Vertex v{};
        v.position = acc.posSum * inv;
        glm::vec3 n = acc.nrmSum * inv;
        const float len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
        v.normal = (len > 1e-6f) ? (n / len) : glm::vec3(0.0f, 1.0f, 0.0f);
        v.uv = acc.uvSum * inv;
        v.color = acc.colorSum * inv;
        keyToIndex.emplace(k, static_cast<uint32_t>(out.verts.size()));
        out.verts.push_back(v);
    }

    out.indices.reserve(triKeys.size() * 3);
    std::unordered_set<uint64_t> emittedTriangles;
    emittedTriangles.reserve(std::min<size_t>(triKeys.size(), 8192u));
    for (const TriKeys& tk : triKeys) {
        auto ita = keyToIndex.find(tk.a);
        auto itb = keyToIndex.find(tk.b);
        auto itc = keyToIndex.find(tk.c);
        if (ita == keyToIndex.end() || itb == keyToIndex.end() || itc == keyToIndex.end())
            continue;
        const uint32_t a = ita->second;
        const uint32_t b = itb->second;
        const uint32_t c = itc->second;
        if (a == b || b == c || a == c)
            continue;
        uint32_t s0 = a;
        uint32_t s1 = b;
        uint32_t s2 = c;
        if (s1 < s0) std::swap(s0, s1);
        if (s2 < s1) std::swap(s1, s2);
        if (s1 < s0) std::swap(s0, s1);
        const uint64_t triangleKey =
            (static_cast<uint64_t>(s0 & 0x1fffff) << 42u) |
            (static_cast<uint64_t>(s1 & 0x1fffff) << 21u) |
            static_cast<uint64_t>(s2 & 0x1fffff);
        if (!emittedTriangles.insert(triangleKey).second)
            continue;
        out.indices.push_back(a);
        out.indices.push_back(b);
        out.indices.push_back(c);
    }

    return !out.verts.empty() && out.indices.size() >= 3;
}

bool EmitAudioDataC(const std::string& projectRoot, Ps1SceneExportResult& data,
                    const std::string& outCFile, std::string& outError) {
    data.audioClips.clear();
    std::unordered_map<std::string, uint8_t> clipIndex;
    size_t totalSpuBytes = 0;

    auto ensureClip = [&](const std::string& sourcePath, bool sfx, bool sample, uint8_t& outIndex) -> bool {
        std::string path=sourcePath;
        std::replace(path.begin(),path.end(),'\\','/');
        outIndex = 0;
        if (path.empty()) return true;
        const std::string key = (sample ? "SAMPLE:" : sfx ? "SFX:" : "BGM:") + path;
        auto found = clipIndex.find(key);
        if (found != clipIndex.end()) { outIndex = found->second; return true; }
        if (data.audioClips.size() >= 63) {
            outError = "PS1 audio supports at most 63 unique clips";
            return false;
        }
        const fs::path absolute = PathUtf8::FromString(projectRoot) /
                                  PathUtf8::FromString(path);
        Ps1VagData encoded;
        std::string encodeError;
        if ((sfx && !sample) != IsMidiPath(path)) {
            outError = "AudioSource '" + path + "': SFX requires .mid / .midi; BGM requires WAV / MP3 / VAG";
            return false;
        }
        if (sfx && !sample) {
            Ps1ExportedAudioClip clip; clip.path = path; clip.sfx = true;
            if (!ReadMidi(PathUtf8::ToString(absolute), clip.midi, encodeError)) {
                outError = "MIDI SFX '" + path + "': " + encodeError; return false;
            }
            data.audioClips.push_back(std::move(clip));
            outIndex = static_cast<uint8_t>(data.audioClips.size()); clipIndex[key] = outIndex; return true;
        }
        if (!EncodeAudioForPs1(PathUtf8::ToString(absolute), false,
                               encoded, encodeError)) {
            outError = "PS1 audio encode failed for '" + path + "': " + encodeError;
            return false;
        }
        if (sample) {
            if (encoded.frames.size() > 65536u) { outError = "Sample SFX '" + path + "' exceeds 64 KiB SPU ADPCM; shorten it or use BGM streaming"; return false; }
            // Loop to the voice's explicit loop address. One-shots point at
            // the silent SPU block; looping sources point at the sample start.
            if (!encoded.frames.empty()) encoded.frames[encoded.frames.size() - 15u] = 3u;
        }
        encoded.frames.resize((encoded.frames.size() + 63u) & ~size_t(63u), 0);
        totalSpuBytes += encoded.frames.size();
        Ps1ExportedAudioClip clip;
        clip.path = path;
        clip.sfx = sfx; clip.sample = sample;
        clip.loop = false;
        clip.sampleRate = encoded.sampleRate;
        clip.data = std::move(encoded.frames);
        data.audioClips.push_back(std::move(clip));
        const uint8_t index = static_cast<uint8_t>(data.audioClips.size());
        clipIndex[key] = index;
        outIndex = index;
        return true;
    };

    for (auto& entity : data.entities) {
        if (!ensureClip(entity.audioClipPath, entity.audioSfx, entity.audioSample, entity.audioClipIndex))
            return false;
      for (auto& script : entity.scripts) {
        const CompiledModule* module = nullptr;
        for (const CompiledModule& candidate : data.modules)
            if (candidate.className == script.className) {
                module = &candidate;
                break;
            }
        for (size_t i = 0; i < script.assetFieldPaths.size(); ++i) {
            if (!module || i >= module->fields.size() ||
                module->fields[i].valueKind != FieldValueKind::AudioClip)
                continue;
            uint8_t index = 0;
            if (!ensureClip(script.assetFieldPaths[i], IsMidiPath(script.assetFieldPaths[i]), false, index))
                return false;
            if (index != 0 && i < script.fieldValuesQ16.size())
                script.fieldValuesQ16[i] = ToFixed16(static_cast<double>(index));
        }
      }
    }

    // Computed clip paths need the same project audio catalog as literal paths.
    // Include it only when scripts actually assign AudioSource.clip at runtime.
    if (std::any_of(data.modules.begin(), data.modules.end(), [](const auto& module) {
            return ModuleUsesHostFunction(module, HostFunc::AudioSource_SetClip);
        })) {
        std::vector<std::string> paths;
        const fs::path base=PathUtf8::FromString(projectRoot);
        for(const char* folder:{"assets","scripts"}) {
            const fs::path dir=base/folder;
            if(!fs::exists(dir))continue;
            for(const auto& entry:fs::recursive_directory_iterator(dir))if(entry.is_regular_file()){
                std::string ext=PathUtf8::ToString(entry.path().extension());
                std::transform(ext.begin(),ext.end(),ext.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
                if(ext==".wav"||ext==".mp3"||ext==".vag"||ext==".mid"||ext==".midi")
                    paths.push_back(PathUtf8::ToString(fs::relative(entry.path(),base)));
            }
        }
        std::sort(paths.begin(),paths.end());
        for(auto& path:paths){std::replace(path.begin(),path.end(),'\\','/');uint8_t index=0;
            if(!ensureClip(path,IsMidiPath(path),false,index))return false;}
    }

    /* Audio is streamed through two 32 KiB SPU buffers at runtime, so clips
       no longer need to be downsampled to fit all at once in SPU RAM. */

    const fs::path cPath = PathUtf8::FromString(outCFile);
    if (cPath.has_parent_path()) fs::create_directories(cPath.parent_path());
    const fs::path ps1SourceDir = cPath.parent_path().parent_path();
    const fs::path audioDir = ps1SourceDir / "audio";
    fs::create_directories(audioDir);

    std::vector<std::string> cdFileNames;
    cdFileNames.reserve(data.audioClips.size());
    for (size_t i = 0; i < data.audioClips.size(); ++i) {
        std::ostringstream name;
        name << "S" << std::setfill('0') << std::setw(3) << data.buildSceneIndex
             << "A" << std::setw(2) << i << ".VAG";
        cdFileNames.push_back(name.str());
        if (data.audioClips[i].sfx) { cdFileNames.back().clear(); continue; }
        const fs::path audioPath = audioDir / name.str();
        std::ofstream audioOut(audioPath, std::ios::binary | std::ios::trunc);
        if (!audioOut.is_open()) {
            outError = "cannot create PS1 audio file: " + PathUtf8::ToString(audioPath);
            return false;
        }
        const auto& bytes = data.audioClips[i].data;
        audioOut.write(reinterpret_cast<const char*>(bytes.data()),
                       static_cast<std::streamsize>(bytes.size()));
        if (!audioOut.good()) {
            outError = "cannot write PS1 audio file: " + PathUtf8::ToString(audioPath);
            return false;
        }
    }

    if (!data.audioClips.empty()) {
        const fs::path isoPath = ps1SourceDir / "iso.xml";
        std::ifstream isoIn(isoPath, std::ios::binary);
        if (!isoIn.is_open()) {
            outError = "cannot open PS1 iso.xml: " + PathUtf8::ToString(isoPath);
            return false;
        }
        std::string isoText((std::istreambuf_iterator<char>(isoIn)),
                            std::istreambuf_iterator<char>());
        const std::string marker = "            <dummy sectors=\"1024\"/>";
        const size_t markerPos = isoText.find(marker);
        if (markerPos == std::string::npos) {
            outError = "cannot add audio files to PS1 iso.xml";
            return false;
        }
        std::ostringstream audioEntries;
        for (const std::string& name : cdFileNames) {
            if (name.empty()) continue;
            audioEntries << "            <file name=\"" << name
                         << "\" type=\"data\" source=\"${PROJECT_SOURCE_DIR}/audio/"
                         << name << "\" />\n";
        }
        isoText.insert(markerPos, audioEntries.str());
        std::ofstream isoOut(isoPath, std::ios::binary | std::ios::trunc);
        if (!isoOut.is_open()) {
            outError = "cannot update PS1 iso.xml: " + PathUtf8::ToString(isoPath);
            return false;
        }
        isoOut.write(isoText.data(), static_cast<std::streamsize>(isoText.size()));
        if (!isoOut.good()) {
            outError = "cannot write PS1 iso.xml: " + PathUtf8::ToString(isoPath);
            return false;
        }
    }

    std::ofstream out(cPath, std::ios::trunc);
    if (!out.is_open()) { outError = "cannot open audio_data.c: " + outCFile; return false; }
    out << "/* Auto-generated PS1 CD audio metadata. */\n#include \"../runtime/audio.h\"\n\n";
    const bool hasMidi = std::any_of(data.audioClips.begin(), data.audioClips.end(), [](const auto& c) { return c.sfx && !c.sample; });
    for (size_t i = 0; i < data.audioClips.size(); ++i) {
        const auto& clip = data.audioClips[i]; if (!clip.sfx || clip.sample) continue;
        out << "static const ps1_midi_event midi_events_" << i << "[] = {\n";
        for (const auto& e : clip.midi.events)
            out << "{" << e.timeUs << "u," << unsigned(e.status) << "," << unsigned(e.data1) << "," << unsigned(e.data2) << "},\n";
        out << "};\nstatic const ps1_midi_sequence midi_" << i << " = {midi_events_" << i << ","
            << clip.midi.events.size() << "u," << clip.midi.durationUs << "u};\n";
    }
    std::vector<uint8_t> bank;
    if (hasMidi) for (unsigned tone = 0; tone < 8; ++tone) {
        std::vector<int16_t> pcm(448);
        for (size_t sample = 0; sample < pcm.size(); ++sample)
            pcm[sample] = static_cast<int16_t>(MidiTone(tone, double(sample) / 112.0) * 24000.0f);
        auto adpcm = EncodePcmForPs1(pcm, true); bank.insert(bank.end(), adpcm.begin(), adpcm.end());
    }
    size_t residentBytes = bank.size();
    for (const auto& clip : data.audioClips) if (clip.sample) residentBytes += clip.data.size();
    if (residentBytes > 440u * 1024u) { outError = "Resident SFX exceeds the shared 440 KiB SPU budget; shorten clips or use BGM streaming"; return false; }
    for (size_t i = 0; i < data.audioClips.size(); ++i) {
        const auto& clip = data.audioClips[i]; if (!clip.sample) continue;
        out << "static const uint8_t sample_" << i << "[] __attribute__((aligned(64))) = {";
        for (size_t b = 0; b < clip.data.size(); ++b) { if (b % 32 == 0) out << "\n"; out << unsigned(clip.data[b]) << ","; }
        out << "};\n";
    }
    out << "const uint8_t g_ps1_midi_bank[] __attribute__((aligned(64))) = {";
    if (bank.empty()) out << "0";
    for (size_t i = 0; i < bank.size(); ++i) { if (i % 32 == 0) out << "\n"; out << unsigned(bank[i]) << ","; }
    out << "};\nconst uint32_t g_ps1_midi_bank_size = " << bank.size() << "u;\n";
    out << "const uint16_t g_ps1_midi_pitch[128] = {";
    for (int note = 0; note < 128; ++note)
        out << std::clamp(static_cast<int>(std::lround(440.0 * std::pow(2.0, (note - 69) / 12.0) * 112.0 * 4096.0 / 44100.0)), 1, 16383) << ",";
    out << "};\n";
    out << "const ps1_audio_clip g_ps1_audio_clips[] = {\n";
    if (data.audioClips.empty()) {
        out << "    { 0, 0u, 0u },\n";
    } else {
        for (size_t i = 0; i < data.audioClips.size(); ++i) {
            if (data.audioClips[i].sample) {
                out << "    {0," << data.audioClips[i].data.size() << "u," << data.audioClips[i].sampleRate << "u,0,sample_" << i << "," << json(data.audioClips[i].path).dump() << "},\n"; continue;
            }
            if (data.audioClips[i].sfx) {
                out << "    {0, 0u, 0u, &midi_" << i << ",0," << json(data.audioClips[i].path).dump() << "},\n"; continue;
            }
            out << "    { \"\\\\" << cdFileNames[i] << "\", "
                << data.audioClips[i].data.size()
                << "u, " << data.audioClips[i].sampleRate << "u, 0, 0," << json(data.audioClips[i].path).dump() << " },\n";
        }
    }
    out << "};\nconst unsigned int g_ps1_audio_clip_count = "
        << data.audioClips.size() << "u;\n";
    MIPSYNC_INFO("PS1 audio export: {} streamed clip(s), {} KiB CD data",
                 data.audioClips.size(), totalSpuBytes / 1024u);
    return true;
}

static SimplifiedMesh ClusterDecimateToBudget(const std::vector<Vertex>& inVerts,
                                              const std::vector<uint32_t>& inIndices,
                                              size_t maxVerts,
                                              size_t maxTris) {
    SimplifiedMesh best;
    if (inVerts.empty() || inIndices.size() < 3 || maxVerts < 3 || maxTris == 0)
        return best;

    glm::vec3 bmin = inVerts[inIndices[0]].position;
    glm::vec3 bmax = bmin;
    for (uint32_t index : inIndices) {
        if (index >= inVerts.size())
            continue;
        bmin = glm::min(bmin, inVerts[index].position);
        bmax = glm::max(bmax, inVerts[index].position);
    }
    const glm::vec3 extent = glm::max(bmax - bmin, glm::vec3(1e-6f));
    const float longestAxis = std::max({ extent.x, extent.y, extent.z });

    for (int grid = 64; grid >= 2; --grid) {
        SimplifiedMesh trial;
        if (!BuildClusteredMesh(inVerts, inIndices, longestAxis / static_cast<float>(grid), trial))
            continue;
        CullDegenerateTriangles(trial);
        if (trial.indices.empty())
            continue;

        if ((trial.indices.size() / 3) > maxTris) {
            trial = SpatialDecimateTriangles(trial.verts, trial.indices, maxTris);
            CompactMeshVertices(trial);
            CullDegenerateTriangles(trial);
        }
        if (trial.verts.size() > maxVerts || (trial.indices.size() / 3) > maxTris)
            continue;

        if (trial.indices.size() > best.indices.size() ||
            (trial.indices.size() == best.indices.size() && trial.verts.size() > best.verts.size())) {
            best = std::move(trial);
        }
    }

    if (!best.indices.empty()) {
        MIPSYNC_INFO("ClusterDecimateToBudget: succeeded with {}v/{}t (budget {}v/{}t)",
                     best.verts.size(), best.indices.size() / 3, maxVerts, maxTris);
    }
    return best;
}

static bool MeshWithinBudget(const SimplifiedMesh& mesh, size_t maxVerts, size_t maxTris) {
    return mesh.verts.size() <= maxVerts && (mesh.indices.size() / 3) <= maxTris;
}

static SimplifiedMesh SelectTrianglesToBudget(const std::vector<Vertex>& inVerts,
                                              const std::vector<uint32_t>& inIndices,
                                              size_t maxVerts,
                                              size_t maxTris) {
    SimplifiedMesh out;
    if (inVerts.empty() || inIndices.size() < 3 || maxVerts < 3 || maxTris == 0)
        return out;

    struct RankedTri {
        float area = 0.0f;
        size_t tri = 0;
    };

    std::vector<RankedTri> ranked;
    ranked.reserve(inIndices.size() / 3);
    for (size_t ti = 0; ti + 2 < inIndices.size(); ti += 3) {
        const uint32_t i0 = inIndices[ti + 0];
        const uint32_t i1 = inIndices[ti + 1];
        const uint32_t i2 = inIndices[ti + 2];
        if (i0 >= inVerts.size() || i1 >= inVerts.size() || i2 >= inVerts.size())
            continue;
        if (i0 == i1 || i1 == i2 || i0 == i2)
            continue;
        const float area = TriangleArea(inVerts[i0].position, inVerts[i1].position, inVerts[i2].position);
        if (area > 1e-12f)
            ranked.push_back({ area, ti });
    }

    std::sort(ranked.begin(), ranked.end(),
              [](const RankedTri& a, const RankedTri& b) {
                  if (a.area == b.area)
                      return a.tri < b.tri;
                  return a.area > b.area;
              });

    std::unordered_map<uint32_t, uint32_t> remap;
    remap.reserve(maxVerts);
    out.verts.reserve(maxVerts);
    out.indices.reserve(maxTris * 3);

    auto canAddTriangle = [&](uint32_t i0, uint32_t i1, uint32_t i2) {
        size_t needed = 0;
        if (remap.find(i0) == remap.end()) ++needed;
        if (remap.find(i1) == remap.end()) ++needed;
        if (remap.find(i2) == remap.end()) ++needed;
        return out.verts.size() + needed <= maxVerts;
    };

    auto addIndex = [&](uint32_t oldIndex) {
        auto it = remap.find(oldIndex);
        if (it != remap.end()) {
            out.indices.push_back(it->second);
            return;
        }
        const uint32_t newIndex = static_cast<uint32_t>(out.verts.size());
        remap.emplace(oldIndex, newIndex);
        out.verts.push_back(inVerts[oldIndex]);
        out.indices.push_back(newIndex);
    };

    for (const RankedTri& tri : ranked) {
        if ((out.indices.size() / 3) >= maxTris)
            break;
        const uint32_t i0 = inIndices[tri.tri + 0];
        const uint32_t i1 = inIndices[tri.tri + 1];
        const uint32_t i2 = inIndices[tri.tri + 2];
        if (!canAddTriangle(i0, i1, i2))
            continue;
        addIndex(i0);
        addIndex(i1);
        addIndex(i2);
    }

    CullDegenerateTriangles(out);
    return out;
}

static SimplifiedMesh SpatialDecimateToBudgetPreserveUvs(const std::vector<Vertex>& inVerts,
                                                         const std::vector<uint32_t>& inIndices,
                                                         size_t maxVerts,
                                                         size_t maxTris) {
    size_t triBudget = maxTris;
    SimplifiedMesh best;

    while (triBudget >= 64) {
        SimplifiedMesh trial = SpatialDecimateTriangles(inVerts, inIndices, triBudget);
        CompactMeshVertices(trial);
        CullDegenerateTriangles(trial);
        if (!trial.indices.empty())
            best = trial;
        if (MeshWithinBudget(trial, maxVerts, maxTris)) {
            MIPSYNC_INFO("SpatialDecimateToBudgetPreserveUvs: succeeded with {}v/{}t",
                         trial.verts.size(), trial.indices.size() / 3);
            return trial;
        }

        const size_t nextBudget = std::max<size_t>(64, (triBudget * 9) / 10);
        if (nextBudget == triBudget)
            break;
        triBudget = nextBudget;
    }

    if (!best.indices.empty()) {
        MIPSYNC_WARN("SpatialDecimateToBudgetPreserveUvs: best result still over budget: {}v/{}t (budget {}v/{}t)",
                     best.verts.size(), best.indices.size() / 3, maxVerts, maxTris);
    }
    return best;
}

static size_t CountVerticesUsed(const SimplifiedMesh& mesh) {
    std::vector<uint8_t> used(mesh.verts.size(), 0);
    size_t count = 0;
    for (uint32_t idx : mesh.indices) {
        if (idx < used.size() && !used[idx]) {
            used[idx] = 1;
            ++count;
        }
    }
    return count;
}

static void FinalizeExportedMesh(SimplifiedMesh& mesh) {
    NormalizeNormals(mesh.verts);
    CullDegenerateTriangles(mesh);
}

/// Align winding with smoothed normals only when the whole mesh appears inverted.
/// Per-triangle fixes are unsafe for hard-surface FBX files with mirrored UVs or
/// mixed smoothing, because they can punch holes into otherwise closed parts.
static bool FixTriangleWindingForPs1(std::vector<Vertex>& verts, std::vector<uint32_t>& indices, bool forceFlip = false, bool useForceFlip = false) {
    size_t flipCount = 0;
    size_t totalCount = 0;

    for (size_t ti = 0; ti + 2 < indices.size(); ti += 3) {
        const uint32_t i0 = indices[ti + 0];
        const uint32_t i1 = indices[ti + 1];
        const uint32_t i2 = indices[ti + 2];
        if (i0 >= verts.size() || i1 >= verts.size() || i2 >= verts.size())
            continue;
        const glm::vec3& a = verts[i0].position;
        const glm::vec3& b = verts[i1].position;
        const glm::vec3& c = verts[i2].position;
        glm::vec3 faceN = glm::cross(b - a, c - a);
        const float flen = glm::length(faceN);
        if (!(flen > 1e-10f))
            continue;
        faceN /= flen;
        glm::vec3 smooth = verts[i0].normal + verts[i1].normal + verts[i2].normal;
        const float slen = glm::length(smooth);
        if (slen > 1e-6f) {
            smooth /= slen;
            totalCount++;
            if (glm::dot(faceN, smooth) < 0.0f)
                flipCount++;
        }
    }

    const bool globallyInverted = useForceFlip ? forceFlip : (totalCount > 0 && flipCount > (totalCount / 2));
    if (globallyInverted) {
        for (size_t ti = 0; ti + 2 < indices.size(); ti += 3)
            std::swap(indices[ti + 1], indices[ti + 2]);
    }

    MIPSYNC_INFO("FixTriangleWindingForPs1: {} mesh winding ({} / {} triangles opposed normals, total triangles {})",
                 globallyInverted ? "flipped global" : "kept",
                 flipCount, totalCount, indices.size() / 3);
    return globallyInverted;
}

/* Keep only genuinely suspect animated faces two-sided. This preserves the
 * handful of triangles whose authored winding disagrees with their smoothed
 * normals without doubling an entire character mesh. */
static void DuplicateOpposedTriangles(std::vector<Vertex>& verts,
                                      std::vector<uint32_t>& indices) {
    const size_t originalSize = indices.size();
    size_t duplicated = 0;
    for (size_t ti = 0; ti + 2 < originalSize; ti += 3) {
        const uint32_t i0 = indices[ti + 0];
        const uint32_t i1 = indices[ti + 1];
        const uint32_t i2 = indices[ti + 2];
        if (i0 >= verts.size() || i1 >= verts.size() || i2 >= verts.size())
            continue;
        glm::vec3 face = glm::cross(
            verts[i1].position - verts[i0].position,
            verts[i2].position - verts[i0].position);
        glm::vec3 smooth = verts[i0].normal + verts[i1].normal + verts[i2].normal;
        const float faceLength = glm::length(face);
        const float smoothLength = glm::length(smooth);
        if (!(faceLength > 1e-10f) || !(smoothLength > 1e-6f))
            continue;
        face /= faceLength;
        smooth /= smoothLength;
        if (glm::dot(face, smooth) >= 0.0f)
            continue;
        indices.push_back(i0);
        indices.push_back(i2);
        indices.push_back(i1);
        ++duplicated;
    }
    if (duplicated > 0) {
        MIPSYNC_INFO("Selective animated backfaces: {} / {} triangles duplicated",
                     duplicated, originalSize / 3);
    }
}


static SimplifiedMesh SimplifyToBudget(const std::vector<Vertex>& inVerts,
                                      const std::vector<uint32_t>& inIndices,
                                      size_t maxVerts,
                                      size_t maxTris,
                                      float meshHalf,
                                      bool preserveUvSeams) {
    SimplifiedMesh full;
    full.verts = inVerts;
    full.indices = inIndices;
    if (MeshWithinBudget(full, maxVerts, maxTris))
        return full;

    const float maxSafeEps = meshHalf * 0.03f;

    // 1. Try progressive welding with separateUvSeams = true (preserve texture UV boundaries)
    float eps = meshHalf * 0.001f;
    for (int attempt = 0; attempt < 15; ++attempt) {
        if (eps > maxSafeEps)
            break;
        SimplifiedMesh trial = full;
        WeldMeshVerts(trial.verts, trial.indices, eps, true);
        CullDegenerateTriangles(trial);
        if (!trial.indices.empty() && MeshWithinBudget(trial, maxVerts, maxTris)) {
            MIPSYNC_INFO("SimplifyToBudget: succeeded with separateUvSeams=true, eps={:.5f}", eps);
            return trial;
        }
        eps *= 1.3f;
    }

    if (preserveUvSeams) {
        MIPSYNC_WARN("SimplifyToBudget: preserving UV seams; using spatial decimation instead of cross-UV welding");
        return SpatialDecimateToBudgetPreserveUvs(inVerts, inIndices, maxVerts, maxTris);
    }

    // 2. Fallback to progressive welding with separateUvSeams = false (allow merging across seams to fit budget)
    eps = meshHalf * 0.001f;
    for (int attempt = 0; attempt < 15; ++attempt) {
        if (eps > maxSafeEps)
            break;
        SimplifiedMesh trial = full;
        WeldMeshVerts(trial.verts, trial.indices, eps, false);
        CullDegenerateTriangles(trial);
        if (!trial.indices.empty() && MeshWithinBudget(trial, maxVerts, maxTris)) {
            MIPSYNC_INFO("SimplifyToBudget: succeeded with separateUvSeams=false, eps={:.5f}", eps);
            return trial;
        }
        eps *= 1.3f;
    }

    // 3. Last fallback: SpatialDecimateTriangles
    MIPSYNC_WARN("SimplifyToBudget: welding failed to reach budget with safe eps, falling back to SpatialDecimate");
    return SpatialDecimateTriangles(inVerts, inIndices, maxTris);
}

/// Helper to detect if a mesh is an open thin shell (contains boundary edges shared by only 1 triangle).
/// Welds vertices purely by position ignoring UV boundaries to check actual topology manifoldness.
static bool IsOpenShellMesh(const std::vector<Vertex>& verts, const std::vector<uint32_t>& indices) {
    if (indices.empty() || verts.empty())
        return false;

    // Weld vertices purely by position to build topological connectivity
    const float eps = 1e-4f;
    const float inv = 1.0f / eps;

    std::unordered_map<uint64_t, uint32_t> posToWeldedIdx;
    std::vector<uint32_t> weldedIndices;
    weldedIndices.reserve(indices.size());

    auto getWeldedIdx = [&](uint32_t origIdx) -> uint32_t {
        if (origIdx >= verts.size())
            return origIdx;
        const glm::vec3& p = verts[origIdx].position;
        const int xi = static_cast<int>(std::lround(p.x * inv));
        const int yi = static_cast<int>(std::lround(p.y * inv));
        const int zi = static_cast<int>(std::lround(p.z * inv));
        uint64_t key = PackQ(xi, yi, zi);
        auto it = posToWeldedIdx.find(key);
        if (it != posToWeldedIdx.end())
            return it->second;
        uint32_t newIdx = static_cast<uint32_t>(posToWeldedIdx.size());
        posToWeldedIdx[key] = newIdx;
        return newIdx;
    };

    for (uint32_t idx : indices) {
        weldedIndices.push_back(getWeldedIdx(idx));
    }

    std::unordered_map<uint64_t, int> edgeShareCount;
    edgeShareCount.reserve(weldedIndices.size());

    const size_t triCount = weldedIndices.size() / 3;
    for (size_t ti = 0; ti < triCount; ++ti) {
        uint32_t i0 = weldedIndices[ti * 3 + 0];
        uint32_t i1 = weldedIndices[ti * 3 + 1];
        uint32_t i2 = weldedIndices[ti * 3 + 2];

        if (i0 == i1 || i1 == i2 || i2 == i0)
            continue;

        auto addEdge = [&](uint32_t u, uint32_t v) {
            uint32_t mn = std::min(u, v);
            uint32_t mx = std::max(u, v);
            uint64_t key = (static_cast<uint64_t>(mn) << 32) | mx;
            edgeShareCount[key]++;
        };

        addEdge(i0, i1);
        addEdge(i1, i2);
        addEdge(i2, i0);
    }

    size_t boundaryCount = 0;
    for (const auto& [edge, count] : edgeShareCount) {
        if (count == 1) {
            boundaryCount++;
        }
    }

    if (edgeShareCount.empty())
        return false;

    const float ratio = static_cast<float>(boundaryCount) / static_cast<float>(edgeShareCount.size());
    MIPSYNC_INFO("Topological analysis (position-welded): boundary edges = {} / {}, ratio = {:.3f}", boundaryCount, edgeShareCount.size(), ratio);
    return boundaryCount > 0 && ratio > 0.002f;
}

static bool IsHighQualityPs1Prop(const std::string& relPath) {
    std::string lower = relPath;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lower.find("phonograph") != std::string::npos ||
           lower.find("phono") != std::string::npos;
}

/// Duplicate every triangle with reversed winding so both front and back faces
/// are rendered.  This is essential for thin shell geometry (e.g. phonograph horn)
/// where the inside would otherwise be culled by the PS1 GTE nclip test.
static void DuplicateTrianglesDoubleSided(std::vector<uint32_t>& indices) {
    const size_t origSize = indices.size();
    indices.reserve(origSize * 2);
    for (size_t ti = 0; ti + 2 < origSize; ti += 3) {
        // Append reversed winding copy (swap i1 and i2)
        indices.push_back(indices[ti + 0]);
        indices.push_back(indices[ti + 2]);
        indices.push_back(indices[ti + 1]);
    }
    MIPSYNC_INFO("DuplicateTrianglesDoubleSided: {} -> {} triangles",
                 origSize / 3, indices.size() / 3);
}

std::shared_ptr<Mesh> BuildPs1PreviewMeshInternal(const Mesh& sourceMesh, bool preserveUvSeams) {
    constexpr size_t kMaxTris  = 1800;
    constexpr size_t kMaxVerts = 2600;

    const auto& verts = sourceMesh.GetVertices();
    const auto& indices = sourceMesh.GetIndices();
    if (verts.empty() || indices.size() < 3)
        return nullptr;

    std::vector<Vertex> workVerts = verts;
    std::vector<uint32_t> workIndices = indices;
    if (!sourceMesh.IsModelPart()) AlignMeshBottom(workVerts);
    WeldMeshVerts(workVerts, workIndices, 1e-5f, true);
    NormalizeNormals(workVerts);

    const float sourceHalf = MeshBBoxHalfExtent(workVerts);
    if (sourceHalf < 1e-6f)
        return nullptr;

    const bool needsDoubleSided = IsOpenShellMesh(workVerts, workIndices);
    const size_t meshMaxTris  = needsDoubleSided ? 6500 : kMaxTris;
    const size_t meshMaxVerts = needsDoubleSided ? 6500 : kMaxVerts;
    const size_t simpMaxTris  = needsDoubleSided ? (meshMaxTris / 2) : meshMaxTris;

    const bool overBudget =
        (workVerts.size() > meshMaxVerts) || ((workIndices.size() / 3) > simpMaxTris);
    SimplifiedMesh simp = overBudget
        ? SimplifyToBudget(workVerts, workIndices, meshMaxVerts, simpMaxTris, sourceHalf,
                           preserveUvSeams)
        : SimplifiedMesh{ workVerts, workIndices };
    if (simp.verts.empty() || simp.indices.empty()) {
        simp = preserveUvSeams
            ? SpatialDecimateToBudgetPreserveUvs(workVerts, workIndices, meshMaxVerts, simpMaxTris)
            : SpatialDecimateTriangles(workVerts, workIndices, simpMaxTris);
    }
    if (simp.verts.empty() || simp.indices.empty())
        return nullptr;

    RefitMeshHalfExtent(simp.verts, sourceHalf);
    FinalizeExportedMesh(simp);
    FixTriangleWindingForPs1(simp.verts, simp.indices);
    if (needsDoubleSided)
        DuplicateTrianglesDoubleSided(simp.indices);
    if (simp.verts.empty() || simp.indices.empty())
        return nullptr;

    const float previewHalf = std::max(MeshBBoxHalfExtent(simp.verts), 1e-6f);
    // Whole meshes are already fitted to unit size by the importer. A model
    // part must keep its whole-model scale: the PS1 exporter, the PC renderer
    // and entity bounds all use it. Re-fitting each part to unit size made a
    // tire part ~7x larger in the Editor's PS1 preview than in a PS1 build.
    const float toRuntimeWorld = sourceMesh.IsModelPart()
        ? sourceHalf / previewHalf
        : 0.5f / previewHalf;
    for (auto& v : simp.verts)
        v.position *= toRuntimeWorld;

    return std::make_shared<Mesh>(simp.verts, simp.indices);
}

bool EmitMeshDataC(const std::string& projectRoot, Ps1SceneExportResult& data,
                   const std::string& outCFile, std::string& outError) {
    try {
        const fs::path cPath = PathUtf8::FromString(outCFile);
        if (cPath.has_parent_path())
            fs::create_directories(cPath.parent_path());

        std::ofstream out(cPath, std::ios::trunc);
        if (!out.is_open()) {
            outError = "cannot open mesh_data.c: " + outCFile;
            return false;
        }

        out << "/* Auto-generated by Mipsync PS1SceneExport. Do not edit. */\n"
               "#include \"../runtime/scene.h\"\n\n";

        // Ensure asset manager root is correct (Build PS1 may run from installs).
        // NOTE: SetProjectRoot() clears caches when changed, so keep it stable.
        if (AssetManager::Get().GetProjectRoot() != projectRoot)
            AssetManager::Get().SetProjectRoot(projectRoot);

        // PS1 custom meshes are fitted to +/-1024 to preserve vertex precision.
        constexpr float kPs1TemplateHalf = 1024.0f;
        constexpr float kPs1UnitsPerWorld = 64.0f;
        constexpr float kPs1Q12One = 4096.0f;
        // PS1-friendly budgets per mesh. When meshes exceed these, we automatically
        // simplify when over budget. FBX is welded by position before simplification.
        // Per-mesh export budget (u16 in PS1 runtime).
        const size_t kMaxTris  = 1800;
        const size_t kMaxVerts = 2600;

        // Map mesh path + render role to indices (1-based in entities; 0 = none).
        // A first-person view model can need a heavier/double-sided export, but
        // sharing that with normal world meshes makes the whole scene expensive.
        std::unordered_map<std::string, uint16_t> meshIndex;
        std::unordered_map<std::string, std::pair<uint16_t, uint16_t>> vertexAnimIndex;
        std::unordered_map<std::string, bool> skinnedAnimFlippedCache;
        data.meshPaths.clear();
        data.meshViewModelVariants.clear();
        data.meshOccluderVariants.clear();
        data.meshSubdivisionLevels.clear();
        data.meshSubdivisionMaxEdges.clear();
        data.meshSubdivisionScales.clear();
        data.meshSubdivisionExplicit.clear();

        auto registerVertexSequence = [&](const Ps1ExportedEntity& e,
                                          const std::string& path,
                                          uint16_t requestedCount,
                                          uint16_t& firstOut,
                                          uint16_t& countOut) {
            firstOut = 0;
            countOut = 0;
            if (path.empty() || requestedCount == 0 || !IsSkinnedAnimMeshKey(path))
                return;
            const size_t hash = path.find('#');
            const std::string baseKey =
                hash == std::string::npos ? path : path.substr(0, hash);
            const bool viewModel = e.renderPreset == 3u;
            const std::string roleKey = baseKey + (viewModel ? "\nvm" : "\nworld");
            auto existing = vertexAnimIndex.find(roleKey);
            if (existing != vertexAnimIndex.end()) {
                firstOut = existing->second.first;
                countOut = existing->second.second;
                return;
            }
            firstOut = static_cast<uint16_t>(data.meshPaths.size() + 1u);
            for (uint16_t frame = 0; frame < requestedCount; ++frame) {
                data.meshPaths.push_back(baseKey + "#" + std::to_string(frame));
                data.meshViewModelVariants.push_back(viewModel);
                data.meshOccluderVariants.push_back(e.prerenderOccluder);
                data.meshSubdivisionLevels.push_back(0);
                data.meshSubdivisionMaxEdges.push_back(0.0f);
                data.meshSubdivisionScales.emplace_back(1.0f);
                data.meshSubdivisionExplicit.push_back(false);
                ++countOut;
            }
            vertexAnimIndex[roleKey] = { firstOut, countOut };
        };

        for (auto& e : data.entities) {
            if (e.meshKind != 4 || e.meshPath.empty()) continue;
            if (!e.vertexIdleMeshPath.empty() || !e.vertexWalkMeshPath.empty() ||
                !e.vertexAimMeshPath.empty() || !e.vertexTriggerMeshPath.empty()) {
                registerVertexSequence(e, e.vertexIdleMeshPath, e.vertexIdleFrameCount,
                                       e.vertexIdleFirstMeshIndex, e.vertexIdleFrameCount);
                registerVertexSequence(e, e.vertexWalkMeshPath, e.vertexWalkFrameCount,
                                       e.vertexWalkFirstMeshIndex, e.vertexWalkFrameCount);
                registerVertexSequence(e, e.vertexAimMeshPath, e.vertexAimFrameCount,
                                       e.vertexAimFirstMeshIndex, e.vertexAimFrameCount);
                registerVertexSequence(e, e.vertexTriggerMeshPath, e.vertexTriggerFrameCount,
                                       e.vertexTriggerFirstMeshIndex, e.vertexTriggerFrameCount);
                if (e.vertexIdleFirstMeshIndex > 0) {
                    e.meshIndex = e.vertexIdleFirstMeshIndex;
                    e.vertexAnimFirstMeshIndex = e.vertexIdleFirstMeshIndex;
                    e.vertexAnimFrameCount = e.vertexIdleFrameCount;
                    e.vertexAnimFps = e.vertexIdleFps;
                } else if (e.vertexWalkFirstMeshIndex > 0) {
                    e.meshIndex = e.vertexWalkFirstMeshIndex;
                    e.vertexAnimFirstMeshIndex = e.vertexWalkFirstMeshIndex;
                    e.vertexAnimFrameCount = e.vertexWalkFrameCount;
                    e.vertexAnimFps = e.vertexWalkFps;
                }
                continue;
            }
            std::string key =
                e.meshPath + (e.renderPreset == 3u ? "\nvm" :
                              (e.prerenderOccluder ? "\noccluder" : "\nworld"));
            if (e.meshSubdivisionLevels > 0 || e.meshSubdivisionExplicit) {
                key += "\nsub:" + std::to_string(e.meshSubdivisionLevels) + ":" +
                       std::to_string(e.meshSubdivisionMaxEdgeLength) + ":" +
                       std::to_string(e.scale[0]) + ":" +
                       std::to_string(e.scale[1]) + ":" +
                       std::to_string(e.scale[2]);
            }
            auto it = meshIndex.find(key);
            if (it == meshIndex.end()) {
                const uint16_t idx = static_cast<uint16_t>(data.meshPaths.size() + 1u);
                data.meshPaths.push_back(e.meshPath);
                data.meshViewModelVariants.push_back(e.renderPreset == 3u);
                data.meshOccluderVariants.push_back(e.prerenderOccluder);
                data.meshSubdivisionLevels.push_back(e.meshSubdivisionLevels);
                data.meshSubdivisionMaxEdges.push_back(e.meshSubdivisionMaxEdgeLength);
                data.meshSubdivisionScales.emplace_back(
                    std::abs(e.scale[0]), std::abs(e.scale[1]), std::abs(e.scale[2]));
                data.meshSubdivisionExplicit.push_back(e.meshSubdivisionExplicit);
                meshIndex[key] = idx;
                e.meshIndex = idx;
            } else {
                e.meshIndex = it->second;
            }

            if (e.colliderShape == 3 && !e.colliderConvex) {
                const std::string& colliderSource = e.colliderMeshPath.empty() ? e.meshPath : e.colliderMeshPath;
                const std::string collisionKey = colliderSource + "\ncollision";
                auto collisionIt = meshIndex.find(collisionKey);
                if (collisionIt == meshIndex.end()) {
                    const uint16_t idx = static_cast<uint16_t>(data.meshPaths.size() + 1u);
                    data.meshPaths.push_back(colliderSource + "#collision");
                    data.meshViewModelVariants.push_back(false);
                    data.meshOccluderVariants.push_back(false);
                    data.meshSubdivisionLevels.push_back(0);
                    data.meshSubdivisionMaxEdges.push_back(0.0f);
                    data.meshSubdivisionScales.emplace_back(1.0f);
                    data.meshSubdivisionExplicit.push_back(false);
                    meshIndex[collisionKey] = idx;
                    e.colliderMeshIndex = idx;
                } else {
                    e.colliderMeshIndex = collisionIt->second;
                }
            }
        }

        std::vector<int> meshScaleQ12(data.meshPaths.size(), 128);
        std::vector<std::array<int16_t, 3>> meshBoundsCenters(
            data.meshPaths.size(), std::array<int16_t, 3>{0, 0, 0});
        // Runtime culling uses these authored-space bounds rather than the
        // entity pivot, which may be far outside long or asymmetrical meshes.
        std::vector<uint16_t> meshBoundsRadii(data.meshPaths.size(), 1024u);
        std::vector<uint32_t> meshRigidLightBinMasks(data.meshPaths.size(), 0u);
        std::vector<bool> meshVertexLit(data.meshPaths.size(), false);
        std::vector<bool> meshHeightfield(data.meshPaths.size(), false);
        std::vector<size_t> meshVertexCounts(data.meshPaths.size(), 0u);
        std::vector<size_t> meshTriangleCounts(data.meshPaths.size(), 0u);
        std::vector<size_t> skinnedTopologyBase(data.meshPaths.size(), SIZE_MAX);
        std::unordered_map<std::string, size_t> firstSkinnedMeshBySequence;
        std::unordered_map<std::string, float> skinnedSequenceHalf;
        for (const Ps1SkinnedAnimMeshData& anim : data.skinnedAnimMeshes) {
            const size_t hash = anim.key.find('#');
            const std::string base =
                hash == std::string::npos ? anim.key : anim.key.substr(0, hash);
            float& half = skinnedSequenceHalf[base];
            for (float coordinate : anim.positions)
                half = std::max(half, std::abs(coordinate));
        }
        for (size_t mi = 0; mi < data.meshPaths.size(); ++mi) {
            const std::string& rel = data.meshPaths[mi];
            if (!IsSkinnedAnimMeshKey(rel))
                continue;
            const size_t hash = rel.find('#');
            const std::string base =
                hash == std::string::npos ? rel : rel.substr(0, hash);
            auto [it, inserted] = firstSkinnedMeshBySequence.emplace(base, mi);
            skinnedTopologyBase[mi] = it->second;
        }

        // Emit each mesh as a vertex array + tri list with face normals.
        for (size_t mi = 0; mi < data.meshPaths.size(); ++mi) {
            const std::string& rel = data.meshPaths[mi];
            const bool isCollisionMesh = IsCollisionMeshKey(rel);
            const std::string sourceRel = CollisionMeshSourceKey(rel);
            const bool isTerrainMesh = IsTerrainMeshKey(sourceRel);
            const bool isVertexLitTerrain = !IsCollisionMeshKey(rel) && IsVertexLitTerrain(data, sourceRel);
            const bool isProModelerMesh = IsProModelerMeshKey(sourceRel);
            const bool isAuthoredProModelerMesh =
                sourceRel.rfind("promodelerdata://", 0) == 0 ||
                sourceRel.rfind("probuilderdata://", 0) == 0;
            const bool isSkinnedAnimMesh = IsSkinnedAnimMeshKey(rel);
            const bool isRigidBoneMesh = IsRigidBoneMeshKey(rel);
            const size_t animHash = isSkinnedAnimMesh ? rel.find('#') : std::string::npos;
            const std::string animBaseKey = isSkinnedAnimMesh
                ? (animHash == std::string::npos ? rel : rel.substr(0, animHash))
                : std::string{};
            const size_t topologyBase = isSkinnedAnimMesh
                ? skinnedTopologyBase[mi] : mi;
            const bool shareSkinnedTopology =
                isSkinnedAnimMesh && topologyBase != SIZE_MAX && topologyBase != mi;
            const Mesh loadedMesh = isTerrainMesh
                ? MeshFromTerrainKey(sourceRel, data)
                : (isProModelerMesh
                    ? MeshFromProModelerKey(sourceRel, data)
                    : (isSkinnedAnimMesh
                        ? MeshFromSkinnedAnimKey(rel, data)
                        : (isRigidBoneMesh
                            ? MeshFromRigidBoneKey(rel, data)
                            : Mesh::LoadFromFileCpu(AssetManager::Get().ToAbsolute(sourceRel)))));
            if (loadedMesh.GetVertexCount() == 0) continue;
            const auto& verts = loadedMesh.GetVertices();
            const auto& indices = loadedMesh.GetIndices();
            if (verts.empty() || indices.size() < 3) continue;

            if (isCollisionMesh && sourceRel.rfind("terraindata://collision", 0) == 0) {
                // A terrain collides as a heightfield (physics.c ps1_heightfield).
                const Ps1TerrainMeshData* terrain = nullptr;
                for (const Ps1TerrainMeshData& candidate : data.terrainMeshes)
                    if (candidate.key == sourceRel)
                        terrain = &candidate;
                if (!terrain)
                    continue;
                const Ps1Heightfield field = BuildPs1Heightfield(terrain->size, terrain->subdivisions, terrain->heights);
                meshScaleQ12[mi] = 1;
                meshBoundsCenters[mi] = { 0, 0, 0 };
                meshBoundsRadii[mi] = 0;
                meshVertexCounts[mi] = 1;
                meshTriangleCounts[mi] = 1;
                meshHeightfield[mi] = true;
                out << "static const SVECTOR k_ps1_mesh_" << mi << "_verts[] = { { 0, 0, 0, 0 } };\n"
                    << "static const SVECTOR k_ps1_mesh_" << mi << "_norms[] = { { 0, 4096, 0, 0 } };\n"
                    << "static const ps1_mesh_tri k_ps1_mesh_" << mi << "_tris[] = { { 0u, 0u, 0u, 0, 4096, 0, 128, 255, 255, 255, 0 } };\n"
                    << "static const int16_t k_ps1_mesh_" << mi << "_heights[] = {";
                for (size_t i = 0; i < field.heights.size(); ++i)
                    out << (i % 16 == 0 ? "\n    " : " ") << field.heights[i] << ",";
                out << "\n};\nstatic const ps1_heightfield k_ps1_mesh_" << mi << "_heightfield = { "
                    << field.grid << "u, " << field.halfSize << ", " << field.cellSize << ", "
                    << field.heightUnit << ", k_ps1_mesh_" << mi << "_heights };\n\n";
                continue;
            }

            if (isCollisionMesh) {
                // Shared with the editor's play-mode physics.
                Ps1CollisionMesh collision;
                if (!BuildPs1CollisionMesh(verts, indices, !isTerrainMesh && !isProModelerMesh, collision)) {
                    MIPSYNC_WARN("PS1 collision mesh '{}' could not be built; skipped", rel);
                    continue;
                }
                meshScaleQ12[mi] = collision.scaleQ12;
                meshBoundsCenters[mi] = collision.boundsCenter;
                meshBoundsRadii[mi] = collision.boundsRadius;
                meshVertexCounts[mi] = collision.verts.size();
                meshTriangleCounts[mi] = collision.tris.size();
                out << "static const SVECTOR k_ps1_mesh_" << mi << "_verts[] = {\n";
                for (const auto& v : collision.verts)
                    out << "    { " << v[0] << ", " << v[1] << ", " << v[2] << ", 0 },\n";
                out << "};\n\nstatic const SVECTOR k_ps1_mesh_" << mi << "_norms[] = {\n";
                for (const auto& n : collision.normals)
                    out << "    { " << n[0] << ", " << n[1] << ", " << n[2] << ", 0 },\n";
                out << "};\n\nstatic const ps1_mesh_tri k_ps1_mesh_" << mi << "_tris[] = {\n";
                for (size_t ti = 0; ti < collision.tris.size(); ++ti) {
                    const auto& tri = collision.tris[ti];
                    const auto& n = collision.triNormals[ti];
                    out << "    { " << tri[0] << "u, " << tri[1] << "u, " << tri[2] << "u, "
                        << n[0] << ", " << n[1] << ", " << n[2] << ", 128, 255, 255, 255, 0 },\n";
                }
                out << "};\n\n";
                continue;
            }

            std::vector<Vertex> workVerts = verts;
            std::vector<uint32_t> workIndices = indices;
            if (!isTerrainMesh && !isProModelerMesh && !isSkinnedAnimMesh && !isRigidBoneMesh)
                AlignMeshBottom(workVerts);
            const size_t vertsBeforeWeld = workVerts.size();
            if (!isSkinnedAnimMesh && !isRigidBoneMesh)
                WeldMeshVerts(workVerts, workIndices, 1e-5f,
                              !isCollisionMesh, !isCollisionMesh);
            NormalizeNormals(workVerts);

            uint8_t subdivisionLevels =
                mi < data.meshSubdivisionLevels.size()
                    ? data.meshSubdivisionLevels[mi] : 0;
            float maxEdge = mi < data.meshSubdivisionMaxEdges.size()
                ? data.meshSubdivisionMaxEdges[mi] : 0.0f;
            /* Do not silently tessellate any mesh here. Mesh Subdivider is the
             * sole opt-in source for these values. A late blanket fallback used
             * to turn simple Prop walls into thousands of triangles and made
             * entering a room vastly more expensive than authored topology. */
            if (!isCollisionMesh && !isSkinnedAnimMesh && !isRigidBoneMesh &&
                subdivisionLevels > 0) {
                const glm::vec3 subdivisionScale =
                    mi < data.meshSubdivisionScales.size()
                        ? data.meshSubdivisionScales[mi] : glm::vec3(1.0f);
                const size_t sourceTriangleCount = workIndices.size() / 3u;
                const Mesh sourceMesh(workVerts, workIndices, false, true);
                const Mesh subdivided = Mesh::CreateSubdivided(
                    sourceMesh, subdivisionLevels, maxEdge,
                    subdivisionScale, true);
                workVerts = subdivided.GetVertices();
                workIndices = subdivided.GetIndices();
                NormalizeNormals(workVerts);
                MIPSYNC_INFO(
                    "PS1 Mesh Subdivider '{}': {} -> {} triangles (max {} levels, edge {:.3f})",
                    rel, sourceTriangleCount, workIndices.size() / 3u,
                    static_cast<int>(subdivisionLevels), maxEdge);
            }

            const float sourceHalf = MeshBBoxHalfExtent(workVerts);
            if (sourceHalf < 1e-6f) {
                MIPSYNC_WARN("PS1 mesh '{}' has zero extent; skipping", rel);
                continue;
            }
            const float sequenceHalf = isSkinnedAnimMesh
                ? std::max(skinnedSequenceHalf[animBaseKey], sourceHalf)
                : sourceHalf;
            meshScaleQ12[mi] = std::clamp(
                static_cast<int>(std::lround((sequenceHalf * kPs1UnitsPerWorld / kPs1TemplateHalf) * kPs1Q12One)),
                1,
                32767);

            const bool usedAsViewModel =
                mi < data.meshViewModelVariants.size() && data.meshViewModelVariants[mi];
            const bool usedAsOccluder =
                mi < data.meshOccluderVariants.size() && data.meshOccluderVariants[mi];
            const bool highQualityProp = IsHighQualityPs1Prop(rel);
            size_t skinnedAnimMaxTris = 320;
            size_t skinnedAnimMaxVerts = 1000;
            if (isSkinnedAnimMesh)
                FindSkinnedAnimBudget(data, rel, skinnedAnimMaxTris, skinnedAnimMaxVerts);
            if (isRigidBoneMesh)
                FindRigidBoneBudget(data, rel, skinnedAnimMaxTris, skinnedAnimMaxVerts);
            /* Animated character parts were previously duplicated wholesale
             * for two-sided rendering. Runtime backface culling then threw
             * one copy away, but still walked twice as many triangles every
             * frame. Export the corrected authored winding once; deliberate
             * two-sided world/view-model shells keep their existing path. */
            const bool skinnedAnimDoubleSided = false;
            const bool rigidBoneDoubleSided = false;
            // Determine if the mesh requires double-sided rendering (e.g. thin shells).
            // View models are often authored as thin/partial meshes; force a
            // reversed copy so close first-person weapons do not lose faces.
            const bool needsDoubleSided =
                !isCollisionMesh && !usedAsOccluder && !isTerrainMesh &&
                !isSkinnedAnimMesh && !isRigidBoneMesh &&
                (usedAsViewModel ||
                 (!isAuthoredProModelerMesh && IsOpenShellMesh(workVerts, workIndices)));

            // Dynamic budgets per mesh type to keep PS1 performance usable.
            // View models stay denser than world meshes, but cannot consume an
            // entire PS1 frame by themselves; double-sided meshes are budgeted
            // after considering the reversed winding copy.
            const size_t meshMaxTris =
                isCollisionMesh ? 768 : (usedAsOccluder ? 192 :
                (isRigidBoneMesh ? skinnedAnimMaxTris :
                 (isTerrainMesh ? 1200 : (isSkinnedAnimMesh ? skinnedAnimMaxTris : (usedAsViewModel ? 5000 : (highQualityProp ? 12000 : (needsDoubleSided ? 6500 : kMaxTris)))))));
            const size_t meshMaxVerts =
                isCollisionMesh ? 1024 : (usedAsOccluder ? 320 :
                (isRigidBoneMesh ? skinnedAnimMaxVerts :
                 (isTerrainMesh ? 1300 : (isSkinnedAnimMesh ? skinnedAnimMaxVerts : (usedAsViewModel ? 5000 : (highQualityProp ? 8000 : (needsDoubleSided ? 6500 : kMaxVerts)))))));
            const size_t simpMaxTris =
                (skinnedAnimDoubleSided || rigidBoneDoubleSided) ? skinnedAnimMaxTris : (needsDoubleSided ? (meshMaxTris / 2) : meshMaxTris);

            float meshTiling[2] = { 1.0f, 1.0f };
            float meshOffset[2] = { 0.0f, 0.0f };
            bool exportUvs = false;
            bool bakedUvRepeats = false;
            FindMeshUvTransform(
                data, rel, meshTiling, meshOffset, exportUvs, &bakedUvRepeats);
            if (usedAsOccluder)
                exportUvs = false;

            const bool overBudget =
                (workVerts.size() > meshMaxVerts) || ((workIndices.size() / 3) > simpMaxTris);
            if (isSkinnedAnimMesh && overBudget) {
                outError = "animated mesh exceeded stable sequence topology budget: " + rel;
                MIPSYNC_ERROR("PS1 animated mesh '{}' exceeded its sequence topology budget; "
                              "per-pose simplification would invalidate shared indices", rel);
                return false;
            }
            SimplifiedMesh simp;
            if (!overBudget) {
                simp = SimplifiedMesh{ workVerts, workIndices };
            } else {
                simp = SimplifyToBudget(
                    workVerts, workIndices, meshMaxVerts, simpMaxTris,
                    sourceHalf, exportUvs);
            }
            if (simp.verts.empty() || simp.indices.empty()) {
                MIPSYNC_WARN("PS1 mesh '{}' simplify failed; retrying spatial decimation", rel);
                simp = exportUvs
                    ? SpatialDecimateToBudgetPreserveUvs(workVerts, workIndices, meshMaxVerts, simpMaxTris)
                    : SpatialDecimateTriangles(workVerts, workIndices, simpMaxTris);
            }
            if ((simp.verts.empty() || simp.indices.empty() || !MeshWithinBudget(simp, meshMaxVerts, simpMaxTris)) &&
                isRigidBoneMesh) {
                MIPSYNC_WARN("PS1 mesh '{}' using clustered rigid-mesh fallback", rel);
                simp = ClusterDecimateToBudget(workVerts, workIndices, meshMaxVerts, simpMaxTris);
            }
            if ((simp.verts.empty() || simp.indices.empty() || !MeshWithinBudget(simp, meshMaxVerts, simpMaxTris)) &&
                (isSkinnedAnimMesh || isRigidBoneMesh)) {
                MIPSYNC_WARN("PS1 mesh '{}' using strict triangle-budget fallback", rel);
                simp = SelectTrianglesToBudget(workVerts, workIndices, meshMaxVerts, simpMaxTris);
            }
            if (simp.verts.empty() || simp.indices.empty()) {
                MIPSYNC_ERROR("PS1 mesh '{}' could not be decimated; skipped", rel);
                continue;
            }

            /* Preserve repeat boundaries before 8-bit UV quantization. A 1.0
             * endpoint must stay on the last texel instead of wrapping to 0;
             * cards otherwise collapse to a one-texel strip. Baked materials
             * carry eight repeats per cell; ordinary materials carry one. */
            if (exportUvs && (bakedUvRepeats || (!isSkinnedAnimMesh && !isRigidBoneMesh))) {
                const size_t sourceTriangles = simp.indices.size() / 3u;
                const size_t repeatTriangleBudget = meshMaxTris;
                const size_t repeatVertexBudget = meshMaxVerts;
                const SimplifiedMesh unsplit = simp;
                const float repeatSpan = bakedUvRepeats ? kPs1BakedTextureRepeats : 1.f;
                float packedOffset[2] = { meshOffset[0], meshOffset[1] };
                /* ProModeler planar UVs are commonly centred around zero.
                 * After packing eight identical repeats into one texture,
                 * that needlessly places the mesh across the packed cell's
                 * zero seam and forces extra polygons. An integer source-UV
                 * shift is visually identical for a repeating texture; use it
                 * to fit any range narrower than the atlas into one cell. */
                for (int axis = 0; axis < 2; ++axis) {
                    float minUv = std::numeric_limits<float>::max();
                    float maxUv = std::numeric_limits<float>::lowest();
                    for (const Vertex& vertex : simp.verts) {
                        const float sourceUv = axis == 0 ? vertex.uv.x : vertex.uv.y;
                        const float transformed =
                            sourceUv * meshTiling[axis] + meshOffset[axis];
                        minUv = std::min(minUv, transformed);
                        maxUv = std::max(maxUv, transformed);
                    }
                    if (maxUv - minUv < repeatSpan - 1e-4f) {
                        const float shift = std::ceil(-minUv + 1e-5f);
                        if (minUv + shift >= -1e-4f &&
                            maxUv + shift < repeatSpan - 1e-4f) {
                            packedOffset[axis] += shift;
                        }
                    }
                }
                const float splitTiling[2] = {
                    meshTiling[0] / repeatSpan,
                    meshTiling[1] / repeatSpan
                };
                const float splitOffset[2] = {
                    packedOffset[0] / repeatSpan,
                    packedOffset[1] / repeatSpan
                };
                const bool repeatSplit = SplitProModelerUvRepeats(
                    simp, splitTiling, splitOffset,
                    repeatTriangleBudget, repeatVertexBudget);
                if (repeatSplit) {
                    WeldMeshVerts(simp.verts, simp.indices, 1e-5f, true);
                    MIPSYNC_INFO(
                        "PS1 mesh UV repeats '{}': {} triangles -> {} tiled triangles (authored density)",
                        rel, sourceTriangles, simp.indices.size() / 3u);
                    meshTiling[0] = meshTiling[1] = 1.0f;
                    meshOffset[0] = meshOffset[1] = 0.0f;
                } else {
                    simp = unsplit;
                    for (Vertex& vertex : simp.verts) {
                        vertex.uv.x =
                            (vertex.uv.x * meshTiling[0] + meshOffset[0]) /
                            repeatSpan;
                        vertex.uv.y =
                            (vertex.uv.y * meshTiling[1] + meshOffset[1]) /
                            repeatSpan;
                    }
                    meshTiling[0] = meshTiling[1] = 1.0f;
                    meshOffset[0] = meshOffset[1] = 0.0f;
                    MIPSYNC_WARN(
                        "PS1 mesh UV repeat split exceeded mesh budget for '{}'; using wrapped UV fallback at authored density",
                        rel);
                }
            }

            RefitMeshHalfExtent(simp.verts, sourceHalf);
            if (isSkinnedAnimMesh) {
                // Animation samples share triangle indices, UVs and position
                // references. Even a temporarily zero-area face must retain
                // its vertices: compacting a pose renumbers later samples.
                NormalizeNormals(simp.verts);
            } else {
                FinalizeExportedMesh(simp);
            }
            bool forceFlip = false;
            bool useForceFlip = false;
            if (isSkinnedAnimMesh) {
                auto it = skinnedAnimFlippedCache.find(animBaseKey);
                if (it != skinnedAnimFlippedCache.end()) {
                    forceFlip = it->second;
                    useForceFlip = true;
                }
            }

            const bool globallyInverted = FixTriangleWindingForPs1(simp.verts, simp.indices, forceFlip, useForceFlip);

            if (isSkinnedAnimMesh && !useForceFlip) {
                skinnedAnimFlippedCache[animBaseKey] = globallyInverted;
            }
            // Spatially reduced viewmodels retain their shell workaround.
            // Characters retain authored surface endpoints and winding; adding
            // opposed faces only to the first pose would change shared topology
            // and misalign all later pose normals (or silently truncate faces).
            if (isSkinnedAnimMesh && usedAsViewModel && !shareSkinnedTopology)
                DuplicateOpposedTriangles(simp.verts, simp.indices);
            if (needsDoubleSided || skinnedAnimDoubleSided || rigidBoneDoubleSided) {
                DuplicateTrianglesDoubleSided(simp.indices);
            }
            if (isAuthoredProModelerMesh && !isCollisionMesh) {
                const size_t quadPairCount = ReorderTrianglesForPs1Quads(simp);
                if (quadPairCount > 0u) {
                    MIPSYNC_INFO(
                        "PS1 native quad order '{}': {} triangle pairs ({:.1f}% fewer GPU primitives)",
                        rel, quadPairCount,
                        100.0f * static_cast<float>(quadPairCount) /
                            static_cast<float>(simp.indices.size() / 3u));
                }
            }
            if (simp.verts.empty() || simp.indices.empty()) {
                MIPSYNC_ERROR("PS1 mesh '{}' has no valid triangles after cull; skipped", rel);
                continue;
            }

            // Fit longest AABB axis to +/-64 PSX template (cube contract).
            const float exportHalf = isSkinnedAnimMesh
                ? std::max(sequenceHalf, 1e-6f)
                : std::max(MeshBBoxHalfExtent(simp.verts), 1e-6f);
            const float toTemplate = kPs1TemplateHalf / exportHalf;

            const size_t vcount = std::min(simp.verts.size(), meshMaxVerts);
            const size_t tcount = std::min(simp.indices.size() / 3, meshMaxTris);
            if (vcount == 0 || tcount == 0) {
                MIPSYNC_ERROR("PS1 mesh '{}' has no triangles after decimation; skipped", rel);
                continue;
            }
            meshVertexCounts[mi] = vcount;
            meshTriangleCounts[mi] = shareSkinnedTopology
                ? meshTriangleCounts[topologyBase] : tcount;

            glm::vec3 templateMin = simp.verts[0].position * toTemplate;
            glm::vec3 templateMax = templateMin;
            for (size_t vi = 1; vi < vcount; ++vi) {
                const glm::vec3 templatePosition = simp.verts[vi].position * toTemplate;
                templateMin = glm::min(templateMin, templatePosition);
                templateMax = glm::max(templateMax, templatePosition);
            }
            const glm::vec3 templateCenter = (templateMin + templateMax) * 0.5f;
            const float templateRadius = glm::length((templateMax - templateMin) * 0.5f);
            for (int axis = 0; axis < 3; ++axis) {
                meshBoundsCenters[mi][static_cast<size_t>(axis)] =
                    static_cast<int16_t>(ClampI16(static_cast<int>(std::lround(
                        templateCenter[static_cast<size_t>(axis)]))));
            }
            meshBoundsRadii[mi] = static_cast<uint16_t>(std::clamp(
                static_cast<int>(std::ceil(templateRadius)), 1, 32767));

            if (overBudget || workVerts.size() != vertsBeforeWeld) {
                MIPSYNC_INFO("PS1 mesh '{}' export: {}v/{}t -> welded {}v/{}t -> {}v/{}t (budget {}v/{}t)",
                            rel,
                            verts.size(), (indices.size() / 3),
                            workVerts.size(), (workIndices.size() / 3),
                            vcount, tcount,
                            meshMaxVerts, meshMaxTris);
            }

            out << "static const SVECTOR k_ps1_mesh_" << mi << "_verts[] = {\n";
            int clamped = 0;
            for (size_t vi = 0; vi < vcount; ++vi) {
                const glm::vec3& p = simp.verts[vi].position;
                const int rawx = static_cast<int>(std::round(p.x * toTemplate));
                const int rawy = static_cast<int>(std::round(p.y * toTemplate));
                const int rawz = static_cast<int>(std::round(p.z * toTemplate));
                const int vx = ClampI16(rawx);
                const int vy = ClampI16(rawy);
                const int vz = ClampI16(rawz);
                if (vx != rawx || vy != rawy || vz != rawz) ++clamped;
                out << "    { " << vx << ", " << vy << ", " << vz << ", 0 },\n";
            }
            out << "};\n\n";
            if (clamped > 0) {
                MIPSYNC_WARN("PS1 mesh '{}' SVECTOR clamped {} / {} vertices (sourceHalf={:.4f})",
                             rel, clamped, vcount, sourceHalf);
            }

            /* UV/material seams duplicate many vertices. Static/rigid meshes
             * may share equal positions directly. For baked vertex animation,
             * however, two vertices that overlap in the bind frame can carry
             * different skin weights and separate later (notably hands and
             * feet). Only share them when their quantised trajectory matches
             * in every compatible animation frame. This also makes sharing
             * safe while the runtime interpolates between animation meshes. */
            if (isRigidBoneMesh ||
                (!isSkinnedAnimMesh && !isCollisionMesh) ||
                (isSkinnedAnimMesh && !shareSkinnedTopology)) {
                struct TrajectoryFrame {
                    const Ps1SkinnedAnimMeshData* mesh = nullptr;
                    float toTemplate = 1.0f;
                };
                std::vector<TrajectoryFrame> trajectoryFrames;
                bool canShareAnimatedPositions =
                    isSkinnedAnimMesh && !overBudget &&
                    simp.verts.size() == workVerts.size() &&
                    vcount == simp.verts.size();
                if (canShareAnimatedPositions) {
                    for (const Ps1SkinnedAnimMeshData& frame : data.skinnedAnimMeshes) {
                        if (frame.positions.size() != vcount * 3u)
                            continue;
                        const size_t frameHash = frame.key.find('#');
                        const std::string frameBase = frameHash == std::string::npos
                            ? frame.key : frame.key.substr(0, frameHash);
                        const auto halfIt = skinnedSequenceHalf.find(frameBase);
                        if (halfIt == skinnedSequenceHalf.end())
                            continue;
                        trajectoryFrames.push_back({
                            &frame,
                            kPs1TemplateHalf / std::max(halfIt->second, 1e-6f)
                        });
                    }
                    canShareAnimatedPositions = !trajectoryFrames.empty();
                }

                auto sameAnimatedTrajectory = [&](uint16_t a, uint16_t b) {
                    for (const TrajectoryFrame& trajectory : trajectoryFrames) {
                        const std::vector<float>& positions = trajectory.mesh->positions;
                        for (size_t axis = 0; axis < 3u; ++axis) {
                            const int qa = ClampI16(static_cast<int>(std::round(
                                positions[static_cast<size_t>(a) * 3u + axis] *
                                trajectory.toTemplate)));
                            const int qb = ClampI16(static_cast<int>(std::round(
                                positions[static_cast<size_t>(b) * 3u + axis] *
                                trajectory.toTemplate)));
                            if (qa != qb)
                                return false;
                        }
                    }
                    return true;
                };

                std::unordered_map<uint64_t, std::vector<uint16_t>> positionCandidates;
                positionCandidates.reserve(vcount);
                size_t canonicalPositionCount = 0;
                out << "static const uint16_t k_ps1_mesh_" << mi << "_position_refs[] = {\n";
                for (size_t vi = 0; vi < vcount; ++vi) {
                    const glm::vec3& p = simp.verts[vi].position;
                    const int vx = ClampI16(static_cast<int>(std::round(p.x * toTemplate)));
                    const int vy = ClampI16(static_cast<int>(std::round(p.y * toTemplate)));
                    const int vz = ClampI16(static_cast<int>(std::round(p.z * toTemplate)));
                    const uint64_t key =
                        static_cast<uint64_t>(static_cast<uint16_t>(vx)) |
                        (static_cast<uint64_t>(static_cast<uint16_t>(vy)) << 16u) |
                        (static_cast<uint64_t>(static_cast<uint16_t>(vz)) << 32u);
                    uint16_t reference = static_cast<uint16_t>(vi);
                    std::vector<uint16_t>& candidates = positionCandidates[key];
                    if (!isSkinnedAnimMesh || canShareAnimatedPositions) {
                        for (uint16_t candidate : candidates) {
                            if (!isSkinnedAnimMesh ||
                                sameAnimatedTrajectory(candidate, static_cast<uint16_t>(vi))) {
                                reference = candidate;
                                break;
                            }
                        }
                    }
                    /* Splitting faces at UV repeat lines can leave the two
                     * sides of one cut a fixed-point unit apart. Share one
                     * projection for them, so the runtime needs no
                     * per-triangle inflation (which itself opens pinholes
                     * between thin far triangles) to hide the seam. */
                    if (reference == vi && !isSkinnedAnimMesh) {
                        for (int dz = -1; dz <= 1 && reference == vi; ++dz)
                            for (int dy = -1; dy <= 1 && reference == vi; ++dy)
                                for (int dx = -1; dx <= 1 && reference == vi; ++dx) {
                                    if (!dx && !dy && !dz) continue;
                                    const uint64_t neighbourKey =
                                        static_cast<uint64_t>(static_cast<uint16_t>(vx + dx)) |
                                        (static_cast<uint64_t>(static_cast<uint16_t>(vy + dy)) << 16u) |
                                        (static_cast<uint64_t>(static_cast<uint16_t>(vz + dz)) << 32u);
                                    const auto found = positionCandidates.find(neighbourKey);
                                    if (found != positionCandidates.end() && !found->second.empty())
                                        reference = found->second.front();
                                }
                        if (reference != vi) {
                            out << "    " << reference << "u,\n";
                            continue;
                        }
                    }
                    if (reference == vi) {
                        candidates.push_back(reference);
                        ++canonicalPositionCount;
                    }
                    out << "    " << reference << "u,\n";
                }
                out << "};\n\n";
                if (isSkinnedAnimMesh) {
                    MIPSYNC_INFO(
                        "PS1 animated position sharing '{}': {} / {} canonical trajectories across {} frames",
                        rel, canonicalPositionCount, vcount, trajectoryFrames.size());
                }
            }

            if (isSkinnedAnimMesh && !usedAsViewModel) {
                out << "static const SVECTOR k_ps1_mesh_" << mi << "_face_norms[] = {\n";
                for (size_t ti = 0; ti < tcount; ++ti) {
                    glm::vec3 normal;
                    ComputeTriNormal(simp.verts[simp.indices[ti * 3]].position,
                        simp.verts[simp.indices[ti * 3 + 1]].position,
                        simp.verts[simp.indices[ti * 3 + 2]].position, normal);
                    out << "    { " << float_to_norm12_4(normal.x) << ", "
                        << float_to_norm12_4(normal.y) << ", "
                        << float_to_norm12_4(normal.z) << ", 0 },\n";
                }
                out << "};\n\n";
            }
            if (!shareSkinnedTopology) {
            // Vertex normals (12.4 fixed; ONE=4096). Keep in mesh local space.
            out << "static const SVECTOR k_ps1_mesh_" << mi << "_norms[] = {\n";
            for (size_t vi = 0; vi < vcount; ++vi) {
                glm::vec3 n = simp.verts[vi].normal;
                const float len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
                if (!(len > 1e-6f)) n = glm::vec3(0.0f, 1.0f, 0.0f);
                else n /= len;
                const int nx = float_to_norm12_4(n.x);
                const int ny = float_to_norm12_4(n.y);
                const int nz = float_to_norm12_4(n.z);
                out << "    { " << nx << ", " << ny << ", " << nz << ", 0 },\n";
            }
            out << "};\n\n";

            if (exportUvs) {
                int texWidth = 64;
                int texHeight = 64;

                std::string texPath;
                int maxTexSize = 64;
                for (const auto& e : data.entities) {
                    if (e.meshKind == 4 && e.textureIndex > 0 &&
                        (e.meshPath == rel || SameSkinnedAnimSequence(e.meshPath, rel) ||
                         SameSkinnedAnimSequence(e.vertexIdleMeshPath, rel) ||
                         SameSkinnedAnimSequence(e.vertexWalkMeshPath, rel) ||
                         SameSkinnedAnimSequence(e.vertexAimMeshPath, rel) ||
                         SameSkinnedAnimSequence(e.vertexTriggerMeshPath, rel))) {
                        if (e.textureIndex <= data.texturePaths.size()) {
                            texPath = data.texturePaths[e.textureIndex - 1];
                            if (e.textureIndex <= data.textureMaxSizes.size())
                                maxTexSize = data.textureMaxSizes[e.textureIndex - 1];
                        }
                        break;
                    }
                }

                if (!texPath.empty()) {
                    const bool bakedTexture = texPath.rfind(kPs1BakedTexturePrefix, 0) == 0;
                    const int repeats = bakedTexture ? 8 : 1;
                    maxTexSize /= repeats;
                    if (bakedTexture)
                        texPath.erase(0, std::char_traits<char>::length(kPs1BakedTexturePrefix));
                    std::string absPath = AssetManager::Get().ToAbsolute(texPath);
                    int w = 0, h = 0, comp = 0;
                    const auto textureBytes = AssetFiles::Exists(PathUtf8::FromString(absPath))
                        ? AssetFiles::Read(PathUtf8::FromString(absPath)) : AssetFiles::Bytes{};
                    if (stbi_info_from_memory(textureBytes.data(), static_cast<int>(textureBytes.size()), &w, &h, &comp)) {
                        // Match the actual resized TIM, including baked repeats.
                        if (w > maxTexSize || h > maxTexSize) {
                            float scale = static_cast<float>(maxTexSize) / static_cast<float>(std::max(w, h));
                            w = std::max(1, static_cast<int>(std::lround(static_cast<float>(w) * scale)));
                            h = std::max(1, static_cast<int>(std::lround(static_cast<float>(h) * scale)));
                        }
                        // Round even up
                        w = (w < 2) ? 2 : ((w + 1) & ~1);
                        h = (h < 2) ? 2 : ((h + 1) & ~1);
                        texWidth = w * repeats;
                        texHeight = h * repeats;
                    } else {
                        // Fallback if stbi_info fails
                        auto texPtr = AssetManager::Get().GetTexture(texPath);
                        if (texPtr) {
                            int w2 = texPtr->GetWidth();
                            int h2 = texPtr->GetHeight();
                            if (w2 > maxTexSize || h2 > maxTexSize) {
                                float scale = static_cast<float>(maxTexSize) / static_cast<float>(std::max(w2, h2));
                                w2 = std::max(1, static_cast<int>(std::lround(static_cast<float>(w2) * scale)));
                                h2 = std::max(1, static_cast<int>(std::lround(static_cast<float>(h2) * scale)));
                            }
                            w2 = (w2 < 2) ? 2 : ((w2 + 1) & ~1);
                            h2 = (h2 < 2) ? 2 : ((h2 + 1) & ~1);
                            texWidth = w2 * repeats;
                            texHeight = h2 * repeats;
                        }
                    }
                }

                // Per-face materials may use textures of another size than
                // the entity's; their vertices carry the slot in alpha.
                std::map<uint8_t, std::pair<int, int>> faceTextureSizes;
                out << "static const ps1_uv8 k_ps1_mesh_" << mi << "_uvs[] = {\n";
                for (size_t vi = 0; vi < vcount; ++vi) {
                    const glm::vec2& uv = simp.verts[vi].uv;
                    const float fu = uv.x * meshTiling[0] + meshOffset[0];
                    const float fv = uv.y * meshTiling[1] + meshOffset[1];
                    int width = texWidth, height = texHeight;
                    if (isProModelerMesh) {
                        const uint8_t faceTexture = ProModelerFaceTextureIndex(
                            data, sourceRel, ToByte01(simp.verts[vi].color.a));
                        if (faceTexture != 0) {
                            auto [it, inserted] = faceTextureSizes.try_emplace(faceTexture, texWidth, texHeight);
                            if (inserted)
                                ExportedTextureSize(data, faceTexture, it->second.first, it->second.second);
                            width = it->second.first;
                            height = it->second.second;
                        }
                    }
                    out << "    { " << static_cast<int>(UvToPsxU(fu, width)) << ", "
                        << static_cast<int>(UvToPsxV(fv, height)) << " },\n";
                }
                out << "};\n\n";
            }

            // The first half of simp.indices are original triangles; the second
            // half are reversed-winding copies from DuplicateTrianglesDoubleSided.
            // Both copies must use the OUTWARD-facing normal for GTE lighting.
            // The reversed copies' cross product points inward, so we negate it.
            float terrainMinY = 0.0f;
            float terrainMaxY = 0.0f;
            if (isTerrainMesh && !simp.verts.empty()) {
                terrainMinY = terrainMaxY = simp.verts[0].position.y;
                for (const auto& v : simp.verts) {
                    terrainMinY = std::min(terrainMinY, v.position.y);
                    terrainMaxY = std::max(terrainMaxY, v.position.y);
                }
            }
            out << "static const ps1_mesh_tri k_ps1_mesh_" << mi << "_tris[] = {\n";
            for (size_t ti = 0; ti < tcount; ++ti) {
                const uint32_t i0 = simp.indices[ti * 3 + 0];
                const uint32_t i1 = simp.indices[ti * 3 + 1];
                const uint32_t i2 = simp.indices[ti * 3 + 2];
                if (i0 >= vcount || i1 >= vcount || i2 >= vcount) continue;
                glm::vec3 n;
                const glm::vec3 a = simp.verts[i0].position * toTemplate;
                const glm::vec3 b = simp.verts[i1].position * toTemplate;
                const glm::vec3 c = simp.verts[i2].position * toTemplate;
                ComputeTriNormal(a, b, c, n);
                const glm::vec3 center = (simp.verts[i0].position + simp.verts[i1].position + simp.verts[i2].position) / 3.0f;
                const uint8_t shade =
                    isTerrainMesh ? TerrainTriShade(n, center, terrainMinY, terrainMaxY) :
                    (isRigidBoneMesh ? RigidLightDirectionBin(n) : 128);
                if (isRigidBoneMesh && shade < 27u)
                    meshRigidLightBinMasks[mi] |= (1u << shade);
                const glm::vec4 triColor = (isTerrainMesh || isProModelerMesh)
                    ? (simp.verts[i0].color + simp.verts[i1].color + simp.verts[i2].color) / 3.0f
                    : glm::vec4(1.0f);
                const uint8_t faceTextureIndex = isProModelerMesh
                    ? ProModelerFaceTextureIndex(
                        data, sourceRel, ToByte01(triColor.a))
                    : 0u;
                // The cross product of the swapped vertices for reversed-winding copies
                // naturally points inward, which is correct for interior lighting.
                out << "    { " << i0 << "u, " << i1 << "u, " << i2 << "u, "
                    << float_to_norm12_4(n.x) << ", "
                    << float_to_norm12_4(n.y) << ", "
                    << float_to_norm12_4(n.z) << ", "
                    << static_cast<int>(shade) << ", "
                    << static_cast<int>(ToByte01(triColor.r)) << ", "
                    << static_cast<int>(ToByte01(triColor.g)) << ", "
                    << static_cast<int>(ToByte01(triColor.b)) << ", "
                    << static_cast<int>(faceTextureIndex) << " },\n";
            }
            out << "};\n\n";
            if (isVertexLitTerrain) {
                // Paint and layer colour per vertex (255 = white); the runtime
                // lights each vertex with the scene lights and interpolates.
                out << "static const uint8_t k_ps1_mesh_" << mi << "_vertex_colors[] = {\n";
                for (size_t vi = 0; vi < vcount; ++vi) {
                    const Vertex& v = simp.verts[vi];
                    out << "    " << static_cast<int>(ToByte01(v.color.r)) << ", "
                        << static_cast<int>(ToByte01(v.color.g)) << ", "
                        << static_cast<int>(ToByte01(v.color.b)) << ",\n";
                }
                out << "};\n\n";
                meshVertexLit[mi] = true;
            }
            }
        }

        out << "const ps1_mesh g_ps1_meshes[] = {\n";
        for (size_t mi = 0; mi < data.meshPaths.size(); ++mi) {
            const std::string& rel = data.meshPaths[mi];
            const std::string sourceRel = CollisionMeshSourceKey(rel);
            float tiling[2] = { 1.0f, 1.0f };
            float offset[2] = { 0.0f, 0.0f };
            bool exportUvs = false;
            FindMeshUvTransform(data, rel, tiling, offset, exportUvs);
            const bool isTerrainMesh = IsTerrainMeshKey(rel);
            const bool isSmoothMesh = rel.rfind("primitivesphere://", 0) == 0;
            const bool hasStaticPositionRefs =
                !IsCollisionMeshKey(rel) &&
                !IsSkinnedAnimMeshKey(rel);
            const size_t topologyMi = IsSkinnedAnimMeshKey(rel) &&
                                      mi < skinnedTopologyBase.size() &&
                                      skinnedTopologyBase[mi] != SIZE_MAX
                ? skinnedTopologyBase[mi] : mi;
            std::string meshFlags = "0";
            if (meshVertexLit[mi])
                meshFlags = "PS1_MESH_FLAG_VERTEX_LIT";
            else if (isTerrainMesh)
                meshFlags = "PS1_MESH_FLAG_TERRAIN";
            if (isSmoothMesh)
                meshFlags = meshFlags == "0" ? "PS1_MESH_FLAG_SMOOTH"
                                             : meshFlags + " | PS1_MESH_FLAG_SMOOTH";
            out << "    { k_ps1_mesh_" << mi << "_verts, "
                << " k_ps1_mesh_" << topologyMi << "_norms, "
                << " (uint16_t)(sizeof(k_ps1_mesh_" << mi << "_verts)/sizeof(k_ps1_mesh_" << mi << "_verts[0])), "
                << (exportUvs ? ("k_ps1_mesh_" + std::to_string(topologyMi) + "_uvs") : std::string("0"))
                << ", "
                << (IsRigidBoneMeshKey(rel)
                        ? ("k_ps1_mesh_" + std::to_string(mi) + "_position_refs")
                        : (hasStaticPositionRefs
                            ? ("k_ps1_mesh_" + std::to_string(mi) + "_position_refs")
                            : (IsSkinnedAnimMeshKey(rel)
                            ? ("k_ps1_mesh_" + std::to_string(topologyMi) + "_position_refs")
                            : std::string("0"))))
                << ", "
                << " k_ps1_mesh_" << topologyMi << "_tris, "
                << " (uint16_t)(sizeof(k_ps1_mesh_" << topologyMi << "_tris)/sizeof(k_ps1_mesh_" << topologyMi << "_tris[0])), "
                << meshScaleQ12[mi] << ", "
                << meshBoundsCenters[mi][0] << ", "
                << meshBoundsCenters[mi][1] << ", "
                << meshBoundsCenters[mi][2] << ", "
                << meshBoundsRadii[mi] << ", "
                << meshFlags << ", "
                << meshRigidLightBinMasks[mi] << "u, "
                << (IsSkinnedAnimMeshKey(rel) &&
                    !(mi < data.meshViewModelVariants.size() && data.meshViewModelVariants[mi])
                    ? "k_ps1_mesh_" + std::to_string(mi) + "_face_norms" : "0")
                << ", "
                << (meshVertexLit[mi] ? "k_ps1_mesh_" + std::to_string(mi) + "_vertex_colors" : std::string("0"))
                << ", "
                << (meshHeightfield[mi] ? "&k_ps1_mesh_" + std::to_string(mi) + "_heightfield" : std::string("0"))
                << " },\n";
        }
        out << "};\n";
        out << "const unsigned int g_ps1_mesh_count = " << data.meshPaths.size() << "u;\n";

        // Reserve cache space per entity instance, taking the largest frame
        // across all its clips. Summing every baked frame overallocates RAM;
        // counting unique meshes alone underallocates for repeated props.
        size_t cachedVertices = 0;
        size_t cachedTriangles = 0;
        for (const auto& entity : data.entities) {
            if (entity.meshKind != 4 || entity.meshIndex == 0 ||
                entity.renderPreset == 3 || entity.rigidAnimFrameCount != 0)
                continue;
            size_t vertices = 0;
            size_t triangles = 0;
            auto includeRange = [&](uint16_t first, uint16_t count) {
                if (first == 0) return;
                for (size_t frame = 0; frame < count; ++frame) {
                    const size_t index = static_cast<size_t>(first) - 1u + frame;
                    if (index >= meshVertexCounts.size()) break;
                    vertices = std::max(vertices, meshVertexCounts[index]);
                    triangles = std::max(triangles, meshTriangleCounts[index]);
                }
            };
            includeRange(entity.meshIndex, 1);
            includeRange(entity.vertexAnimFirstMeshIndex, entity.vertexAnimFrameCount);
            includeRange(entity.vertexIdleFirstMeshIndex, entity.vertexIdleFrameCount);
            includeRange(entity.vertexWalkFirstMeshIndex, entity.vertexWalkFrameCount);
            includeRange(entity.vertexAimFirstMeshIndex, entity.vertexAimFrameCount);
            includeRange(entity.vertexTriggerFirstMeshIndex, entity.vertexTriggerFrameCount);
            cachedVertices += vertices;
            cachedTriangles += triangles;
        }
        const size_t vertexCacheCap = std::clamp<size_t>(cachedVertices, 1, 16384);
        const size_t triangleCacheCap = std::clamp<size_t>(cachedTriangles, 1, 16384);
        const fs::path limitsPath = cPath.parent_path() / "render_limits.h";
        std::ofstream limits(limitsPath, std::ios::trunc);
        limits << "/* Auto-generated by Mipsync PS1SceneExport. */\n"
                  "#ifndef MIPSYNC_GENERATED_RENDER_LIMITS_H\n"
                  "#define MIPSYNC_GENERATED_RENDER_LIMITS_H\n"
                  "#define PS1_STATIC_VERTEX_CACHE_TOTAL " << vertexCacheCap << "\n"
                  "#define PS1_STATIC_TRI_CACHE_TOTAL " << triangleCacheCap << "\n"
                  "#endif\n";
        if (!limits.good()) {
            outError = "failed to write render_limits.h: " + PathUtf8::ToString(limitsPath);
            return false;
        }
        MIPSYNC_INFO("PS1 render vertex/triangle pools: {} vertices, {} triangles ({} bytes)",
                     vertexCacheCap, triangleCacheCap,
                     vertexCacheCap * 30u + triangleCacheCap * 12u);
        return out.good();
    } catch (const std::exception& ex) {
        outError = ex.what();
        return false;
    }
}

} // namespace

bool BuildPs1CollisionMesh(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices,
                           bool alignBottom, Ps1CollisionMesh& out) {
    constexpr float kTemplateHalf = 1024.0f;
    constexpr float kUnitsPerWorld = 64.0f;
    constexpr float kQ12One = 4096.0f;
    constexpr size_t kMaxVerts = 1024;
    constexpr size_t kMaxTris = 768;
    out = {};
    if (vertices.empty() || indices.size() < 3)
        return false;
    std::vector<Vertex> workVerts = vertices;
    std::vector<uint32_t> workIndices = indices;
    if (alignBottom)
        AlignMeshBottom(workVerts);
    WeldMeshVerts(workVerts, workIndices, 1e-5f, false, false);
    NormalizeNormals(workVerts);
    const float sourceHalf = MeshBBoxHalfExtent(workVerts);
    if (sourceHalf < 1e-6f)
        return false;
    out.scaleQ12 = std::clamp(
        static_cast<int>(std::lround((sourceHalf * kUnitsPerWorld / kTemplateHalf) * kQ12One)), 1, 32767);

    SimplifiedMesh simp;
    if (workVerts.size() <= kMaxVerts && workIndices.size() / 3 <= kMaxTris)
        simp = SimplifiedMesh{ workVerts, workIndices };
    else
        simp = SimplifyToBudget(workVerts, workIndices, kMaxVerts, kMaxTris, sourceHalf, false);
    if (simp.verts.empty() || simp.indices.empty())
        simp = SpatialDecimateTriangles(workVerts, workIndices, kMaxTris);
    if (simp.verts.empty() || simp.indices.empty())
        return false;
    RefitMeshHalfExtent(simp.verts, sourceHalf);
    FinalizeExportedMesh(simp);
    FixTriangleWindingForPs1(simp.verts, simp.indices);
    if (simp.verts.empty() || simp.indices.empty())
        return false;

    const float toTemplate = kTemplateHalf / std::max(MeshBBoxHalfExtent(simp.verts), 1e-6f);
    if (simp.verts.size() > kMaxVerts || simp.indices.size() / 3 > kMaxTris)
        MIPSYNC_WARN("PS1 collision mesh over budget ({}v/{}t > {}v/{}t); the excess is dropped and leaves holes",
                     simp.verts.size(), simp.indices.size() / 3, kMaxVerts, kMaxTris);
    const size_t vcount = std::min(simp.verts.size(), kMaxVerts);
    const size_t tcount = std::min(simp.indices.size() / 3, kMaxTris);
    glm::vec3 lo = simp.verts[0].position * toTemplate, hi = lo;
    for (size_t vi = 0; vi < vcount; ++vi) {
        const glm::vec3 p = simp.verts[vi].position * toTemplate;
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
        out.verts.push_back({ ClampI16(static_cast<int>(std::round(p.x))),
                              ClampI16(static_cast<int>(std::round(p.y))),
                              ClampI16(static_cast<int>(std::round(p.z))) });
        glm::vec3 n = simp.verts[vi].normal;
        const float len = glm::length(n);
        n = len > 1e-6f ? n / len : glm::vec3(0.0f, 1.0f, 0.0f);
        out.normals.push_back({ float_to_norm12_4(n.x), float_to_norm12_4(n.y), float_to_norm12_4(n.z) });
    }
    const glm::vec3 center = (lo + hi) * 0.5f;
    for (int axis = 0; axis < 3; ++axis)
        out.boundsCenter[static_cast<size_t>(axis)] = ClampI16(static_cast<int>(std::lround(center[axis])));
    out.boundsRadius = static_cast<uint16_t>(std::clamp(
        static_cast<int>(std::ceil(glm::length((hi - lo) * 0.5f))), 1, 32767));
    for (size_t ti = 0; ti < tcount; ++ti) {
        const uint32_t i0 = simp.indices[ti * 3 + 0];
        const uint32_t i1 = simp.indices[ti * 3 + 1];
        const uint32_t i2 = simp.indices[ti * 3 + 2];
        if (i0 >= vcount || i1 >= vcount || i2 >= vcount)
            continue;
        glm::vec3 n;
        ComputeTriNormal(simp.verts[i0].position * toTemplate, simp.verts[i1].position * toTemplate,
                         simp.verts[i2].position * toTemplate, n);
        out.tris.push_back({ static_cast<uint16_t>(i0), static_cast<uint16_t>(i1), static_cast<uint16_t>(i2) });
        out.triNormals.push_back({ float_to_norm12_4(n.x), float_to_norm12_4(n.y), float_to_norm12_4(n.z) });
    }
    return !out.tris.empty();
}

Ps1Heightfield BuildPs1Heightfield(float size, int subdivisions, const std::vector<float>& heights) {
    Ps1Heightfield field;
    field.grid = std::clamp(subdivisions, 1, 128);
    const size_t row = static_cast<size_t>(field.grid + 1);
    const bool valid = heights.size() == row * row;
    size = std::max(size, 0.01f);
    field.halfSize = ToFixed16(size * 0.5f);
    field.cellSize = std::max<int32_t>(1, ToFixed16(size / static_cast<float>(field.grid)));
    float maxAbs = 0.0f;
    if (valid)
        for (float h : heights)
            maxAbs = std::max(maxAbs, std::abs(h));
    // As fine as int16 allows, but at least 1/1024 world unit per step.
    field.heightUnit = std::max<int32_t>(64, static_cast<int32_t>(std::ceil(maxAbs * 65536.0f / 32000.0f)));
    field.heights.assign(row * row, 0);
    if (valid)
        for (size_t i = 0; i < row * row; ++i)
            field.heights[i] = static_cast<int16_t>(std::clamp(
                std::lround(heights[i] * 65536.0f / static_cast<float>(field.heightUnit)), -32767L, 32767L));
    return field;
}

Ps1EntityWorldTransform Ps1WorldTransformFromLocals(const std::vector<std::array<glm::vec3, 3>>& rootToLeafLocals) {
    glm::mat4 matrix(1.0f);
    for (const auto& local : rootToLeafLocals) {
        Ps1ResolvedTransform transform;
        transform.position = local[0];
        transform.rotation = local[1];
        transform.scale = local[2];
        matrix = matrix * Ps1TransformMatrix(transform);
    }
    const Ps1ResolvedTransform world = DecomposePs1Transform(matrix);
    return { world.position, world.rotation, world.scale };
}


std::shared_ptr<Mesh> BuildPs1PreviewMesh(const Mesh& sourceMesh, bool preserveUvSeams) {
    return BuildPs1PreviewMeshInternal(sourceMesh, preserveUvSeams);
}

std::shared_ptr<Ps1SkinnedPreview> BuildPs1SkinnedPreview(
    const std::shared_ptr<SkeletalModelAsset>& sourceModel, int meshPartIndex, int targetTris, int targetVerts,
    const std::string& controllerPath, const std::string& state, bool viewModel) {
    if (!sourceModel) return nullptr;
    const auto& model = *sourceModel;
    auto preview = std::make_shared<Ps1SkinnedPreview>();
    preview->sourceModel = sourceModel;
    preview->meshPart = meshPartIndex;
    preview->targetTris = targetTris;
    preview->targetVerts = targetVerts;
    preview->controllerPath = controllerPath;
    preview->state = state;
    uint32_t offset = 0, count = static_cast<uint32_t>(model.sourceIndices.size());
    if (meshPartIndex >= 0 && static_cast<size_t>(meshPartIndex) < model.meshParts.size()) {
        const auto& part = model.meshParts[meshPartIndex];
        offset = part.indexOffset;
        count = part.indexCount;
    }
    if (offset >= model.sourceIndices.size()) return nullptr;
    count = std::min<uint32_t>(count, static_cast<uint32_t>(model.sourceIndices.size() - offset));
    std::vector<uint32_t> used, remap(model.sourceVertices.size(), UINT32_MAX);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t source = model.sourceIndices[offset + i];
        if (source >= remap.size()) return nullptr;
        if (remap[source] == UINT32_MAX) {
            remap[source] = static_cast<uint32_t>(used.size());
            used.push_back(source);
        }
        preview->indices.push_back(remap[source]);
    }
    if (used.empty() || preview->indices.size() < 3) return nullptr;
    glm::mat4 sampleBones[kMaxBones];
    json animator = {{"controller", controllerPath}, {"state", state}};
    // Resolve the same initial controller clip used by the PS1 vertex bake.
    const auto clips = ResolvePs1AnimatorClips(model.sourcePath, sourceModel, &animator);
    if (viewModel && clips.idle.stackIndex >= 0 && clips.idle.duration > 0.0 && clips.idle.clipModel)
        EvaluateRetargetedBoneMatrices(model, *clips.idle.clipModel, clips.idle.stackIndex, 0.0, sampleBones);
    else model.EvaluateBoneMatrices({}, 0.0, sampleBones);
    std::vector<Vertex> samples;
    samples.reserve(used.size());
    for (uint32_t source : used) samples.push_back(BakeSkinnedVertexForPs1(model, source, sampleBones));
    size_t tris = static_cast<size_t>(std::clamp(targetTris, 32, 4000));
    size_t verts = static_cast<size_t>(std::clamp(targetVerts, 64, 5000));
    if (meshPartIndex >= 0 && model.meshParts.size() > 1) {
        const size_t parts = model.meshParts.size();
        tris = std::clamp<size_t>((tris * 4 + parts - 1) / parts, 96, tris);
        verts = std::clamp<size_t>(tris * 3, 64, verts);
    }
    if (viewModel)
        ReduceSkinnedTopologyForPs1(samples, used, preview->indices, tris, verts,
                                   &preview->sourceClusters);
    else
        ReduceCharacterSurfaceForPs1(model, clips.idle.clipModel.get(), clips.idle.stackIndex,
            clips.idle.duration, samples, used, preview->indices, tris);
    if (preview->sourceClusters.empty())
        for (uint32_t source : used) preview->sourceClusters.push_back({source});
    UpdatePs1SkinnedPreview(*preview, model, sampleBones);
    return preview;
}

void UpdatePs1SkinnedPreview(Ps1SkinnedPreview& preview, const SkeletalModelAsset& model,
                            const glm::mat4* bones) {
    uint64_t hash = 14695981039346656037ULL;
    const auto* bytes = reinterpret_cast<const uint8_t*>(bones);
    for (size_t i = 0; i < std::min<size_t>(model.bones.size(), kMaxBones) * sizeof(glm::mat4); ++i)
        hash = (hash ^ bytes[i]) * 1099511628211ULL;
    if (preview.poseValid && hash == preview.poseHash) return;
    std::vector<SkinnedVertex> vertices;
    vertices.reserve(preview.sourceClusters.size());
    for (const auto& cluster : preview.sourceClusters) {
        SkinnedVertex vertex{};
        vertex.position = vertex.normal = glm::vec3(0.0f);
        vertex.uv = glm::vec2(0.0f);
        vertex.color = glm::vec4(0.0f);
        for (uint32_t source : cluster) {
            const Vertex baked = BakeSkinnedVertexForPs1(model, source, bones);
            vertex.position += baked.position;
            vertex.normal += baked.normal;
            vertex.uv += baked.uv;
            vertex.color += baked.color;
        }
        const float count = static_cast<float>(cluster.size());
        vertex.position = vertex.position / count / model.displayScale + model.displayCenter;
        vertex.uv /= count;
        vertex.color /= count;
        const float length = glm::length(vertex.normal);
        vertex.normal = length > 1e-4f ? vertex.normal / length : glm::vec3(0, 1, 0);
        // Already posed in model world space: identity skin/part transforms
        // avoid assigning a whole triangle to a different moving bone.
        vertex.boneWeights = glm::vec4(0.0f);
        vertices.push_back(vertex);
    }
    if (!preview.mesh) preview.mesh = std::make_shared<SkinnedMesh>(vertices, preview.indices);
    else preview.mesh->UpdateVertexData(vertices);
    preview.poseHash = hash;
    preview.poseValid = true;
}

std::shared_ptr<MipsyncEngine::SkinnedMesh> BuildPs1RigidBonePreview(
    const MipsyncEngine::SkeletalModelAsset& model, int meshPartIndex, bool seamFill,
    int targetTris, int targetVerts) {
    
    if (model.sourceVertices.empty() || model.sourceIndices.empty() || model.bones.empty())
        return nullptr;

    uint32_t indexOffset = 0;
    uint32_t indexCount = static_cast<uint32_t>(model.sourceIndices.size());
    if (meshPartIndex >= 0 && static_cast<size_t>(meshPartIndex) < model.meshParts.size()) {
        const auto& part = model.meshParts[static_cast<size_t>(meshPartIndex)];
        indexOffset = part.indexOffset;
        indexCount = part.indexCount;
    }
    if (indexOffset >= model.sourceIndices.size())
        return nullptr;
    indexCount = std::min<uint32_t>(indexCount, static_cast<uint32_t>(model.sourceIndices.size() - indexOffset));
    if (indexCount < 3)
        return nullptr;

    const int maxBoneIndex = static_cast<int>(std::min<size_t>(model.bones.size(), kMaxBones)) - 1;
    if (maxBoneIndex < 0)
        return nullptr;

    // This mesh is already below the low-poly character budget. Its optimized
    // topology is therefore the authored topology: do not manufacture rigid
    // joint cuts in the editor preview. Keeping the original skin weights also
    // prevents both detached chunks and the long single-bone triangle spikes
    // that a per-face rigid preview would otherwise produce.
    if ((indexCount / 3u) <= 1200u) {
        std::vector<SkinnedVertex> previewVertices;
        std::vector<uint32_t> previewIndices;
        std::unordered_map<uint32_t, uint32_t> remap;
        previewVertices.reserve(std::min<size_t>(model.sourceVertices.size(), indexCount));
        previewIndices.reserve(indexCount);
        remap.reserve(std::min<size_t>(model.sourceVertices.size(), indexCount));
        for (uint32_t ii = 0; ii < indexCount; ++ii) {
            const uint32_t sourceIndex = model.sourceIndices[indexOffset + ii];
            if (sourceIndex >= model.sourceVertices.size())
                continue;
            auto [it, inserted] = remap.emplace(
                sourceIndex, static_cast<uint32_t>(previewVertices.size()));
            if (inserted)
                previewVertices.push_back(model.sourceVertices[sourceIndex]);
            previewIndices.push_back(it->second);
        }
        if (!previewVertices.empty() && previewIndices.size() >= 3)
            return std::make_shared<MipsyncEngine::SkinnedMesh>(previewVertices, previewIndices);
    }

    RigidSplitGeometry splitGeometry =
        BuildRigidSplitGeometry(model, indexOffset, indexCount, maxBoneIndex, seamFill);
    std::unordered_map<int, std::vector<uint32_t>> initialTriangles =
        std::move(splitGeometry.triangles);

    struct TempBoneCount {
        int bone = 0;
        size_t triCount = 0;
    };
    std::vector<TempBoneCount> activeBones;
    for (auto& [b, tris] : initialTriangles) {
        if (!tris.empty()) {
            activeBones.push_back({ b, tris.size() / 3 });
        }
    }
    std::sort(activeBones.begin(), activeBones.end(), [](const TempBoneCount& a, const TempBoneCount& b) {
        return a.triCount > b.triCount;
    });

    // Keep this in sync with RegisterRigidBonePartsFromJson(). The editor
    // preview and the exported PS1 character must make the same bone cuts.
    const size_t maxRigidPartsPerSkinnedMesh = 20;
    std::unordered_set<int> keptBones;
    auto lowerBoneName = [](std::string text) {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        return text;
    };
    auto contains = [](const std::string& text, const char* needle) {
        return text.find(needle) != std::string::npos;
    };
    auto rigidBonePriority = [&](int bone) {
        if (bone < 0 || static_cast<size_t>(bone) >= model.bones.size())
            return 0;
        const std::string name = lowerBoneName(model.bones[static_cast<size_t>(bone)].name);
        if (contains(name, "thumb") || contains(name, "index") || contains(name, "middle") ||
            contains(name, "ring") || contains(name, "pinky"))
            return 0;
        if (contains(name, "leftarm") || contains(name, "rightarm"))
            return 9000;
        if (contains(name, "forearm") || contains(name, "lowerarm"))
            return 8900;
        if (contains(name, "lefthand") || contains(name, "righthand") ||
            contains(name, "wrist"))
            return 8800;
        if (contains(name, "hips") || contains(name, "pelvis"))
            return 8600;
        if (contains(name, "spine"))
            return 8500;
        if (contains(name, "neck") || contains(name, "head"))
            return 8400;
        if (contains(name, "upleg") || contains(name, "thigh"))
            return 8200;
        if (contains(name, "leftleg") || contains(name, "rightleg") ||
            contains(name, "calf") || contains(name, "shin"))
            return 8100;
        if (contains(name, "foot"))
            return 8000;
        if (contains(name, "shoulder"))
            return 7600;
        return 0;
    };
    std::vector<TempBoneCount> selectedBones = activeBones;
    std::sort(selectedBones.begin(), selectedBones.end(), [&](const TempBoneCount& a, const TempBoneCount& b) {
        const int pa = rigidBonePriority(a.bone);
        const int pb = rigidBonePriority(b.bone);
        if (pa != pb)
            return pa > pb;
        return a.triCount > b.triCount;
    });
    const size_t numKept = std::min<size_t>(selectedBones.size(), maxRigidPartsPerSkinnedMesh);
    for (size_t i = 0; i < numKept; ++i) {
        keptBones.insert(selectedBones[i].bone);
    }

    std::unordered_map<int, int> boneRedirect;
    for (int b = 0; b <= maxBoneIndex; ++b) {
        if (keptBones.count(b)) {
            boneRedirect[b] = b;
        } else {
            int curr = b;
            int redirect = -1;
            while (curr >= 0) {
                int parent = GetParentBoneIndex(model, curr);
                if (parent < 0)
                    break;
                if (keptBones.count(parent)) {
                    redirect = parent;
                    break;
                }
                curr = parent;
            }
            if (redirect < 0) {
                redirect = activeBones.empty() ? 0 : activeBones[0].bone;
            }
            boneRedirect[b] = redirect;
        }
    }

    struct BoneGroup {
        int bone = 0;
        uint32_t triCount = 0;
        uint16_t targetTris = 64;
        uint16_t targetVerts = 192;
        std::vector<uint32_t> indices;
    };
    std::unordered_map<int, BoneGroup> groups;
    for (auto& [b, tris] : initialTriangles) {
        if (tris.empty())
            continue;
        int redirect = boneRedirect[b];
        BoneGroup& group = groups[redirect];
        group.bone = redirect;
        group.triCount += static_cast<uint32_t>(tris.size() / 3);
        group.indices.insert(group.indices.end(), tris.begin(), tris.end());
    }

    std::vector<BoneGroup> ordered;
    ordered.reserve(groups.size());
    for (auto& [_, group] : groups) {
        if (group.triCount >= 1)
            ordered.push_back(std::move(group));
    }
    std::sort(ordered.begin(), ordered.end(), [](const BoneGroup& a, const BoneGroup& b) {
        return a.triCount > b.triCount;
    });

    if (ordered.empty())
        return nullptr;

    const size_t totalSourceTris = std::accumulate(
        ordered.begin(), ordered.end(), size_t{0},
        [](size_t sum, const BoneGroup& group) { return sum + static_cast<size_t>(group.triCount); });
    const size_t originalSourceTris = indexCount / 3u;
    const bool preserveLowPolyRigidMesh =
        totalSourceTris <= 1000u ||
        (originalSourceTris <= 1200u && totalSourceTris <= 1600u);
    const size_t performanceBudget = std::clamp<size_t>(
        std::min<size_t>(static_cast<size_t>(std::max(targetTris, 32)),
                         std::max<size_t>(originalSourceTris, 480u)),
        480u, 1000u);
    const size_t rigidTotalTargetTris = preserveLowPolyRigidMesh
        ? totalSourceTris
        : performanceBudget;

    for (BoneGroup& group : ordered) {
        size_t partTargetTris = group.triCount;
        if (!preserveLowPolyRigidMesh) {
            const double weight = totalSourceTris > 0
                ? static_cast<double>(group.triCount) / static_cast<double>(totalSourceTris)
                : 1.0 / static_cast<double>(ordered.size());
            const size_t weightedTarget = static_cast<size_t>(
                std::lround(static_cast<double>(rigidTotalTargetTris) * weight));
            partTargetTris = std::min<size_t>(
                group.triCount,
                std::clamp<size_t>(weightedTarget, 8, 320));
        }
        group.targetTris = static_cast<uint16_t>(partTargetTris);
        group.targetVerts = static_cast<uint16_t>(std::clamp<size_t>(partTargetTris * 3, 36, 2048));
    }

    std::vector<SkinnedVertex> finalVertices;
    std::vector<uint32_t> finalIndices;

    for (const BoneGroup& group : ordered) {
        std::vector<Vertex> localVertices;
        std::vector<uint32_t> localIndices;
        std::unordered_map<uint32_t, uint32_t> remap;

        for (uint32_t oldIndex : group.indices) {
            auto remapIt = remap.find(oldIndex);
            if (remapIt != remap.end()) {
                localIndices.push_back(remapIt->second);
                continue;
            }
            const SkinnedVertex& sv = splitGeometry.vertices[oldIndex];
            const uint32_t newIndex = static_cast<uint32_t>(localVertices.size());
            remap[oldIndex] = newIndex;
            localIndices.push_back(newIndex);

            Vertex v;
            v.position = sv.position;
            v.normal = sv.normal;
            v.uv = sv.uv;
            v.color = sv.color;
            localVertices.push_back(v);
        }

        if (localVertices.empty() || localIndices.size() < 3)
            continue;

        // Simplify to budget
        SimplifiedMesh simp;
        const float sourceHalf = std::max(MeshBBoxHalfExtent(localVertices), 1e-6f);
        const size_t meshMaxTris = group.targetTris;
        const size_t meshMaxVerts = group.targetVerts;

        simp = SimplifyToBudget(localVertices, localIndices, meshMaxVerts, meshMaxTris, sourceHalf, true);
        if (simp.verts.empty() || simp.indices.empty()) {
            simp = SpatialDecimateToBudgetPreserveUvs(localVertices, localIndices, meshMaxVerts, meshMaxTris);
        }
        if (simp.verts.empty() || simp.indices.empty() || !MeshWithinBudget(simp, meshMaxVerts, meshMaxTris)) {
            simp = ClusterDecimateToBudget(localVertices, localIndices, meshMaxVerts, meshMaxTris);
        }
        if (simp.verts.empty() || simp.indices.empty() || !MeshWithinBudget(simp, meshMaxVerts, meshMaxTris)) {
            simp = SelectTrianglesToBudget(localVertices, localIndices, meshMaxVerts, meshMaxTris);
        }
        if (simp.verts.empty() || simp.indices.empty())
            continue;

        RefitMeshHalfExtent(simp.verts, sourceHalf);
        FinalizeExportedMesh(simp);
        FixTriangleWindingForPs1(simp.verts, simp.indices);

        if (seamFill && !simp.verts.empty()) {
            glm::vec3 partMin = simp.verts.front().position;
            glm::vec3 partMax = partMin;
            for (const Vertex& vertex : simp.verts) {
                partMin = glm::min(partMin, vertex.position);
                partMax = glm::max(partMax, vertex.position);
            }
            const glm::vec3 partCenter = (partMin + partMax) * 0.5f;
            for (Vertex& vertex : simp.verts)
                vertex.position = partCenter + (vertex.position - partCenter) * 1.025f;
        }

        uint32_t vertexOffset = static_cast<uint32_t>(finalVertices.size());
        for (uint32_t idx : simp.indices) {
            finalIndices.push_back(idx + vertexOffset);
        }

        for (const auto& v : simp.verts) {
            SkinnedVertex sv;
            sv.position = v.position;
            sv.normal = v.normal;
            sv.uv = v.uv;
            sv.color = v.color;
            sv.boneIndices = glm::vec4(static_cast<float>(group.bone), 0.0f, 0.0f, 0.0f);
            sv.boneWeights = glm::vec4(1.0f, 0.0f, 0.0f, 0.0f);
            finalVertices.push_back(sv);
        }
    }

    if (finalVertices.empty() || finalIndices.size() < 3)
        return nullptr;

    return std::make_shared<MipsyncEngine::SkinnedMesh>(finalVertices, finalIndices);
}

namespace {

bool CollectPrefabRequirements(
    const json& entities, const std::string& projectRoot,
    std::map<std::string, uint32_t>& requirements, std::string& outError) {
    std::unordered_map<std::string, std::shared_ptr<CompiledModule>> cache;
    std::function<bool(const json&)> visit = [&](const json& ent) -> bool {
        std::vector<const json*> scripts;
        if (ent.contains("mipsScripts") && ent["mipsScripts"].is_array())
            for (const json& script : ent["mipsScripts"])
                if (script.is_object() && script.value("enabled", true))
                    scripts.push_back(&script);
        if (ent.contains("mipsScript") && ent["mipsScript"].is_object() &&
            ent["mipsScript"].value("enabled", true))
            scripts.push_back(&ent["mipsScript"]);
        for (const json* script : scripts) {
            if (!script->contains("path") || !(*script)["path"].is_string())
                continue;
            const std::string path = (*script)["path"].get<std::string>();
            auto cached = cache.find(path);
            if (cached == cache.end()) {
                const fs::path abs =
                    PathUtf8::FromString(projectRoot) / PathUtf8::FromString(path);
                std::vector<std::string> errors;
                auto module = MipsRuntime::CompileScriptFile(
                    PathUtf8::ToString(abs), errors);
                if (!module) {
                    // The normal script compilation pass reports the error.
                    continue;
                }
                cached = cache.emplace(path, std::move(module)).first;
            }
            const CompiledModule& module = *cached->second;
            if (module.ps1DynamicPrefabSpawn) {
                outError = "PS1 Scene.Spawn/Prewarm requires a literal prefab path "
                           "or a Prefab field: " + path;
                return false;
            }
            for (const PrefabRequirement& requirement : module.prefabRequirements) {
                std::string prefabPath = requirement.path;
                if (prefabPath.empty() && !requirement.fieldName.empty()) {
                    if (module.FindFieldIndex(requirement.fieldName) < 0) {
                        outError = "PS1 prefab path must be a literal or a Prefab field: " +
                                   path + "." + requirement.fieldName;
                        return false;
                    }
                    if (!script->contains("fields") ||
                        !(*script)["fields"].is_object() ||
                        !(*script)["fields"].contains(requirement.fieldName) ||
                        !(*script)["fields"][requirement.fieldName].is_string()) {
                        outError = "PS1 Prefab field is unset: " + path + "." +
                                   requirement.fieldName;
                        return false;
                    }
                    prefabPath = (*script)["fields"][requirement.fieldName]
                                     .get<std::string>();
                }
                if (prefabPath.empty()) {
                    outError = "PS1 Prefab field is unset: " + path + "." +
                               requirement.fieldName;
                    return false;
                }
                uint32_t requested = requirement.capacity;
                if (!requirement.capacityFieldName.empty()) {
                    // Scene value first, then the declared field default.
                    double value = 0.0;
                    const json* fields = script->contains("fields") &&
                        (*script)["fields"].is_object() ? &(*script)["fields"] : nullptr;
                    if (fields && fields->contains(requirement.capacityFieldName) &&
                        (*fields)[requirement.capacityFieldName].is_number()) {
                        value = (*fields)[requirement.capacityFieldName].get<double>();
                    } else {
                        const int index = module.FindFieldIndex(requirement.capacityFieldName);
                        if (index >= 0) {
                            const uint16_t constant = module.fields[index].defaultConstIndex;
                            if (constant < module.numberConstants.size())
                                value = module.numberConstants[constant];
                        }
                    }
                    if (value >= 1.0)
                        requested = std::max(requested, static_cast<uint32_t>(value));
                    else
                        MIPSYNC_WARN("PS1 prefab '{}': Prewarm capacity field {}.{} is {}; "
                                     "using the default", prefabPath, path,
                                     requirement.capacityFieldName, value);
                }
                if (requested > kPs1PrefabRootCap)
                    MIPSYNC_WARN("PS1 prefab '{}': requested capacity {} exceeds the "
                                 "PS1 limit {}; clamping", prefabPath, requested,
                                 kPs1PrefabRootCap);
                uint32_t& capacity = requirements[prefabPath];
                capacity = std::max(capacity, requested);
            }
        }
        if (ent.contains("children") && ent["children"].is_array())
            for (const json& child : ent["children"])
                if (!visit(child))
                    return false;
        return true;
    };
    for (const json& ent : entities)
        if (!visit(ent))
            return false;
    return true;
}

uint32_t MaxSourceId(const json& ent) {
    uint32_t result = ent.value("id", 0u);
    if (ent.contains("children") && ent["children"].is_array())
        for (const json& child : ent["children"])
            result = std::max(result, MaxSourceId(child));
    return result;
}

uint32_t AssignPrefabIds(json& ent, uint32_t nextId,
                         std::unordered_set<uint32_t>& sourceIds) {
    const uint32_t assigned = nextId++;
    ent["id"] = assigned;
    ent.erase("parent");
    ent["active"] = false;
    sourceIds.insert(assigned);
    if (ent.contains("children") && ent["children"].is_array())
        for (json& child : ent["children"])
            nextId = AssignPrefabIds(child, nextId, sourceIds);
    return nextId;
}

bool AppendPrefabCopies(
    json& root, const std::string& projectRoot,
    const std::map<std::string, uint32_t>& requirements,
    std::vector<Ps1ExportedPrefab>& outPrefabs,
    std::unordered_set<uint32_t>& prefabSourceIds,
    std::unordered_set<std::string>& appendedPaths,
    std::string& outError) {
    uint32_t nextId = 1;
    for (const json& ent : root["entities"])
        nextId = std::max(nextId, MaxSourceId(ent) + 1u);

    for (const auto& [path, requested] : requirements) {
        if (appendedPaths.contains(path))
            continue;
        const uint32_t capacity = std::clamp<uint32_t>(
            requested == 0 ? 4u : requested, 1u, kPs1PrefabRootCap);
        const fs::path absolute =
            PathUtf8::FromString(projectRoot) / PathUtf8::FromString(path);
        json prefabRoot;
        try {
            std::istringstream input(AssetFiles::ReadText(absolute));
            input >> prefabRoot;
        } catch (const std::exception& ex) {
            outError = "Cannot read PS1 prefab '" + path + "': " + ex.what();
            return false;
        }
        if (!prefabRoot.contains("entity") || !prefabRoot["entity"].is_object()) {
            outError = "Invalid PS1 prefab (missing entity): " + path;
            return false;
        }
        Ps1ExportedPrefab prefab;
        prefab.path = path;
        for (uint32_t copy = 0; copy < capacity; ++copy) {
            json clone = prefabRoot["entity"];
            nextId = AssignPrefabIds(clone, nextId, prefabSourceIds);
            prefab.rootSourceIds.push_back(clone.value("id", 0u));
            root["entities"].push_back(std::move(clone));
        }
        MIPSYNC_INFO("PS1 prefab '{}': {} runtime instance(s)", path, capacity);
        outPrefabs.push_back(std::move(prefab));
        appendedPaths.insert(path);
    }
    return true;
}

} // namespace

bool ExportPs1SceneAndScripts(const std::string& projectRoot,
                              const BuildManifest& bootManifest,
                              const std::string& generatedDir,
                              Ps1SceneExportResult& outResult,
                              std::string& outError) {
    outResult = {};
    outResult.buildSceneIndex = static_cast<unsigned int>(std::max(0, bootManifest.startupSceneIndex));
    outError.clear();

    if (AssetManager::Get().GetProjectRoot() != projectRoot)
        AssetManager::Get().SetProjectRoot(projectRoot);

    const std::string sceneRel = bootManifest.StartupScenePath();
    if (sceneRel.empty()) {
        outError = "No startup scene in build settings (Scenes In Build).";
        return false;
    }

    const fs::path scenePath = PathUtf8::FromString(projectRoot) / sceneRel;
    if (!fs::is_regular_file(scenePath)) {
        outError = "Startup scene not found: " + PathUtf8::ToString(scenePath);
        return false;
    }
    MIPSYNC_INFO("PS1 startup scene: {} (build index {})", sceneRel,
                 bootManifest.startupSceneIndex);

    try {
        std::ifstream in(scenePath);
        if (!in.is_open()) {
            outError = "Cannot open scene: " + PathUtf8::ToString(scenePath);
            return false;
        }
        json root;
        in >> root;
        // Each scene runs in a separate executable, keeping all scene assets
        // out of RAM until requested. The catalog is identical in every image.
        const fs::path catalogPath = PathUtf8::FromString(generatedDir) / "scene_catalog.h";
        fs::create_directories(catalogPath.parent_path());
        std::ofstream catalog(catalogPath, std::ios::trunc);
        catalog << "#ifndef MIPSYNC_GENERATED_SCENE_CATALOG_H\n"
                   "#define MIPSYNC_GENERATED_SCENE_CATALOG_H\n"
                   "#define MIPSYNC_BUILD_SCENE_COUNT " << bootManifest.scenesInBuild.size() << "\n"
                   "#define MIPSYNC_CURRENT_SCENE_INDEX " << outResult.buildSceneIndex << "\n"
                   "#define MIPSYNC_SAVE_GAME_ID " << json(bootManifest.companyName+"/"+bootManifest.productName).dump() << "\n"
                   "static const char* const k_mipsync_scene_paths[] = {\n";
        for (std::string path : bootManifest.scenesInBuild) {
            std::replace(path.begin(), path.end(), '\\', '/');
            catalog << "    " << json(path).dump() << ",\n";
        }
        catalog << "};\nstatic const char* const k_mipsync_scene_executables[] = {\n";
        for (size_t index = 0; index < bootManifest.scenesInBuild.size(); ++index) {
            std::ostringstream executable;
            executable << "cdrom:\\";
            if (index == 0) executable << "PSX";
            else executable << "SCN" << std::setfill('0') << std::setw(5) << index;
            executable << ".EXE;1";
            catalog << "    " << json(executable.str()).dump() << ",\n";
        }
        catalog << "};\n#endif\n";
        if (!catalog.good()) {
            outError = "Cannot write scene catalog: " + PathUtf8::ToString(catalogPath);
            return false;
        }
        if (!root.contains("entities") || !root["entities"].is_array()) {
            outError = "Invalid scene file (missing entities array).";
            return false;
        }

        std::unordered_set<uint32_t> inactiveSourceEntityIds;
        root["entities"] = FilterActivePs1Entities(
            root["entities"], inactiveSourceEntityIds);

        // Expand runtime-prefab spawns into inactive PS1 entity copies. PC
        // loads the .nprefab directly; PS1 reuses these baked instances.
        std::map<std::string, uint32_t> prefabRequirements;
        if (!CollectPrefabRequirements(root["entities"], projectRoot,
                                       prefabRequirements, outError))
            return false;
        std::unordered_set<uint32_t> prefabSourceIds;
        std::unordered_set<std::string> appendedPrefabs;
        for (int pass = 0; pass < 4; ++pass) {
            if (!AppendPrefabCopies(root, projectRoot, prefabRequirements,
                                    outResult.prefabs, prefabSourceIds,
                                    appendedPrefabs, outError))
                return false;
            const size_t before = prefabRequirements.size();
            if (!CollectPrefabRequirements(root["entities"], projectRoot,
                                           prefabRequirements, outError))
                return false;
            if (prefabRequirements.size() == before)
                break;
        }

        std::unordered_map<uint32_t, Ps1ResolvedTransform> flatWorldTransforms;
        BuildFlatWorldTransforms(root["entities"], flatWorldTransforms);
        std::unordered_map<uint32_t, Ps1ResolvedAnimator> flatAnimatorContexts;
        BuildFlatAnimatorContexts(root["entities"], flatAnimatorContexts);
        std::unordered_map<uint32_t, uint32_t> flatControlRoots;

        uint32_t nextId = 1;
        for (const json& ent : root["entities"])
            FlattenEntityJson(ent, outResult, nextId,
                              glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(1.0f),
                              &flatWorldTransforms, &flatAnimatorContexts, nullptr, 0,
                              &flatControlRoots);
        if (!prefabSourceIds.empty()) {
            for (Ps1ExportedEntity& entity : outResult.entities) {
                if (prefabSourceIds.contains(entity.sourceEntityId)) {
                    entity.active = false;
                    entity.meshEnabled = false;
                }
            }
        }
        ExtractUiElements(root, outResult);
        ExtractPostProcessFog(root, outResult);
        BuildUiGlyphs(outResult);

        // Preserve scene order and the editor's eight enabled-light limit.
        auto scanLights = [&](auto&& self, const json& e, const glm::mat4& parent) -> void {
            glm::mat4 world = parent * Ps1TransformMatrix(ReadEntityLocalTransform(e));
            const uint32_t sourceId = e.value("id", 0u);
            if (prefabSourceIds.contains(sourceId))
                return;
            if (const auto it = flatWorldTransforms.find(sourceId); it != flatWorldTransforms.end())
                world = it->second.matrix;
            if (e.contains("light") && e["light"].is_object() &&
                e["light"].value("enabled", true) && outResult.lights.size() < 8) {
                const json& lj = e["light"];
                Ps1ExportedLight light;
                light.type = static_cast<uint8_t>(std::clamp(lj.value("type", 1), 0, 2));
                for (size_t i = 0; i < outResult.entities.size(); ++i)
                    if (sourceId != 0 && outResult.entities[i].sourceEntityId == sourceId) {
                        light.entityIndex = static_cast<int>(i);
                        break;
                    }
                glm::vec3 direction = glm::vec3(world[2]); // -forward, toward the source
                if (glm::length(direction) > 0.00001f) direction = glm::normalize(direction);
                else direction = glm::vec3(0, 0, 1);
                float color[3] = { 1, 1, 1 };
                ReadVec3(lj.value("color", json::array({ 1, 1, 1 })), color);
                const float intensity = std::max(lj.value("intensity", 1.0f), 0.0f);
                for (int axis = 0; axis < 3; ++axis) {
                    light.position[axis] = world[3][axis];
                    light.direction[axis] = static_cast<int16_t>(std::round(direction[axis] * 4096));
                    light.colorQ12[axis] = static_cast<int32_t>(std::round(
                        std::clamp(color[axis] * intensity, 0.0f, 64.0f) * 4096));
                }
                light.range = light.type == 0 ? 0 : std::max(lj.value("range", 10.0f), 0.0f);
                const float outer = lj.value("spotAngle", 45.0f);
                const float inner = lj.value("spotInnerAngle", 30.0f);
                light.cosOuter = static_cast<int16_t>(std::round(std::cos(glm::radians(
                    std::clamp(outer, 1.0f, 89.0f))) * 4096));
                light.cosInner = static_cast<int16_t>(std::round(std::cos(glm::radians(
                    std::clamp(inner, 0.5f, std::max(outer, 0.5f)))) * 4096));
                outResult.lights.push_back(light);
            }
            if (e.contains("children") && e["children"].is_array())
                for (const json& child : e["children"]) self(self, child, world);
        };
        for (const json& ent : root["entities"])
            scanLights(scanLights, ent, glm::mat4(1.0f));
        if (!outResult.lights.empty()) {
            outResult.hasLight = true;
            const auto it = std::find_if(outResult.lights.begin(), outResult.lights.end(),
                [](const auto& light) { return light.type == 0; });
            const auto& legacy = it == outResult.lights.end() ? outResult.lights.front() : *it;
            for (int axis = 0; axis < 3; ++axis) {
                outResult.lightDirXYZ12_4[axis] = legacy.direction[axis];
                outResult.lightColor[axis] = ToByte01(legacy.colorQ12[axis] / 4096.0f);
                outResult.ambientColor[axis] = ToByte01(0.15f * 0.12f);
            }
        }

        // Compile scripts referenced by entities.
        std::unordered_map<std::string, size_t> moduleIndexByClass;
        std::unordered_map<std::string, std::shared_ptr<CompiledModule>> moduleByPath;

        for (auto& e : outResult.entities) {
          for (auto& script : e.scripts) {
            if (script.path.empty()) continue;

            std::shared_ptr<CompiledModule> mod;
            auto cached = moduleByPath.find(script.path);
            if (cached != moduleByPath.end()) {
                mod = cached->second;
            } else {
                const fs::path absScript =
                    PathUtf8::FromString(projectRoot) / PathUtf8::FromString(script.path);
                std::vector<std::string> compileErrors;
                mod = MipsRuntime::CompileScriptFile(PathUtf8::ToString(absScript), compileErrors);
                if (!mod || !compileErrors.empty()) {
                    std::ostringstream message;
                    message << "PS1 script compilation failed for " << script.path;
                    for (const auto& err : compileErrors)
                        message << "\n - " << err;
                    outError = message.str();
                    return false;
                }
                moduleByPath[script.path] = mod;
            }

            script.className = mod->className;
            if (moduleIndexByClass.find(mod->className) == moduleIndexByClass.end()) {
                moduleIndexByClass[mod->className] = outResult.modules.size();
                outResult.modules.push_back(*mod);
                outResult.moduleClassNames.push_back(mod->className);
            }

            // Field overrides from scene JSON (if present).
            script.fieldValuesQ16.resize(mod->fields.size(), 0);
            script.assetFieldPaths.resize(mod->fields.size());
            for (size_t fi = 0; fi < mod->fields.size(); ++fi) {
                const auto& field = mod->fields[fi];
                if (field.valueKind == FieldValueKind::AudioClip ||
                    field.valueKind == FieldValueKind::Prefab) {
                    auto assetIt = script.assetFieldOverrides.find(field.name);
                    if (assetIt != script.assetFieldOverrides.end())
                        script.assetFieldPaths[fi] = assetIt->second;
                    continue;
                }
                auto overrideIt = script.fieldOverrides.find(field.name);
                if (overrideIt != script.fieldOverrides.end()) {
                    script.fieldValuesQ16[fi] = ToFixed16(overrideIt->second);
                } else if (field.defaultConstIndex < mod->numberConstants.size()) {
                    script.fieldValuesQ16[fi] =
                        ToFixed16(mod->numberConstants[field.defaultConstIndex]);
                }
            }
          }
        }

        std::unordered_map<uint32_t, int> entityIndexById;
        std::unordered_map<uint32_t, int> entityIndexBySourceId;
        entityIndexById.reserve(outResult.entities.size());
        entityIndexBySourceId.reserve(outResult.entities.size());
        for (size_t i = 0; i < outResult.entities.size(); ++i) {
            entityIndexById[outResult.entities[i].id] = static_cast<int>(i);
            if (outResult.entities[i].sourceEntityId != 0)
                entityIndexBySourceId[outResult.entities[i].sourceEntityId] = static_cast<int>(i);
        }

        for (Ps1ExportedPrefab& prefab : outResult.prefabs) {
            for (uint32_t sourceId : prefab.rootSourceIds) {
                const auto found = entityIndexBySourceId.find(sourceId);
                if (found == entityIndexBySourceId.end() || found->second > 65535) {
                    outError = "PS1 prefab root entity was not exported: " + prefab.path;
                    return false;
                }
                prefab.rootIndices.push_back(
                    static_cast<uint16_t>(found->second));
            }
        }

        for (auto& group : outResult.uiButtonGroups) {
            auto resolveSound = [&](uint32_t id, uint16_t& index) {
                if (!id) return;
                auto found = entityIndexBySourceId.find(id);
                if (found == entityIndexBySourceId.end()) return;
                const auto& source = outResult.entities[found->second];
                if (source.audioEnabled && source.audioSfx)
                    index = static_cast<uint16_t>(found->second + 1);
            };
            resolveSound(group.navigationAudioSourceId, group.navigationAudioSourceIndex);
            resolveSound(group.confirmAudioSourceId, group.confirmAudioSourceIndex);
        }

        // Scene object references are authored as stable source entity IDs.
        // The PS1 runtime addresses the flattened entity table, so rewrite
        // references to one-based runtime handles (zero remains None).
        for (Ps1ExportedEntity& owner : outResult.entities) {
            for (Ps1ExportedScript& script : owner.scripts) {
                const auto moduleIt = moduleIndexByClass.find(script.className);
                if (moduleIt == moduleIndexByClass.end())
                    continue;
                const CompiledModule& module = outResult.modules[moduleIt->second];
                for (size_t fi = 0; fi < module.fields.size() &&
                                    fi < script.fieldValuesQ16.size(); ++fi) {
                    const CompiledField& field = module.fields[fi];
                    if (field.valueKind != FieldValueKind::EntityReference)
                        continue;
                    const int32_t sourceId = script.fieldValuesQ16[fi] / 65536;
                    if (sourceId == 0) {
                        script.fieldValuesQ16[fi] = 0;
                        continue;
                    }
                    const auto referencedIt = entityIndexBySourceId.find(
                        static_cast<uint32_t>(sourceId));
                    if (referencedIt == entityIndexBySourceId.end()) {
                        if (inactiveSourceEntityIds.count(
                                static_cast<uint32_t>(sourceId)) != 0) {
                            script.fieldValuesQ16[fi] = 0;
                            continue;
                        }
                        outError = "PS1 script field '" + field.name +
                                   "' references a missing scene object";
                        return false;
                    }
                    const size_t referencedIndex = static_cast<size_t>(referencedIt->second);
                    if (field.typeName == "Camera" &&
                        !outResult.entities[referencedIndex].hasCamera) {
                        outError = "PS1 script field '" + field.name +
                                   "' requires an object with a Camera component";
                        return false;
                    }
                    script.fieldValuesQ16[fi] = ToFixed16(
                        static_cast<double>(referencedIndex + 1));
                }
            }
        }

        for (Ps1ExportedUiButtonAction& action : outResult.uiButtonActions) {
            const auto entityIt = entityIndexBySourceId.find(action.targetSourceEntityId);
            if (entityIt == entityIndexBySourceId.end()) {
                outError = "PS1 Button On Click target entity is missing for method " + action.methodName;
                return false;
            }
            const Ps1ExportedEntity& target = outResult.entities[static_cast<size_t>(entityIt->second)];
            const Ps1ExportedScript* targetScript = nullptr;
            for (const Ps1ExportedScript& script : target.scripts) {
                if (script.path == action.scriptPath) {
                    targetScript = &script;
                    break;
                }
            }
            if (!targetScript) {
                outError = "PS1 Button On Click script is missing on target: " + action.scriptPath;
                return false;
            }
            const auto moduleIt = moduleIndexByClass.find(targetScript->className);
            if (moduleIt == moduleIndexByClass.end() || moduleIt->second > 255) {
                outError = "PS1 Button On Click module is unavailable: " + targetScript->className;
                return false;
            }
            const CompiledModule& module = outResult.modules[moduleIt->second];
            const CompiledMethod* method = module.FindMethod(action.methodName);
            if (!method || !method->isPublic || method->parameterCount != 0 ||
                method->returnType != "void") {
                outError = "PS1 Button On Click requires an argument-free void method: " +
                           targetScript->className + "." + action.methodName;
                return false;
            }
            action.targetEntityIndex = static_cast<uint16_t>(entityIt->second);
            action.moduleIndex = static_cast<uint8_t>(moduleIt->second);
        }

        // Keep enough hierarchy information to propagate runtime parent
        // transform changes after the scene's render transforms are flattened.
        for (auto& e : outResult.entities) {
            e.parentEntityIndex = -1;
            if (e.parentEntityId == 0)
                continue;
            const auto parentIt = entityIndexBySourceId.find(e.parentEntityId);
            if (parentIt != entityIndexBySourceId.end())
                e.parentEntityIndex = parentIt->second;
        }

        // Resolve rigid roots and pick the primary camera, falling back to the first camera.
        int bestPrimaryCamera = -1;
        int bestAnyCamera = -1;
        for (size_t i = 0; i < outResult.entities.size(); ++i) {
            auto& e = outResult.entities[i];
            if (prefabSourceIds.contains(e.sourceEntityId))
                continue;
            if (e.rigidRootEntityId != 0) {
                auto it = entityIndexById.find(e.rigidRootEntityId);
                if (it != entityIndexById.end())
                    e.rigidRootEntityIndex = it->second;
            }
            if (!e.hasCamera)
                continue;

            const int idx = static_cast<int>(i);
            if (bestAnyCamera < 0) {
                bestAnyCamera = idx;
            }
            if (e.cameraPrimary &&
                bestPrimaryCamera < 0) {
                bestPrimaryCamera = idx;
            }
        }
        outResult.cameraEntityIndex = bestPrimaryCamera >= 0 ? bestPrimaryCamera : bestAnyCamera;

        // Count bindings.
        for (const auto& e : outResult.entities) {
            for (const auto& script : e.scripts)
                if (!script.className.empty()) ++outResult.bindingCount;
        }

        if (!ValidatePs1Target(outResult.modules, outResult.bindingCount, outError))
            return false;

        // C scripts: one glue file per script, sized for this scene's
        // objects, plus the shared sources under assets/scripts/lib.
        {
            const fs::path cscriptsDir = PathUtf8::FromString(generatedDir) / "cscripts";
            std::error_code cleanError;
            fs::remove_all(cscriptsDir, cleanError);
            std::unordered_map<std::string, size_t> instancesByClass;
            for (const auto& e : outResult.entities)
                for (const auto& script : e.scripts)
                    if (!script.className.empty()) ++instancesByClass[script.className];
            bool anyC = false;
            for (size_t m = 0; m < outResult.modules.size(); ++m) {
                const CompiledModule& module = outResult.modules[m];
                if (!module.cScript) continue;
                anyC = true;
                fs::create_directories(cscriptsDir);
                std::ofstream glue(cscriptsDir / (module.className + ".c"), std::ios::binary | std::ios::trunc);
                glue << CScript::GenerateGlue(module, CScript::GlueTarget::Ps1, m,
                                              instancesByClass[module.className]);
                if (!glue.good()) { outError = "cannot write the C script glue for " + module.className; return false; }
            }
            const fs::path libDir = PathUtf8::FromString(projectRoot) / "assets" / "scripts" / "lib";
            std::error_code libError;
            if (anyC && fs::is_directory(libDir, libError)) {
                size_t index = 0;
                for (const auto& entry : fs::recursive_directory_iterator(libDir, libError)) {
                    if (!entry.is_regular_file() || !CScript::IsCScriptPath(PathUtf8::ToString(entry.path()))) continue;
                    std::ofstream lib(cscriptsDir / ("lib_" + std::to_string(index++) + ".c"), std::ios::binary | std::ios::trunc);
                    lib << "/* Generated by Mipsync. */\n#include " << json(PathUtf8::ToString(entry.path())).dump() << "\n";
                }
            }
        }

        ScriptsDataEmit scriptStats{};
        const fs::path scriptsC = PathUtf8::FromString(generatedDir) / "scripts_data.c";
        if (!EmitScriptsDataC(outResult.modules, PathUtf8::ToString(scriptsC), scriptStats, outError))
            return false;

        const fs::path runtimeLimitsH =
            PathUtf8::FromString(generatedDir) / "runtime_limits.h";
        {
            std::ofstream limits(runtimeLimitsH, std::ios::trunc);
            if (!limits.is_open()) {
                outError = "cannot open runtime_limits.h: " +
                           PathUtf8::ToString(runtimeLimitsH);
                return false;
            }
            // The VM still validates the public PS1 maxima, but only reserves
            // storage for this project's actual modules and bindings. A full
            // 32-instance pool costs over 500 KiB before the scene is loaded.
            limits << "#ifndef MIPSYNC_GENERATED_RUNTIME_LIMITS_H\n"
                      "#define MIPSYNC_GENERATED_RUNTIME_LIMITS_H\n\n"
                      "#define MIPSYNC_GENERATED_MODULE_CAP "
                   << std::max<size_t>(1, outResult.modules.size()) << "\n"
                      "#define MIPSYNC_GENERATED_INSTANCE_CAP "
                   << std::max<uint32_t>(1, outResult.bindingCount) << "\n\n"
                      "#endif /* MIPSYNC_GENERATED_RUNTIME_LIMITS_H */\n";
            if (!limits.good()) {
                outError = "failed to write runtime_limits.h: " +
                           PathUtf8::ToString(runtimeLimitsH);
                return false;
            }
        }

        ResolveEntityAppearances(projectRoot, scenePath, outResult);

        const fs::path meshC = PathUtf8::FromString(generatedDir) / "mesh_data.c";
        if (!EmitMeshDataC(projectRoot, outResult, PathUtf8::ToString(meshC), outError))
            return false;

        const fs::path texC = PathUtf8::FromString(generatedDir) / "textures_data.c";
        std::vector<int> textureMaxSizes = outResult.textureMaxSizes;
        textureMaxSizes.resize(outResult.texturePaths.size(), 64);
        auto requestUiTexture = [&](uint8_t index, int width, int height) {
            if (index > 0 && index <= textureMaxSizes.size())
                textureMaxSizes[index - 1u] = std::max(textureMaxSizes[index - 1u],
                    std::clamp(std::max(width, height), 64, 256));
        };
        for (const auto& ui : outResult.uiElements)
            requestUiTexture(ui.textureIndex, ui.w, ui.h);
        for (const auto& group : outResult.uiButtonGroups)
            requestUiTexture(group.cursorTextureIndex, group.cursorW, group.cursorH);
        if (!EmitTexturesDataC(outResult.texturePaths, projectRoot, PathUtf8::ToString(texC), outError,
                              outResult.backgroundImagePaths, textureMaxSizes,
                              outResult.indexedTexturePages))
            return false;

        const fs::path audioC = PathUtf8::FromString(generatedDir) / "audio_data.c";
        if (!EmitAudioDataC(projectRoot, outResult, PathUtf8::ToString(audioC), outError))
            return false;

        const fs::path sceneC = PathUtf8::FromString(generatedDir) / "scene_data.c";
        if (!EmitSceneDataC(outResult, PathUtf8::ToString(sceneC), outError))
            return false;

        MIPSYNC_INFO("PS1 scene export: {} entities, {} textures, {} ui, {} scripts, {} bindings, camera {}",
                     outResult.entities.size(), outResult.texturePaths.size(),
                     outResult.uiElements.size(), scriptStats.scriptCount, outResult.bindingCount,
                     outResult.cameraEntityIndex);
        return true;
    } catch (const std::exception& ex) {
        outError = ex.what();
        return false;
    }
}

int Ps1TerrainTileAlignedGrid(const std::vector<std::array<float, 4>>& repeats, int maxGrid, int minGrid) {
    for (int grid = maxGrid; grid >= std::max(1, minGrid); --grid) {
        bool aligned = true;
        for (const auto& r : repeats) {
            for (int axis = 0; axis < 2 && aligned; ++axis) {
                const float span = std::abs(r[axis]), offset = r[axis + 2];
                if (span / grid > 1.0001f) { aligned = false; break; }
                for (int cell = 0; cell < grid; ++cell) {
                    const float u0 = static_cast<float>(cell) / grid * span + offset;
                    const float u1 = static_cast<float>(cell + 1) / grid * span + offset;
                    if (std::floor(u0 + 1e-3f) != std::floor(u1 - 1e-3f)) { aligned = false; break; }
                }
            }
            if (!aligned) break;
        }
        if (aligned)
            return grid;
    }
    return 0;
}

} // namespace MipsyncEngine::Mips
