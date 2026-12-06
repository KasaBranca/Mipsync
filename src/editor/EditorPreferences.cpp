#include "EditorPreferences.h"
#include "EditorDropdown.h"
#include "EditorTheme.h"
#include "EditorMenu.h"
#include "EditorPreferencesNativeWindow.h"
#include "EditorAnimatorUi.h"
#include "EditorIconSet.h"
#include <cstdio>
#include <imgui_internal.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <cfloat>

namespace MipsyncEngine {
const std::vector<const char*>& EditorPreferenceCategories() {
    static const std::vector<const char*> categories = {
        "General", "Appearance", "Scene View", "Gizmos", "Game View", "Project", "Console", "PS1 Controller"};
    return categories;
}
const std::vector<PreferenceDefinition>& EditorPreferenceDefinitions() {
    using K = PreferenceKind;
    static const auto definitions = [] {
    std::vector<PreferenceDefinition> result = {
        {"focusGameOnPlay", "General", "Focus Game View on Play", K::Toggle, 1, 0, 1},
        {"saveBeforePlay", "General", "Prefer Save before Play", K::Toggle, 0, 0, 1, nullptr,
            "Choose Save as the default action in the save confirmation shown before Play."},
        {"undoSteps", "General", "Undo history limit", K::Integer, 64, 8, 256},
        {"doubleClickTime", "General", "Double-click interval (seconds)", K::Number, .3, .1, .8},
        {"dragThreshold", "General", "Drag threshold (pixels)", K::Number, 6, 1, 20},
        {"fontSize", "Appearance", "Font size (restart required)", K::Integer, 13, 8, 32, nullptr, "Saved now; restart the editor when convenient to apply the new font size."},
        {"scrollbarSize", "Appearance", "Scrollbar width", K::Number, 11, 8, 24},
        {"tooltipDelay", "Appearance", "Tooltip delay (seconds)", K::Number, .4, 0, 2, nullptr, "Delay for preference descriptions and other delayed tooltips."},
        {"orbitSensitivity", "Scene View", "Orbit sensitivity", K::Number, .3, .01, 2},
        {"panSensitivity", "Scene View", "Pan sensitivity", K::Number, .01, .001, .05},
        {"zoomSensitivity", "Scene View", "Zoom sensitivity", K::Number, 1, .1, 4},
        {"flySpeed", "Scene View", "Fly speed", K::Number, 5, .1, 100},
        {"flyBoost", "Scene View", "Shift speed multiplier", K::Number, 3, 1, 10},
        {"invertOrbitY", "Scene View", "Invert orbit Y", K::Toggle, 0, 0, 1},
        {"sceneFov", "Scene View", "Field of view", K::Number, 60, 15, 120},
        {"sceneNearClip", "Scene View", "Near clipping plane", K::Number, .001, .001, 1},
        {"sceneFarClip", "Scene View", "Far clipping plane", K::Number, 2000, 10, 10000},
        {"gizmoColliders", "Gizmos", "Collider outlines", K::Toggle, 1, 0, 1},
        {"gizmoLights", "Gizmos", "Light icons and ranges", K::Toggle, 1, 0, 1},
        {"gizmoCameras", "Gizmos", "Camera frustums", K::Toggle, 1, 0, 1},
        {"gizmoMeshes", "Gizmos", "Mesh subdivision preview", K::Toggle, 1, 0, 1},
        {"gizmoCanvases", "Gizmos", "Canvas outlines", K::Toggle, 1, 0, 1},
        {"gizmoModeler", "Gizmos", "Modeler overlay", K::Toggle, 1, 0, 1},
        {"gameViewGizmos", "Game View", "Show gizmos", K::Toggle, 0, 0, 1},
        {"gameViewStatistics", "Game View", "Show statistics", K::Toggle, 0, 0, 1},
        {"gameViewPlayMode", "Game View", "Play behavior", K::Choice, 0, 0, 1, "Play Focused\0Play Maximized\0"},
        {"gameViewWidth", "Game View", "Render width", K::Integer, 1024, 160, 3840},
        {"gameViewHeight", "Game View", "Render height", K::Integer, 768, 120, 2160},
        {"scriptLanguage", "Scripting", "New script language", K::Choice, 0, 0, 1, "C\0Mips# (legacy)\0", "Language of scripts made with Create > Script. Existing scripts in either language keep working, and one project can mix both."},
        {"projectThumbnailSize", "Project", "Thumbnail size", K::Number, 72, 48, 160},
        {"projectTooltips", "Project", "Asset path tooltips", K::Toggle, 1, 0, 1},
        {"projectAutoRefresh", "Project", "Refresh files automatically", K::Toggle, 0, 0, 1},
        {"projectRefreshInterval", "Project", "Refresh interval (seconds)", K::Number, 5, 1, 60},
        {"consoleInfo", "Console", "Show information", K::Toggle, 1, 0, 1},
        {"consoleWarnings", "Console", "Show warnings", K::Toggle, 1, 0, 1},
        {"consoleErrors", "Console", "Show errors", K::Toggle, 1, 0, 1},
        {"consoleDebug", "Console", "Show debug and trace", K::Toggle, 1, 0, 1},
        {"consoleAutoScroll", "Console", "Follow latest messages", K::Toggle, 1, 0, 1},
        {"consoleDisplayLimit", "Console", "Maximum visible messages", K::Integer, 1000, 50, 10000},
        {"padMouseSensitivity", "PS1 Controller", "Mouse stick sensitivity", K::Number, .003, .0001, .02, nullptr, "Mouse speed is converted to a stick value between -1 and 1. Faster motion reaches full stick deflection."},
        {"padInvertMouseX", "PS1 Controller", "Invert mouse X", K::Toggle, 0, 0, 1},
        {"padInvertMouseY", "PS1 Controller", "Invert mouse Y", K::Toggle, 0, 0, 1},
        {"padDeadzone", "PS1 Controller", "Physical stick deadzone", K::Number, .125, 0, .9},
    };
    for (const auto& control : PS1Controls)
        result.push_back({control.preference,"PS1 Controller",control.name,K::Binding,
            double(control.binding),-1,std::strstr(control.name,"Stick") ? 1103.0 : 1004.0,nullptr,"Keyboard or mouse input for this PS1 control in Game View."});
    return result;
    }();
    return definitions;
}
static const PreferenceDefinition* Find(const char* key) {
    for (const auto& d : EditorPreferenceDefinitions()) if (std::strcmp(d.key, key) == 0) return &d;
    return nullptr;
}
double EditorPreferences::Get(const char* key) const {
    const auto* d = Find(key);
    if (!d) return 0;
    double value = std::strcmp(key, "fontSize") == 0 ? m_DefaultFontSize : d->initial;
    auto it = m_Document.find(key);
    if (it != m_Document.end()) {
        if (std::strcmp(key, "gameViewPlayMode") == 0 && it->is_string())
            value = *it == "Maximized" ? 1 : 0;
        else if (it->is_boolean()) value = it->get<bool>() ? 1 : 0;
        else if (it->is_number()) value = it->get<double>();
    }
    if (!std::isfinite(value)) value = d->initial;
    value = std::clamp(value, d->minimum, d->maximum);
    if (d->kind == PreferenceKind::Binding) {
        const int binding = static_cast<int>(std::round(value));
        if (std::none_of(PS1BindingOptions().begin(),PS1BindingOptions().end(),
            [binding](const auto& option) { return option.code==binding; })) value=d->initial;
    }
    return d->kind == PreferenceKind::Number ? value : std::round(value);
}
PS1PadMapping EditorPreferences::GetPS1PadMapping() const {
    PS1PadMapping mapping;
    for (size_t i=0; i<PS1Controls.size(); ++i) mapping.bindings[i]=static_cast<int>(Get(PS1Controls[i].preference));
    mapping.mouseSensitivity=static_cast<float>(Get("padMouseSensitivity"));
    mapping.deadzone=static_cast<float>(Get("padDeadzone"));
    mapping.invertMouseX=Enabled("padInvertMouseX"); mapping.invertMouseY=Enabled("padInvertMouseY");
    return mapping;
}
void EditorPreferences::Set(const char* key, double value) {
    const auto* d = Find(key);
    if (!d) return;
    if (!std::isfinite(value)) value = d->initial;
    value = std::clamp(value, d->minimum, d->maximum);
    if (d->kind != PreferenceKind::Number) value = std::round(value);
    if (std::strcmp(key, "gameViewPlayMode") == 0) m_Document[key] = value == 1 ? "Maximized" : "Focused";
    else if (d->kind == PreferenceKind::Toggle) m_Document[key] = value != 0;
    else m_Document[key] = value;
}
void EditorPreferences::Load(const nlohmann::json& document, float defaultFontSize) {
    m_DefaultFontSize = std::clamp(defaultFontSize, 8.0f, 32.0f);
    m_Document = document.is_object() ? document : nlohmann::json::object();
    // Migrate the old separate mouse destination into visible direction bindings.
    // Keep individually customized keys and only replace the old stick defaults.
    if (!m_Document.contains("padDirectionBindingsVersion") && m_Document.contains("padMouseStick")) {
        const auto& oldTarget=m_Document["padMouseStick"];
        const double value=oldTarget.is_number() ? oldTarget.get<double>() : 2;
        const int target=std::isfinite(value) ? int(std::clamp(value,0.0,2.0)) : 2;
        constexpr int keys[8]={'W','S','A','D','I','K','J','L'};
        constexpr int directions[4]={PS1MouseUp,PS1MouseDown,PS1MouseLeft,PS1MouseRight};
        for (int i=0; i<8; ++i) {
            const char* key=PS1Controls[16+i].preference;
            const auto found=m_Document.find(key);
            if (found!=m_Document.end() && (!found->is_number() || found->get<double>()!=keys[i])) continue;
            m_Document[key]=(target==i/4+1) ? directions[i%4] : keys[i];
        }
    }
    m_Document["padDirectionBindingsVersion"]=1;
    m_Document.erase("padMouseStick");
    auto version = m_Document.find("fontSizeDefaultVersion");
    if (m_Document.contains("fontSize") &&
        (version == m_Document.end() || !version->is_number() || version->get<double>() < 1) && Get("fontSize") == 12)
        Set("fontSize", 13);
    for (const auto& d : EditorPreferenceDefinitions()) Set(d.key, Get(d.key));
}
nlohmann::json EditorPreferences::Save() const {
    auto result = m_Document;
    result["fontSizeDefaultVersion"] = 1;
    result["preferencesVersion"] = 1;
    return result;
}
double EditorPreferences::DefaultValue(const char* key) const {
    const auto* d = Find(key);
    if (!d) return 0;
    return std::strcmp(key, "fontSize") == 0 ? m_DefaultFontSize : d->initial;
}
bool EditorPreferences::IsModified(const char* key) const {
    const auto* d = Find(key);
    if (!d) return false;
    const double tolerance = d->kind == PreferenceKind::Number ? std::max(1e-6, (d->maximum - d->minimum) * 1e-5) : 0.5;
    return std::abs(Get(key) - std::clamp(DefaultValue(key), d->minimum, d->maximum)) > tolerance;
}
void EditorPreferences::Reset(const char* key) { Set(key, DefaultValue(key)); }
void EditorPreferences::ResetCategory(const char* category) {
    for (const auto& d : EditorPreferenceDefinitions()) if (std::strcmp(d.category, category) == 0)
        Set(d.key, std::strcmp(d.key, "fontSize") == 0 ? m_DefaultFontSize : d.initial);
}
bool EditorPreferences::Matches(const PreferenceDefinition& d, const char* search) const {
    auto lower = [](std::string s) { for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return s; };
    return lower(std::string(d.category) + " " + d.label + " " + (d.help ? d.help : "")).find(lower(search)) != std::string::npos;
}
namespace {
using namespace AnimatorUi;
// The search box keeps its own edit buffer; reload it after clearing m_Search.
bool s_SyncSearch = false;

EditorIcon CategoryIcon(const std::string& category) {
    if (category == "General") return EditorIcon::Sliders;
    if (category == "Appearance") return EditorIcon::Palette;
    if (category == "Scene View") return EditorIcon::Scene;
    if (category == "Gizmos") return EditorIcon::Gizmos;
    if (category == "Game View") return EditorIcon::Play;
    if (category == "Project") return EditorIcon::Folder;
    if (category == "Console") return EditorIcon::Console;
    if (category == "PS1 Controller") return EditorIcon::Gamepad;
    return EditorIcon::Sliders;
}

const char* CategoryDescription(const std::string& category) {
    if (category == "General") return "Play mode, undo history and input timing.";
    if (category == "Appearance") return "Text size, scrollbars and tooltips.";
    if (category == "Scene View") return "Camera navigation and projection in the Scene View.";
    if (category == "Gizmos") return "Overlays drawn on top of the Scene View.";
    if (category == "Game View") return "Play behavior, overlays and render resolution.";
    if (category == "Project") return "Thumbnails, tooltips and file refreshing in the Project window.";
    if (category == "Console") return "Which messages the Console shows and how it scrolls.";
    if (category == "PS1 Controller") return "How keyboard and mouse drive the virtual PS1 pad in Game View.";
    return "";
}

// Figma-like switch. Returns true when toggled.
bool ToggleSwitch(const char* id, bool* value) {
    const float h = std::round(ImGui::GetFontSize() * 1.35f);
    const float w = std::round(h * 1.8f);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float y = at.y + std::floor((ImGui::GetFrameHeight() - h) * 0.5f);
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y));
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(w, ImGui::GetFrameHeight()));
    if (clicked) *value = !*value;
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec4 track = *value ? (hovered ? UiTokens::BrandHover : UiTokens::Brand)
                                : (hovered ? UiTokens::BgHover : UiTokens::BgTertiary);
    dl->AddRectFilled(ImVec2(at.x, y), ImVec2(at.x + w, y + h), U32(track), h * 0.5f);
    const float r = h * 0.5f - 2.5f;
    const float cx = *value ? at.x + w - h * 0.5f : at.x + h * 0.5f;
    dl->AddCircleFilled(ImVec2(cx, y + h * 0.5f), r, IM_COL32(255, 255, 255, 255), 20);
    return clicked;
}

