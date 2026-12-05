// SPDX-License-Identifier: GPL-2.0-or-later
// The Emulator panel: the bundled PCSX-Redux fork's screen inside the editor.
// It registers itself through EditorExtensions.h, so the MIT-licensed PC
// game player is linked without it.
#include "EditorApp.h"
#include "EditorExtensions.h"
#include "../ps1/Ps1EditorPrefs.h"
#include "EditorBuildSettings.h"
#include "EditorTheme.h"
#include "EditorToolbar.h"
#include "EditorGameView.h"
#include "EmulatorBridge.h"
#include "../core/Input.h"
#include "../core/Log.h"
#include "../renderer/Texture.h"
#include <GLFW/glfw3.h>
#include <imgui_internal.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace MipsyncEngine {

namespace {

// The editor's PS1 bindings (Preferences > Input: keys, mouse buttons, mouse
// look and pad 1), as sampled for Play, mapped to the emulated DualShock.
EmulatorBridge::PadInput EditorPad() {
    static constexpr uint16_t hardwareBits[16] = {
        Ps1Pad::Cross, Ps1Pad::Circle, Ps1Pad::Square, Ps1Pad::Triangle, Ps1Pad::Start, Ps1Pad::Select,
        Ps1Pad::L1, Ps1Pad::R1, Ps1Pad::L2, Ps1Pad::R2, Ps1Pad::L3, Ps1Pad::R3,
        Ps1Pad::Up, Ps1Pad::Down, Ps1Pad::Left, Ps1Pad::Right};
    const PS1PadFrame state = Input::GetPS1PadState();
    EmulatorBridge::PadInput pad;
    for (int i = 0; i < 16; ++i)
        if (state.held & (1u << i))
            pad.pressed |= hardwareBits[i];
    // Axes are up-positive; the pad reports down as higher.
    auto toByte = [](float v) {
        return static_cast<uint8_t>(std::lround(128.0f + std::clamp(v, -1.0f, 1.0f) * 127.0f));
    };
    pad.analog = true;
    pad.sticks[0] = toByte(state.axes[0]);
    pad.sticks[1] = toByte(-state.axes[1]);
    pad.sticks[2] = toByte(state.axes[2]);
    pad.sticks[3] = toByte(-state.axes[3]);
    return pad;
}

uint16_t GamepadPad(int joystick) {
    GLFWgamepadstate state;
    if (!glfwJoystickIsGamepad(joystick) || !glfwGetGamepadState(joystick, &state))
        return 0;
    uint16_t pad = 0;
    auto button = [&](int b, uint16_t bit) { if (state.buttons[b]) pad |= bit; };
    button(GLFW_GAMEPAD_BUTTON_A, Ps1Pad::Cross);
    button(GLFW_GAMEPAD_BUTTON_B, Ps1Pad::Circle);
    button(GLFW_GAMEPAD_BUTTON_X, Ps1Pad::Square);
    button(GLFW_GAMEPAD_BUTTON_Y, Ps1Pad::Triangle);
    button(GLFW_GAMEPAD_BUTTON_LEFT_BUMPER, Ps1Pad::L1);
    button(GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER, Ps1Pad::R1);
    button(GLFW_GAMEPAD_BUTTON_START, Ps1Pad::Start);
    button(GLFW_GAMEPAD_BUTTON_BACK, Ps1Pad::Select);
    button(GLFW_GAMEPAD_BUTTON_DPAD_UP, Ps1Pad::Up);
    button(GLFW_GAMEPAD_BUTTON_DPAD_DOWN, Ps1Pad::Down);
    button(GLFW_GAMEPAD_BUTTON_DPAD_LEFT, Ps1Pad::Left);
    button(GLFW_GAMEPAD_BUTTON_DPAD_RIGHT, Ps1Pad::Right);
    if (state.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER] > 0.5f) pad |= Ps1Pad::L2;
    if (state.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] > 0.5f) pad |= Ps1Pad::R2;
    // Digital pad: the left stick doubles as the D-pad.
    const float lx = state.axes[GLFW_GAMEPAD_AXIS_LEFT_X], ly = state.axes[GLFW_GAMEPAD_AXIS_LEFT_Y];
    if (lx < -0.5f) pad |= Ps1Pad::Left;
    if (lx > 0.5f) pad |= Ps1Pad::Right;
    if (ly < -0.5f) pad |= Ps1Pad::Up;
    if (ly > 0.5f) pad |= Ps1Pad::Down;
    return pad;
}

