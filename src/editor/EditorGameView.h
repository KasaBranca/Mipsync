#pragma once
#include <string>
#include <vector>

#include "GameViewSettings.h"

namespace MipsyncEngine {
struct RenderStatistics;

class EditorToolbar;

/// Width of the Play Focused / Play Maximized dropdown (compact: "Focused").
float PlayModeComboWidth(bool compact);
/// The Play Focused / Play Maximized dropdown, shared by the Game View and
/// the Emulator, which follow the same setting. True when it changed.
bool DrawPlayModeCombo(EditorToolbar& toolbar, GameViewPlayMode& mode, float width, bool compact);
bool DrawGameViewControls(GameViewSettings& settings);
/// The window covering the editor workspace for Play Maximized. windowId is
/// an ImGui "###" id, one per view.
bool BeginMaximizedGameView(const ImVec2& position, const ImVec2& size, bool focus,
                            const char* name = "Game View###MaximizedGameView");
/// The Statistics box in a view's top-right corner: label / value rows.
/// Shared by the Game View and the Emulator.
struct StatisticsRow {
    const char* label;
    std::string value;
};
void DrawStatisticsOverlay(const ImVec2& panelMin, const ImVec2& panelSize,
                           const std::vector<StatisticsRow>& rows);
/// The Statistics toggle on a view's toolbar.
bool DrawStatisticsToggle(EditorToolbar& toolbar, bool& enabled, float width, bool compact);
void DrawGameViewStatistics(const ImVec2& panelMin, const ImVec2& panelSize,
                            const GameViewSettings& settings, const RenderStatistics& statistics,
                            size_t activeObjects, float frameRate);
} // namespace MipsyncEngine