bool SearchField(const char* id, const char* hint, char* buffer, size_t size, bool focus) {
    const float iconSize = IconSize();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(iconSize + 14.0f, ImGui::GetStyle().FramePadding.y + 1.0f));
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (focus) ImGui::SetKeyboardFocusHere();
    const bool changed = ImGui::InputTextWithHint(id, hint, buffer, size);
    ImGui::PopStyleVar();
    const float h = ImGui::GetItemRectSize().y;
    DrawEditorIcon(ImGui::GetWindowDrawList(), EditorIcon::Search,
                   ImVec2(at.x + 7.0f + iconSize * 0.5f, at.y + h * 0.5f), iconSize, U32(UiTokens::IconTertiary));
    return changed;
}
} // namespace

void EditorPreferencesWindow::Open(const char* category) {
    for (auto c : EditorPreferenceCategories()) if (std::strcmp(c, category) == 0) m_Category = c;
    m_Search[0] = '\0';
    s_SyncSearch = true;
    m_Open = m_Focus = true;
}
void EditorPreferencesWindow::DrawMenu() {
    for (const auto* category : EditorPreferenceCategories())
        if (EditorMenu::MenuItem(category)) Open(category);
}
bool EditorPreferencesWindow::Draw(EditorPreferences& preferences) {
    if (!m_Open) return false;
    ImGuiWindowClass windowClass;
    windowClass.ClassId = ImGui::GetID("PreferencesStandalone");
    windowClass.ViewportFlagsOverrideSet = ImGuiViewportFlags_NoAutoMerge;
    windowClass.ViewportFlagsOverrideClear = ImGuiViewportFlags_NoDecoration;
    ImGui::SetNextWindowClass(&windowClass);
    const auto* mainViewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(mainViewport->WorkPos.x + mainViewport->WorkSize.x * .5f,
                                   mainViewport->WorkPos.y + mainViewport->WorkSize.y * .5f),
                            ImGuiCond_FirstUseEver, ImVec2(.5f, .5f));
    ImGui::SetNextWindowSize(ImVec2(860, 600), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(620, 380), ImVec2(FLT_MAX, FLT_MAX));
    const bool focusSearch = m_Focus;
    if (m_Focus) { ImGui::SetNextWindowFocus(); m_Focus = false; }
    bool changed = false;
    // The native platform window already provides the caption and close button.
    // Keep an ImGui caption only when viewports/native decorations are unavailable.
    const bool nativeCaption = (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) != 0;
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    if (nativeCaption) flags |= ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, UiTokens::Bg);
    const bool visible = ImGui::Begin("Preferences", &m_Open, flags);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    m_ItemRects.clear();
    if (visible) {
        if (nativeCaption) PreferencesNativeWindow::Apply(ImGui::GetWindowViewport());
        const bool windowFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
        const bool requestSearchFocus = focusSearch ||
            (windowFocused && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F));
        if (windowFocused && ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) {
            if (m_Search[0]) {
                m_Search[0] = '\0';
                s_SyncSearch = true;
            } else {
                m_Open = false;
            }
        }

        const auto& definitions = EditorPreferenceDefinitions();
        const float fontSize = ImGui::GetFontSize();
        const float sidebarW = std::clamp(std::round(fontSize * 15.0f), 180.0f, 240.0f);

        // ── Sidebar: search + categories ─────────────────────────────────
        ImGui::PushStyleColor(ImGuiCol_ChildBg, UiTokens::BgSecondary);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 12.0f));
        ImGui::BeginChild("Sidebar", ImVec2(sidebarW, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
        ImGui::PopStyleVar();
        {
            if (s_SyncSearch) {
                if (auto* state = ImGui::GetInputTextState(ImGui::GetID("##PreferencesSearch")))
                    state->ReloadUserBufAndMoveToEnd();
                s_SyncSearch = false;
            }
            SearchField("##PreferencesSearch", "Search", m_Search, sizeof(m_Search), requestSearchFocus);
            m_ItemRects["search"] = ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("Search all preferences (Ctrl+F)");
            ImGui::Dummy(ImVec2(0, 6));
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float rowH = std::round(fontSize * 2.3f);
            const float iconSize = IconSize();
            for (const char* category : EditorPreferenceCategories()) {
                int matches = 0;
                for (const auto& d : definitions)
                    if (std::strcmp(d.category, category) == 0 && preferences.Matches(d, m_Search)) ++matches;
                const bool searching = m_Search[0] != '\0';
                const bool enabled = matches > 0;
                const bool selected = !searching && m_Category == category;
                ImGui::PushID(category);
                const ImVec2 min = ImGui::GetCursorScreenPos();
                const float width = ImGui::GetContentRegionAvail().x;
                ImGui::BeginDisabled(!enabled);
                const bool clicked = ImGui::InvisibleButton("##category", ImVec2(width, rowH));
                m_ItemRects[std::string("category:") + category] = ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
                const bool hovered = ImGui::IsItemHovered();
                ImGui::EndDisabled();
                if (clicked) {
                    m_Category = category;
                    if (searching) {
                        m_Search[0] = '\0';
                        s_SyncSearch = true;
                    }
                }
                const ImVec2 max(min.x + width, min.y + rowH);
                if (selected)
                    dl->AddRectFilled(min, max, U32(UiTokens::BgSelected), EditorTheme::ShapeCornerSmall);
                else if (hovered && enabled)
                    dl->AddRectFilled(min, max, U32(UiTokens::BgRowHover), EditorTheme::ShapeCornerSmall);
                const ImVec4 fg = !enabled ? UiTokens::TextDisabled : selected ? UiTokens::Text : UiTokens::TextSecondary;
                DrawEditorIcon(dl, CategoryIcon(category), ImVec2(min.x + 8.0f + iconSize * 0.5f, min.y + rowH * 0.5f),
                               iconSize, U32(!enabled ? UiTokens::IconTertiary : selected ? UiTokens::Icon : UiTokens::IconSecondary));
                const ImVec2 ts = ImGui::CalcTextSize(category);
                dl->AddText(ImVec2(min.x + 16.0f + iconSize, std::floor(min.y + (rowH - ts.y) * 0.5f)), U32(fg), category);
                if (searching && enabled) {
                    char count[16];
                    std::snprintf(count, sizeof(count), "%d", matches);
                    const ImVec2 cs = ImGui::CalcTextSize(count);
                    dl->AddText(ImVec2(max.x - cs.x - 10.0f, std::floor(min.y + (rowH - cs.y) * 0.5f)),
                                U32(UiTokens::TextTertiary), count);
                }
                ImGui::PopID();
            }
            // Footer note pinned to the bottom of the sidebar.
            const char* note = "Changes save automatically";
            const ImVec2 ns = ImGui::CalcTextSize(note);
            const ImVec2 winPos = ImGui::GetWindowPos(), winSize = ImGui::GetWindowSize();
            const float noteY = winPos.y + winSize.y - ns.y - 14.0f;
            if (noteY > ImGui::GetCursorScreenPos().y + 8.0f)
                dl->AddText(ImVec2(winPos.x + 18.0f, noteY), U32(UiTokens::TextTertiary), note);
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
        {
            const ImVec2 sMax = ImGui::GetItemRectMax();
            ImGui::GetWindowDrawList()->AddLine(ImVec2(sMax.x - 0.5f, ImGui::GetItemRectMin().y),
                                                ImVec2(sMax.x - 0.5f, sMax.y), U32(UiTokens::Border));
        }
        ImGui::SameLine(0, 0);

        // ── Content ──────────────────────────────────────────────────────
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(28.0f, 22.0f));
        ImGui::BeginChild("Settings", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
        ImGui::PopStyleVar();
        {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const bool searching = m_Search[0] != '\0';
            const float contentW = ImGui::GetContentRegionAvail().x;

            // Header.
            int resultCount = 0;
            bool categoryModified = false;
            for (const auto& d : definitions) {
                if (searching && preferences.Matches(d, m_Search)) ++resultCount;
                if (!searching && m_Category == d.category && preferences.IsModified(d.key)) categoryModified = true;
            }
            const ImVec2 headerAt = ImGui::GetCursorScreenPos();
            std::string title = searching ? std::string("Search results") : m_Category;
            ImGui::PushFont(EditorTheme::FontSemiBold(), std::round(fontSize * 1.35f));
            ImGui::TextUnformatted(title.c_str());
            ImGui::PopFont();
            if (searching)
                ImGui::TextColored(UiTokens::TextTertiary, "%d %s for \"%s\"", resultCount,
                                   resultCount == 1 ? "match" : "matches", m_Search);
            else
                ImGui::TextColored(UiTokens::TextTertiary, "%s", CategoryDescription(m_Category));
            if (!searching) {
                const char* resetLabel = "Reset to Defaults";
                const float bw = LabelButtonWidth(resetLabel);
                ImGui::SetCursorScreenPos(ImVec2(headerAt.x + contentW - bw, headerAt.y + 2.0f));
                ImGui::BeginDisabled(!categoryModified);
                if (IconButton("##reset_category", EditorIcon::Reset, ImVec2(bw, ImGui::GetFrameHeight()),
                               categoryModified ? "Restore every setting on this page" : "All settings use their defaults",
                               resetLabel, true)) {
                    preferences.ResetCategory(m_Category.c_str());
                    changed = true;
                }
                m_ItemRects["reset"] = ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
                ImGui::EndDisabled();
                ImGui::SetCursorScreenPos(ImVec2(headerAt.x, headerAt.y));
                ImGui::PushFont(EditorTheme::FontSemiBold(), std::round(fontSize * 1.35f));
                ImGui::Dummy(ImVec2(1, ImGui::GetTextLineHeightWithSpacing()));
                ImGui::PopFont();
                ImGui::Dummy(ImVec2(1, ImGui::GetTextLineHeightWithSpacing()));
            }
            ImGui::Dummy(ImVec2(0, 10));

            // Rows, grouped into cards (one per category when searching;
            // PS1 bindings get their own card).
            const float controlW = std::clamp(std::floor(contentW * 0.40f), 180.0f, 300.0f);
            const float padX = 14.0f, padY = 10.0f;
            const ImVec2 frame = ImGui::GetStyle().FramePadding;
            ImDrawListSplitter splitter;
            bool cardOpen = false;
            ImVec2 cardMin{};
            std::string cardKey;
            int rowsInCard = 0;
            auto closeCard = [&] {
                if (!cardOpen) return;
                const ImVec2 cardMax(cardMin.x + contentW, ImGui::GetCursorScreenPos().y);
                splitter.SetCurrentChannel(dl, 0);
                dl->AddRectFilled(cardMin, cardMax, U32(UiTokens::BgSecondary), EditorTheme::ShapeCornerLarge);
                splitter.Merge(dl);
                cardOpen = false;
                ImGui::Dummy(ImVec2(0, 14));
            };
            auto openCard = [&](const std::string& key, const char* caption, EditorIcon icon, bool withIcon) {
                closeCard();
                if (caption && caption[0]) {
                    const ImVec2 at = ImGui::GetCursorScreenPos();
                    float x = at.x + 2.0f;
                    const float iconSize = IconSize();
                    if (withIcon) {
                        DrawEditorIcon(dl, icon, ImVec2(x + iconSize * 0.5f, at.y + ImGui::GetTextLineHeight() * 0.5f),
                                       iconSize, U32(UiTokens::IconSecondary));
                        x += iconSize + 6.0f;
                    }
                    ImGui::SetCursorScreenPos(ImVec2(x, at.y));
                    ImGui::PushFont(EditorTheme::FontMedium());
                    ImGui::TextColored(UiTokens::TextSecondary, "%s", caption);
                    ImGui::PopFont();
                    if (key == "bindings" || key.ends_with("#b")) {
                        ImGui::SetCursorScreenPos(ImVec2(x, ImGui::GetCursorScreenPos().y));
                        ImGui::TextColored(UiTokens::TextTertiary, "Keyboard or mouse input for each PS1 control in Game View.");
                    }
                    ImGui::SetCursorScreenPos(ImVec2(at.x, ImGui::GetCursorScreenPos().y + 4.0f));
                }
                splitter.Split(dl, 2);
                splitter.SetCurrentChannel(dl, 1);
                cardMin = ImGui::GetCursorScreenPos();
                cardOpen = true;
                cardKey = key;
                rowsInCard = 0;
            };

            for (const auto& d : definitions) {
                if ((!searching && m_Category != d.category) || !preferences.Matches(d, m_Search)) continue;
                const bool binding = d.kind == PreferenceKind::Binding;
                const std::string key = searching ? std::string(d.category) + (binding ? "#b" : "")
                                                  : std::string(binding ? "bindings" : "main");
                if (!cardOpen || key != cardKey) {
                    if (searching) {
                        const std::string caption = std::string(d.category) + (binding ? "  \xC2\xB7  Bindings" : "");
                        openCard(key, caption.c_str(), CategoryIcon(d.category), true);
                    } else {
                        openCard(key, binding ? "Bindings" : nullptr, EditorIcon::Count, false);
                    }
                }

                ImGui::PushID(d.key);
                const ImVec2 rowMin = ImGui::GetCursorScreenPos();
                if (rowsInCard > 0)
                    dl->AddLine(ImVec2(rowMin.x + padX, rowMin.y), ImVec2(rowMin.x + contentW - padX, rowMin.y),
                                U32(UiTokens::Border));
                ++rowsInCard;
                const bool modified = preferences.IsModified(d.key);
                const float resetW = ImGui::GetFrameHeight();
                const float labelX = rowMin.x + padX;
                const float labelRight = rowMin.x + contentW - padX - controlW - resetW - 12.0f;
                const float controlX = rowMin.x + contentW - padX - controlW;

                // Label + help text.
                ImGui::SetCursorScreenPos(ImVec2(labelX, rowMin.y + padY));
                ImGui::BeginGroup();
                ImGui::PushTextWrapPos(labelRight);
                const float labelTop = ImGui::GetCursorScreenPos().y;
                ImGui::SetCursorScreenPos(ImVec2(labelX, labelTop + frame.y));
                ImGui::TextUnformatted(d.label);
                if (d.help && !binding) {
                    ImGui::PushStyleColor(ImGuiCol_Text, UiTokens::TextTertiary);
                    ImGui::TextUnformatted(d.help);
                    ImGui::PopStyleColor();
                }
                ImGui::PopTextWrapPos();
                ImGui::EndGroup();
                const float labelBottom = ImGui::GetItemRectMax().y + frame.y;
                if (modified)
                    dl->AddCircleFilled(ImVec2(rowMin.x + padX * 0.5f, labelTop + ImGui::GetFrameHeight() * 0.5f),
                                        2.5f, U32(UiTokens::Brand), 12);

                // Per-row reset (only when changed).
                if (modified) {
                    ImGui::SetCursorScreenPos(ImVec2(controlX - resetW - 6.0f, labelTop));
                    if (IconButton("##reset_row", EditorIcon::Reset, ImVec2(resetW, resetW), "Reset to default")) {
                        preferences.Reset(d.key);
                        changed = true;
                    }
                }

                // Control.
                ImGui::SetCursorScreenPos(ImVec2(controlX, labelTop));
                double value = preferences.Get(d.key);
                bool edited = false;
                if (d.kind == PreferenceKind::Toggle) {
                    bool on = value != 0;
                    const float switchW = std::round(std::round(fontSize * 1.35f) * 1.8f);
                    ImGui::SetCursorScreenPos(ImVec2(controlX + controlW - switchW, labelTop));
                    edited = ToggleSwitch("##Value", &on);
                    value = on;
                } else {
                    ImGui::SetNextItemWidth(controlW);
                    if (d.kind == PreferenceKind::Choice) {
                        int index = static_cast<int>(value);
                        edited = EditorDropdown::Combo("##Value", &index, d.choices);
                        value = index;
                    } else if (d.kind == PreferenceKind::Binding) {
                        const int current = static_cast<int>(value);
                        const char* label = "None";
                        for (const auto& option : PS1BindingOptions()) if (option.code == current) label = option.label.c_str();
                        if (EditorDropdown::BeginCombo("##Value", label, ImGuiComboFlags_HeightLarge)) {
                            for (const auto& option : PS1BindingOptions()) {
                                if (option.code > d.maximum) continue;
                                if (EditorDropdown::Selectable(option.label.c_str(), option.code == current)) {
                                    value = option.code;
                                    edited = true;
                                }
                                if (option.code == current) ImGui::SetItemDefaultFocus();
                            }
                            EditorDropdown::EndCombo();
                        }
                    } else if (d.kind == PreferenceKind::Integer) {
                        int number = static_cast<int>(value);
                        const float speed = static_cast<float>(std::max(0.05, (d.maximum - d.minimum) / 400.0));
                        edited = ImGui::DragInt("##Value", &number, speed, static_cast<int>(d.minimum),
                                                static_cast<int>(d.maximum), "%d", ImGuiSliderFlags_AlwaysClamp);
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                            ImGui::SetTooltip("Drag, or double-click to type (%d to %d)",
                                              static_cast<int>(d.minimum), static_cast<int>(d.maximum));
                        value = number;
                    } else {
                        float number = static_cast<float>(value);
                        edited = EditorTheme::SliderFloat("##Value", &number, static_cast<float>(d.minimum),
                                                          static_cast<float>(d.maximum), d.minimum < .01 ? "%.3f" : "%.2f");
                        value = number;
                    }
                }
                m_ItemRects[std::string("control:") + d.key] =
                    ImRect(ImVec2(controlX, labelTop), ImVec2(controlX + controlW, labelTop + ImGui::GetFrameHeight()));
                if (edited) { preferences.Set(d.key, value); changed = true; }

                const float rowBottom = std::max(labelBottom, labelTop + ImGui::GetFrameHeight()) + padY;
                ImGui::SetCursorScreenPos(ImVec2(rowMin.x, rowBottom));
                ImGui::Dummy(ImVec2(contentW, 0));
                ImGui::PopID();
            }
            closeCard();
            if (searching && resultCount == 0) {
                ImGui::Dummy(ImVec2(0, 20));
                Hint("No preferences match your search. Try a shorter word.");
            }
        }
        ImGui::EndChild();
    }
    ImGui::End();
    return changed;
}
} // namespace MipsyncEngine
