// Emulator command lines for both boot kinds (disc image and standalone PS-EXE).
#include "ps1/Ps1EmulatorArgs.h"
#include <cstdio>
#include <string>

using namespace MipsyncEngine::Ps1;

static int failures = 0;
static void Expect(const std::string& actual, const std::string& expected, const char* what) {
    if (actual == expected) return;
    std::fprintf(stderr, "%s\n  expected: %s\n  actual:   %s\n", what, expected.c_str(), actual.c_str());
    ++failures;
}

int main() {
    const std::string cue = "/p/My Game/out/game.cue", exe = "/p/My Game/out/PSX.EXE", bios = "/b/openbios.bin";

    if (DetectEmulatorFamily("/Applications/PCSX-Redux.app/Contents/MacOS/PCSX-Redux") != EmulatorFamily::PcsxRedux ||
        DetectEmulatorFamily("C:/emu/pcsx-redux.exe") != EmulatorFamily::PcsxRedux ||
        DetectEmulatorFamily("/Applications/DuckStation.app/Contents/MacOS/DuckStation") != EmulatorFamily::DuckStation) {
        std::fprintf(stderr, "emulator family detection\n");
        ++failures;
    }

    // DuckStation: positional boot file after "--", no -bios <file>, no -cdimage/-exec.
    Expect(EmulatorArguments(EmulatorFamily::DuckStation, cue, true, bios, ""),
           "-fullscreen -- \"" + cue + "\"", "DuckStation boots a CUE");
    Expect(EmulatorArguments(EmulatorFamily::DuckStation, exe, false, bios, ""),
           "-fullscreen -- \"" + exe + "\"", "DuckStation boots a standalone EXE");
    Expect(EmulatorArguments(EmulatorFamily::DuckStation, exe, false, "", "-fastboot"),
           "-fullscreen -fastboot -- \"" + exe + "\"", "DuckStation keeps extra args before the boot file");

    // PCSX-Redux: unchanged command line.
#ifdef _WIN32
    const std::string run = "-portable -run ";
#else
    const std::string run = "-run ";
#endif
    Expect(EmulatorArguments(EmulatorFamily::PcsxRedux, cue, true, bios, ""),
           run + "-interpreter -bios \"" + bios + "\" -iso \"" + cue + "\"", "PCSX-Redux boots a CUE");
    Expect(EmulatorArguments(EmulatorFamily::PcsxRedux, exe, false, "", "-dynarec"),
           run + "-loadexe \"" + exe + "\" -dynarec", "PCSX-Redux boots an EXE with extra args");

    if (failures) return 1;
    std::puts("PS1 emulator arguments: OK");
    return 0;
}
