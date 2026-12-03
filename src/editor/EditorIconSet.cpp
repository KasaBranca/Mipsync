#include "EditorIconSet.h"
#include "EditorIconSvgs.h"
#include "EditorAssetIconSvgs.h"
#include "EditorComponentIconSvgs.h"
#include "EditorTheme.h"

#include <glad/glad.h>
// The bundled glad is trimmed to the symbols the renderer uses.
#ifndef GL_TEXTURE_BINDING_2D
#define GL_TEXTURE_BINDING_2D 0x8069
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#define NANOSVG_IMPLEMENTATION
#define NANOSVGRAST_IMPLEMENTATION
#include <nanosvg.h>
#include <nanosvgrast.h>

namespace MipsyncEngine {
namespace {

// Must match EditorIcon order; names are resources/icons/ui/<name>.svg.
constexpr const char* kIconNames[] = {
    "move", "rotate", "scale", "local", "world", "stats", "gizmos",
    "play", "pause", "stop", "step", "first", "last", "previous", "next",
    "transform", "mesh", "skinned", "camera", "sun", "bulb", "spot", "audio", "script", "rigidbody",
    "collider_box", "collider_sphere", "collider_capsule", "collider_mesh", "animator", "postprocess",
    "canvas", "text", "image", "button", "button_group", "spectrum", "cull", "terrain", "subdivide",
    "empty", "prefab",
    "folder", "material", "scene", "clip", "file", "model", "texture",
    "pm_object", "pm_vertex", "pm_edge", "pm_face",
    "shape_box", "shape_plane", "shape_ramp", "shape_stairs", "shape_cylinder", "shape_cone",
    "shape_pyramid", "shape_custom",
    "extrude", "flip", "trash", "bevel", "loop",
    "more",
    "plus", "minus", "sidebar", "arrange", "frame", "link", "search", "flag", "arrow_right", "help",
    "sliders", "palette", "console", "gamepad", "reset",
    "monitor", "hammer", "grip", "folder_open", "check_circle", "x_circle",
    "terrain_sculpt", "terrain_paint", "terrain_settings",
};
static_assert(sizeof(kIconNames) / sizeof(kIconNames[0]) == static_cast<size_t>(EditorIcon::Count),
              "kIconNames must list every EditorIcon");

// Must match EditorAssetIcon order; names are resources/icons/assets/<name>.svg.
constexpr const char* kAssetIconNames[] = {
    "folder", "scene", "script", "texture", "material", "animator", "prefab", "model", "clip",
    "audio", "file", "folder_full",
};
static_assert(sizeof(kAssetIconNames) / sizeof(kAssetIconNames[0]) ==
                  static_cast<size_t>(EditorAssetIcon::Count),
              "kAssetIconNames must list every EditorAssetIcon");

enum class IconSet : uint32_t { Mask = 0, Asset = 1, Component = 2 };

// Key: bits 30..31 = set, bit 29 = dark theme, bits 16..28 = icon index, bits 0..15 = pixels.
std::unordered_map<uint32_t, GLuint> s_IconTextures;

template <typename Entries>
const char* FindSvg(const Entries& entries, std::string_view name) {
    for (const auto& entry : entries)
        if (name == entry.name) return entry.svg;
    return nullptr;
}

// Rasterizes an SVG. Mask icons become a white image whose alpha is the
// coverage (tinted by ImGui's vertex color); full-color icons keep their
// authored RGBA. Returns 0 if the SVG is missing or invalid.
GLuint RasterizeIcon(const char* source, int pixels, bool keepColor, const char* neutral) {
    // No GL context (headless UI tests): draw nothing rather than crash.
    if (!source || !glad_glGenTextures) return 0;
    std::string svg(source);
    // nanosvg does not resolve currentColor. Mask icons keep only coverage, so
    // any opaque color works; full-color icons use it for theme-neutral parts.
    for (size_t at = svg.find("currentColor"); at != std::string::npos; at = svg.find("currentColor", at))
        svg.replace(at, 12, neutral);

    const std::unique_ptr<NSVGimage, decltype(&nsvgDelete)> image(
        nsvgParse(svg.data(), "px", 96.0f), nsvgDelete);
    const std::unique_ptr<NSVGrasterizer, decltype(&nsvgDeleteRasterizer)> rasterizer(
        nsvgCreateRasterizer(), nsvgDeleteRasterizer);
    if (!image || !image->shapes || !rasterizer) return 0;
    std::vector<unsigned char> rgba(static_cast<size_t>(pixels) * pixels * 4, 0);
    const float scale = static_cast<float>(pixels) / (image->width > 0.0f ? image->width : 24.0f);
    nsvgRasterize(rasterizer.get(), image.get(), 0.0f, 0.0f, scale, rgba.data(),
                  pixels, pixels, pixels * 4);
    if (!keepColor)
        for (size_t i = 0; i < rgba.size(); i += 4)
            rgba[i] = rgba[i + 1] = rgba[i + 2] = 255;

    GLint previous = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
    GLint previousAlignment = 4;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &previousAlignment);
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, pixels, pixels, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glPixelStorei(GL_UNPACK_ALIGNMENT, previousAlignment);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous));
    return texture;
}

