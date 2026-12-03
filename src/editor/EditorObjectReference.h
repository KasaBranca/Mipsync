#pragma once
#include "EditorSurface.h"
#include "EditorTheme.h"

namespace MipsyncEngine::EditorSurface {
enum class ReferenceAction { None, Select, Pick };

// One hit rectangle remains available for drag/drop and the context menu.
// The existing reference is selected through its label; the right-hand icon
// always opens the picker. Empty fields open the picker over their entire face.
inline ReferenceAction ObjectReferenceButton(const char* display, bool hasReference,
                                              float width = -1.0f, ImTextureID icon = 0,
                                              ImU32 tint = 0) {
    const float height = ImGui::GetTextLineHeight() + 2.0f * EditorTheme::FramePaddingY;
    const bool pressed = ImGui::InvisibleButton("##object_reference", ImVec2(width, height),
                                                ImGuiButtonFlags_EnableNav);
    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    if (!ImGui::IsItemVisible()) return ReferenceAction::None;

    auto* draw = ImGui::GetWindowDrawList();
    const bool hovered = ImGui::IsItemHovered();
    const ImVec4 fill = ImGui::GetStyleColorVec4(hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg);
    const ImVec4 shadow = ImLerp(fill, ImVec4(0, 0, 0, fill.w), 0.34f);
    const ImVec4 base = ImLerp(fill, ImVec4(0, 0, 0, fill.w), 0.08f);
    const float rounding = ImGui::GetStyle().FrameRounding;
    const int first = draw->VtxBuffer.Size;
    draw->AddRectFilled(min, max, ImGui::GetColorU32(fill), rounding);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(draw, first, draw->VtxBuffer.Size,
        min, ImVec2(min.x, max.y), ImGui::GetColorU32(shadow), ImGui::GetColorU32(base));

    const ImVec2 rimMin(min.x + 0.5f, min.y + 0.5f);
    const ImVec2 rimMax(max.x - 0.5f, max.y - 0.5f);
    const int rimStart = draw->VtxBuffer.Size;
    draw->AddRect(rimMin, rimMax, ImGui::GetColorU32(ImVec4(1, 1, 1, 0.34f)),
                  std::max(0.0f, rounding - 0.5f));
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(draw, rimStart, draw->VtxBuffer.Size,
        min, ImVec2(min.x, max.y), IM_COL32(0, 0, 0, 255), IM_COL32(191, 211, 233, 255));
    ImGui::RenderTextClipped(ImVec2(min.x + 5.0f, min.y), ImVec2(max.x - 20.0f, max.y),
                             display, nullptr, nullptr, ImVec2(0.0f, 0.5f));
    const ImVec2 center(max.x - 10.0f, (min.y + max.y) * 0.5f);
    const ImU32 color = tint ? tint : ImGui::GetColorU32(ImGuiCol_Text);
    if (icon) {
        const ImRect rect = CenteredReferenceIcon(min, max);
        // Crop the existing object-reference PNG by UV, preserving the file.
        constexpr ImVec2 uv0(10.0f / 258.0f, 1.0f - 64.0f / 324.0f);
        constexpr ImVec2 uv1(247.0f / 258.0f, 1.0f - 301.0f / 324.0f);
        draw->AddImage(icon, rect.Min, rect.Max, uv0, uv1, color);
    } else {
        draw->AddCircle(center, 4.0f, color, 12, 1.0f);
        draw->AddLine(ImVec2(center.x - 3.0f, center.y), ImVec2(center.x + 3.0f, center.y), color);
        draw->AddLine(ImVec2(center.x, center.y - 3.0f), ImVec2(center.x, center.y + 3.0f), color);
    }
    if (!pressed) return ReferenceAction::None;
    const bool clickedSelector = ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
        ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Left].x >= max.x - 20.0f;
    return !hasReference || clickedSelector ? ReferenceAction::Pick : ReferenceAction::Select;
}
} // namespace MipsyncEngine::EditorSurface