bool s_EmulatorDockEnsured = false;

void EnsureEmulatorDocked() {
    // Layouts saved before the Emulator panel existed: tab it with the Game View once.
    if (s_EmulatorDockEnsured)
        return;
    if (!(ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_DockingEnable))
        return;
    ImGuiWindow* gameWin = ImGui::FindWindowByName("Game View");
    ImGuiWindow* emuWin = ImGui::FindWindowByName("Emulator");
    if (!gameWin || !gameWin->DockNode || !emuWin)
        return;
    s_EmulatorDockEnsured = true;
    if (emuWin->DockNode)
        return;
    ImGui::DockBuilderDockWindow("Emulator", gameWin->DockNode->ID);
    ImGui::DockBuilderFinish(ImGui::GetID("MyDockSpace"));
}

bool s_WasMaximized = false;

bool EmulatorActive(EditorApp& editor) {
    return EmulatorBridge::Get().IsRunning() || editor.GetBuildSettings().IsBuildAndRunInProgress();
}

// Play Maximized covers the editor workspace while the game runs, as the
// Game View does in Play; pausing shows the editor again.
bool MaximizedNow(EditorApp& editor) {
    const EmulatorBridge& bridge = EmulatorBridge::Get();
    return editor.GetPlayMode() == GameViewPlayMode::Maximized && bridge.IsRunning() && !bridge.Paused();
}

// What the PS1 game itself achieves, measured in the emulator: frames the
// game finishes per second (display flips), the emulated video refresh, the
// display mode and the GPU primitives of the last finished frame.
void DrawEmulatorStatistics(const ImVec2& areaMin, const ImVec2& area, const EmulatorStatistics& s) {
    char value[80];
    std::vector<StatisticsRow> rows;
    if (s.flips) {
        std::snprintf(value, sizeof(value), "%.1f FPS", s.gameFrameRate);
        rows.push_back({"Game frame rate", value});
        std::snprintf(value, sizeof(value), "%.2f ms", s.gameFrameRate > 0.0 ? 1000.0 / s.gameFrameRate : 0.0);
        rows.push_back({"Game frame time", value});
    } else {
        rows.push_back({"Game frame rate", "-"});
        rows.push_back({"Game frame time", "-"});
    }
    std::snprintf(value, sizeof(value), "%.1f Hz %s", s.refreshRate, s.pal ? "PAL" : "NTSC");
    rows.push_back({"Video refresh", value});
    std::snprintf(value, sizeof(value), "%d x %d, %s", s.width, s.height, s.is24Bit ? "24-bit" : "15-bit");
    rows.push_back({"Display", value});
    std::snprintf(value, sizeof(value), "%u", s.triangles); rows.push_back({"Triangles / frame", value});
    std::snprintf(value, sizeof(value), "%u", s.sprites); rows.push_back({"Sprites / frame", value});
    std::snprintf(value, sizeof(value), "%u", s.lines); rows.push_back({"Lines / frame", value});
    DrawStatisticsOverlay(areaMin, area, rows);
}

