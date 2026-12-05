#include "EditorGameView.h"
#include "EditorToolbar.h"
#include "../renderer/Renderer.h"
#include <imgui_internal.h>
#include <cstdio>
#include <optional>

namespace MipsyncEngine {

float PlayModeComboWidth(bool compact) {
    return ImGui::CalcTextSize(compact ? "Maximized" : "Play Maximized").x + 16.0f + ImGui::GetFrameHeight();
}

bool DrawPlayModeCombo(EditorToolbar& toolbar, GameViewPlayMode& mode, float width, bool compact) {
    bool changed = false;
    const bool maximized = mode == GameViewPlayMode::Maximized;
    const char* preview = compact ? (maximized ? "Maximized" : "Focused")
                                  : (maximized ? "Play Maximized" : "Play Focused");
    if (toolbar.BeginCombo("##GamePlayPresentation", preview, width)) {
        for (GameViewPlayMode option : {GameViewPlayMode::Focused, GameViewPlayMode::Maximized}) {
            if (EditorDropdown::Selectable(option == GameViewPlayMode::Focused ? "Play Focused" : "Play Maximized",
                                           mode == option)) {
                changed |= mode != option;
                mode = option;
            }
        }
        EditorDropdown::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Play Focused: run in the docked view\n"
                          "Play Maximized: fill the editor workspace while playing\n"
                          "The Game View and the Emulator share this setting.");
    return changed;
}

bool DrawGameViewControls(GameViewSettings& settings) {
    EditorToolbar toolbar;
    bool changed = false;
    const float gizmoWidth = EditorToolbar::IconButtonWidth("Gizmos");
    float statsWidth = EditorToolbar::IconButtonWidth("Statistics");
    float modeWidth = PlayModeComboWidth(false);
    const bool compact = modeWidth + statsWidth + gizmoWidth > toolbar.Width();
    if (compact) {
        statsWidth = EditorToolbar::IconButtonWidth("Stats");
        modeWidth = PlayModeComboWidth(true);
    }
    const bool wrap = 60.0f + statsWidth + gizmoWidth > toolbar.Width();
    modeWidth = wrap ? toolbar.Width() : std::max(60.0f, std::min(modeWidth, toolbar.RightAlignedX(statsWidth + gizmoWidth, 3) - 4.0f));
    changed |= DrawPlayModeCombo(toolbar, settings.playMode, modeWidth, compact);
    std::optional<EditorToolbar> secondRow;
    EditorToolbar* toggles = &toolbar;
    if (wrap) {
        toolbar.End();
        secondRow.emplace();
        toggles = &*secondRow;
    }
    toggles->SetX(std::max(toggles->CursorX(), toggles->RightAlignedX(statsWidth + gizmoWidth, 2)));
    auto wrapFor = [&](float width) {
        if (toggles->CursorX() > 0.0f && width > toggles->Width() - toggles->CursorX() + 0.5f) {
            toggles->End();
            secondRow.emplace();
            toggles = &*secondRow;
        }
    };
    wrapFor(statsWidth);
    changed |= DrawStatisticsToggle(*toggles, settings.showStatistics, statsWidth, compact);
    wrapFor(gizmoWidth);
    const bool gizmos = settings.showGizmos;
    if (gizmos) ImGui::PushStyleColor(ImGuiCol_Button, UiTokens::BgSelected);
    if (toggles->IconButton("Gizmos", ToolbarIcon::Gizmos, gizmoWidth, gizmos)) { settings.showGizmos = !gizmos; changed = true; }
    if (gizmos) ImGui::PopStyleColor();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Toggle scene gizmos, light rays, ranges and previews");
    return changed;
}

bool BeginMaximizedGameView(const ImVec2& position, const ImVec2& size, bool focus, const char* name) {
    ImGui::SetNextWindowPos(position);
    ImGui::SetNextWindowSize(size);
    ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
    if (focus) ImGui::SetNextWindowFocus();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    const bool visible = ImGui::Begin(name, nullptr,
        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNavInputs);
    ImGui::PopStyleVar(2);
    // Other docked panels stay alive behind this temporary presentation; their layout is untouched.
    ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
    return visible;
}

bool DrawStatisticsToggle(EditorToolbar& toolbar, bool& enabled, float width, bool compact) {
    const bool wasEnabled = enabled;
    bool changed = false;
    if (wasEnabled) ImGui::PushStyleColor(ImGuiCol_Button, UiTokens::BgSelected);
    if (toolbar.IconButton(compact ? "Stats" : "Statistics", ToolbarIcon::Statistics, width, wasEnabled)) {
        enabled = !enabled;
        changed = true;
    }
    if (wasEnabled) ImGui::PopStyleColor();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Toggle rendering statistics");
    return changed;
}

void DrawStatisticsOverlay(const ImVec2& panelMin, const ImVec2& panelSize,
                           const std::vector<StatisticsRow>& rows) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float line = ImGui::GetTextLineHeight() + 6.0f;
    const float width = std::min(270.0f * ImGui::GetFontSize() / 14.0f, panelSize.x - 16.0f);
    if (width < 80.0f || panelSize.y < line * 2.0f) return;
    const ImVec2 min(panelMin.x + panelSize.x - width - 8.0f, panelMin.y + 8.0f);
    const float count = static_cast<float>(rows.size()) + 1.0f;
    const ImVec2 max(min.x + width, std::min(min.y + line * count + 18.0f, panelMin.y + panelSize.y - 8.0f));
    draw->PushClipRect(min, max, true);
    ImVec4 face = EditorTheme::PanelFace;
    face.w = 0.96f;
    draw->AddRectFilled(min, max, ImGui::ColorConvertFloat4ToU32(face), 3.0f);
    draw->AddRect(min, max, ImGui::ColorConvertFloat4ToU32(EditorTheme::Border), 3.0f);
    const ImU32 color = ImGui::GetColorU32(ImGuiCol_Text);
    ImVec2 cursor(min.x + 10.0f, min.y + 8.0f);
    draw->AddText(cursor, color, "Statistics");
    cursor.y += line;
    draw->AddLine(ImVec2(min.x + 10.0f, cursor.y - 3.0f), ImVec2(max.x - 10.0f, cursor.y - 3.0f),
                  ImGui::ColorConvertFloat4ToU32(EditorTheme::Border));
    for (const StatisticsRow& row : rows) {
        const char* value = row.value.c_str();
        const float valueX = std::max(cursor.x, max.x - 10.0f - ImGui::CalcTextSize(value).x);
        const ImVec4 labelClip(cursor.x, cursor.y, std::max(cursor.x, valueX - 8.0f), cursor.y + line);
        draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), cursor, color, row.label, nullptr, 0.0f, &labelClip);
        draw->AddText(ImVec2(valueX, cursor.y), color, value);
        cursor.y += line;
    }
    draw->PopClipRect();
}

void DrawGameViewStatistics(const ImVec2& panelMin, const ImVec2& panelSize,
                            const GameViewSettings& settings, const RenderStatistics& statistics,
                            size_t activeObjects, float frameRate) {
    char value[80];
    std::vector<StatisticsRow> rows;
    std::snprintf(value, sizeof(value), "%.1f FPS", frameRate); rows.push_back({"Editor frame rate", value});
    std::snprintf(value, sizeof(value), "%.2f ms", frameRate > 0.0f ? 1000.0f / frameRate : 0.0f); rows.push_back({"Editor frame time", value});
    std::snprintf(value, sizeof(value), "%d x %d", settings.renderWidth, settings.renderHeight); rows.push_back({"Render resolution", value});
    std::snprintf(value, sizeof(value), "%llu", static_cast<unsigned long long>(statistics.drawCalls)); rows.push_back({"3D draw calls", value});
    std::snprintf(value, sizeof(value), "%llu", static_cast<unsigned long long>(statistics.triangles)); rows.push_back({"Triangles", value});
    std::snprintf(value, sizeof(value), "%zu", activeObjects); rows.push_back({"Active objects", value});
    DrawStatisticsOverlay(panelMin, panelSize, rows);
}

} // namespace MipsyncEngine
