#pragma once

#include <imgui_internal.h>
#include <algorithm>
#include <cmath>

namespace MipsyncEngine::EditorSurface {

// Flat face for surfaces that are not pressable controls, such as foldout
// headers: one fill tone, no gradient or bevel; borders only when requested.
inline void DrawFlatFace(ImDrawList* draw, ImVec2 min, ImVec2 max, ImU32 color,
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

// Tint the surface with the control's state color, then add reflections along
// the upper and lower edges. Segment joins clip the outline at the shared edge.
inline void DrawGlassFace(ImDrawList* draw, ImVec2 min, ImVec2 max, ImU32 color,
                          float rounding, ImU32 border = 0, float borderSize = 0,
                          bool pressed = false, float scale = 1.0f,
                          ImDrawFlags corners = ImDrawFlags_RoundCornersAll) {
    if (!draw || max.x <= min.x || max.y <= min.y) return;
    if (!(color & IM_COL32_A_MASK)) {
        DrawFlatFace(draw, min, max, color, rounding, border, borderSize);
        return;
    }

    const ImVec4 tint = ImGui::ColorConvertU32ToFloat4(color);
    const float edgeWidth = std::max(1.0f, scale);
    const float halfEdge = std::max(borderSize, edgeWidth) * 0.5f;
    const auto savedFlags = draw->Flags;
    draw->Flags |= ImDrawListFlags_AntiAliasedLines;
    draw->Flags &= ~ImDrawListFlags_AntiAliasedLinesUseTex;
    draw->PushClipRect(min, max, true);

    constexpr auto leftCorners = ImDrawFlags_RoundCornersTopLeft | ImDrawFlags_RoundCornersBottomLeft;
    constexpr auto rightCorners = ImDrawFlags_RoundCornersTopRight | ImDrawFlags_RoundCornersBottomRight;
    if ((corners & leftCorners) == 0) min.x -= halfEdge + edgeWidth + 1.0f;
    if ((corners & rightCorners) == 0) max.x += halfEdge + edgeWidth + 1.0f;

    const int fillStart = draw->VtxBuffer.Size;
    const ImVec4 top = ImLerp(tint, ImVec4(0.79f, 0.87f, 0.97f, tint.w), pressed ? 0.07f : 0.20f);
    const ImVec4 bottom = ImLerp(tint, ImVec4(0.11f, 0.15f, 0.22f, tint.w), 0.24f);
    draw->AddRectFilled(min, max, color, rounding, corners);
    const float height = max.y - min.y;
    for (int i = fillStart; i < draw->VtxBuffer.Size; ++i) {
        auto& vertex = draw->VtxBuffer[i];
        const float y = ImSaturate((vertex.pos.y - min.y) / height);
        ImVec4 glass = ImLerp(top, bottom, y);
        const float coverage = ImGui::ColorConvertU32ToFloat4(vertex.col).w;
        glass.w = coverage * ImLerp(pressed ? 0.74f : 0.68f, 0.42f, y);
        vertex.col = ImGui::ColorConvertFloat4ToU32(glass);
    }

    const ImVec2 rimMin(min.x + halfEdge, min.y + halfEdge);
    const ImVec2 rimMax(max.x - halfEdge, max.y - halfEdge);
    if (rimMax.x > rimMin.x && rimMax.y > rimMin.y) {
        const int rimStart = draw->VtxBuffer.Size;
        const float rimRounding = std::max(0.0f, rounding - halfEdge);
        draw->AddRect(rimMin, rimMax, IM_COL32_WHITE, rimRounding, corners, edgeWidth);
        const ImVec4 borderTint = ImGui::ColorConvertU32ToFloat4(border);
        for (int i = rimStart; i < draw->VtxBuffer.Size; ++i) {
            auto& vertex = draw->VtxBuffer[i];
            const float y = ImSaturate((vertex.pos.y - rimMin.y) / (rimMax.y - rimMin.y));
            const float upper = 1.0f - y;
            const float reflection = (pressed ? 0.18f : 0.48f) * upper * upper * upper;
            const float bounce = (pressed ? 0.26f : 0.16f) * y * y * y;
            ImVec4 light = ImLerp(ImVec4(0.55f, 0.74f, 1.0f, 1.0f),
                                  ImVec4(0.96f, 0.98f, 1.0f, 1.0f), upper);
            if (borderSize > 0.0f)
                light = ImLerp(light, borderTint, borderTint.w * 0.18f);
            light.w = ImGui::ColorConvertU32ToFloat4(vertex.col).w * tint.w * (0.12f + reflection + bounce);
            vertex.col = ImGui::ColorConvertFloat4ToU32(light);
        }
    }
    draw->PopClipRect();
    draw->Flags = savedFlags;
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
