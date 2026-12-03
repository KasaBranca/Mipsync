#include "Ps1EmulatorArgs.h"

#include <cctype>
#include <filesystem>

namespace MipsyncEngine::Ps1 {

EmulatorFamily DetectEmulatorFamily(const std::string& emulatorPath) {
    std::string stem = std::filesystem::path(emulatorPath).stem().string();
    for (auto& c : stem)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return stem.find("pcsx") != std::string::npos ? EmulatorFamily::PcsxRedux
                                                  : EmulatorFamily::DuckStation;
}

std::string EmulatorArguments(EmulatorFamily family, const std::string& bootPath, bool bootIsDisc,
                              const std::string& biosPath, const std::string& extraArgs) {
    const std::string quoted = "\"" + bootPath + "\"";
    if (family == EmulatorFamily::DuckStation) {
        // DuckStation boots the positional file, disc image or PS-EXE alike, and
        // rejects unknown options. Its -bios is a switch that starts the BIOS
        // shell, so a BIOS path after it would become the boot file. Extra
        // arguments go before "--", which ends option parsing.
        std::string args = "-fullscreen";
        if (!extraArgs.empty()) args += " " + extraArgs;
        return args + " -- " + quoted;
    }

    const auto has = [&](const char* token) { return extraArgs.find(token) != std::string::npos; };
#ifdef _WIN32
    // Windows packages keep emulator settings next to the executable.
    std::string args = "-portable -run ";
#else
    // On macOS Redux stores settings in the user Library, outside its signed app.
    std::string args = "-run ";
#endif
    // Emulator logs stay out of the editor's stdout unless asked for: some
    // BIOS/runtime probes spam "unknown address" reads and writes forever.
    if (has("-stdout")) args += "-stdout ";
    // Interpreter by default: dynarec crashes on some bundled builds.
    if (!has("-dynarec") && !has("-interpreter")) args += "-interpreter ";
    if (!biosPath.empty()) args += "-bios \"" + biosPath + "\" ";
    args += (bootIsDisc ? "-iso " : "-loadexe ") + quoted;
    if (!extraArgs.empty()) args += " " + extraArgs;
    return args;
}

} // namespace MipsyncEngine::Ps1
