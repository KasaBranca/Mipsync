#pragma once

#include <imgui_internal.h>
#include <algorithm>
#include <cmath>

namespace MipsyncEngine::EditorSurface {

// Shared by native buttons, input frames, combos and custom editor surfaces
// (patched into ImGui by cmake/ImGuiRaisedControls.cmake). Figma-style faces
// are flat: one fill tone, no gradient or bevel; borders only when requested.
inline void DrawRaisedFace(ImDrawList* draw, ImVec2 min, ImVec2 max, ImU32 color,
                           float rounding, ImU32 border = 0, float borderSize = 0,
                           bool pressed = false, float scale = 1.0f,
                           ImDrawFlags corners = ImDrawFlags_RoundCornersAll) {
    (void)pressed; (void)scale;
    if (!draw || max.x <= min.x || max.y <= min.y) return;
    if (color & IM_COL32_A_MASK)
        draw->AddRectFilled(min, max, color, rounding, corners);
    if (borderSize > 0 && (border & IM_COL32_A_MASK)) {
        const ImDrawListFlags saved = draw->Flags;
        draw->Flags |= ImDrawListFlags_AntiAliasedLines;
        const float half = borderSize * 0.5f;
        draw->AddRect(ImVec2(min.x + half, min.y + half), ImVec2(max.x - half, max.y - half),
                      border, std::max(0.0f, rounding - half), corners, borderSize);
        draw->Flags = saved;
    }
}

/// Directional chevron used for tree disclosure and submenu marks.
inline void DrawChevron(ImDrawList* draw, ImVec2 center, float size, ImU32 color, ImGuiDir dir) {
    if (!draw) return;
    const float a = size * 0.32f, b = size * 0.17f;
    ImVec2 points[3];
    switch (dir) {
    case ImGuiDir_Right: points[0] = ImVec2(center.x - b, center.y - a); points[1] = ImVec2(center.x + b, center.y);
                         points[2] = ImVec2(center.x - b, center.y + a); break;
    case ImGuiDir_Left:  points[0] = ImVec2(center.x + b, center.y - a); points[1] = ImVec2(center.x - b, center.y);
                         points[2] = ImVec2(center.x + b, center.y + a); break;
    case ImGuiDir_Up:    points[0] = ImVec2(center.x - a, center.y + b); points[1] = ImVec2(center.x, center.y - b);
                         points[2] = ImVec2(center.x + a, center.y + b); break;
    default:             points[0] = ImVec2(center.x - a, center.y - b); points[1] = ImVec2(center.x, center.y + b);
                         points[2] = ImVec2(center.x + a, center.y - b); break;
    }
    const ImDrawListFlags saved = draw->Flags;
    draw->Flags |= ImDrawListFlags_AntiAliasedLines;
    draw->AddPolyline(points, 3, color, ImDrawFlags_None, std::max(1.25f, size / 10.0f));
    draw->Flags = saved;
}

/// Single disclosure/dropdown glyph: a thin antialiased chevron.
inline void DrawChevronDown(ImDrawList* draw, ImVec2 center, float size, ImU32 color) {
    if (!draw) return;
    const float w = size * 0.32f, h = size * 0.17f;
    const ImDrawListFlags saved = draw->Flags;
    draw->Flags |= ImDrawListFlags_AntiAliasedLines;
    const ImVec2 points[] = { ImVec2(center.x - w, center.y - h),
                              ImVec2(center.x, center.y + h),
                              ImVec2(center.x + w, center.y - h) };
    draw->AddPolyline(points, 3, color, ImDrawFlags_None, std::max(1.25f, size / 10.0f));
    draw->Flags = saved;
}

inline ImRect CenteredReferenceIcon(const ImVec2& fieldMin, const ImVec2& fieldMax,
                                   float size = 10.0f, float rightInset = 10.0f) {
    const ImVec2 center(fieldMax.x - rightInset, (fieldMin.y + fieldMax.y) * 0.5f);
    return ImRect(ImVec2(center.x - size * 0.5f, center.y - size * 0.5f),
                  ImVec2(center.x + size * 0.5f, center.y + size * 0.5f));
}

inline bool ClearButton(const char* id, float side) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    const bool pressed = ImGui::Button(id, ImVec2(side, side));
    ImGui::PopStyleColor();
    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    const ImVec2 center((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
    const float extent = std::max(2.0f, side * 0.14f);
    const ImU32 color = ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddLine(ImVec2(center.x - extent, center.y - extent),
                  ImVec2(center.x + extent, center.y + extent), color, 1.0f);
    draw->AddLine(ImVec2(center.x + extent, center.y - extent),
                  ImVec2(center.x - extent, center.y + extent), color, 1.0f);
    return pressed;
}

} // namespace MipsyncEngine::EditorSurface
