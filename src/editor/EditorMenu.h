#pragma once
#include "EditorTheme.h"
#include <imgui.h>

namespace MipsyncEngine::EditorMenu {
bool BeginHoverMenu(const char* label, bool enabled = true);
// Dark, Figma-style menus: one step darker than panels, hairline border,
// quiet neutral highlight rows inset evenly from every popup edge.
inline constexpr ImVec4 Face = UiTokens::BgMenu;
inline constexpr ImVec4 RowHover = UiTokens::Rgba(0xFFFFFF, 0x14);
inline constexpr ImVec4 RowPressed = UiTokens::Rgba(0xFFFFFF, 0x1F);
/// Gap between a row highlight and the popup edge (left, right, top, bottom).
inline constexpr float kRowInset = 4.0f;
inline constexpr ImVec4 Text = UiTokens::Text;
inline constexpr ImVec4 Disabled = UiTokens::TextDisabled;
inline constexpr ImVec4 Border = UiTokens::Hex(0x3D3D3D);

void PushPopupStyle(bool applyBorder = true);
void PopPopupStyle();
void PushItemsStyle(bool nativeMenuRows = false);
void PopItemsStyle();
bool BeginPopup(const char* id, ImGuiWindowFlags flags = 0);
bool BeginPopupContextItem(const char* id = nullptr,
                          ImGuiPopupFlags flags = ImGuiPopupFlags_MouseButtonRight);
bool BeginPopupContextWindow(const char* id = nullptr,
                            ImGuiPopupFlags flags = ImGuiPopupFlags_MouseButtonRight);
// Also accepts ordinary ImGui popups so mixed popup/dialog code can safely
// share the closing function without inheriting a menu's appearance.
void EndPopup();
bool BeginMenu(const char* label, bool enabled = true);
void EndMenu();
bool MenuItem(const char* label, const char* shortcut = nullptr, bool selected = false, bool enabled = true);
bool MenuItem(const char* label, const char* shortcut, bool* selected, bool enabled = true);
}
