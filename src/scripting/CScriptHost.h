#pragma once
// Runs C script components on the desktop (editor Play and PC players).
//
// All C scripts of a project are compiled by the bundled Zig/Clang into one
// shared library, loaded with the engine's MpHostApi table. Every engine call
// goes through the VM's host functions (VM::CallHost), so C and Mips# share one
// implementation of each built-in.
#include "../mips/VM.h"

#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace MipsyncEngine::CScript {

class ScriptLibrary;

class Host {
public:
    static Host& Get();

    /// Compiles the project's C scripts into a library and loads it, unless
    /// the loaded one is current. False with compiler errors on failure (the
    /// previous library, if any, stays loaded).
    bool EnsureBuilt(const std::filesystem::path& projectRoot, std::vector<std::string>& errors);
    /// Rebuilds after a source change during Play and moves live components
    /// to the new code; a struct whose layout is unchanged keeps its state.
    /// Returns true when it reloaded.
    bool ReloadIfChanged(const std::filesystem::path& projectRoot, std::vector<Mips::ScriptInstance>& instances,
                         std::vector<std::string>& errors);

    /// Runs an event on a C script instance (creating its struct first).
    bool Invoke(Mips::VM& vm, Mips::ScriptInstance& instance, const std::string& method,
                std::vector<std::string>& errors);
    /// Inspector edits during Play: copies instance.fields into the struct.
    void ApplyFields(Mips::ScriptInstance& instance);

    /// Frees mp_scene_alloc memory and the clock (Play start / stop, scene change).
    void ResetPlayState();
    /// True once after a script crashed; the editor then stops Play.
    bool TakeStopRequest() { const bool stop = m_StopRequested; m_StopRequested = false; return stop; }


private:
    Host() = default;
    const void* FindModule(const std::string& name) const;
    bool PrepareState(Mips::ScriptInstance& instance, const void* module);

    std::shared_ptr<ScriptLibrary> m_Library;
    std::string m_InputsHash;
    double m_LastCheck = 0.0;
    bool m_StopRequested = false;
};

} // namespace MipsyncEngine::CScript
