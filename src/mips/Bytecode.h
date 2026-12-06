#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <memory>
#include "InspectorAttributes.h"
#include "../../templates/ps1/starter/runtime/bytecode_abi.h"

namespace MipsyncEngine::Mips {

enum class OpCode : uint8_t {
#define MIPSYNC_CPP_OPCODE(cName, cppName, value) cppName = value,
    MIPSYNC_OPCODE_LIST(MIPSYNC_CPP_OPCODE)
#undef MIPSYNC_CPP_OPCODE
};

enum class HostFunc : uint16_t {
#define MIPSYNC_CPP_HOST_FUNC(cName, cppName, value) cppName = value,
    MIPSYNC_HOST_FUNC_LIST(MIPSYNC_CPP_HOST_FUNC)
#undef MIPSYNC_CPP_HOST_FUNC
};

struct CompiledMethod {
    std::string name;
    std::string returnType = "void";
    std::vector<uint8_t> code;
    uint32_t localCount = 0;
    uint16_t parameterCount = 0;
    bool isPublic = false;
};

enum class FieldValueKind : uint8_t { Number = 0, Bool, AudioClip, Array, EntityReference, Prefab };

struct CompiledField {
    InspectorAttributes inspector;
    std::string name;
    std::string typeName;
    FieldValueKind valueKind = FieldValueKind::Number;
    uint16_t defaultConstIndex = 0;
    bool hasGetter = true;
    bool hasSetter = true;
    bool isPublic = true;
};

struct PrefabRequirement {
    std::string path;
    std::string fieldName; // non-empty when resolved from a Prefab field at build time
    uint32_t capacity = 0; // 0 = inferred default; Prewarm increases it
    // Scene.Prewarm(prefab, intField): resolved from the serialized scene value
    // (or the field default) at PS1 export time.
    std::string capacityFieldName;
};

/// Scripts are written in Mips# (compiled to bytecode here) or in C
/// (compiled by Clang/GCC; the module then only describes the component).
enum class ScriptLanguage : uint8_t { MipsSharp = 0, C };

/// How a C script's struct and functions map onto the component.
struct CScriptField {
    std::string name;        ///< C member name
    std::string cType;       ///< as written, e.g. "float", "MpVec3"
    std::string kind;        ///< float | int | bool | vec3 | entity | audio | prefab
    int moduleField = -1;    ///< first CompiledModule field (vec3: x, then y, z)
};
struct CScriptMethod {
    std::string cName;       ///< e.g. "Player_on_trigger_enter"
    std::string name;        ///< component method, e.g. "OnTriggerEnter"
    int parameterCount = 1;  ///< self, plus dt or the other object
};
struct CScriptInfo {
    std::string typeName;    ///< the struct, also the file stem
    std::string sourcePath;  ///< absolute .c path
    bool hasDefaults = false;///< Type__defaults exists (MP_DEFAULTS)
    std::string layout;      ///< every member "name:type;" - reload keeps state when unchanged
    std::vector<CScriptField> fields;  ///< serialized members only
    std::vector<CScriptMethod> methods;
};

struct CompiledModule {
    std::string className;
    ScriptLanguage language = ScriptLanguage::MipsSharp;
    std::shared_ptr<const CScriptInfo> cScript; ///< set for C scripts
    std::vector<CompiledField> fields;
    std::vector<CompiledMethod> methods;
    std::vector<double> numberConstants;
    std::vector<std::string> stringConstants;
    std::vector<std::string> nameConstants; // globals / members
    std::vector<PrefabRequirement> prefabRequirements;
    bool ps1DynamicPrefabSpawn = false;
    // Desktop-valid constructs that intentionally cannot run with matching
    // semantics on the current PS1 runtime. The PS1 exporter reports these.
    std::vector<std::string> ps1CompatibilityErrors;
    // Valid on both targets but likely to behave differently on PS1 (for
    // example a Prewarm capacity the exporter cannot resolve).
    std::vector<std::string> ps1Warnings;

    const CompiledMethod* FindMethod(const std::string& name) const;
    int FindFieldIndex(const std::string& name) const;
};

// Returns visible field/group starts in display order, retaining VM indices.
std::vector<size_t> InspectorFieldIndices(const std::vector<CompiledField>& fields);

std::vector<uint8_t> SerializePlayerModule(const CompiledModule& module);
std::shared_ptr<CompiledModule> DeserializePlayerModule(const std::vector<uint8_t>& bytes);

class BytecodeWriter {
public:
    std::vector<uint8_t>& Code() { return m_Code; }
    const std::vector<uint8_t>& Code() const { return m_Code; }

    void EmitOp(OpCode op);
    void EmitU8(uint8_t value);
    void EmitU16(uint16_t value);
    void EmitI32(int32_t value);

    size_t EmitJumpPlaceholder();
    size_t EmitJumpIfFalsePlaceholder();
    void PatchJump(size_t jumpOffset, size_t targetOffset);

    size_t CurrentOffset() const { return m_Code.size(); }

private:
    std::vector<uint8_t> m_Code;
};

} // namespace MipsyncEngine::Mips
