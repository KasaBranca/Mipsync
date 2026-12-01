#include "EditorMenu.h"
#include <imgui_internal.h>
#include <vector>

namespace MipsyncEngine::EditorMenu {
namespace {
// Popups (menus, context menus, submenus) styled by this module, so EndPopup /
// EndMenu know which ones to unwind.
std::vector<ImGuiWindow*> s_Popups;

// Native ImGui menu rows pad their highlight by half the item spacing on each
// side; window padding = inset + half spacing keeps the highlight exactly
// kRowInset from every popup edge.
constexpr ImVec2 kRowSpacing{ 8.0f, 8.0f };
constexpr ImVec2 kMenuPadding{ kRowInset + kRowSpacing.x * 0.5f, kRowInset + kRowSpacing.y * 0.5f };

bool TrackStyledPopup(bool open) {
    if (!open) return false;
    PushItemsStyle(true);
    s_Popups.push_back(ImGui::GetCurrentWindow());
    return true;
}
bool FinishBegin(bool open) {
    PopPopupStyle();
    return TrackStyledPopup(open);
}
bool PopTrackedPopup() {
    const bool styled = !s_Popups.empty() && s_Popups.back() == ImGui::GetCurrentWindow();
    if (styled) { s_Popups.pop_back(); PopItemsStyle(); }
    return styled;
}
} // namespace

void PushPopupStyle(bool applyBorder) {
    ImGui::PushStyleColor(ImGuiCol_PopupBg, Face);
    ImGui::PushStyleColor(ImGuiCol_Border, applyBorder ? Border : ImGui::GetStyleColorVec4(ImGuiCol_Border));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, EditorTheme::ShapeCornerLarge);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, kMenuPadding);
}
void PopPopupStyle() { ImGui::PopStyleVar(3); ImGui::PopStyleColor(2); }

void PushItemsStyle(bool nativeMenuRows) {
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, nativeMenuRows ? kRowSpacing : ImVec2(kRowSpacing.x, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0, 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_MenuItemRounding, EditorTheme::ShapeCornerSmall);
    ImGui::PushStyleVar(ImGuiStyleVar_SelectableRounding, EditorTheme::ShapeCornerSmall);
    ImGui::PushStyleColor(ImGuiCol_Text, Text);
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, Disabled);
    ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0, 0, 0, 0));
    // One quiet, neutral highlight for every menu and dropdown row.
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, RowHover);
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, RowPressed);
    ImGui::PushStyleColor(ImGuiCol_Separator, Border);
}
void PopItemsStyle() { ImGui::PopStyleColor(6); ImGui::PopStyleVar(4); }

bool BeginPopup(const char* id, ImGuiWindowFlags flags) {
    PushPopupStyle(); return FinishBegin(ImGui::BeginPopup(id, flags));
}
bool BeginPopupContextItem(const char* id, ImGuiPopupFlags flags) {
    PushPopupStyle(); return FinishBegin(ImGui::BeginPopupContextItem(id, flags));
}
bool BeginPopupContextWindow(const char* id, ImGuiPopupFlags flags) {
    PushPopupStyle(); return FinishBegin(ImGui::BeginPopupContextWindow(id, flags));
}
void EndPopup() {
    PopTrackedPopup();
    ImGui::EndPopup();
}

bool BeginHoverMenu(const char* label, bool enabled) {
    auto* window = ImGui::GetCurrentWindow();
    const auto& context = *ImGui::GetCurrentContext();
    const float padding = ImGui::GetStyle().ItemSpacing.x;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + ImGui::CalcTextSize(label).x + padding,
                     min.y + ImGui::GetFrameHeight());
    if (enabled && window->DC.MenuBarAppending && context.ActiveId == 0 &&
        ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup) &&
        ImGui::IsMouseHoveringRect(min, max) && !ImGui::IsPopupOpen(label))
        ImGui::OpenPopup(label);
    return BeginMenu(label, enabled);
}

// Menu-bar menus and submenus get the same popup + row style as context menus.
// The popup look is captured when ImGui begins the menu window, so it is
// pushed around BeginMenu only.
bool BeginMenu(const char* label, bool enabled) {
    PushPopupStyle();
    // The menu's own row (menu bar label or submenu parent) stays highlighted
    // with the same neutral fill while its popup is open.
    ImGui::PushStyleColor(ImGuiCol_Header, RowHover);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, RowHover);
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, RowPressed);
    const bool open = ImGui::BeginMenu(label, enabled);
    ImGui::PopStyleColor(3);
    PopPopupStyle();
    return TrackStyledPopup(open);
}
void EndMenu() {
    PopTrackedPopup();
    ImGui::EndMenu();
}
bool MenuItem(const char* label, const char* shortcut, bool selected, bool enabled) {
    return ImGui::MenuItem(label, shortcut, selected, enabled);
}
bool MenuItem(const char* label, const char* shortcut, bool* selected, bool enabled) {
    const bool picked = MenuItem(label, shortcut, selected && *selected, enabled);
    if (picked && selected) *selected = !*selected;
    return picked;
}
} // namespace MipsyncEngine::EditorMenu
