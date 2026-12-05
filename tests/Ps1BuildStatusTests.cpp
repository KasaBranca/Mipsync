// FindUpToDateBuild: Play in Emulator reuses the previous PS1 build only while
// nothing it was built from has changed.
#include "ps1/Ps1Build.h"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
using namespace MipsyncEngine::Ps1;

static int failures = 0;
static void Expect(bool condition, const char* what) {
    if (condition) return;
    std::fprintf(stderr, "FAILED: %s\n", what);
    ++failures;
}

static void Write(const fs::path& path, fs::file_time_type time) {
    fs::create_directories(path.parent_path());
    std::ofstream(path) << "x";
    fs::last_write_time(path, time);
}

int main() {
    const fs::path root = fs::temp_directory_path() / "mipsync-ps1-build-status";
    fs::remove_all(root);
    const fs::path project = root / "Project", engine = root / "Engine";
    const auto past = fs::file_time_type::clock::now() - std::chrono::hours(2);
    const auto built = past + std::chrono::hours(1);
    const auto later = built + std::chrono::minutes(1);

    Write(project / "scenes" / "Main.nscene", past);
    Write(engine / "templates" / "ps1" / "starter" / "runtime" / "main.c", past);
    Write(engine / "MipsyncEngine", past);

    Ps1BuildRequest request;
    request.projectPath = project.string();
    request.settings.productName = "My Game";
    request.engineRoot = engine.string();
    Ps1BuildResult result;
    Expect(!FindUpToDateBuild(request, result), "no build yet");

    const fs::path out = project / "Builds" / "PS1" / "My Game" / "out";
    Write(out / "PSX.EXE", built);
    Write(out / "game.cue", built);
    Expect(FindUpToDateBuild(request, result), "fresh build is reused");
    Expect(result.discCuePath == (out / "game.cue").string(), "reused build's disc image");

    // Files the build does not read do not count.
    Write(project / "mipsync.log", later);
    Write(project / "editor_layout.ini", later);
    Write(project / "Builds" / "PS1" / "My Game" / "build.log", later);
    Expect(FindUpToDateBuild(request, result), "editor and log files are ignored");

    Write(project / "scenes" / "Main.nscene", later);
    Expect(!FindUpToDateBuild(request, result), "an edited scene needs a build");
    Write(project / "scenes" / "Main.nscene", past);

    Write(engine / "templates" / "ps1" / "starter" / "runtime" / "main.c", later);
    Expect(!FindUpToDateBuild(request, result), "a newer PS1 runtime needs a build");
    Write(engine / "templates" / "ps1" / "starter" / "runtime" / "main.c", past);

    Write(engine / "MipsyncEngine", later);
    Expect(!FindUpToDateBuild(request, result), "a newer engine needs a build");

    fs::remove_all(root);
    if (failures == 0) std::printf("PS1 build status tests passed\n");
    return failures == 0 ? 0 : 1;
}
