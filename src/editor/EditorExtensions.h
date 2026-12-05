#pragma once
// SPDX-License-Identifier: MIT
//
// Optional editor features that live in separately licensed sources. The
// Emulator panel (GPL-2.0-or-later, src/editor/EditorEmulatorPanel.cpp)
// registers itself here; the MIT-licensed PC game player is linked without
// it, so the hooks stay empty there.

#include "../ps1/Ps1Runner.h"

namespace MipsyncEngine {

class EditorApp;

struct EditorExtensionHooks {
    /// Draws extension panels each editor frame.
    void (*drawPanels)(EditorApp& editor) = nullptr;
    /// Runs a PS1 build inside the editor. False: not handled.
    bool (*launchPs1)(const Ps1::LaunchRequest& request, Ps1::LaunchResult& result) = nullptr;
    /// Draws extension views that cover the editor workspace (the maximized
    /// Emulator), after the docked panels.
    void (*drawOverlays)(EditorApp& editor) = nullptr;

    /// The Emulator as a Play target of the editor toolbar. Null: PC only.
    /// Active while the emulator runs or its build is in progress.
    bool (*emulatorActive)(EditorApp& editor) = nullptr;
    bool (*emulatorPaused)() = nullptr;
    void (*emulatorSetPaused)(bool paused) = nullptr;
    void (*emulatorStop)(EditorApp& editor) = nullptr;
};

EditorExtensionHooks& GetEditorExtensionHooks();

} // namespace MipsyncEngine
