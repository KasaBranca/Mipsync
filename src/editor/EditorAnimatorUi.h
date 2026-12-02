#pragma once
// ─────────────────────────────────────────────────
// Nostalty — Shared widgets for the Animator Controller window and its
// Inspector pages (state / transition). Figma-style: flat plates, SVG icons,
// hairline sections, label-left property rows.
// ─────────────────────────────────────────────────

#include "EditorIconSet.h"
#include "EditorSurface.h"
#include "EditorTheme.h"
#include "../animation/AnimationTypes.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <algorithm>
#include <cfloat>
#include <cmath>

namespace MipsyncEngine::AnimatorUi {

inline ImU32 U32(const ImVec4& c) { return ImGui::ColorConvertFloat4ToU32(c); }

inline float IconSize() { return std::round(ImGui::GetFontSize() * 1.15f); }

/// Per-type accent for parameter badges.
inline ImVec4 ParameterColor(AnimatorParamType type) {
    switch (type) {
    case AnimatorParamType::Float: return UiTokens::Hex(0x4CB3FF);
    case AnimatorParamType::Int: return UiTokens::Hex(0x3DD6B5);
    case AnimatorParamType::Bool: return UiTokens::Hex(0xFFB547);
    case AnimatorParamType::Trigger: return UiTokens::Hex(0xC08CFF);
    }
    return UiTokens::TextSecondary;
}

inline const char* ParameterLetter(AnimatorParamType type) {
    switch (type) {
    case AnimatorParamType::Float: return "F";
    case AnimatorParamType::Int: return "I";
    case AnimatorParamType::Bool: return "B";
    case AnimatorParamType::Trigger: return "T";
    }
    return "?";
}

inline const char* ParameterTypeName(AnimatorParamType type) {
    switch (type) {
    case AnimatorParamType::Float: return "Float";
    case AnimatorParamType::Int: return "Int";
    case AnimatorParamType::Bool: return "Bool";
    case AnimatorParamType::Trigger: return "Trigger";
    }
    return "?";
}

/// Small rounded type badge ("F", "I", "B", "T") centered in a box.
inline void DrawParameterBadge(ImDrawList* dl, ImVec2 min, float size, AnimatorParamType type) {
    const ImVec4 color = ParameterColor(type);
    const ImVec2 max(min.x + size, min.y + size);
    dl->AddRectFilled(min, max, U32(UiTokens::WithAlpha(color, 0.16f)), EditorTheme::ShapeCornerSmall);
    const char* letter = ParameterLetter(type);
    const ImVec2 ts = ImGui::CalcTextSize(letter);
    dl->AddText(ImVec2(std::floor(min.x + (size - ts.x) * 0.5f), std::floor(min.y + (size - ts.y) * 0.5f)),
                U32(color), letter);
}

/// Flat icon (and optional label) button. Transparent until hovered unless
/// `plate` is set. Content stays white/grey; selection only tints the plate.
inline bool IconButton(const char* id, EditorIcon icon, ImVec2 size, const char* tooltip = nullptr,
                       const char* label = nullptr, bool plate = false, bool active = false,
                       bool danger = false) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const bool clicked = ImGui::InvisibleButton(id, size);
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    const bool disabled = (ImGui::GetItemFlags() & ImGuiItemFlags_Disabled) != 0;
    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    ImVec4 face(0, 0, 0, 0);
    if (plate) face = UiTokens::BgTertiary;
    if (active) face = UiTokens::BgSelected;
    if (!disabled && held) face = UiTokens::BgPressed;
    else if (!disabled && hovered && !active)
        face = danger ? UiTokens::WithAlpha(UiTokens::Danger, 0.18f) : UiTokens::BgHover;
    // Plated buttons read as pressable; ghost buttons stay flat until hovered.
    if (face.w > 0.0f && plate)
        EditorSurface::DrawRaisedFace(dl, min, max, U32(face), EditorTheme::ShapeCornerSmall, 0, 0, held && !disabled);
    else if (face.w > 0.0f)
        dl->AddRectFilled(min, max, U32(face), EditorTheme::ShapeCornerSmall);
    const ImVec4 fg = disabled ? UiTokens::TextDisabled
                    : danger   ? UiTokens::Hex(0xFF8A75)
                    : (hovered || active) ? UiTokens::Icon
                                          : UiTokens::IconSecondary;
    const float iconSize = IconSize();
    const float cy = (min.y + max.y) * 0.5f;
    if (label && label[0]) {
        const ImVec2 ts = ImGui::CalcTextSize(label, nullptr, true);
        const float total = (icon != EditorIcon::Count ? iconSize + 6.0f : 0.0f) + ts.x;
        float x = std::floor((min.x + max.x - total) * 0.5f);
        if (icon != EditorIcon::Count) {
            DrawEditorIcon(dl, icon, ImVec2(x + iconSize * 0.5f, cy), iconSize, U32(fg));
            x += iconSize + 6.0f;
        }
        const ImVec4 textColor = disabled ? UiTokens::TextDisabled
                               : danger   ? UiTokens::Hex(0xFF8A75)
                                          : UiTokens::Text;
        const char* labelEnd = ImGui::FindRenderedTextEnd(label);
        dl->AddText(ImVec2(x, std::floor(cy - ts.y * 0.5f)), U32(textColor), label, labelEnd);
    } else if (icon != EditorIcon::Count) {
        DrawEditorIcon(dl, icon, ImVec2((min.x + max.x) * 0.5f, cy), iconSize, U32(fg));
    }
    if (tooltip && tooltip[0] && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", tooltip);
    return clicked && !disabled;
}

/// Width of an icon+label button.
inline float LabelButtonWidth(const char* label, bool withIcon = true) {
    return ImGui::CalcTextSize(label, nullptr, true).x + (withIcon ? IconSize() + 6.0f : 0.0f) + 20.0f;
}

/// Full-width action with icon + label on a raised plate.
inline bool ActionButton(const char* id, EditorIcon icon, const char* label, float width = -1.0f,
                         bool danger = false) {
    if (width <= 0.0f) width = ImGui::GetContentRegionAvail().x;
    ImGui::PushID(id);
    const bool pressed = IconButton("##action", icon, ImVec2(width, ImGui::GetFrameHeight()), nullptr, label,
                                    true, false, danger);
    ImGui::PopID();
    return pressed;
}

/// Hairline divider plus a small muted caption (optional right-aligned note).
inline void Section(const char* title, const char* note = nullptr) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::Dummy(ImVec2(0.0f, 4.0f));
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    dl->AddLine(ImVec2(p.x, p.y), ImVec2(p.x + width, p.y), U32(UiTokens::Border));
    ImGui::Dummy(ImVec2(0.0f, 6.0f));
    if (title && title[0]) {
        ImGui::PushFont(EditorTheme::FontMedium());
        ImGui::TextColored(UiTokens::TextTertiary, "%s", title);
        ImGui::PopFont();
        if (note && note[0]) {
            const float noteW = ImGui::CalcTextSize(note).x;
            ImGui::SameLine(std::max(0.0f, ImGui::GetCursorPosX() + width - noteW -
                                                ImGui::GetItemRectSize().x - ImGui::GetStyle().ItemSpacing.x));
            ImGui::TextColored(UiTokens::TextTertiary, "%s", note);
        }
    }
}