// The toolbar and the screen, in the docked panel or the maximized view.
void DrawEmulatorView(EditorApp& editor) {
    EmulatorBridge& bridge = EmulatorBridge::Get();
    const bool running = bridge.IsRunning();
    const bool building = editor.GetBuildSettings().IsBuildAndRunInProgress();

    {
        EditorToolbar toolbar;
        // Right side, like the Game View's toggles: status, then Reset.
        const bool stalled = running && bridge.SecondsSinceHeartbeat() > 3.0;
        const char* status = stalled ? "Not responding"
                           : running ? bridge.Status().c_str()
                           : building ? "Building..." : "Not running";
        const float resetWidth = EditorToolbar::IconButtonWidth("Reset");
        const float statusWidth = ImGui::CalcTextSize(status).x + 16.0f;
        float statsWidth = EditorToolbar::IconButtonWidth("Statistics");
        // The Game View's dropdown and toggles, sharing its settings.
        const bool compact = PlayModeComboWidth(false) + statusWidth + statsWidth + resetWidth > toolbar.Width();
        if (compact) statsWidth = EditorToolbar::IconButtonWidth("Stats");
        GameViewPlayMode mode = editor.GetPlayMode();
        if (DrawPlayModeCombo(toolbar, mode, PlayModeComboWidth(compact), compact))
            editor.SetPlayMode(mode);
        toolbar.SetX(std::max(toolbar.CursorX(), toolbar.RightAlignedX(statusWidth + statsWidth + resetWidth, 3)));
        ImGui::BeginDisabled(true);
        toolbar.Button(status, statusWidth);
        ImGui::EndDisabled();
        bool showStatistics = editor.GetShowStatistics();
        if (DrawStatisticsToggle(toolbar, showStatistics, statsWidth, compact))
            editor.SetShowStatistics(showStatistics);
        ImGui::BeginDisabled(!running);
        if (toolbar.IconButton("Reset", ToolbarIcon::Reset, resetWidth))
            bridge.SendCommand(EmulatorShm::SoftReset);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Restart the game, as the console's reset button");
    }

    // Screen: the PS1 display stretched to 4:3 like a TV, letterboxed.
    const ImVec2 areaMin = ImGui::GetCursorScreenPos();
    const ImVec2 area = ImGui::GetContentRegionAvail();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(areaMin, ImVec2(areaMin.x + area.x, areaMin.y + area.y), IM_COL32(0, 0, 0, 255));
    ImGui::InvisibleButton("##emulator_screen", ImVec2(std::max(area.x, 1.0f), std::max(area.y, 1.0f)));
    const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (const Texture* texture = bridge.GetTexture()) {
        float w = area.x, h = area.x * 3.0f / 4.0f;
        if (h > area.y) {
            h = area.y;
            w = h * 4.0f / 3.0f;
        }
        const ImVec2 p0(std::floor(areaMin.x + (area.x - w) * 0.5f), std::floor(areaMin.y + (area.y - h) * 0.5f));
        draw->AddImage(static_cast<ImTextureID>(static_cast<intptr_t>(texture->GetID())), p0,
                       ImVec2(p0.x + w, p0.y + h));
    } else {
        const char* hint = running ? "Booting..."
                         : building ? "Building the PS1 game..."
                         : "Press Play in the toolbar and choose Emulator.";
        const ImVec2 size = ImGui::CalcTextSize(hint);
        draw->AddText(ImVec2(areaMin.x + (area.x - size.x) * 0.5f, areaMin.y + (area.y - size.y) * 0.5f),
                      ImGui::GetColorU32(EditorTheme::TextMuted), hint);
    }

    if (running && editor.GetShowStatistics())
        DrawEmulatorStatistics(areaMin, area, bridge.Statistics());

    // Input goes to the game only while the view has focus, with the same
    // bindings as Play in the Game View; clicking the screen captures the
    // mouse for mouse look, Esc releases it.
    const bool screenHovered = ImGui::IsItemHovered();
    const bool clicked = screenHovered &&
        (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right));
    editor.SetExternalGameViewState(running && focused, running && clicked);
    if (running && screenHovered && !editor.IsExternalGameViewCursorLocked())
        ImGui::SetTooltip("Click to capture mouse (Esc to release)");
    EmulatorBridge::PadInput pad1, pad2;
    if (running && focused) {
        pad1 = EditorPad();
        pad2.pressed = GamepadPad(GLFW_JOYSTICK_2);
    }
    bridge.SetInput(pad1, pad2);
}

