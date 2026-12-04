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
};

EditorExtensionHooks& GetEditorExtensionHooks();

} // namespace MipsyncEngine
