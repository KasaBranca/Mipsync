// SPDX-License-Identifier: GPL-2.0-or-later
// The Emulator panel: the bundled PCSX-Redux fork's screen inside the editor.
// It registers itself through EditorExtensions.h, so the MIT-licensed PC
// game player is linked without it.
#include "EditorApp.h"
#include "EditorExtensions.h"
#include "../ps1/Ps1EditorPrefs.h"
#include "EditorBuildSettings.h"
#include "EditorTheme.h"
#include "EmulatorBridge.h"
#include "../core/Input.h"
#include "../core/Log.h"
#include "../renderer/Texture.h"
#include <GLFW/glfw3.h>
#include <imgui_internal.h>
#include <algorithm>
#include <cmath>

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

void DrawEmulatorPanel(EditorApp& editor) {
    EditorBuildSettings& buildSettings = editor.GetBuildSettings();
    EmulatorBridge& bridge = EmulatorBridge::Get();
    bridge.Poll();
    if (bridge.ConsumeStarted()) {
        if (ImGuiWindow* emuWin = ImGui::FindWindowByName("Emulator"))
            ImGui::FocusWindow(emuWin);
    }

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    // No keyboard navigation: the arrow keys and Enter drive the game, and
    // should neither move ImGui's focus outline nor press the toolbar.
    const bool open = ImGui::Begin("Emulator", nullptr, ImGuiWindowFlags_NoNavInputs | ImGuiWindowFlags_NoNavFocus);
    ImGui::PopStyleVar();
    if (!open) {
        bridge.SetInput(EmulatorPadInput{});
        editor.SetExternalGameViewState(false, false);
        ImGui::End();
        return;
    }

    // Toolbar.
    ImGui::Dummy(ImVec2(0.0f, 4.0f));
    ImGui::Indent(8.0f);
    const bool running = bridge.IsRunning();
    std::string message;
    ImGui::BeginDisabled(buildSettings.IsBuildInProgress());
    if (EditorTheme::AeroButton(running ? "Rebuild & Run" : "Build & Run", ImVec2(0.0f, EditorTheme::ButtonHeight),
                                AeroButtonKind::Primary))
        buildSettings.RunBuildAndRun(message);
    ImGui::EndDisabled();
    ImGui::BeginDisabled(!running);
    ImGui::SameLine();
    if (EditorTheme::AeroButton(bridge.Paused() ? "Resume" : "Pause", ImVec2(0.0f, EditorTheme::ButtonHeight),
                                AeroButtonKind::Secondary))
        bridge.SendCommand(bridge.Paused() ? EmulatorShm::Resume : EmulatorShm::Pause);
    ImGui::SameLine();
    if (EditorTheme::AeroButton("Reset", ImVec2(0.0f, EditorTheme::ButtonHeight), AeroButtonKind::Secondary))
        bridge.SendCommand(EmulatorShm::SoftReset);
    ImGui::SameLine();
    if (EditorTheme::AeroButton("Stop", ImVec2(0.0f, EditorTheme::ButtonHeight), AeroButtonKind::Danger))
        bridge.Stop();
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool stalled = running && bridge.SecondsSinceHeartbeat() > 3.0;
    ImGui::TextColored(stalled ? EditorTheme::Warning : EditorTheme::TextMuted, "%s",
                       stalled ? "Not responding" : (running ? bridge.Status().c_str() : "Not running"));
    ImGui::Unindent(8.0f);
    ImGui::Dummy(ImVec2(0.0f, 2.0f));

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
        const char* hint = running ? "Booting..." : "Build & Run shows the PS1 build here.";
        const ImVec2 size = ImGui::CalcTextSize(hint);
        draw->AddText(ImVec2(areaMin.x + (area.x - size.x) * 0.5f, areaMin.y + (area.y - size.y) * 0.5f),
                      ImGui::GetColorU32(EditorTheme::TextMuted), hint);
    }

    // Input goes to the game only while the panel has focus, with the same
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
    ImGui::End();
    EnsureEmulatorDocked();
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
    return true;
}();

} // namespace

} // namespace MipsyncEngine
