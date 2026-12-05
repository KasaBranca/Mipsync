#include "../assets/AssetManager.h"
#include <imgui_internal.h>
/*
 * Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md).
 * Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include "EditorTheme.h"
#include "../core/RuntimePaths.h"
#include <filesystem>
#include <vector>
#include <cmath>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace MipsyncEngine {

ImVec4 EditorTheme::BtnFace = UiTokens::BgTertiary;
ImVec4 EditorTheme::BtnFaceLight = UiTokens::BgHover;
ImVec4 EditorTheme::BtnShadow = UiTokens::Border;
ImVec4 EditorTheme::BtnDarkShadow = UiTokens::Bg;
ImVec4 EditorTheme::BtnHighlight = UiTokens::BorderHighlight;
ImVec4 EditorTheme::PanelFace = UiTokens::BgSecondary;
ImVec4 EditorTheme::PanelAlt = UiTokens::Bg;
ImVec4 EditorTheme::WorkArea = UiTokens::Bg;
ImVec4 EditorTheme::Desktop = UiTokens::Bg;
ImVec4 EditorTheme::InputBg = UiTokens::BgPressed;
ImVec4 EditorTheme::TitleBarTop = UiTokens::Bg;
ImVec4 EditorTheme::TitleBarBottom = UiTokens::Bg;
ImVec4 EditorTheme::TitleBarText = UiTokens::Text;
ImVec4 EditorTheme::Selection = UiTokens::Brand;
ImVec4 EditorTheme::SelectionText = UiTokens::TextOnBrand;
ImVec4 EditorTheme::PsAccent = UiTokens::Brand;
ImVec4 EditorTheme::LinkCyan = UiTokens::TextBrand;
ImVec4 EditorTheme::TextBrand = UiTokens::TextBrand;
ImVec4 EditorTheme::TextPrimary = UiTokens::Text;
ImVec4 EditorTheme::TextSecondary = UiTokens::TextSecondary;
ImVec4 EditorTheme::TextMuted = UiTokens::TextTertiary;
ImVec4 EditorTheme::TextDisabled = UiTokens::TextDisabled;
ImVec4 EditorTheme::Error = UiTokens::Danger;
ImVec4 EditorTheme::ErrorBg = UiTokens::DangerBg;
ImVec4 EditorTheme::SuccessLabel = UiTokens::Success;
ImVec4 EditorTheme::DangerFace = UiTokens::Danger;
ImVec4 EditorTheme::DangerText = UiTokens::TextOnBrand;
ImVec4 EditorTheme::Warning = UiTokens::Warning;
ImVec4 EditorTheme::BorderLight = UiTokens::Border;
ImVec4 EditorTheme::BorderDark = UiTokens::Bg;
ImVec4 EditorTheme::Background = UiTokens::Bg;
ImVec4 EditorTheme::Accent = UiTokens::Brand;
ImVec4 EditorTheme::AccentHover = UiTokens::BrandHover;
ImVec4 EditorTheme::AccentActive = UiTokens::BrandPressed;
ImVec4 EditorTheme::AccentMuted = UiTokens::WithAlpha(UiTokens::Brand, 0.35f);
ImVec4 EditorTheme::Primary = UiTokens::Brand;
ImVec4 EditorTheme::OnPrimary = UiTokens::TextOnBrand;
ImVec4 EditorTheme::SurfaceContainer = UiTokens::BgSecondary;
ImVec4 EditorTheme::SurfaceContainerHigh = UiTokens::BgTertiary;
ImVec4 EditorTheme::SurfaceRaised = UiTokens::BgTertiary;
ImVec4 EditorTheme::SurfaceHover = UiTokens::BgHover;
ImVec4 EditorTheme::OnSurface = UiTokens::Text;
ImVec4 EditorTheme::OnSurfaceVariant = UiTokens::TextSecondary;
ImVec4 EditorTheme::Outline = UiTokens::Border;
ImVec4 EditorTheme::OutlineVariant = UiTokens::Border;
ImVec4 EditorTheme::PanelBackground = UiTokens::BgSecondary;
ImVec4 EditorTheme::GlassPanel = UiTokens::BgSecondary;
ImVec4 EditorTheme::Border = UiTokens::Border;
ImVec4 EditorTheme::BorderStrong = UiTokens::BorderStrong;
ImVec4 EditorTheme::Success = UiTokens::Success;
ImVec4 EditorTheme::SuccessHover = UiTokens::SuccessHover;
ImVec4 EditorTheme::Danger = UiTokens::Danger;
ImVec4 EditorTheme::DangerHover = UiTokens::DangerHover;

namespace {

bool gDarkMode = true;
ImFont* gFontMedium = nullptr;
ImFont* gFontSemiBold = nullptr;

ImU32 U32(const ImVec4& c) {
    return ImGui::ColorConvertFloat4ToU32(c);
}

using namespace UiTokens;

std::filesystem::path ResolveBundledFont(const char* filename) {
    const std::filesystem::path candidate =
        GetBundledResourcesDirectory() / "fonts" / filename;
    if (std::filesystem::exists(candidate))
        return candidate;
    return {};
}

} // namespace

bool EditorTheme::IsDarkMode() {
    return gDarkMode;
}

void EditorTheme::SetDarkMode(bool dark) {
    gDarkMode = dark;

    const ImVec4 bg = dark ? UiTokens::Bg : UiTokens::Hex(0xECECEC);
    const ImVec4 panel = dark ? UiTokens::BgSecondary : UiTokens::Hex(0xFAFAFA);
    const ImVec4 panelAlt = dark ? UiTokens::Bg : UiTokens::Hex(0xF4F4F4);
    const ImVec4 control = dark ? UiTokens::BgTertiary : UiTokens::Hex(0xF0F0F0);
    const ImVec4 hover = dark ? UiTokens::BgHover : UiTokens::Hex(0xE2E2E2);
    const ImVec4 pressed = dark ? UiTokens::BgPressed : UiTokens::Hex(0xD8D8D8);
    const ImVec4 text = dark ? UiTokens::Text : UiTokens::Hex(0x242424);
    const ImVec4 textSecondary = dark ? UiTokens::TextSecondary : UiTokens::Hex(0x5F6368);
    const ImVec4 textMuted = dark ? UiTokens::TextTertiary : UiTokens::Hex(0x858585);
    const ImVec4 textDisabled = dark ? UiTokens::TextDisabled : UiTokens::Hex(0xADADAD);
    const ImVec4 border = dark ? UiTokens::Border : UiTokens::Hex(0xD2D2D2);
    const ImVec4 borderStrong = dark ? UiTokens::BorderStrong : UiTokens::Hex(0xA9A9A9);

    BtnFace = control;
    BtnFaceLight = hover;
    BtnShadow = border;
    BtnDarkShadow = pressed;
    BtnHighlight = borderStrong;
    PanelFace = panel;
    PanelAlt = bg;
    (void)panelAlt;
    WorkArea = bg;
    Desktop = bg;
    InputBg = dark ? UiTokens::BgTertiary : UiTokens::Hex(0xF3F3F3);
    TitleBarTop = panel;
    TitleBarBottom = panel;
    TitleBarText = text;
    Selection = UiTokens::Brand;
    SelectionText = UiTokens::TextOnBrand;
    PsAccent = UiTokens::Brand;
    LinkCyan = UiTokens::TextBrand;
    TextBrand = UiTokens::TextBrand;
    TextPrimary = text;
    TextSecondary = textSecondary;
    TextMuted = textMuted;
    TextDisabled = textDisabled;
    Error = UiTokens::Danger;
    ErrorBg = dark ? UiTokens::DangerBg : UiTokens::Hex(0xFCE8E3);
    SuccessLabel = dark ? UiTokens::Success : UiTokens::Hex(0x07883F);
    DangerFace = UiTokens::Danger;
    DangerText = UiTokens::TextOnBrand;
    Warning = dark ? UiTokens::Warning : UiTokens::Hex(0x9A6700);
    BorderLight = border;
    BorderDark = pressed;

    Background = WorkArea;
    Accent = Selection;
    AccentHover = UiTokens::BrandHover;
    AccentActive = UiTokens::BrandPressed;
    AccentMuted = UiTokens::WithAlpha(UiTokens::Brand, dark ? 0.35f : 0.22f);
    Primary = Selection;
    OnPrimary = SelectionText;
    SurfaceContainer = PanelFace;
    SurfaceContainerHigh = control;
    SurfaceRaised = control;
    SurfaceHover = hover;
    OnSurface = TextPrimary;
    OnSurfaceVariant = TextSecondary;
    Outline = BorderLight;
    OutlineVariant = BorderLight;
    PanelBackground = PanelFace;
    GlassPanel = PanelFace;
    Border = BorderLight;
    BorderStrong = borderStrong;
    Success = SuccessLabel;
    SuccessHover = UiTokens::SuccessHover;
    Danger = DangerFace;
    DangerHover = UiTokens::DangerHover;
}

void EditorTheme::DrawTitleBar(ImDrawList* drawList, ImVec2 min, ImVec2 max, const char* title) {
    // Godot section panel title header with clean bottom separator
    const float h = 30.0f;
    const ImVec2 barMax(max.x, min.y + h);
    drawList->AddRectFilled(min, barMax, U32(PanelFace));
    drawList->AddLine(ImVec2(min.x, barMax.y), ImVec2(max.x, barMax.y), U32(BorderLight));

    if (title && title[0]) {
        const ImVec2 textPos(min.x + 10.0f, min.y + 7.0f);
        drawList->AddText(textPos, U32(EditorTheme::TextSecondary), title);
    }
}

void EditorTheme::DrawCanvasBackground(ImDrawList* drawList, ImVec2 min, ImVec2 max) {
    drawList->AddRectFilled(min, max, U32(WorkArea));
}

void EditorTheme::DrawFocusRing(ImDrawList* drawList, ImVec2 min, ImVec2 max,
                                float rounding) {
    if (!drawList)
        return;
    // Keyboard focus only: a mouse click also focuses the control, and an
    // outline after every click is noise. ImGui hides its own nav cursor
    // after mouse input and shows it after keyboard navigation.
    if (!GImGui || !GImGui->NavCursorVisible)
        return;

    // Godot's editor theme uses a separate, expanded StyleBoxFlat for focus
    // instead of replacing the control's normal/hover/pressed style box.
    // ImGui already owns the item geometry, so draw that outside outline here.
    constexpr float expand = 1.0f;
    drawList->AddRect(ImVec2(min.x - expand, min.y - expand),
                      ImVec2(max.x + expand, max.y + expand),
                      U32(Accent), rounding + expand, 0, 2.0f);
}

ImVec4 EditorTheme::GetClearColor() {
    return Desktop;
}

ImFont* EditorTheme::FontMedium() {
    return gFontMedium ? gFontMedium : ImGui::GetFont();
}

ImFont* EditorTheme::FontSemiBold() {
    return gFontSemiBold ? gFontSemiBold : ImGui::GetFont();
}

void EditorTheme::DrawChevron(ImDrawList* drawList, ImVec2 center, float size, ImU32 color,
                              bool open) {
    if (!drawList) return;
    const float h = size * 0.5f;
    const float q = size * 0.25f;
    const float thickness = std::max(1.25f, size / 7.0f);
    const ImDrawListFlags saved = drawList->Flags;
    drawList->Flags |= ImDrawListFlags_AntiAliasedLines;
    if (open) {
        const ImVec2 points[] = { ImVec2(center.x - h * 0.8f, center.y - q * 0.9f),
                                  ImVec2(center.x, center.y + q * 1.1f),
                                  ImVec2(center.x + h * 0.8f, center.y - q * 0.9f) };
        drawList->AddPolyline(points, 3, color, ImDrawFlags_None, thickness);
    } else {
        const ImVec2 points[] = { ImVec2(center.x - q * 0.9f, center.y - h * 0.8f),
                                  ImVec2(center.x + q * 1.1f, center.y),
                                  ImVec2(center.x - q * 0.9f, center.y + h * 0.8f) };
        drawList->AddPolyline(points, 3, color, ImDrawFlags_None, thickness);
    }
    drawList->Flags = saved;
}

void EditorTheme::DrawEmptyState(const char* title, const char* body) {
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (avail.x < 40.0f || avail.y < 40.0f) return;
    const float wrap = std::min(avail.x - 32.0f, 260.0f);
    ImFont* titleFont = FontMedium();
    const float size = ImGui::GetFontSize();
    const ImVec2 titleSize = titleFont->CalcTextSizeA(size, FLT_MAX, 0.0f, title);
    const ImVec2 bodySize = ImGui::CalcTextSize(body, nullptr, false, wrap);
    const float total = titleSize.y + 6.0f + bodySize.y;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float top = origin.y + std::max(12.0f, (avail.y - total) * 0.4f);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddText(titleFont, size, ImVec2(std::floor(origin.x + (avail.x - titleSize.x) * 0.5f), top),
                  U32(TextSecondary), title);
    ImGui::SetCursorScreenPos(ImVec2(std::floor(origin.x + (avail.x - wrap) * 0.5f),
                                     top + titleSize.y + 6.0f));
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrap);
    ImGui::PushStyleColor(ImGuiCol_Text, TextMuted);
    // Center each wrapped line by measuring them individually.
    const char* text = body;
    const char* end = body + std::strlen(body);
    while (text < end) {
        const char* lineEnd = ImGui::GetFont()->CalcWordWrapPosition(size, text, end, wrap);
        if (lineEnd == text) lineEnd = end;
        const float width = ImGui::CalcTextSize(text, lineEnd).x;
        const ImVec2 lineStart = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(std::floor(origin.x + (avail.x - width) * 0.5f), lineStart.y));
        ImGui::TextUnformatted(text, lineEnd);
        text = lineEnd;
        while (text < end && (*text == ' ' || *text == '\n')) ++text;
    }
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();
}

bool EditorTheme::StyledButton(const char* label, const ImVec2& size, AeroButtonKind kind) {
    const float h = size.y > 0.0f ? size.y : ButtonHeight;

    ImVec4 face = BtnFace;
    ImVec4 hover = BtnFaceLight;
    ImVec4 active = BtnDarkShadow;
    ImVec4 text = TextPrimary;
    ImVec4 border = ImVec4(0, 0, 0, 0);
    float borderSize = 0.0f;
    float rounding = ShapeCornerSmall;

    switch (kind) {
    case AeroButtonKind::Danger:
        face = Danger;
        hover = DangerHover;
        active = DangerHover;
        text = SelectionText;
        border = Danger;
        borderSize = 0.0f;
        break;
    case AeroButtonKind::Success:
        face = Success;
        hover = SuccessHover;
        active = SuccessHover;
        text = SelectionText;
        border = Success;
        borderSize = 0.0f;
        break;
    case AeroButtonKind::Primary:
        face = Brand;
        hover = BrandHover;
        active = BrandPressed;
        text = SelectionText;
        border = Brand;
        borderSize = 0.0f;
        break;
    case AeroButtonKind::Secondary:
    default:
        break;
    }

    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, rounding);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, borderSize);
    ImGui::PushStyleColor(ImGuiCol_Border, border);
    ImGui::PushStyleColor(ImGuiCol_Button, face);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, active);
    ImGui::PushStyleColor(ImGuiCol_Text, text);

    const bool pressed = ImGui::Button(label, ImVec2(size.x, h));
    if (ImGui::IsItemFocused()) {
        DrawFocusRing(ImGui::GetWindowDrawList(), ImGui::GetItemRectMin(),
                      ImGui::GetItemRectMax(), rounding);
    }

    ImGui::PopStyleColor(5);
    ImGui::PopStyleVar(3);
    return pressed;
}

bool EditorTheme::Checkbox(const char* label, bool* value) {
    if (!label || !value)
        return false;

    const ImGuiStyle& style = ImGui::GetStyle();
    const float hitHeight = ImGui::GetFrameHeight();
    // Keep a full-height hit target, but use the compact visual size found in
    // Godot's inspector. The old square filled the entire row and collided
    // visually with component-card borders.
    const float size = std::max(14.0f, std::floor(hitHeight * 0.68f));
    const ImVec2 labelSize = ImGui::CalcTextSize(label, nullptr, true);
    const float labelGap = labelSize.x > 0.0f ? style.ItemInnerSpacing.x : 0.0f;
    const ImVec2 itemMin = ImGui::GetCursorScreenPos();
    const ImVec2 min(itemMin.x, itemMin.y + std::floor((hitHeight - size) * 0.5f));
    const ImVec2 max(min.x + size, min.y + size);
    const ImVec2 itemSize(size + labelGap + labelSize.x, hitHeight);

    const bool pressed = ImGui::InvisibleButton(label, itemSize);
    if (pressed)
        *value = !*value;

    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    ImVec4 fill = *value ? Selection : InputBg;
    if (held)
        fill = *value ? AccentActive : BtnDarkShadow;
    else if (hovered)
        fill = *value ? AccentHover : BtnFaceLight;

    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(min, max, ImGui::GetColorU32(fill), ShapeCornerExtraSmall);
    if (!*value)
        drawList->AddRect(min, max, ImGui::GetColorU32(BorderStrong),
                          ShapeCornerExtraSmall, 0, 1.0f);

    if (*value) {
        const float scale = size / 18.0f;
        const ImVec2 checkA(min.x + 4.5f * scale, min.y + 9.2f * scale);
        const ImVec2 checkB(min.x + 7.4f * scale, min.y + 12.0f * scale);
        const ImVec2 checkC(min.x + 13.5f * scale, min.y + 5.7f * scale);
        const ImU32 checkColor = ImGui::GetColorU32(SelectionText);
        const float thickness = std::max(1.5f, 1.7f * scale);
        const ImVec2 check[] = { checkA, checkB, checkC };
        const ImDrawListFlags saved = drawList->Flags;
        drawList->Flags |= ImDrawListFlags_AntiAliasedLines;
        drawList->AddPolyline(check, 3, checkColor, ImDrawFlags_None, thickness);
        drawList->Flags = saved;
    }

    if (labelSize.x > 0.0f) {
        const char* renderedEnd = label;
        while (*renderedEnd && !(renderedEnd[0] == '#' && renderedEnd[1] == '#'))
            ++renderedEnd;
        const ImVec2 textPos(max.x + labelGap,
                             itemMin.y + (hitHeight - labelSize.y) * 0.5f);
        drawList->AddText(textPos, ImGui::GetColorU32(ImGuiCol_Text),
                          label, renderedEnd);
    }

    if (ImGui::IsItemFocused())
        DrawFocusRing(drawList, min, max, ShapeCornerExtraSmall);

    return pressed;
}

void EditorTheme::Apply() {
    // Figma-style system: tone-separated surfaces, borderless rounded
    // controls, generous rows, and one accent reserved for selection/focus.
    ImGuiStyle& s = ImGui::GetStyle();
    ImVec4* c = s.Colors;

    s.WindowRounding = 0.0f;
    s.ChildRounding = ShapeCornerMedium;
    s.FrameRounding = ShapeCornerSmall;
    s.PopupRounding = ShapeCornerLarge;
    s.ScrollbarRounding = 8.0f;
    s.GrabRounding = ShapeCornerSmall;
    s.TabRounding = ShapeCornerSmall;

    s.WindowPadding = ImVec2(10.0f, 10.0f);
    s.FramePadding = ImVec2(8.0f, FramePaddingY);
    s.ItemSpacing = ImVec2(8.0f, 6.0f);
    s.ItemInnerSpacing = ImVec2(6.0f, 4.0f);
    s.CellPadding = ImVec2(6.0f, 3.0f);
    s.ScrollbarSize = 10.0f;
    s.GrabMinSize = 10.0f;
    s.IndentSpacing = 16.0f;
    s.TabBarOverlineSize = 0.0f;
    s.TabBorderSize = 0.0f;
    s.TabBarBorderSize = 0.0f;

    // Surfaces are separated by tone; outlines are reserved for dividers.
    s.WindowBorderSize = 0.0f;
    s.ChildBorderSize = 0.0f;
    s.PopupBorderSize = 1.0f;
    s.FrameBorderSize = 0.0f;
    s.SeparatorTextBorderSize = 1.0f;
    s.SeparatorTextAlign = ImVec2(0.0f, 0.5f);
    s.SeparatorTextPadding = ImVec2(10.0f, 4.0f);

    // Floating-panel docking: panels are separated by a canvas gap, and the
    // ImGui window-menu (down-arrow) button never appears in panel headers.
    s.DockingSeparatorSize = 4.0f;
    s.WindowMenuButtonPosition = ImGuiDir_None;

    s.TreeLinesFlags = ImGuiTreeNodeFlags_DrawLinesNone;
    s.TreeLinesSize = 1.0f;
    s.TreeLinesRounding = 0.0f;
    s.CircleTessellationMaxError = 0.20f;
    s.CurveTessellationTol = 1.0f;
    // Axis-aligned 1 px rules stay crisp; strokes that need smoothness (icons,
    // chevrons) opt into antialiasing locally.
    s.AntiAliasedLines = false;
    s.AntiAliasedLinesUseTex = false;
    s.AntiAliasedFill = true;
    s.DisabledAlpha = 0.45f;
    s.SelectableTextAlign = ImVec2(0.0f, 0.5f);

    c[ImGuiCol_Text] = TextPrimary;
    // TextDisabled is used for secondary labels and hints throughout the
    // editor, so it maps to the readable tertiary tone; disabled widgets are
    // dimmed through DisabledAlpha instead.
    c[ImGuiCol_TextDisabled] = TextMuted;
    c[ImGuiCol_WindowBg] = PanelFace;
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = gDarkMode ? UiTokens::BgMenu : PanelFace;
    c[ImGuiCol_Border] = BorderLight;
    c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);

    c[ImGuiCol_FrameBg] = InputBg;
    c[ImGuiCol_FrameBgHovered] = SurfaceHover;
    c[ImGuiCol_FrameBgActive] = SurfaceHover;

    c[ImGuiCol_TitleBg] = PanelFace;
    c[ImGuiCol_TitleBgActive] = PanelFace;
    c[ImGuiCol_TitleBgCollapsed] = PanelFace;

    c[ImGuiCol_MenuBarBg] = WorkArea;

    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = UiTokens::Rgba(0xFFFFFF, 0x26);
    c[ImGuiCol_ScrollbarGrabHovered] = UiTokens::Rgba(0xFFFFFF, 0x40);
    c[ImGuiCol_ScrollbarGrabActive] = UiTokens::Rgba(0xFFFFFF, 0x59);

    c[ImGuiCol_CheckMark] = SelectionText;
    c[ImGuiCol_SliderGrab] = Accent;
    c[ImGuiCol_SliderGrabActive] = AccentActive;

    c[ImGuiCol_Button] = BtnFace;
    c[ImGuiCol_ButtonHovered] = BtnFaceLight;
    c[ImGuiCol_ButtonActive] = BtnDarkShadow;

    // Lists and trees: quiet hover, translucent-blue selection.
    c[ImGuiCol_Header] = UiTokens::BgSelected;
    c[ImGuiCol_HeaderHovered] = UiTokens::BgRowHover;
    c[ImGuiCol_HeaderActive] = UiTokens::BgSelected;

    c[ImGuiCol_Separator] = BorderLight;
    c[ImGuiCol_SeparatorHovered] = UiTokens::WithAlpha(Accent, 0.70f);
    c[ImGuiCol_SeparatorActive] = Accent;

    c[ImGuiCol_ResizeGrip] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ResizeGripHovered] = UiTokens::WithAlpha(Accent, 0.60f);
    c[ImGuiCol_ResizeGripActive] = Accent;

    // Panel headers read as segmented text tabs on the panel surface.
    c[ImGuiCol_Tab] = PanelFace;
    c[ImGuiCol_TabHovered] = UiTokens::BgRowHover;
    c[ImGuiCol_TabSelected] = SurfaceContainerHigh;
    c[ImGuiCol_TabSelectedOverline] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TabDimmed] = PanelFace;
    c[ImGuiCol_TabDimmedSelected] = SurfaceContainerHigh;
    c[ImGuiCol_TabDimmedSelectedOverline] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TabActive] = SurfaceContainerHigh;
    c[ImGuiCol_TabUnfocused] = PanelFace;
    c[ImGuiCol_TabUnfocusedActive] = SurfaceContainerHigh;

    c[ImGuiCol_DockingPreview] = UiTokens::WithAlpha(Accent, 0.30f);
    c[ImGuiCol_DockingEmptyBg] = WorkArea;

    c[ImGuiCol_TableHeaderBg] = SurfaceContainerHigh;
    c[ImGuiCol_TableBorderStrong] = BorderLight;
    c[ImGuiCol_TableBorderLight] = BorderLight;
    c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableRowBgAlt] = UiTokens::Rgba(0xFFFFFF, 0x06);

    c[ImGuiCol_PlotLines] = Accent;
    c[ImGuiCol_PlotHistogram] = UiTokens::Component;
    c[ImGuiCol_NavCursor] = Accent;
    c[ImGuiCol_NavWindowingHighlight] = Accent;
    c[ImGuiCol_InputTextCursor] = TextPrimary;
    c[ImGuiCol_TextLink] = LinkCyan;
    c[ImGuiCol_TreeLines] = BorderLight;
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.55f);

    c[ImGuiCol_DragDropTarget] = Accent;
    c[ImGuiCol_TextSelectedBg] = UiTokens::WithAlpha(Accent, 0.35f);
}

float EditorTheme::GetDefaultFontSizeForDisplay() {
#ifdef _WIN32
    // Query DPI of the primary monitor.
    HDC hdc = GetDC(nullptr);
    if (hdc) {
        const int dpiX = GetDeviceCaps(hdc, LOGPIXELSX);
        ReleaseDC(nullptr, hdc);
        // 96 DPI = 100% = 13px baseline
        // Scale proportionally: size = 13 * (dpi / 96)
        const float scale = static_cast<float>(dpiX) / 96.0f;
        // Also factor in vertical resolution for very high-res displays.
        const int screenH = GetSystemMetrics(SM_CYSCREEN);
        float sizeFromRes = 13.0f;
        if (screenH >= 2160)      sizeFromRes = 16.0f; // 4K
        else if (screenH >= 1440) sizeFromRes = 14.0f; // 1440p
        else                      sizeFromRes = 13.0f; // 1080p and below
        // Take the larger of DPI-scaled and resolution-based values.
        return std::max(sizeFromRes, std::round(13.0f * scale));
    }
#endif
    return 13.0f;
}

static void LoadFontsInternal(float fontSize) {
    ImGuiIO& io = ImGui::GetIO();

    // Inter is designed for UI sizes; render it at its natural weight. The old
    // 1.1x rasterizer boost made 13 px text look smeared and heavy.
    ImFontConfig cfg;
    cfg.OversampleH = 2;
    cfg.OversampleV = 1;
    cfg.PixelSnapH = true;
    cfg.RasterizerMultiply = 1.0f;

    const char* cjkPaths[] = {
        "C:\\Windows\\Fonts\\meiryo.ttc",
        "C:\\Windows\\Fonts\\YuGothM.ttc",
        "C:\\Windows\\Fonts\\YuGothR.ttc",
        "/System/Library/Fonts/ヒラギノ角ゴシック W3.ttc",
    };
    auto mergeCjk = [&]() {
        ImFontConfig cjkCfg = cfg;
        cjkCfg.MergeMode = true;
        for (const char* path : cjkPaths) {
            if (std::filesystem::exists(path)) {
                io.Fonts->AddFontFromFileTTF(path, fontSize, &cjkCfg,
                                             io.Fonts->GetGlyphRangesJapanese());
                break;
            }
        }
    };
    auto loadInter = [&](const char* file) -> ImFont* {
        const std::filesystem::path path = ResolveBundledFont(file);
        if (path.empty()) return nullptr;
        ImFont* font = io.Fonts->AddFontFromFileTTF(PathUtf8::ToString(path).c_str(), fontSize, &cfg);
        if (font) mergeCjk();
        return font;
    };

    ImFont* font = loadInter("Inter-Regular.ttf");
    if (!font) {
        const char* fallbacks[] = {
            "C:\\Windows\\Fonts\\SegUIVar.ttf",
            "C:\\Windows\\Fonts\\segoeui.ttf",
        };
        for (const char* path : fallbacks) {
            if (std::filesystem::exists(path)) {
                font = io.Fonts->AddFontFromFileTTF(path, fontSize, &cfg);
                break;
            }
        }
        if (font) mergeCjk();
    }
    if (!font)
        font = io.Fonts->AddFontDefault(&cfg);
    io.FontDefault = font;

    gFontMedium = loadInter("Inter-Medium.ttf");
    gFontSemiBold = loadInter("Inter-SemiBold.ttf");

    io.FontGlobalScale = 1.0f;
}

void EditorTheme::LoadFonts(float fontSize) {
    if (fontSize <= 0.0f)
        fontSize = GetDefaultFontSizeForDisplay();
    LoadFontsInternal(fontSize);
}

void EditorTheme::RebuildFonts(float fontSize) {
    if (fontSize <= 0.0f)
        fontSize = GetDefaultFontSizeForDisplay();
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    LoadFontsInternal(fontSize);
    io.Fonts->Build();
}

} // namespace MipsyncEngine
