#pragma once
// ─────────────────────────────────────────────────
// Nostalty — Project panel asset icons (ImDrawList)
// ─────────────────────────────────────────────────

#include <imgui.h>

namespace MipsyncEngine {

class Texture;

enum class AssetKind;

/// Draw texture in a cell preserving source aspect ratio (letterboxed), UV flipped for OpenGL.
void DrawTexturedImageAspectFit(ImDrawList* drawList, const Texture& tex, ImVec2 cellMin,
                                ImVec2 cellMax);

// Project window icons are the full-color set (resources/icons/assets), not
// the tinted line icons used by toolbars, Hierarchy and Inspector. `tint`
// multiplies the authored colors; lower its alpha to dim read-only items.

/// Folder artwork used by the Project grid; `hasContent` shows papers inside, as Finder does.
void DrawFolderIcon(ImDrawList* drawList, ImVec2 min, ImVec2 max, bool hasContent,
                    ImU32 tint = IM_COL32_WHITE);
/// Small folder used in Project tree rows.
void DrawFolderGlyph(ImDrawList* drawList, ImVec2 center, float size, bool hasContent,
                     ImU32 tint = IM_COL32_WHITE);
/// File-type icon for assets without a preview.
void DrawAssetKindIcon(ImDrawList* drawList, AssetKind kind, ImVec2 min, ImVec2 max,
                       ImU32 tint = IM_COL32_WHITE);

} // namespace MipsyncEngine
