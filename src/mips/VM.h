#pragma once

#include "Bytecode.h"
#include "Value.h"
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <array>

namespace MipsyncEngine {

class Entity;
class Scene;
class PhysicsWorld;
struct MipsScriptComponent;

namespace Mips {

struct VMExecutionLimits {
    size_t maxInstructionsPerInvocation = 100000;
    size_t maxStackValues = 4096;
    size_t maxArrayElements = 4096;
    size_t maxRuntimeStrings = 1024;
    size_t maxRuntimeStringBytes = 1024 * 1024;
};

struct CoroutineState {
    std::string methodName;
    size_t instruction = 0;
    std::vector<Value> stack;
    std::vector<Value> locals;
    std::vector<std::string> runtimeStrings;
    float waitSeconds = 0.0f;
    uint8_t waitFrames = 0;
    bool completed = false;
};

struct RuntimePool {
    std::string name;
    std::vector<uint32_t> entityIds;
    std::vector<bool> active;
};

struct RuntimePrefabState {
    std::string path;
    uint32_t capacity = 0;
    std::vector<uint32_t> spawned;
    std::vector<bool> active;
};

struct ScriptInstance {
    std::shared_ptr<CompiledModule> module;
    Entity* entity = nullptr;
    uint32_t entityId = 0;
    MipsScriptComponent* sourceComponent = nullptr;
    std::vector<double> fields;
    std::vector<Value> runtimeFields;
    std::vector<std::string> assetFields;
    std::vector<CoroutineState> coroutines;
    /// C scripts: the component struct (owned) and its glue module.
    std::shared_ptr<void> nativeState;
    const void* nativeModule = nullptr;
};

class VM {
public:
    void SetDeltaTime(float dt) { m_DeltaTime = dt; }
    void SetScene(MipsyncEngine::Scene* scene) { m_Scene = scene; }
    void SetPhysicsWorld(MipsyncEngine::PhysicsWorld* world) { m_PhysicsWorld = world; }
    void SetActiveInstances(std::vector<ScriptInstance>* instances) { m_ActiveInstances = instances; }
    std::vector<ScriptInstance>* GetActiveInstances() const { return m_ActiveInstances; }
    MipsyncEngine::Scene* GetScene() const { return m_Scene; }
    float GetDeltaTime() const { return m_DeltaTime; }
    uint32_t GetPhysicsOtherEntityId() const { return m_PhysicsOtherEntityId; }
    void SetPhysicsOtherEntityId(uint32_t entityId) { m_PhysicsOtherEntityId = entityId; }
    bool IsDestroyPending(uint32_t entityId) const;
    std::vector<uint32_t> TakeDestroyRequests();
    void ClearDestroyRequests() { m_DestroyRequests.clear(); }
    void SetExecutionLimits(const VMExecutionLimits& limits) { m_Limits = limits; }
    const VMExecutionLimits& GetExecutionLimits() const { return m_Limits; }
    size_t GetLastInvocationInstructions() const { return m_LastInvocationInstructions; }

    bool RunMethod(ScriptInstance& instance, const std::string& methodName,
                   std::vector<std::string>& outErrors);
    void ResumeCoroutines(ScriptInstance& instance, float deltaTime,
                          std::vector<std::string>& outErrors);

    /// Runs one host function (the Mips# built-ins) for a script instance and
    /// returns its result. C scripts reach the engine through this, so both
    /// languages share one implementation of every built-in.
    Value CallHost(ScriptInstance& instance, HostFunc func, std::vector<Value> args,
                   std::vector<std::string>& outErrors);
    /// Frees the runtime strings of the previous native (C) callback.
    void BeginNativeInvocation();
    Value MakeString(const std::string& text) { return MakeRuntimeString(text); }
    const std::string& StringOf(const Value& value) const { return ResolveString(value); }

    const std::vector<RuntimePool>& GetRuntimePools() const { return m_RuntimePools; }
    const std::vector<RuntimePrefabState>& GetRuntimePrefabs() const { return m_RuntimePrefabs; }
    std::vector<uint32_t> TakeSpawnRequests() { return std::exchange(m_SpawnRequests, {}); }
    std::vector<uint32_t> TakeDespawnRequests() { return std::exchange(m_DespawnRequests, {}); }
    void ResetRuntimeState() {
        m_RuntimePools.clear();
        m_RuntimePrefabs.clear();
        m_SpawnRequests.clear();
        m_DespawnRequests.clear();
    }

private:
    bool Execute(ScriptInstance& instance, const CompiledMethod& method,
                 std::vector<std::string>& outErrors, CoroutineState* coroutine = nullptr);

    void ExecuteHostCall(HostFunc func, std::vector<Value>& args, std::vector<std::string>& outErrors);
    Value Pop();
    void Push(const Value& value);
    bool IsTruthy(const Value& value) const;

    float m_DeltaTime = 0.0f;
    uint32_t m_PhysicsOtherEntityId = 0;
    std::vector<uint32_t> m_DestroyRequests;
    size_t m_LastInvocationInstructions = 0;
    Scene* m_Scene = nullptr;
    PhysicsWorld* m_PhysicsWorld = nullptr;
    ScriptInstance* m_Instance = nullptr;
    std::vector<ScriptInstance>* m_ActiveInstances = nullptr;
    const CompiledModule* m_Module = nullptr;
    std::vector<Value> m_Stack;
    std::vector<Value> m_Locals; // re-used per Execute (supports Host refs)
    std::vector<std::string> m_RuntimeStrings;
    VMExecutionLimits m_Limits;
    size_t m_RuntimeStringBytes = 0;
    bool m_RuntimeStringLimitExceeded = false;

    const std::string& ResolveString(const Value& value) const;
    Value MakeRuntimeString(const std::string& text);
    static Value MakeValueVec3(double x, double y, double z);
    bool ReadVec3(const Value& value, double& x, double& y, double& z) const;
    Entity* ResolveEntity(const Value& value) const;
    void SetEntityActive(Entity& entity, bool active, bool notify);
    int RegisterRuntimePool(const std::string& name);
    RuntimePool* FindRuntimePool(const std::string& name);
    RuntimePrefabState* FindRuntimePrefab(const std::string& path);
    void RecordRuntimePrefab(const std::string& path, uint32_t capacity, uint32_t entityId);

    std::vector<RuntimePool> m_RuntimePools;
    std::vector<RuntimePrefabState> m_RuntimePrefabs;
    std::vector<uint32_t> m_SpawnRequests;
    std::vector<uint32_t> m_DespawnRequests;
};

} // namespace Mips
} // namespace MipsyncEngine
