#pragma once

#include "EditorTheme.h"
#include "EditorDropdown.h"
#include "EditorSurface.h"
#include "EditorIcons.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace MipsyncEngine {

// Figma-style toolbar: ghost controls (no fill until hovered), rounded faces
// inset from the bar edge, small gaps instead of divider rules.
class EditorToolbar {
public:
    explicit EditorToolbar(float height = 30.0f, ImVec4 background = EditorTheme::PanelFace)
        : m_Height(std::max(height, ImGui::GetTextLineHeight() + 8.0f)),
          m_ReturnX(ImGui::GetCursorPosX()), m_Y(ImGui::GetCursorPosY()),
          m_Origin(ImGui::GetWindowPos()), m_Width(ImGui::GetWindowWidth()),
          m_Draw(ImGui::GetWindowDrawList()) {
        m_Origin.x -= ImGui::GetScrollX();
        m_Origin.y -= ImGui::GetScrollY();
        if (std::abs(m_Y - ImGui::GetWindowContentRegionMin().y) < 0.5f)
            m_Y -= ImGui::GetStyle().WindowPadding.y;
        ImGui::BeginGroup();
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, EditorTheme::ShapeCornerSmall);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                            ImVec2(8.0f, std::max(1.0f, (ItemHeight() - ImGui::GetTextLineHeight()) * 0.5f)));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, UiTokens::BgRowHover);
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, UiTokens::BgRowHover);
        m_Draw->AddRectFilled(ImVec2(m_Origin.x, Top()),
                             ImVec2(m_Origin.x + m_Width, Top() + m_Height),
                             ImGui::ColorConvertFloat4ToU32(background));
        Place();
    }

    ~EditorToolbar() { End(); }
    EditorToolbar(const EditorToolbar&) = delete;
    EditorToolbar& operator=(const EditorToolbar&) = delete;

    float Height() const { return m_Height; }
    /// Controls are inset from the bar so rounded faces never touch its edges.
    float ItemHeight() const { return m_Height - kInset * 2.0f; }
    float Width() const { return m_Width; }
    float CursorX() const { return m_X; }

    void SetX(float x) { m_X = std::max(x, m_X); Place(); }
    /// X at which `count` items totalling `contentWidth` end flush right,
    /// including the gaps placed between items and the edge inset.
    float RightAlignedX(float contentWidth, int count = 1) const {
        return m_Width - contentWidth - kGap * static_cast<float>(std::max(0, count - 1)) - kInset;
    }

    bool Button(const char* label, float width = 0.0f) {
        Place();
        const bool pressed = ImGui::Button(label, ImVec2(width, ItemHeight()));
        Item();
        return pressed;
    }

    static float IconButtonWidth(const char* label) {
        return ImGui::CalcTextSize(label, nullptr, true).x + 16.0f + ImGui::GetFontSize() + 4.0f;
    }

    bool IconButton(const char* label, ToolbarIcon icon, float width = 0.0f, bool active = false) {
        Place();
        const float iconSize = ImGui::GetFontSize();
        const ImVec2 padding = ImGui::GetStyle().FramePadding;
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(padding.x + iconSize + 4.0f, padding.y));
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
        const bool pressed = ImGui::Button(label, ImVec2(width > 0.0f ? width : IconButtonWidth(label), ItemHeight()));
        ImGui::PopStyleVar(2);
        const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        m_Draw->PushClipRect(min, max, true);
        DrawToolbarIcon(icon, m_Draw, ImVec2(min.x + padding.x + iconSize * 0.5f, (min.y + max.y) * 0.5f),
                        std::round(iconSize * 1.15f),
                        ImGui::GetColorU32(active ? UiTokens::TextOnBrand : UiTokens::IconSecondary));
        m_Draw->PopClipRect();
        Item();
        return pressed;
    }

    bool BeginCombo(const char* id, const char* preview, float width) {
        Place();
        ImGui::SetNextItemWidth(width);
        Record(m_X, m_X + width);
        m_X += width + kGap;
        return EditorDropdown::BeginCombo(id, preview);
    }

    bool DragInt(const char* label, int* value, float width, float speed,
                 int min, int max) {
        Place();
        ImGui::SetNextItemWidth(width);
        const bool changed = ImGui::DragInt(label, value, speed, min, max);
        Item();
        return changed;
    }

    void Text(const char* text, const ImVec4& color, float width = 0.0f) {
        Place();
        const ImVec2 textSize = ImGui::CalcTextSize(text);
        const float cellWidth = width > 0.0f ? width : textSize.x + 16.0f;
        ImGui::Dummy(ImVec2(cellWidth, ItemHeight()));
        m_Draw->PushClipRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), true);
        m_Draw->AddText(ImVec2(m_Origin.x + m_X + 8.0f,
                              Top() + (m_Height - textSize.y) * 0.5f),
                        ImGui::ColorConvertFloat4ToU32(color), text);
        m_Draw->PopClipRect();
        Item();
    }

    // Register a custom control immediately after drawing it.
    void Item(bool sharedDivider = true) {
        const ImVec2 min = ImGui::GetItemRectMin();
        const ImVec2 max = ImGui::GetItemRectMax();
        if (sharedDivider) Record(min.x - m_Origin.x, max.x - m_Origin.x);
        m_X = max.x - m_Origin.x + (sharedDivider ? kGap : 0.0f);
        Place();
    }

    // Connected segments share a capsule silhouette, with round corners only at its ends.
    // Call after the hit target, before its icon; register the item with Item(false).
    void CapsuleFace(const ImVec4& face, int index, int count, float inset = 3.0f) {
        ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        min.y += inset;
        max.y -= inset;
        ImDrawFlags corners = ImDrawFlags_RoundCornersNone;
        if (index == 0) corners = ImDrawFlags_RoundCornersLeft;
        if (index == count - 1)
            corners = index == 0 ? ImDrawFlags_RoundCornersAll : ImDrawFlags_RoundCornersRight;
        EditorSurface::DrawRaisedFace(m_Draw, min, max, ImGui::ColorConvertFloat4ToU32(face),
                                      EditorTheme::ShapeCornerMedium, 0, 0,
                                      ImGui::IsItemActive(), 1.0f, corners);
    }

    void End() {
        if (m_Ended) return;
        m_Ended = true;
        // Controls are inset, so the group must still claim the bar's full
        // height; otherwise moving the cursor below it extends the window
        // without an item (an ImGui error).
        ImGui::SetCursorPos(ImVec2(m_ReturnX, m_Y));
        ImGui::Dummy(ImVec2(1.0f, m_Height));
        ImGui::PopStyleColor(4);
        ImGui::PopStyleVar(4);
        ImGui::EndGroup();
        ImGui::SetCursorPos(ImVec2(m_ReturnX, m_Y + m_Height));
    }

private:
    static constexpr float kInset = 3.0f;
    static constexpr float kGap = 2.0f;
    float Top() const { return m_Origin.y + m_Y; }
    void Place() { ImGui::SetCursorPos(ImVec2(std::max(m_X, kInset + 1.0f), m_Y + kInset)); }
    void Record(float left, float right) {
        m_Boundaries.push_back(left);
        m_Boundaries.push_back(right);
    }
    float m_Height, m_ReturnX, m_Y;
    ImVec2 m_Origin;
    float m_Width, m_X = 0.0f;
    ImDrawList* m_Draw;
    std::vector<float> m_Boundaries;
    bool m_Ended = false;
};

} // namespace MipsyncEngine