const char* IconSource(IconSet set, int index) {
    switch (set) {
    case IconSet::Asset: return FindSvg(EditorAssetIconSvg::kEntries, kAssetIconNames[index]);
    case IconSet::Component: return FindSvg(EditorComponentIconSvg::kEntries, kIconNames[index]);
    case IconSet::Mask: break;
    }
    return FindSvg(EditorIconSvg::kEntries, kIconNames[index]);
}

GLuint IconTexture(IconSet set, int index, int pixels) {
    const bool dark = set == IconSet::Component && EditorTheme::IsDarkMode();
    const uint32_t key = (static_cast<uint32_t>(set) << 30) | (dark ? 1u << 29 : 0u) |
                         (static_cast<uint32_t>(index) << 16) | static_cast<uint32_t>(pixels);
    const auto it = s_IconTextures.find(key);
    if (it != s_IconTextures.end()) return it->second;
    const char* neutral = set != IconSet::Component ? "#ffffff" : dark ? "#d2d2d2" : "#4a4a4a";
    const GLuint texture = RasterizeIcon(IconSource(set, index), pixels, set != IconSet::Mask, neutral);
    if (texture) s_IconTextures.emplace(key, texture);
    return texture;
}

// Rasterizes at the framebuffer's resolution so icons stay sharp on Retina
// displays, then draws at `size` in UI units on the pixel grid.
void DrawIconTexture(ImDrawList* drawList, IconSet set, int index, ImVec2 center, float size,
                     ImU32 color) {
    const float scale = std::max(1.0f, ImGui::GetIO().DisplayFramebufferScale.x);
    const float side = std::max(8.0f, std::round(size));
    const int pixels = std::min(1024, static_cast<int>(std::lround(side * scale)));
    const GLuint texture = IconTexture(set, index, pixels);
    if (!texture) return;
    const ImVec2 min(std::floor(center.x - side * 0.5f + 0.5f),
                     std::floor(center.y - side * 0.5f + 0.5f));
    drawList->AddImage(static_cast<ImTextureID>(static_cast<intptr_t>(texture)), min,
                       ImVec2(min.x + side, min.y + side), ImVec2(0, 0), ImVec2(1, 1), color);
}

} // namespace

void DrawEditorIcon(ImDrawList* drawList, EditorIcon icon, ImVec2 center, float size, ImU32 color) {
    if (!drawList || icon >= EditorIcon::Count || !(color & IM_COL32_A_MASK)) return;
    DrawIconTexture(drawList, IconSet::Mask, static_cast<int>(icon), center, size, color);
}

void DrawEditorComponentIcon(ImDrawList* drawList, EditorIcon icon, ImVec2 center, float size,
                             ImU32 tint) {
    if (!drawList || icon >= EditorIcon::Count || !(tint & IM_COL32_A_MASK)) return;
    if (IconSource(IconSet::Component, static_cast<int>(icon))) {
        DrawIconTexture(drawList, IconSet::Component, static_cast<int>(icon), center, size, tint);
        return;
    }
    ImVec4 color = EditorTheme::TextSecondary;
    color.w *= ImGui::ColorConvertU32ToFloat4(tint).w;
    DrawEditorIcon(drawList, icon, center, size, ImGui::GetColorU32(color));
}

void DrawEditorAssetIcon(ImDrawList* drawList, EditorAssetIcon icon, ImVec2 center, float size,
                         ImU32 tint) {
    if (!drawList || icon >= EditorAssetIcon::Count || !(tint & IM_COL32_A_MASK)) return;
    DrawIconTexture(drawList, IconSet::Asset, static_cast<int>(icon), center, size, tint);
}

void ReleaseEditorIconTextures() {
    for (const auto& entry : s_IconTextures)
        glDeleteTextures(1, &entry.second);
    s_IconTextures.clear();
}

} // namespace MipsyncEngine
