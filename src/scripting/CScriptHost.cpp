#include "CScriptHost.h"
#include "CScript.h"

#include "../assets/AssetManager.h"
#include "../core/Log.h"
#include "../core/RuntimePaths.h"
#include "../scene/Scene.h"

#define MIPSYNC_HOST_SIDE 1
#include "../../resources/scripting/include/mipsync_glue.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <csetjmp>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <fstream>
#include <new>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#include <malloc.h>
#include <cstring>
#else
#include <dlfcn.h>
#endif

namespace MipsyncEngine::CScript {
namespace fs = std::filesystem;
using Mips::ScriptInstance;
using Mips::Value;
using Mips::VM;

// ── The loaded script library ──────────────────────────────────────────────

class ScriptLibrary {
public:
    ~ScriptLibrary() {
#ifdef _WIN32
        if (m_Handle) FreeLibrary(static_cast<HMODULE>(m_Handle));
#else
        if (m_Handle) dlclose(m_Handle);
#endif
        std::error_code ec;
        if (!m_Path.empty()) fs::remove(m_Path, ec);
    }
    bool Load(const fs::path& path, const MpHostApi* api, std::string& error) {
        m_Path = path;
#ifdef _WIN32
        m_Handle = LoadLibraryW(path.wstring().c_str());
        auto* reg = m_Handle ? reinterpret_cast<MpGlueRegisterFn>(
            GetProcAddress(static_cast<HMODULE>(m_Handle), MIPSYNC_GLUE_REGISTER)) : nullptr;
        if (!m_Handle) error = "cannot load " + PathUtf8::ToString(path);
#else
        m_Handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        auto* reg = m_Handle ? reinterpret_cast<MpGlueRegisterFn>(dlsym(m_Handle, MIPSYNC_GLUE_REGISTER)) : nullptr;
        if (!m_Handle) error = dlerror();
#endif
        if (!m_Handle) return false;
        if (!reg) { error = "the script library has no " MIPSYNC_GLUE_REGISTER; return false; }
        uint32_t count = 0, version = 0;
        const MpGlueModule* const* modules = reg(api, &count, &version);
        if (version != MIPSYNC_GLUE_VERSION) { error = "the script library is from another editor version"; return false; }
        for (uint32_t i = 0; i < count; ++i) m_Modules[modules[i]->name] = modules[i];
        return true;
    }
    bool LoadKeep(const fs::path& path, const MpHostApi* api, std::string& error) {
        const bool ok = Load(path, api, error);
        m_Path.clear();
        return ok;
    }
    const MpGlueModule* Find(const std::string& name) const {
        auto it = m_Modules.find(name);
        return it == m_Modules.end() ? nullptr : it->second;
    }

private:
    void* m_Handle = nullptr;
    fs::path m_Path;
    std::unordered_map<std::string, const MpGlueModule*> m_Modules;
};

namespace {

// ── Call context: which script is running ──────────────────────────────────

struct CallContext {
    VM* vm = nullptr;
    ScriptInstance* instance = nullptr;
    std::vector<std::string>* errors = nullptr;
};
thread_local CallContext t_call;
std::deque<std::string> g_strings;          // texts handed to C during one event
std::vector<std::unique_ptr<uint8_t[]>> g_sceneBlocks;  // mp_scene_alloc
std::chrono::steady_clock::time_point g_playStart = std::chrono::steady_clock::now();
// Libraries replaced during Play stay loaded: live structs may point into them.
std::vector<std::shared_ptr<ScriptLibrary>> g_retired;
std::string g_failedInputs;                  // do not retry a build that failed

Scene* CurrentScene() { return t_call.vm ? t_call.vm->GetScene() : nullptr; }

Entity* EntityOf(MpEntity e) {
    Scene* scene = CurrentScene();
    return scene && e.handle ? scene->FindEntity(e.handle) : nullptr;
}

Value ToValue(const MpValue& v) {
    Value out;
    switch (v.tag) {
    case MP_NUMBER: out.tag = Value::Tag::Number; out.number = v.number; break;
    case MP_BOOL: out.tag = Value::Tag::Bool; out.boolValue = v.number != 0.0f; out.number = v.number; break;
    case MP_STRING: out = t_call.vm->MakeString(v.text ? v.text : ""); break;
    case MP_ENTITY:
    case MP_AUDIO_SOURCE:
        if (Entity* entity = EntityOf(v.entity)) {
            out.tag = Value::Tag::Host;
            out.host.kind = v.tag == MP_AUDIO_SOURCE ? Mips::HostKind::AudioSource : Mips::HostKind::Entity;
            out.host.entity = entity;
        }
        break;
    case MP_VEC3:
        out.tag = Value::Tag::Host;
        out.host.kind = Mips::HostKind::ValueVec3;
        out.host.valueVec3[0] = v.vec.x; out.host.valueVec3[1] = v.vec.y; out.host.valueVec3[2] = v.vec.z;
        break;
    default: break;
    }
    return out;
}

MpValue FromValue(const Value& v) {
    MpValue out{};
    switch (v.tag) {
    case Value::Tag::Number: out.tag = MP_NUMBER; out.number = static_cast<float>(v.number); break;
    case Value::Tag::Bool: out.tag = MP_BOOL; out.number = v.boolValue ? 1.0f : 0.0f; break;
    case Value::Tag::String:
        g_strings.push_back(t_call.vm->StringOf(v));
        out.tag = MP_STRING;
        out.text = g_strings.back().c_str();
        break;
    case Value::Tag::Host:
        if (v.host.kind == Mips::HostKind::ValueVec3) {
            out.tag = MP_VEC3;
            out.vec = { static_cast<float>(v.host.valueVec3[0]), static_cast<float>(v.host.valueVec3[1]),
                        static_cast<float>(v.host.valueVec3[2]) };
        } else if (v.host.entity) {
            out.tag = MP_ENTITY;
            out.entity.handle = v.host.entity->GetID();
        }
        break;
    default: break;
    }
    return out;
}

// ── MpHostApi ──────────────────────────────────────────────────────────────

MpValue ApiCall(int id, int argc, const MpValue* argv) {
    if (!t_call.vm || !t_call.instance || argc < 0) return MpValue{};
    std::vector<Value> args;
    args.reserve(static_cast<size_t>(argc));
    for (int i = 0; i < argc; ++i) args.push_back(ToValue(argv[i]));
    std::vector<std::string> scratch;
    const Value result = t_call.vm->CallHost(*t_call.instance, static_cast<Mips::HostFunc>(id), std::move(args),
                                             t_call.errors ? *t_call.errors : scratch);
    return FromValue(result);
}
MpEntity ApiSelf() { return MpEntity{ t_call.instance ? t_call.instance->entityId : 0u }; }
float ApiDeltaTime() { return t_call.vm ? t_call.vm->GetDeltaTime() : 0.0f; }
float ApiTime() {
    return std::chrono::duration<float>(std::chrono::steady_clock::now() - g_playStart).count();
}
MpVec3 ApiGetVec3(MpEntity e, int member) {
    Entity* entity = EntityOf(e);
    Scene* scene = CurrentScene();
    if (!entity || !scene) return MpVec3{ 0, 0, 0 };
    glm::vec3 v{ 0.0f };
    if (member == MP__WORLD_POSITION) v = scene->GetWorldPosition(*entity);
    else if (auto* t = entity->GetComponent<TransformComponent>())
        v = member == MP__ROTATION ? t->rotation : member == MP__SCALE ? t->scale : t->position;
    return MpVec3{ v.x, v.y, v.z };
}
void ApiSetVec3(MpEntity e, int member, MpVec3 v) {
    Entity* entity = EntityOf(e);
    Scene* scene = CurrentScene();
    if (!entity || !scene) return;
    const glm::vec3 value{ v.x, v.y, v.z };
    if (member == MP__WORLD_POSITION) { scene->SetWorldPosition(*entity, value); return; }
    if (auto* t = entity->GetComponent<TransformComponent>())
        (member == MP__ROTATION ? t->rotation : member == MP__SCALE ? t->scale : t->position) = value;
}
void* ApiScript(MpEntity e, const char* type) {
    if (!t_call.vm || !type) return nullptr;
    auto* instances = t_call.vm->GetActiveInstances();
    if (!instances) return nullptr;
    for (ScriptInstance& other : *instances) {
        if (other.entityId != e.handle || !other.module || other.module->className != type) continue;
        if (!other.nativeState && other.module->cScript) {
            // Not run yet this Play: give it its struct now so it can be read.
            std::vector<std::string> ignored;
            Host::Get().Invoke(*t_call.vm, other, "", ignored);
        }
        return other.nativeState.get();
    }
    return nullptr;
}
bool ApiIsValid(MpEntity e) {
    return EntityOf(e) != nullptr && !(t_call.vm && t_call.vm->IsDestroyPending(e.handle));
}
uint32_t ApiEntityId(MpEntity e) { return EntityOf(e) ? e.handle : 0u; }
void ApiLog(int level, const char* text) {
    const std::string where = t_call.instance && t_call.instance->module
        ? "[" + t_call.instance->module->className + "] " : std::string();
    if (level == MP_LOG_ERROR) MIPSYNC_CONSOLE_ERROR("{}{}", where, text ? text : "");
    else if (level == MP_LOG_WARNING) MIPSYNC_CONSOLE_WARN("{}{}", where, text ? text : "");
    else MIPSYNC_CONSOLE_INFO("{}", text ? text : "");
}
int ApiVFormat(char* out, size_t size, const char* format, va_list args) {
    return std::vsnprintf(out, size, format ? format : "", args);
}
void* ApiSceneAlloc(size_t bytes) {
    g_sceneBlocks.push_back(std::make_unique<uint8_t[]>(std::max<size_t>(bytes, 1)));
    std::fill_n(g_sceneBlocks.back().get(), std::max<size_t>(bytes, 1), uint8_t{ 0 });
    return g_sceneBlocks.back().get();
}
float ApiSqrt(float x) { return x > 0.0f ? std::sqrt(x) : 0.0f; }
float ApiSin(float x) { return std::sin(x); }
float ApiCos(float x) { return std::cos(x); }
float ApiAtan2(float y, float x) { return std::atan2(y, x); }

const MpHostApi kApi = {
    .version = MIPSYNC_API_VERSION,
    .size = sizeof(MpHostApi),
    .mp__call = ApiCall,
    .mp_self = ApiSelf,
    .mp_delta_time = ApiDeltaTime,
    .mp_time = ApiTime,
    .mp__get_vec3 = ApiGetVec3,
    .mp__set_vec3 = ApiSetVec3,
    .mp__script = ApiScript,
    .mp_is_valid = ApiIsValid,
    .mp_entity_id = ApiEntityId,
    .mp__log = ApiLog,
    .mp__vformat = ApiVFormat,
    .mp_scene_alloc = ApiSceneAlloc,
    .mp_sqrt = ApiSqrt,
    .mp_sin = ApiSin,
    .mp_cos = ApiCos,
    .mp_atan2 = ApiAtan2,
};

// ── Crash guard: a bad pointer in a script stops Play, not the editor ─────

#ifndef _WIN32
thread_local sigjmp_buf* t_jump = nullptr;
thread_local volatile sig_atomic_t t_signal = 0;
struct sigaction g_previous[32];
constexpr int kSignals[] = { SIGSEGV, SIGBUS, SIGFPE, SIGILL };

void OnScriptCrash(int sig) {
    if (t_jump) {
        t_signal = sig;
        siglongjmp(*t_jump, 1);
    }
    sigaction(sig, &g_previous[sig], nullptr);
    raise(sig);
}
void InstallCrashGuard() {
    static bool installed = false;
    if (installed) return;
    installed = true;
    for (int sig : kSignals) {
        struct sigaction action {};
        action.sa_handler = OnScriptCrash;
        sigemptyset(&action.sa_mask);
        action.sa_flags = SA_NODEFER | SA_ONSTACK;
        sigaction(sig, &action, &g_previous[sig]);
    }
}
const char* SignalName(int sig) {
    return sig == SIGSEGV ? "a bad memory access (SIGSEGV)" : sig == SIGBUS ? "a bad memory access (SIGBUS)"
         : sig == SIGFPE ? "an arithmetic error such as integer division by zero (SIGFPE)"
         : "an invalid instruction (SIGILL)";
}
#endif

#ifdef _WIN32
#if defined(_MSC_VER)
// SEH needs a function without C++ objects to unwind; 0 means no crash.
unsigned long GuardedSeh(void (*fn)(void*), void* context) {
    unsigned long code = 0;
    __try { fn(context); }
    __except (code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) { if (code == 0) code = 1; }
    if (code == EXCEPTION_STACK_OVERFLOW) _resetstkoflw();
    return code;
}
#else
// MinGW has no __try: a vectored handler jumps back to the guard. The GCC
// builtins jump without unwinding, which is all the script frames need.
thread_local void* t_jump[5] = {};
thread_local bool t_armed = false;
thread_local unsigned long t_code = 0;
LONG CALLBACK OnScriptException(EXCEPTION_POINTERS* info) {
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    const bool fatal = code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_INT_DIVIDE_BY_ZERO ||
                       code == EXCEPTION_ILLEGAL_INSTRUCTION || code == EXCEPTION_STACK_OVERFLOW ||
                       code == EXCEPTION_PRIV_INSTRUCTION || code == EXCEPTION_ARRAY_BOUNDS_EXCEEDED;
    if (!t_armed || !fatal) return EXCEPTION_CONTINUE_SEARCH;
    t_armed = false;
    t_code = code;
    __builtin_longjmp(t_jump, 1);
}
__attribute__((noinline)) unsigned long GuardedSeh(void (*fn)(void*), void* context) {
    static PVOID handler = AddVectoredExceptionHandler(1, OnScriptException);
    (void)handler;
    void* saved[5];
    std::memcpy(saved, t_jump, sizeof saved);
    const bool wasArmed = t_armed;
    t_code = 0;
    unsigned long result = 0;
    if (__builtin_setjmp(t_jump) == 0) {
        t_armed = true;
        fn(context);
    } else {
        if (t_code == EXCEPTION_STACK_OVERFLOW) _resetstkoflw();
        result = t_code ? t_code : 1;
    }
    std::memcpy(t_jump, saved, sizeof saved);
    t_armed = wasArmed;
    return result;
}
#endif
#endif

// Runs fn(context); false when the script crashed (with the reason in `error`).
bool Guarded(void (*fn)(void*), void* context, std::string& error) {
#ifndef _WIN32
    InstallCrashGuard();
    sigjmp_buf jump;
    sigjmp_buf* previous = t_jump;
    if (sigsetjmp(jump, 1) != 0) {
        t_jump = previous;
        error = SignalName(t_signal);
        return false;
    }
    t_jump = &jump;
    fn(context);
    t_jump = previous;
    return true;
#else
    const unsigned long code = GuardedSeh(fn, context);
    if (code == 0) return true;
    error = code == EXCEPTION_ACCESS_VIOLATION ? "a bad memory access (access violation)"
          : code == EXCEPTION_INT_DIVIDE_BY_ZERO ? "an integer division by zero"
          : code == EXCEPTION_ILLEGAL_INSTRUCTION ? "an invalid instruction"
          : code == EXCEPTION_STACK_OVERFLOW ? "a stack overflow"
          : "a crash (exception code " + std::to_string(code) + ")";
    return false;
#endif
}

struct EventCall {
    const MpGlueMethod* entry;
    void* state;
    const MpCallArgs* args;
};
void RunEvent(void* context) {
    auto* call = static_cast<EventCall*>(context);
    call->entry->entry(call->state, call->args);
}

std::shared_ptr<ScriptLibrary> BuildLibrary(const fs::path& projectRoot, const LibraryInputs& inputs,
                                            std::vector<std::string>& errors) {
    static int counter = 0;
    const fs::path library = DesktopBuildDirectory(projectRoot) /
        ("scripts-" + std::to_string(++counter) + "-" + inputs.hash + DesktopLibraryExtension());
    if (!CompileDesktopLibrary(projectRoot, inputs, library, errors)) return nullptr;
    auto loaded = std::make_shared<ScriptLibrary>();
    std::string error;
    if (!loaded->Load(library, &kApi, error)) {
        errors.push_back("Cannot load the compiled C scripts: " + error);
        return nullptr;
    }
    return loaded;
}

} // namespace

// ── Host ───────────────────────────────────────────────────────────────────

Host& Host::Get() {
    static Host host;
    return host;
}

bool Host::EnsureBuilt(const fs::path& projectRoot, std::vector<std::string>& errors) {
    // A built game ships the compiled library in <Product>_Data.
    if (const fs::path data = DetectPlayerDataDirectory(); !data.empty()) {
        if (m_Library) return true;
        std::error_code ec;
        const fs::path prebuilt = data / PlayerLibraryName();
        if (!fs::is_regular_file(prebuilt, ec)) return true;
        auto library = std::make_shared<ScriptLibrary>();
        std::string error;
        // Keep the shipped file: an empty path stops the destructor deleting it.
        if (!library->LoadKeep(prebuilt, &kApi, error)) {
            errors.push_back("Cannot load the game's C scripts: " + error);
            return false;
        }
        m_Library = std::move(library);
        return true;
    }
    const LibraryInputs inputs = ScanLibraryInputs(projectRoot);
    if (m_Library && inputs.hash == m_InputsHash) return true;
    if (inputs.scripts.empty() && inputs.libs.empty()) return true;
    WriteEditorSupport(projectRoot);
    auto library = BuildLibrary(projectRoot, inputs, errors);
    if (!library) {
        g_failedInputs = inputs.hash;
        return false;
    }
    if (m_Library) g_retired.push_back(m_Library);
    m_Library = std::move(library);
    m_InputsHash = inputs.hash;
    g_failedInputs.clear();
    MIPSYNC_INFO("[C] Compiled {} C script(s)", inputs.scripts.size());
    return true;
}

bool Host::ReloadIfChanged(const fs::path& projectRoot, std::vector<ScriptInstance>& instances,
                           std::vector<std::string>& errors) {
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (now - m_LastCheck < 0.5) return false;
    m_LastCheck = now;
    static const bool isPlayer = !DetectPlayerDataDirectory().empty();
    if (isPlayer) return false;   // a built game runs its shipped library only
    const LibraryInputs inputs = ScanLibraryInputs(projectRoot);
    if (inputs.hash == m_InputsHash || inputs.hash == g_failedInputs) return false;
    if (!EnsureBuilt(projectRoot, errors)) return false;
    for (ScriptInstance& instance : instances) {
        if (!instance.module || !instance.module->cScript || !instance.nativeState) continue;
        const auto* oldModule = static_cast<const MpGlueModule*>(instance.nativeModule);
        const auto* newModule = static_cast<const MpGlueModule*>(FindModule(instance.module->className));
        if (!newModule || newModule == oldModule) continue;
        if (oldModule && std::string(oldModule->layout) == newModule->layout && oldModule->size == newModule->size) {
            instance.nativeModule = newModule;   // same struct: keep every value
            continue;
        }
        instance.nativeState.reset();            // new struct: start from the serialized values
        PrepareState(instance, newModule);
    }
    MIPSYNC_CONSOLE_INFO("C scripts reloaded");
    return true;
}

const void* Host::FindModule(const std::string& name) const {
    return m_Library ? m_Library->Find(name) : nullptr;
}

bool Host::PrepareState(ScriptInstance& instance, const void* moduleHandle) {
    const auto* module = static_cast<const MpGlueModule*>(moduleHandle);
    if (!module) return false;
    const size_t align = std::max<size_t>(module->align, alignof(std::max_align_t));
    void* memory = ::operator new(std::max<size_t>(module->size, 1), std::align_val_t(align));
    instance.nativeState = std::shared_ptr<void>(memory, [align](void* p) { ::operator delete(p, std::align_val_t(align)); });
    instance.nativeModule = module;
    std::vector<const char*> texts;
    for (const std::string& text : instance.assetFields) texts.push_back(text.c_str());
    instance.fields.resize(instance.module->fields.size());
    texts.resize(instance.fields.size(), nullptr);
    module->init(memory, instance.fields.data(), texts.data());
    return true;
}

bool Host::Invoke(VM& vm, ScriptInstance& instance, const std::string& method, std::vector<std::string>& errors) {
    const auto* module = static_cast<const MpGlueModule*>(instance.nativeModule);
    if (!module || !instance.nativeState) {
        module = static_cast<const MpGlueModule*>(FindModule(instance.module ? instance.module->className : ""));
        if (!module) {
            errors.push_back(instance.module ? instance.module->className + ": the C script is not compiled"
                                             : "C script without a module");
            return false;
        }
        PrepareState(instance, module);
    }
    if (method.empty()) return true;
    const MpGlueMethod* entry = nullptr;
    for (uint32_t i = 0; i < module->method_count; ++i)
        if (method == module->methods[i].name) entry = &module->methods[i];
    if (!entry) {
        errors.push_back("method not found: " + method);
        return false;
    }
    const CallContext previous = t_call;
    t_call = { &vm, &instance, &errors };
    vm.BeginNativeInvocation();
    if (!previous.vm) g_strings.clear();
    MpCallArgs args{};
    args.dt = vm.GetDeltaTime();
    args.other.handle = vm.GetPhysicsOtherEntityId();
    std::string crash;
    void* state = instance.nativeState.get();
    EventCall call{ entry, state, &args };
    const bool ok = Guarded(RunEvent, &call, crash);
    t_call = previous;
    if (!ok) {
        errors.push_back(instance.module->className + "." + method + " crashed with " + crash +
                         ". Play was stopped to keep the editor running.");
        instance.nativeState.reset();
        instance.nativeModule = nullptr;
        m_StopRequested = true;
        return false;
    }
    // Keep the serialized values visible (Inspector) and readable by Mips#.
    module->read(state, instance.fields.data());
    for (size_t i = 0; i < instance.fields.size() && i < instance.runtimeFields.size(); ++i) {
        Value& value = instance.runtimeFields[i];
        if (value.tag == Value::Tag::Bool) value.boolValue = instance.fields[i] != 0.0;
        else if (value.tag == Value::Tag::Number) value.number = instance.fields[i];
    }
    return true;
}

void Host::ApplyFields(ScriptInstance& instance) {
    const auto* module = static_cast<const MpGlueModule*>(instance.nativeModule);
    if (!module || !instance.nativeState) return;
    std::vector<const char*> texts;
    for (const std::string& text : instance.assetFields) texts.push_back(text.c_str());
    texts.resize(instance.fields.size(), nullptr);
    module->apply(instance.nativeState.get(), instance.fields.data(), texts.data());
}

void Host::ResetPlayState() {
    g_sceneBlocks.clear();
    g_strings.clear();
    g_retired.clear();
    g_playStart = std::chrono::steady_clock::now();
    m_StopRequested = false;
}

} // namespace MipsyncEngine::CScript
