#pragma once
// C scripting: components written as plain C (see resources/scripting/include/mipsync.h).
//
// The bundled Zig toolchain (clang) is the C front end. Reflect() asks it for
// the AST of a script and turns the component struct into a CompiledModule
// whose fields drive the Inspector, scenes and the PS1 export exactly like a
// Mips# module; GenerateGlue() writes the code that connects the user's
// functions to the engine on either platform.
#include "../mips/Bytecode.h"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace MipsyncEngine::CScript {

/// True for paths the C backend handles (.c script components).
bool IsCScriptPath(const std::string& path);

/// The bundled toolchain and the API headers.
struct Toolchain {
    std::filesystem::path zig;         ///< zig executable ("zig cc" is clang)
    std::filesystem::path includeDir;  ///< contains mipsync.h
    std::filesystem::path cacheDir;    ///< zig's compile cache
    bool Valid() const { return !zig.empty() && !includeDir.empty(); }
};
/// Finds the toolchain next to the editor (toolchain/zig, resources/scripting)
/// or in the source tree's third_party/.cache during development.
const Toolchain& FindToolchain();

/// Result of running a program: exit code and combined output.
struct ProcessResult {
    int exitCode = -1;
    std::string output;
};
ProcessResult RunProcess(const std::vector<std::string>& argv,
                         const std::filesystem::path& workingDir = {});

/// Compiler diagnostics ("file:line:col: error: ...") with toolchain noise removed.
std::vector<std::string> CleanDiagnostics(const std::string& output, bool errorsOnly);

/// Reads the component described by a .c file. Results are cached per file
/// content, so calling this every frame is cheap.
std::shared_ptr<Mips::CompiledModule> Reflect(const std::filesystem::path& sourcePath,
                                              std::vector<std::string>& errors);

/// Forgets reflected scripts (after a shared header changed).
void ClearReflectionCache();

/// Lifecycle names written in C (snake_case suffixes) map onto the component
/// method names (PascalCase): "on_trigger_enter" -> "OnTriggerEnter".
std::string MethodNameFromSuffix(const std::string& suffix);

enum class GlueTarget { Desktop, Ps1 };
/// The glue for one script: includes the user's file and adds the entry
/// points the engine calls (state setup, field sync, events). On the PS1 the
/// state lives in a pool of `ps1PoolCapacity` structs; `moduleIndex` names the
/// module in scripts_data.c.
std::string GenerateGlue(const Mips::CompiledModule& module, GlueTarget target,
                         size_t moduleIndex = 0, size_t ps1PoolCapacity = 0);

// ── The desktop script library (all of a project's C scripts) ─────────────
struct LibraryInputs {
    std::vector<std::filesystem::path> scripts;  ///< component scripts
    std::vector<std::filesystem::path> libs;     ///< assets/**/lib/*.c
    std::string hash;                            ///< changes with any .c/.h or API header
};
LibraryInputs ScanLibraryInputs(const std::filesystem::path& projectRoot);
std::vector<std::string> LibraryCompileArguments(const std::filesystem::path& projectRoot);
/// Generates the glue and links everything into one shared library.
bool CompileDesktopLibrary(const std::filesystem::path& projectRoot, const LibraryInputs& inputs,
                           const std::filesystem::path& library, std::vector<std::string>& errors);
const char* DesktopLibraryExtension();
/// <project>/.nostalty/scripts/desktop: glue, libraries, compile_commands.json.
std::filesystem::path DesktopBuildDirectory(const std::filesystem::path& projectRoot);
/// Writes compile_commands.json and .clangd so editors resolve <mipsync.h>.
void WriteEditorSupport(const std::filesystem::path& projectRoot);
/// PC game builds: the library shipped in <Product>_Data.
bool BuildPlayerLibrary(const std::filesystem::path& projectRoot, const std::filesystem::path& output,
                        std::vector<std::string>& errors);
std::string PlayerLibraryName();

} // namespace MipsyncEngine::CScript