/// Muted wrapped helper text.
inline void Hint(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, UiTokens::TextTertiary);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

/// Label-left property row, matching the component Inspector.
template <typename DrawControl>
bool PropertyRow(const char* label, DrawControl&& drawControl) {
    ImGui::PushID(label);
    const float available = ImGui::GetContentRegionAvail().x;
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float labelWidth = std::clamp(std::floor(available * 0.36f), 78.0f, 122.0f);
    const ImVec2 labelMin = ImGui::GetCursorScreenPos();
    const float rowHeight = ImGui::GetFrameHeight();
    ImGui::Dummy(ImVec2(std::max(1.0f, labelWidth - spacing), rowHeight));
    ImGui::PushStyleColor(ImGuiCol_Text, UiTokens::TextSecondary);
    ImGui::RenderTextClipped(labelMin, ImVec2(labelMin.x + labelWidth - spacing, labelMin.y + rowHeight),
                             label, nullptr, nullptr, ImVec2(0.0f, 0.5f));
    ImGui::PopStyleColor();
    ImGui::SameLine(0.0f, spacing);
    ImGui::SetNextItemWidth(-FLT_MIN);
    const bool changed = drawControl();
    ImGui::PopID();
    return changed;
}

/// Floating translucent pill behind canvas overlay controls.
inline void DrawOverlayPill(ImDrawList* dl, ImVec2 min, ImVec2 max) {
    dl->AddRectFilled(ImVec2(min.x, min.y + 1.0f), ImVec2(max.x, max.y + 2.0f), IM_COL32(0, 0, 0, 70),
                      EditorTheme::ShapeCornerMedium);
    dl->AddRectFilled(min, max, U32(UiTokens::Rgba(0x2C2C2C, 0xF2)), EditorTheme::ShapeCornerMedium);
    dl->AddRect(min, max, U32(UiTokens::Border), EditorTheme::ShapeCornerMedium);
}

} // namespace MipsyncEngine::AnimatorUi
