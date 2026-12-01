#pragma once
// ─────────────────────────────────────────────────
// Mipsync Engine — Editor Toolbar Icons
// ─────────────────────────────────────────────────

#include <imgui.h>
#include <ImGuizmo.h>

namespace MipsyncEngine {

struct Component;

/// Scalable component glyphs shared by Inspector headers.
void DrawComponentIcon(const Component& component, ImDrawList* drawList,
                       ImVec2 center, float size);
void DrawComponentIcon(const Component& component, ImDrawList* drawList,
                       ImVec2 center, float size, ImU32 color);
class Entity;
/// Hierarchy glyph for an entity: its most descriptive component, or an
/// empty-object glyph.
void DrawEntityIcon(Entity& entity, ImDrawList* drawList, ImVec2 center, float size,
                    ImU32 color);

enum class ToolbarIcon { Statistics, Gizmos, Local, World };
void DrawToolbarIcon(ToolbarIcon icon, ImDrawList* drawList, ImVec2 center,
                     float size, ImU32 color);

enum class GizmoIcon {
    Translate,
    Rotate,
    Scale
};

void DrawGizmoIcon(GizmoIcon icon, ImDrawList* drawList, ImVec2 center, float size, ImU32 color);

bool DrawGizmoIconButton(GizmoIcon icon, ImGuizmo::OPERATION operation, ImGuizmo::OPERATION current, ImGuizmo::OPERATION& selected);

} // namespace MipsyncEngine
