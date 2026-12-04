#include "Ps1Runner.h"
#include "Ps1EditorPrefs.h"
#include "Ps1EmulatorArgs.h"
#include "../assets/AssetManager.h"
#include "../core/Log.h"
#include "../core/MacProcess.h"
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <sstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace MipsyncEngine::Ps1 {
namespace fs = std::filesystem;

namespace {

std::string ResolveBiosOverride(const LaunchRequest& request, std::error_code& ec) {
    if (!request.prefs.biosPath.empty() &&
        fs::is_regular_file(PathUtf8::FromString(request.prefs.biosPath), ec)) {
        return request.prefs.biosPath;
    }
#ifdef _WIN32
    wchar_t buf[MAX_PATH * 2] = {};
    const DWORD n = GetEnvironmentVariableW(L"MIPSYNC_OPENBIOS_PATH", buf,
                                            static_cast<DWORD>(std::size(buf)));
    if (n > 0 && n < std::size(buf)) {
        const int needed = WideCharToMultiByte(CP_UTF8, 0, buf, -1, nullptr, 0, nullptr, nullptr);
        if (needed > 0) {
            std::string out(static_cast<size_t>(needed - 1), '\0');
            WideCharToMultiByte(CP_UTF8, 0, buf, -1, out.data(), needed, nullptr, nullptr);
            if (fs::is_regular_file(PathUtf8::FromString(out), ec))
                return out;
        }
    }
#else
    if (const char* env = std::getenv("MIPSYNC_OPENBIOS_PATH")) {
        std::string out(env);
        if (!out.empty() && fs::is_regular_file(PathUtf8::FromString(out), ec))
            return out;
    }
#endif
    return {};
}

} // namespace

LaunchResult LaunchInEmulator(const LaunchRequest& request) {
    LaunchResult result;

    const std::string emulator = ResolveEmulatorPath(request.prefs);
    if (emulator.empty()) {
        result.message =
            "PS1 emulator not found. Check the bundled runtime under ps1_runtime/emulator "
            "or choose an emulator in Build Settings (MIPSYNC_PS1_EMULATOR).";
        return result;
    }

    std::error_code ec;
    const fs::path emuPath = PathUtf8::FromString(emulator);
    if (!fs::is_regular_file(emuPath, ec)) {
        result.message = "Emulator not found: " + emulator;
        return result;
    }

    const fs::path cue =
        request.discCuePath.empty() ? fs::path{} : PathUtf8::FromString(request.discCuePath);
    const fs::path exe =
        request.psxExePath.empty() ? fs::path{} : PathUtf8::FromString(request.psxExePath);

    const bool hasCue = !cue.empty() && fs::is_regular_file(cue, ec);
    const bool hasExe = !exe.empty() && fs::is_regular_file(exe, ec);
    if (!hasCue && !hasExe) {
        result.message = "No PSX.EXE or .cue to run. Build PS1 target first.";
        return result;
    }

    const EmulatorFamily family = DetectEmulatorFamily(emulator);

    // BIOS resolution order:
    //   1. editor override (request.prefs.biosPath, set in Build Settings),
    //   2. MIPSYNC_OPENBIOS_PATH env (set by the Hub),
    //   3. bundled OpenBIOS image shipped under ps1_runtime/bios/openbios.bin.
    // PCSX-Redux does NOT ship OpenBIOS inside its executable: it expects an
    // external BIOS file (or a configured `pcsx.json`). Without (3) the
    // emulator launches, but `pcsx-redux.main` halts with "No BIOS loaded".
    std::string biosArg = ResolveBiosOverride(request, ec);
    if (biosArg.empty()) {
        biosArg = FindBundledOpenBios();
    }

    const std::string& extraArgs = request.prefs.extraArgs;
    if (family == EmulatorFamily::PcsxRedux && extraArgs.find("-dynarec") != std::string::npos)
        MIPSYNC_WARN("PS1 emulator extra args include -dynarec; this may crash with OpenBIOS. Consider removing it.");
    if (family == EmulatorFamily::DuckStation && !biosArg.empty())
        MIPSYNC_INFO("DuckStation uses the BIOS from its own settings; not passing {}", biosArg);
    std::ostringstream args;
    args << EmulatorArguments(family, PathUtf8::ToString(hasCue ? cue : exe), hasCue, biosArg, extraArgs);
    if (!request.bridgeShm.empty() && family == EmulatorFamily::PcsxRedux)
        args << " -mipsync-shm " << request.bridgeShm;

#ifdef _WIN32
    auto utf8ToWide = [](const std::string& s) {
        if (s.empty())
            return std::wstring{};
        const int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
        std::wstring out(static_cast<size_t>(len), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), len);
        if (!out.empty() && out.back() == L'\0')
            out.pop_back();
        return out;
    };

    std::wstring cmdLine = L"\"" + emuPath.wstring() + L"\" " + utf8ToWide(args.str());

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};

    std::vector<wchar_t> mutableCmd(cmdLine.begin(), cmdLine.end());
    mutableCmd.push_back(L'\0');

    // PCSX-Redux uses -portable, which stores per-user settings/saves next to its exe.
    // Pinning the working directory there keeps state out of the user's project folder.
    const fs::path workDir =
        family == EmulatorFamily::PcsxRedux
            ? emuPath.parent_path()
            : (hasExe ? exe.parent_path() : emuPath.parent_path());
    if (!CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                      workDir.wstring().c_str(), &si, &pi)) {
        result.message = "CreateProcess failed: " + std::to_string(GetLastError());
        return result;
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    result.processId = static_cast<long long>(pi.dwProcessId);

    result.success = true;
    result.message = "Launched emulator: " + PathUtf8::ToString(emuPath.filename());
    MIPSYNC_INFO("{}", result.message);
    MIPSYNC_INFO("PS1 emulator cmd: \"{}\" {}", PathUtf8::ToString(emuPath), args.str());
    return result;
#elif defined(__APPLE__)
    std::vector<std::string> command = MacProcess::SplitArguments(args.str());
    command.insert(command.begin(), emulator);
    const fs::path workDir =
        family == EmulatorFamily::PcsxRedux
            ? emuPath.parent_path()
            : (hasExe ? exe.parent_path() : emuPath.parent_path());
    const pid_t pid = MacProcess::Spawn(command, workDir, -1, true);
    if (pid < 0) {
        result.message = "Cannot start emulator: " + emulator;
        return result;
    }
    std::thread([pid] { int status = 0; waitpid(pid, &status, 0); }).detach();
    result.processId = pid;

    result.success = true;
    result.message = "Launched emulator: " + PathUtf8::ToString(emuPath.filename());
    MIPSYNC_INFO("{}", result.message);
    MIPSYNC_INFO("PS1 emulator cmd: \"{}\" {}", PathUtf8::ToString(emuPath), args.str());
    return result;
#else
    (void)args;
    result.message = "PS1 emulator launch is only implemented on Windows.";
    return result;
#endif
}

bool EmulatorSupportsBridge(const std::string& emulatorPath) {
    // Bundles built from the fork carry a marker beside the emulator
    // (ps1_runtime/emulator/MIPSYNC_BRIDGE).
    std::error_code ec;
    fs::path dir = PathUtf8::FromString(emulatorPath).parent_path();
    for (int i = 0; i < 5 && !dir.empty(); ++i, dir = dir.parent_path())
        if (fs::is_regular_file(dir / "MIPSYNC_BRIDGE", ec))
            return true;
    return false;
}

} // namespace MipsyncEngine::Ps1
