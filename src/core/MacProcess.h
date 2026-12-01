#pragma once
#ifdef __APPLE__
#include <cstdlib>
#include <fcntl.h>
#include <csignal>
#include <filesystem>
#include <spawn.h>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

extern char** environ;

namespace MipsyncEngine::MacProcess {
// Starts `argv` (argv[0] is looked up on PATH) and returns its pid, or -1.
// `output` receives stdout and stderr. A new group lets the caller signal the
// child together with everything it starts.
inline pid_t Spawn(const std::vector<std::string>& argv, const std::filesystem::path& workingDir = {},
                   int output = -1, bool newGroup = false) {
    // Apps opened from Finder or the Hub do not inherit the shell's PATH.
    static const bool pathReady = [] {
        const char* path = std::getenv("PATH");
        return setenv("PATH", (std::string(path ? path : "/usr/bin:/bin") +
                               ":/opt/homebrew/bin:/usr/local/bin").c_str(), 1) == 0;
    }();
    (void)pathReady;
    std::vector<char*> arguments;
    for (const auto& argument : argv) arguments.push_back(const_cast<char*>(argument.c_str()));
    arguments.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attributes;
    posix_spawn_file_actions_init(&actions);
    posix_spawnattr_init(&attributes);
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations" // The replacement needs macOS 26.
    if (!workingDir.empty()) posix_spawn_file_actions_addchdir_np(&actions, workingDir.c_str());
#pragma clang diagnostic pop
    posix_spawn_file_actions_addinherit_np(&actions, STDIN_FILENO);
    for (int fd : {STDOUT_FILENO, STDERR_FILENO}) {
        if (output >= 0) posix_spawn_file_actions_adddup2(&actions, output, fd);
        else posix_spawn_file_actions_addinherit_np(&actions, fd);
    }
    // Keep IPC sockets and open files private to this process.
    short flags = POSIX_SPAWN_CLOEXEC_DEFAULT;
    if (newGroup) flags |= POSIX_SPAWN_SETPGROUP;
    posix_spawnattr_setflags(&attributes, flags);
    pid_t pid = -1;
    if (posix_spawnp(&pid, arguments[0], &actions, &attributes, arguments.data(), environ) != 0) pid = -1;
    posix_spawnattr_destroy(&attributes);
    posix_spawn_file_actions_destroy(&actions);
    return pid;
}
inline int ExitCode(int status) { return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status); }
// Runs to completion; -1 when the program cannot be started.
inline int Run(const std::vector<std::string>& argv, const std::filesystem::path& workingDir = {},
               int output = -1) {
    const pid_t pid = Spawn(argv, workingDir, output);
    int status = 0;
    if (pid < 0 || waitpid(pid, &status, 0) < 0) return -1;
    return ExitCode(status);
}
// Starts an independent program, reaping it in the background.
inline bool Launch(const std::vector<std::string>& argv, const std::filesystem::path& workingDir = {}) {
    const pid_t pid = Spawn(argv, workingDir, -1, true);
    if (pid < 0) return false;
    std::thread([pid] { int status = 0; waitpid(pid, &status, 0); }).detach();
    return true;
}
// Splits a command line on spaces, keeping double-quoted text together.
inline std::vector<std::string> SplitArguments(const std::string& line) {
    std::vector<std::string> result;
    std::string current;
    bool quoted = false, pending = false;
    for (char c : line) {
        if (c == '"') { quoted = !quoted; pending = true; }
        else if (c == ' ' && !quoted) {
            if (pending) result.push_back(std::move(current));
            current.clear();
            pending = false;
        } else { current += c; pending = true; }
    }
    if (pending) result.push_back(std::move(current));
    return result;
}
} // namespace MipsyncEngine::MacProcess
#endif
