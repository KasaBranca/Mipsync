#pragma once

#include "Ps1EditorPrefs.h"
#include <string>

namespace MipsyncEngine::Ps1 {

struct LaunchRequest {
    std::string psxExePath;  // PSX.EXE or boot executable
    std::string discCuePath; // optional .cue (preferred when present)
    EditorPrefs prefs;
    /// Shared memory name of the editor's Emulator panel. Set: the bundled
    /// Mipsync PCSX-Redux runs headless and shows its screen in the panel.
    std::string bridgeShm;
};

struct LaunchResult {
    bool success = false;
    std::string message;
    long long processId = -1; // the emulator process, when known
};

/// True when `emulatorPath` is the Mipsync PCSX-Redux fork, which can run
/// inside the editor's Emulator panel (-mipsync-shm).
bool EmulatorSupportsBridge(const std::string& emulatorPath);

/// Start external PS1 emulator (DuckStation-compatible CLI). Non-blocking.
LaunchResult LaunchInEmulator(const LaunchRequest& request);

} // namespace MipsyncEngine::Ps1
