#pragma once
// Emulator command lines, kept free of engine dependencies so tests can check
// them without launching anything.

#include <string>

namespace MipsyncEngine::Ps1 {

enum class EmulatorFamily {
    PcsxRedux,   // -iso / -loadexe / -run / -portable (Windows) / -bios <file>
    DuckStation, // positional boot file; -fullscreen
};

/// PCSX-Redux when the executable name contains "pcsx", otherwise DuckStation.
EmulatorFamily DetectEmulatorFamily(const std::string& emulatorPath);

/// Arguments after the program name that boot `bootPath`, a .cue when
/// `bootIsDisc`, otherwise a PS-EXE. Paths are double-quoted. `biosPath` is
/// only passed to PCSX-Redux: DuckStation has no option for a BIOS file and
/// uses the one set in its own settings.
std::string EmulatorArguments(EmulatorFamily family, const std::string& bootPath, bool bootIsDisc,
                              const std::string& biosPath, const std::string& extraArgs);

} // namespace MipsyncEngine::Ps1