void DrawEmulatorPanel(EditorApp& editor) {
    EmulatorBridge& bridge = EmulatorBridge::Get();
    bridge.Poll();
    const bool maximized = MaximizedNow(editor);
    // A new session focuses the panel; leaving the maximized view returns to it.
    if ((bridge.ConsumeStarted() && !maximized) || (s_WasMaximized && !maximized)) {
        if (ImGuiWindow* emuWin = ImGui::FindWindowByName("Emulator"))
            ImGui::FocusWindow(emuWin);
    }

    // The same frame as the Game View: padding around the toolbar and screen.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4.0f, 4.0f));
    // No keyboard navigation: the arrow keys and Enter drive the game, and
    // should neither move ImGui's focus outline nor press the toolbar.
    const bool open = ImGui::Begin("Emulator", nullptr, ImGuiWindowFlags_NoNavInputs | ImGuiWindowFlags_NoNavFocus);
    struct PopPadding { ~PopPadding() { ImGui::PopStyleVar(); } } popPadding; // after End, like the Game View
    if (!open || maximized) {
        if (open) {
            const char* hint = "Playing maximized";
            const ImVec2 avail = ImGui::GetContentRegionAvail(), pos = ImGui::GetCursorScreenPos();
            const ImVec2 size = ImGui::CalcTextSize(hint);
            ImGui::GetWindowDrawList()->AddText(ImVec2(pos.x + (avail.x - size.x) * 0.5f, pos.y + (avail.y - size.y) * 0.5f),
                                                ImGui::GetColorU32(EditorTheme::TextMuted), hint);
        } else {
            bridge.SetInput(EmulatorPadInput{});
            editor.SetExternalGameViewState(false, false);
        }
        ImGui::End();
        EnsureEmulatorDocked();
        return;
    }
    DrawEmulatorView(editor);
    ImGui::End();
    EnsureEmulatorDocked();
}

void DrawEmulatorOverlay(EditorApp& editor) {
    const bool maximized = MaximizedNow(editor);
    const bool entering = maximized && !s_WasMaximized;
    s_WasMaximized = maximized;
    if (!maximized)
        return;
    // The Game View's maximized window, with its padding.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4.0f, 4.0f));
    if (BeginMaximizedGameView(editor.GetEditorContentMin(), editor.GetEditorContentSize(), entering,
                               "Emulator###MaximizedEmulator"))
        DrawEmulatorView(editor);
    ImGui::End();
    ImGui::PopStyleVar();
}

void StopEmulator(EditorApp& editor) {
    EditorBuildSettings& buildSettings = editor.GetBuildSettings();
    if (buildSettings.IsBuildAndRunInProgress())
        buildSettings.CommandCancelBuild();
    EmulatorBridge::Get().Stop();
}

bool LaunchPs1InPanel(const Ps1::LaunchRequest& request, Ps1::LaunchResult& result) {
    if (!Ps1::EmulatorSupportsBridge(Ps1::ResolveEmulatorPath(request.prefs)))
        return false;
    result = EmulatorBridge::Get().Start(request);
    return true;
}

const bool s_Registered = [] {
    EditorExtensionHooks& hooks = GetEditorExtensionHooks();
    hooks.drawPanels = DrawEmulatorPanel;
    hooks.launchPs1 = LaunchPs1InPanel;
    hooks.drawOverlays = DrawEmulatorOverlay;
    hooks.emulatorActive = EmulatorActive;
    hooks.emulatorPaused = [] { return EmulatorBridge::Get().Paused(); };
    hooks.emulatorSetPaused = [](bool paused) {
        EmulatorBridge::Get().SendCommand(paused ? EmulatorShm::Pause : EmulatorShm::Resume);
    };
    hooks.emulatorStop = StopEmulator;
    return true;
}();

} // namespace

} // namespace MipsyncEngine
