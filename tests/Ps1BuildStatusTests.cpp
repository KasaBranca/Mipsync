// FindUpToDateBuild: Play in Emulator reuses the previous PS1 build while the
// files it was built from have the same content.
#include "ps1/Ps1Build.h"
#include "ps1/Ps1BuildStatus.h"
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

static void Write(const fs::path& path, const char* text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path) << text;
    // Always newer than anything before: content, not time, has to decide.
    fs::last_write_time(path, fs::file_time_type::clock::now() + std::chrono::hours(1));
}

int main() {
    const fs::path root = fs::temp_directory_path() / "mipsync-ps1-build-status";
    fs::remove_all(root);
    const fs::path project = root / "Project", engine = root / "Engine";
    const fs::path runtime = engine / "templates" / "ps1" / "starter" / "runtime" / "main.c";
    Write(project / "scenes" / "Main.nscene", "scene");
    Write(runtime, "runtime");

    Ps1BuildRequest request;
    request.projectPath = project.string();
    request.settings.productName = "My Game";
    request.engineRoot = engine.string();
    Ps1BuildResult result;
    Expect(!FindUpToDateBuild(request, result), "no build yet");

    const fs::path out = project / "Builds" / "PS1" / "My Game" / "out";
    Write(out / "PSX.EXE", "exe");
    Write(out / "game.cue", "cue");
    Expect(!FindUpToDateBuild(request, result), "a build without a stamp is not trusted");
    WriteBuildStamp(out, ComputeBuildStamp(request));
    Expect(FindUpToDateBuild(request, result), "a stamped build is reused");
    Expect(result.discCuePath == (out / "game.cue").string(), "reused build's disc image");

    // Saved again or reinstalled with the same content: still current.
    Write(project / "scenes" / "Main.nscene", "scene");
    Write(runtime, "runtime");
    Write(project / "mipsync.log", "log");
    Write(project / "editor_layout.ini", "layout");
    Expect(FindUpToDateBuild(request, result), "unchanged content and editor files keep the build");

    Write(project / "scenes" / "Main.nscene", "edited");
    Expect(!FindUpToDateBuild(request, result), "an edited scene needs a build");
    Write(project / "scenes" / "Main.nscene", "scene");
    Expect(FindUpToDateBuild(request, result), "undoing the edit makes the build current again");

    Write(runtime, "new runtime");
    Expect(!FindUpToDateBuild(request, result), "a changed PS1 runtime needs a build");

    fs::remove_all(root);
    if (failures == 0) std::printf("PS1 build status tests passed\n");
    return failures == 0 ? 0 : 1;
}
