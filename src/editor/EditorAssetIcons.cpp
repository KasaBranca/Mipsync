#include "EditorAssetIcons.h"
#include "AssetBrowserPanel.h"
#include "EditorTheme.h"
#include "EditorIconSet.h"
#include "../renderer/Texture.h"
#include <algorithm>
#include <cmath>

namespace MipsyncEngine {
namespace {

ImVec2 AspectFitImageRect(ImVec2 cellMin, ImVec2 cellMax, int texW, int texH, ImVec2& outMax) {
    const float cellW = cellMax.x - cellMin.x;
    const float cellH = cellMax.y - cellMin.y;
    if (texW <= 0 || texH <= 0 || cellW <= 0.0f || cellH <= 0.0f) {
        outMax = cellMax;
        return cellMin;
    }

    const float texAspect = static_cast<float>(texW) / static_cast<float>(texH);
    const float cellAspect = cellW / cellH;
    float displayW = cellW;
    float displayH = cellH;
    if (texAspect > cellAspect)
        displayH = cellW / texAspect;
    else
        displayW = cellH * texAspect;

    const float offsetX = (cellW - displayW) * 0.5f;
    const float offsetY = (cellH - displayH) * 0.5f;
    const ImVec2 imageMin(cellMin.x + offsetX, cellMin.y + offsetY);
    outMax = ImVec2(imageMin.x + displayW, imageMin.y + displayH);
    return imageMin;
}

} // namespace

void DrawTexturedImageAspectFit(ImDrawList* drawList, const Texture& tex, ImVec2 cellMin,
                                ImVec2 cellMax) {
    if (!drawList || tex.GetID() == 0)
        return;

    ImVec2 imageMax;
    const ImVec2 imageMin = AspectFitImageRect(cellMin, cellMax, tex.GetWidth(), tex.GetHeight(), imageMax);
    drawList->AddImage(static_cast<ImTextureID>(static_cast<intptr_t>(tex.GetID())), imageMin,
                       imageMax, ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f));
}

static EditorAssetIcon IconForAssetKind(AssetKind kind) {
    switch (kind) {
    case AssetKind::Folder: return EditorAssetIcon::Folder;
    case AssetKind::Scene: return EditorAssetIcon::Scene;
    case AssetKind::Script: return EditorAssetIcon::Script;
    case AssetKind::Texture: return EditorAssetIcon::Texture;
    case AssetKind::Material: return EditorAssetIcon::Material;
    case AssetKind::AnimatorController: return EditorAssetIcon::Animator;
    case AssetKind::Prefab: return EditorAssetIcon::Prefab;
    case AssetKind::Model: return EditorAssetIcon::Model;
    case AssetKind::AnimationClip: return EditorAssetIcon::Clip;
    case AssetKind::Audio: return EditorAssetIcon::Audio;
    case AssetKind::Other: break;
    }
    return EditorAssetIcon::File;
}

// Full-color file icons fill most of the tile; the art has its own margins.
static void DrawAssetIconInRect(ImDrawList* drawList, EditorAssetIcon icon, ImVec2 min, ImVec2 max,
                                ImU32 tint) {
    const float side = std::min(max.x - min.x, max.y - min.y);
    const ImVec2 center((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
    DrawEditorAssetIcon(drawList, icon, center, std::round(side * 0.86f), tint);
}

static EditorAssetIcon FolderIcon(bool hasContent) {
    return hasContent ? EditorAssetIcon::FolderFull : EditorAssetIcon::Folder;
}

void DrawFolderIcon(ImDrawList* drawList, ImVec2 min, ImVec2 max, bool hasContent, ImU32 tint) {
    DrawAssetIconInRect(drawList, FolderIcon(hasContent), min, max, tint);
}

void DrawFolderGlyph(ImDrawList* drawList, ImVec2 center, float size, bool hasContent, ImU32 tint) {
    DrawEditorAssetIcon(drawList, FolderIcon(hasContent), center, size, tint);
}

void DrawAssetKindIcon(ImDrawList* drawList, AssetKind kind, ImVec2 min, ImVec2 max, ImU32 tint) {
    DrawAssetIconInRect(drawList, IconForAssetKind(kind), min, max, tint);
}

} // namespace MipsyncEngine
