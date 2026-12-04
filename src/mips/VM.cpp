#include "../core/PreparationCancellation.h"
#include "VM.h"
#include "../core/Engine.h"
#include "../core/Log.h"
#include "../core/Input.h"
#include "../game/GameSave.h"
#include "../assets/AssetManager.h"
#include "../audio/AudioSystem.h"
#include "../animation/AnimatorRuntime.h"
#include "../scene/Scene.h"
#include "../scene/SceneIO.h"
#include "../editor/Raycast.h"
#include "../physics/ColliderUtils.h"
#include "../physics/PhysicsWorld.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <cstring>
#include <filesystem>
#include <unordered_map>
#include <utility>

namespace MipsyncEngine::Mips {

namespace {

uint16_t ReadU16(const std::vector<uint8_t>& code, size_t& ip) {
    const uint16_t v = static_cast<uint16_t>(code[ip]) |
                       (static_cast<uint16_t>(code[ip + 1]) << 8);
    ip += 2;
    return v;
}

uint8_t ReadU8(const std::vector<uint8_t>& code, size_t& ip) {
    return code[ip++];
}

int32_t ReadI32(const std::vector<uint8_t>& code, size_t& ip) {
    int32_t v = 0;
    std::memcpy(&v, &code[ip], sizeof(int32_t));
    ip += 4;
    return v;
}

TransformComponent* GetTransform(Entity* entity) {
    return entity ? entity->GetComponent<TransformComponent>() : nullptr;
}

struct SimpleColliderAabb {
    glm::vec3 min{0.0f};
    glm::vec3 max{0.0f};
};

SimpleColliderAabb ComputeSimpleColliderAabb(const Scene& scene, const Entity& entity,
                                             const ColliderComponent& collider) {
    const ColliderUtils::ColliderWorldPose pose =
        ColliderUtils::ComputeWorldPose(scene, entity, collider);
    glm::vec3 localHalf = collider.halfExtents;
    if (collider.shape == ColliderShape::Sphere) {
        localHalf = glm::vec3(collider.radius);
    } else if (collider.shape == ColliderShape::Capsule) {
        localHalf = glm::vec3(
            collider.radius,
            collider.capsuleHeight * 0.5f + collider.radius,
            collider.radius);
    }
    localHalf *= glm::abs(pose.lossyScale);
    const glm::mat3 rotation = glm::mat3_cast(pose.rotation);
    const glm::mat3 absRotation(
        glm::abs(rotation[0]),
        glm::abs(rotation[1]),
        glm::abs(rotation[2]));
    const glm::vec3 worldHalf = absRotation * localHalf;
    return {pose.center - worldHalf, pose.center + worldHalf};
}

bool AabbOverlaps(const SimpleColliderAabb& a, const SimpleColliderAabb& b) {
    return a.min.x < b.max.x && a.max.x > b.min.x &&
           a.min.y < b.max.y && a.max.y > b.min.y &&
           a.min.z < b.max.z && a.max.z > b.min.z;
}

bool IsEntityOrDescendantOf(const Scene& scene, const Entity& entity,
                            const Entity& possibleAncestor);

bool IsGroundedWithinDistance(const Scene& scene, Entity& entity, float distance) {
    const auto* collider = entity.GetComponent<ColliderComponent>();
    if (!collider || !collider->enabled || collider->isTrigger || distance < 0.0f)
        return false;
    const SimpleColliderAabb self = ComputeSimpleColliderAabb(scene, entity, *collider);
    constexpr float kSkin = 0.01f;
    for (const auto& otherPtr : scene.GetEntities()) {
        Entity* other = otherPtr.get();
        if (!other || other == &entity ||
            IsEntityOrDescendantOf(scene, *other, entity) ||
            IsEntityOrDescendantOf(scene, entity, *other))
            continue;
        const auto* otherCollider = other->GetComponent<ColliderComponent>();
        if (!otherCollider || !otherCollider->enabled || otherCollider->isTrigger)
            continue;
        const SimpleColliderAabb bounds =
            ComputeSimpleColliderAabb(scene, *other, *otherCollider);
        if (self.min.x >= bounds.max.x || self.max.x <= bounds.min.x ||
            self.min.z >= bounds.max.z || self.max.z <= bounds.min.z)
            continue;
        const float gap = self.min.y - bounds.max.y;
        if (gap >= -kSkin && gap <= distance + kSkin)
            return true;
    }
    float terrainY = 0.0f;
    if (SampleTerrainColliderHeight(scene, (self.min + self.max) * 0.5f, terrainY, &entity)) {
        const float gap = self.min.y - terrainY;
        if (gap >= -kSkin && gap <= distance + kSkin)
            return true;
    }
    return false;
}

bool IsEntityOrDescendantOf(const Scene& scene, const Entity& entity,
                            const Entity& possibleAncestor) {
    const Entity* cursor = &entity;
    for (int depth = 0; cursor && depth < 128; ++depth) {
        if (cursor == &possibleAncestor)
            return true;
        const uint32_t parentId = cursor->GetParentID();
        cursor = parentId != 0 ? scene.FindEntity(parentId) : nullptr;
    }
    return false;
}

bool SegmentExpandedAabb(const glm::vec3& from, const glm::vec3& desired,
                         const SimpleColliderAabb& bounds, float radius,
                         float& outFraction) {
    const glm::vec3 lower = bounds.min - glm::vec3(radius);
    const glm::vec3 upper = bounds.max + glm::vec3(radius);
    const glm::vec3 delta = desired - from;
    float enter = 0.0f;
    float leave = 1.0f;
    bool startsInside = true;

    for (int axis = 0; axis < 3; ++axis) {
        if (from[axis] < lower[axis] || from[axis] > upper[axis])
            startsInside = false;
        if (std::abs(delta[axis]) <= 1e-7f) {
            if (from[axis] < lower[axis] || from[axis] > upper[axis])
                return false;
            continue;
        }
        float first = (lower[axis] - from[axis]) / delta[axis];
        float second = (upper[axis] - from[axis]) / delta[axis];
        if (first > second)
            std::swap(first, second);
        enter = std::max(enter, first);
        leave = std::min(leave, second);
        if (enter > leave)
            return false;
    }
    if (startsInside || leave < 0.0f || enter > 1.0f)
        return false;
    outFraction = std::clamp(enter, 0.0f, 1.0f);
    return true;
}

glm::vec3 ConstrainFollowCamera(Scene& scene, const Entity& target,
                                const Entity& camera, const glm::vec3& pivot,
                                const glm::vec3& candidate) {
    constexpr float kCameraRadius = 1.0f / 6.0f;
    constexpr float kCollisionSkin = 1.0f / 256.0f;
    float nearest = 1.0f;
    bool blocked = false;

    for (const auto& entityPtr : scene.GetEntities()) {
        Entity* other = entityPtr.get();
        if (!other || other == &camera ||
            IsEntityOrDescendantOf(scene, *other, target))
            continue;
        auto* collider = other->GetComponent<ColliderComponent>();
        if (!collider || !collider->enabled || collider->isTrigger)
            continue;
        const SimpleColliderAabb bounds =
            ComputeSimpleColliderAabb(scene, *other, *collider);
        float fraction = 1.0f;
        if (SegmentExpandedAabb(pivot, candidate, bounds,
                                kCameraRadius + kCollisionSkin, fraction) &&
            (!blocked || fraction < nearest)) {
            nearest = fraction;
            blocked = true;
        }
    }
    return blocked ? glm::mix(pivot, candidate, nearest) : candidate;
}

void MoveEntityWithSimpleCollision(Scene& scene, Entity& entity,
                                   const glm::vec3& velocity, float deltaTime) {
    auto* movingCollider = entity.GetComponent<ColliderComponent>();
    if (!movingCollider || !movingCollider->enabled || movingCollider->isTrigger) {
        scene.SetWorldPosition(entity, scene.GetWorldPosition(entity) + velocity * deltaTime);
        return;
    }

    glm::vec3 worldPosition = scene.GetWorldPosition(entity);
    for (int axis = 0; axis < 3; ++axis) {
        const float displacement = velocity[axis] * deltaTime;
        if (std::abs(displacement) <= 1e-7f)
            continue;

        const float axisStart = worldPosition[axis];
        const SimpleColliderAabb previousAabb =
            ComputeSimpleColliderAabb(scene, entity, *movingCollider);
        worldPosition[axis] += displacement;
        scene.SetWorldPosition(entity, worldPosition);
        SimpleColliderAabb movingAabb =
            ComputeSimpleColliderAabb(scene, entity, *movingCollider);

        for (const auto& otherPtr : scene.GetEntities()) {
            Entity* other = otherPtr.get();
            if (!other || other == &entity)
                continue;
            auto* otherCollider = other->GetComponent<ColliderComponent>();
            if (!otherCollider || !otherCollider->enabled || otherCollider->isTrigger)
                continue;

            const SimpleColliderAabb otherAabb =
                ComputeSimpleColliderAabb(scene, *other, *otherCollider);
            if (axis != 1 && otherCollider->shape == ColliderShape::Mesh &&
                otherAabb.max.y - otherAabb.min.y <= 0.001f)
                continue;
            if (!AabbOverlaps(movingAabb, otherAabb))
                continue;

            if (AabbOverlaps(previousAabb, otherAabb)) {
                const float previousDepth =
                    std::min(previousAabb.max[axis], otherAabb.max[axis]) -
                    std::max(previousAabb.min[axis], otherAabb.min[axis]);
                const float currentDepth =
                    std::min(movingAabb.max[axis], otherAabb.max[axis]) -
                    std::max(movingAabb.min[axis], otherAabb.min[axis]);

                // Existing contact on another axis (most commonly the floor)
                // must not eject the character to that collider's far edge.
                if (currentDepth <= previousDepth + 1e-6f)
                    continue;

                worldPosition[axis] = axisStart;
                scene.SetWorldPosition(entity, worldPosition);
                break;
            }

            float correction = displacement > 0.0f
                ? movingAabb.max[axis] - otherAabb.min[axis]
                : otherAabb.max[axis] - movingAabb.min[axis];
            correction = std::clamp(correction, 0.0f, std::abs(displacement));
            worldPosition[axis] += displacement > 0.0f ? -correction : correction;
            scene.SetWorldPosition(entity, worldPosition);
            movingAabb = ComputeSimpleColliderAabb(scene, entity, *movingCollider);
        }
    }

    // Terrains: stand on the surface under the collider's centre.
    const SimpleColliderAabb finalAabb = ComputeSimpleColliderAabb(scene, entity, *movingCollider);
    float terrainY = 0.0f;
    if (SampleTerrainColliderHeight(scene, (finalAabb.min + finalAabb.max) * 0.5f, terrainY, &entity) &&
        finalAabb.min.y < terrainY) {
        worldPosition.y += terrainY - finalAabb.min.y;
        scene.SetWorldPosition(entity, worldPosition);
    }
}

std::string ResolveSavePath(const std::string& path) {
    namespace fs = std::filesystem;
    fs::path p = PathUtf8::FromString(path);
    if (p.is_absolute())
        return PathUtf8::ToString(p);
    const std::string root = AssetManager::Get().GetProjectRoot();
    return PathUtf8::ToString(PathUtf8::FromString(root) / "saves" / p);
}

int MapKeyName(const std::string& name) {
    static const std::unordered_map<std::string, int> kMap = {
        {"W", GLFW_KEY_W}, {"A", GLFW_KEY_A}, {"S", GLFW_KEY_S}, {"D", GLFW_KEY_D},
        {"Q", GLFW_KEY_Q}, {"E", GLFW_KEY_E}, {"R", GLFW_KEY_R}, {"F", GLFW_KEY_F},
        {"G", GLFW_KEY_G}, {"H", GLFW_KEY_H}, {"I", GLFW_KEY_I}, {"J", GLFW_KEY_J},
        {"K", GLFW_KEY_K}, {"L", GLFW_KEY_L},
        {"Space", GLFW_KEY_SPACE}, {"Jump", GLFW_KEY_SPACE},
        {"Run", GLFW_KEY_LEFT_SHIFT}, {"Aim", GLFW_KEY_RIGHT_SHIFT},
        {"StrafeLeft", GLFW_KEY_Q}, {"StrafeRight", GLFW_KEY_E},
        {"QuickTurn", GLFW_KEY_SPACE}, {"L1", GLFW_KEY_LEFT_SHIFT},
        {"LeftShift", GLFW_KEY_LEFT_SHIFT}, {"RightShift", GLFW_KEY_RIGHT_SHIFT},
        {"LeftControl", GLFW_KEY_LEFT_CONTROL}, {"RightControl", GLFW_KEY_RIGHT_CONTROL},
        {"LeftAlt", GLFW_KEY_LEFT_ALT}, {"RightAlt", GLFW_KEY_RIGHT_ALT},
        {"Up", GLFW_KEY_UP}, {"Down", GLFW_KEY_DOWN},
        {"Left", GLFW_KEY_LEFT}, {"Right", GLFW_KEY_RIGHT},
        {"Escape", GLFW_KEY_ESCAPE}, {"Enter", GLFW_KEY_ENTER},
        {"Tab", GLFW_KEY_TAB}, {"Backspace", GLFW_KEY_BACKSPACE},
        {"0", GLFW_KEY_0}, {"1", GLFW_KEY_1}, {"2", GLFW_KEY_2},
        {"3", GLFW_KEY_3}, {"4", GLFW_KEY_4}, {"5", GLFW_KEY_5},
        {"6", GLFW_KEY_6}, {"7", GLFW_KEY_7}, {"8", GLFW_KEY_8}, {"9", GLFW_KEY_9},
    };
    auto it = kMap.find(name);
    return it != kMap.end() ? it->second : -1;
}

double NumberValue(const Value& v) {
    if (v.tag == Value::Tag::Bool)
        return v.boolValue ? 1.0 : 0.0;
    if (v.tag == Value::Tag::Host && v.host.kind == HostKind::AudioSource)
        return v.host.entity ? static_cast<double>(v.host.entity->GetID()) : 0.0;
    return v.tag == Value::Tag::Number ? v.number : 0.0;
}

Entity* EntityFromHost(const Value& v, Entity* fallback) {
    if (v.tag != Value::Tag::Host)
        return fallback;
    if (v.host.entity)
        return v.host.entity;
    return fallback;
}

Entity* AudioEntityFromHost(const Value& v, Entity* fallback) {
    if (v.tag == Value::Tag::Host && v.host.kind == HostKind::AudioSource && v.host.entity)
        return v.host.entity;
    return fallback;
}

} // namespace

bool VM::IsDestroyPending(uint32_t entityId) const {
    if (m_DestroyRequests.empty()) return false;
    // Destroying a parent also cancels subsequent callbacks on its descendants.
    for (size_t depth = 0; m_Scene && entityId && depth <= m_Scene->GetEntities().size(); ++depth) {
        if (std::find(m_DestroyRequests.begin(), m_DestroyRequests.end(), entityId) != m_DestroyRequests.end())
            return true;
        const Entity* entity = m_Scene->FindEntity(entityId);
        if (!entity) break;
        entityId = entity->GetParentID();
    }
    return false;
}

std::vector<uint32_t> VM::TakeDestroyRequests() {
    return std::exchange(m_DestroyRequests, {});
}

Entity* VM::ResolveEntity(const Value& value) const {
    if (!m_Scene) return nullptr;
    if (value.tag == Value::Tag::Number && std::isfinite(value.number) && value.number > 0 &&
        value.number <= UINT32_MAX && std::floor(value.number) == value.number)
        return m_Scene->FindEntity(static_cast<uint32_t>(value.number));
    if (value.tag != Value::Tag::Host) return nullptr;
    for (const auto& entity : m_Scene->GetEntities()) {
        if (value.host.entity == entity.get()) return entity.get();
        if (value.host.kind == HostKind::Transform && value.host.transform && value.host.transform == entity->GetComponent<TransformComponent>())
            return entity.get();
    }
    if (value.host.kind == HostKind::MipsScript && m_ActiveInstances)
        for (const auto& instance : *m_ActiveInstances)
            if (&instance == value.host.script) return instance.entity;
    return nullptr;
}

void VM::SetEntityActive(Entity& entity, bool active, bool notify) {
    if (entity.IsActive() == active)
        return;
    entity.SetActive(active);
    const uint32_t id = entity.GetID();
    for (RuntimePool& pool : m_RuntimePools)
        for (size_t i = 0; i < pool.entityIds.size(); ++i)
            if (pool.entityIds[i] == id)
                pool.active[i] = active;
    for (RuntimePrefabState& prefab : m_RuntimePrefabs)
        for (size_t i = 0; i < prefab.spawned.size(); ++i)
            if (prefab.spawned[i] == id)
                prefab.active[i] = active;
    if (!notify)
        return;
    std::vector<uint32_t>& queue = active ? m_SpawnRequests : m_DespawnRequests;
    std::function<void(Entity&)> collect = [&](Entity& current) {
        queue.push_back(current.GetID());
        if (!m_Scene)
            return;
        for (uint32_t childId : current.GetChildIDs())
            if (Entity* child = m_Scene->FindEntity(childId))
                collect(*child);
    };
    collect(entity);
}

RuntimePool* VM::FindRuntimePool(const std::string& name) {
    for (RuntimePool& pool : m_RuntimePools)
        if (pool.name == name)
            return &pool;
    return nullptr;
}

RuntimePrefabState* VM::FindRuntimePrefab(const std::string& path) {
    for (RuntimePrefabState& prefab : m_RuntimePrefabs)
        if (prefab.path == path)
            return &prefab;
    return nullptr;
}

void VM::RecordRuntimePrefab(const std::string& path, uint32_t capacity,
                             uint32_t entityId) {
    if (path.empty())
        return;
    RuntimePrefabState* prefab = FindRuntimePrefab(path);
    if (!prefab) {
        m_RuntimePrefabs.push_back({path, capacity, {}});
        prefab = &m_RuntimePrefabs.back();
    }
    prefab->capacity = std::max(prefab->capacity, capacity);
    if (entityId != 0) {
        prefab->spawned.push_back(entityId);
        prefab->active.push_back(true);
    }
}

int VM::RegisterRuntimePool(const std::string& name) {
    if (name.empty())
        return 0;
    if (RuntimePool* existing = FindRuntimePool(name))
        return static_cast<int>(existing->entityIds.size());
    if (m_RuntimePools.size() >= VM_POOL_CAP)
        return 0;

    RuntimePool pool;
    pool.name = name;
    if (m_Scene) {
        for (const auto& entityPtr : m_Scene->GetEntities()) {
            Entity* entity = entityPtr.get();
            if (!entity)
                continue;
            const auto* tag = entity->GetComponent<TagComponent>();
            const std::string& entityName = tag ? tag->tag : std::string{};
            const bool matches = entityName == name ||
                (entityName.size() > name.size() &&
                 entityName.compare(0, name.size(), name) == 0 &&
                 entityName[name.size()] == '.');
            if (!matches)
                continue;
            if (pool.entityIds.size() >= VM_POOL_MEMBER_CAP)
                break;
            pool.entityIds.push_back(entity->GetID());
            pool.active.push_back(false);
            entity->SetActive(false);
        }
    }
    const int count = static_cast<int>(pool.entityIds.size());
    m_RuntimePools.push_back(std::move(pool));
    return count;
}

Value VM::Pop() {
    if (m_Stack.empty())
        return Value{};
    Value v = m_Stack.back();
    m_Stack.pop_back();
    return v;
}

void VM::Push(const Value& value) {
    m_Stack.push_back(value);
}

bool VM::IsTruthy(const Value& value) const {
    switch (value.tag) {
        case Value::Tag::Nil: return false;
        case Value::Tag::Bool: return value.boolValue;
        case Value::Tag::Number: return value.number != 0.0;
        case Value::Tag::String: return true;
        case Value::Tag::Host:
            if (value.host.kind == HostKind::Entity || value.host.kind == HostKind::Transform || value.host.kind == HostKind::MipsScript)
                return ResolveEntity(value) != nullptr;
            if (value.host.kind == HostKind::AudioSource) return value.host.entity != nullptr;
            return value.host.kind != HostKind::None;
        case Value::Tag::Array: return value.array != nullptr;
        default: return false;
    }
}

bool VM::RunMethod(ScriptInstance& instance, const std::string& methodName,
                   std::vector<std::string>& outErrors) {
    if (!instance.module) {
        outErrors.push_back("script has no compiled module");
        return false;
    }

    const CompiledMethod* method = instance.module->FindMethod(methodName);
    if (!method) {
        outErrors.push_back("method not found: " + methodName);
        return false;
    }

    return Execute(instance, *method, outErrors);
}

bool VM::Execute(ScriptInstance& instance, const CompiledMethod& method,
                  std::vector<std::string>& outErrors, CoroutineState* coroutine) {
    m_Instance = &instance;
    m_Module = instance.module.get();
    if (coroutine) {
        m_Stack = coroutine->stack;
        m_Locals = coroutine->locals;
        m_RuntimeStrings = coroutine->runtimeStrings;
    } else {
        m_Stack.clear();
        m_Locals.assign(method.localCount, Value{});
        m_RuntimeStrings.clear();
    }
    m_RuntimeStringBytes = 0;
    for (const std::string& value : m_RuntimeStrings)
        m_RuntimeStringBytes += value.size();
    m_RuntimeStringLimitExceeded = false;

    const auto& code = method.code;
    size_t ip = coroutine ? coroutine->instruction : 0;
    size_t executedInstructions = 0;
    struct InvocationCount { size_t& target;size_t& count;~InvocationCount(){target=count;} } invocationCount{m_LastInvocationInstructions,executedInstructions};

    while (ip < code.size()) {
        if ((executedInstructions & 255u) == 0) CheckPreparationCancelled();
        if (++executedInstructions > m_Limits.maxInstructionsPerInvocation) {
            outErrors.push_back("instruction budget exceeded in " + method.name);
            if (coroutine)
                coroutine->completed = true;
            return false;
        }
        if (m_Stack.size() > m_Limits.maxStackValues) {
            outErrors.push_back("VM stack limit exceeded in " + method.name);
            if (coroutine)
                coroutine->completed = true;
            return false;
        }
        if (m_RuntimeStringLimitExceeded) {
            outErrors.push_back("runtime string memory limit exceeded in " + method.name);
            if (coroutine)
                coroutine->completed = true;
            return false;
        }
        const OpCode op = static_cast<OpCode>(code[ip++]);

        switch (op) {
        case OpCode::PushConst: {
            const uint16_t idx = ReadU16(code, ip);
            Value v;
            v.tag = Value::Tag::Number;
            v.number = (idx < m_Module->numberConstants.size()) ? m_Module->numberConstants[idx] : 0.0;
            Push(v);
            break;
        }
        case OpCode::PushBool: {
            const uint8_t b = ReadU8(code, ip);
            Value v;
            v.tag = Value::Tag::Bool;
            v.boolValue = b != 0;
            Push(v);
            break;
        }
        case OpCode::PushString: {
            const uint16_t idx = ReadU16(code, ip);
            Value v;
            v.tag = Value::Tag::String;
            v.stringIndex = idx;
            Push(v);
            break;
        }
        case OpCode::PushField: {
            const uint16_t idx = ReadU16(code, ip);
            if (idx < m_Module->fields.size() && m_Module->fields[idx].typeName == "AudioSource") {
                Value v;
                if (idx < instance.runtimeFields.size() && instance.runtimeFields[idx].tag == Value::Tag::Host) v = instance.runtimeFields[idx];
                else {
                    v.tag = Value::Tag::Host; v.host.kind = HostKind::AudioSource;
                    const double id = idx < instance.fields.size() ? instance.fields[idx] : 0.0;
                    v.host.entity = m_Scene && id > 0 && id <= UINT32_MAX ? m_Scene->FindEntity(static_cast<uint32_t>(id)) : nullptr;
                }
                Push(v); break;
            }
            if (idx < m_Module->fields.size() &&
                (m_Module->fields[idx].valueKind == FieldValueKind::AudioClip ||
                 m_Module->fields[idx].valueKind == FieldValueKind::Prefab)) {
                Push(MakeRuntimeString(idx < instance.assetFields.size()
                    ? instance.assetFields[idx] : std::string{}));
                break;
            }
            if (idx < instance.runtimeFields.size()) {
                Push(instance.runtimeFields[idx]);
                break;
            }
            Value v;
            const double raw = (idx < instance.fields.size()) ? instance.fields[idx] : 0.0;
            if (idx < m_Module->fields.size() &&
                m_Module->fields[idx].valueKind == FieldValueKind::Bool) {
                v.tag = Value::Tag::Bool;
                v.boolValue = raw != 0.0;
            } else {
                v.tag = Value::Tag::Number;
                v.number = raw;
            }
            Push(v);
            break;
        }
        case OpCode::SetField: {
            const uint16_t idx = ReadU16(code, ip);
            Value val = Pop();
            if (idx < m_Module->fields.size() && m_Module->fields[idx].valueKind == FieldValueKind::EntityReference &&
                val.tag == Value::Tag::Host) {
                const Entity* entity = ResolveEntity(val);
                val = {}; val.tag = Value::Tag::Number; val.number = entity ? entity->GetID() : 0;
            }
            if (idx < m_Module->fields.size() &&
                (m_Module->fields[idx].valueKind == FieldValueKind::AudioClip ||
                 m_Module->fields[idx].valueKind == FieldValueKind::Prefab)) {
                if (idx < instance.assetFields.size() && val.tag == Value::Tag::String)
                    instance.assetFields[idx] = ResolveString(val);
            } else {
                if (idx < instance.runtimeFields.size())
                    instance.runtimeFields[idx] = val;
                if (idx >= instance.fields.size())
                    break;
                if (val.tag == Value::Tag::Bool)
                    instance.fields[idx] = val.boolValue ? 1.0 : 0.0;
                else if (val.tag == Value::Tag::Number)
                    instance.fields[idx] = val.number;
            }
            break;
        }
        case OpCode::PushLocal: {
            const uint16_t idx = ReadU16(code, ip);
            if (idx < m_Locals.size())
                Push(m_Locals[idx]);
            else
                Push(Value{});
            break;
        }
        case OpCode::SetLocal: {
            const uint16_t idx = ReadU16(code, ip);
            Value val = Pop();
            if (idx < m_Locals.size())
                m_Locals[idx] = val;
            break;
        }
        case OpCode::Pop:
            Pop();
            break;
        case OpCode::GetGlobal: {
            const uint16_t nameIdx = ReadU16(code, ip);
            const std::string& name = m_Module->nameConstants[nameIdx];
            Value v;
            if (name == "transform") {
                if (TransformComponent* t = GetTransform(instance.entity)) {
                    v.tag = Value::Tag::Host;
                    v.host.kind = HostKind::Transform;
                    v.host.transform = t;
                }
            } else if (name == "gameObject" && instance.entity) {
                v.tag = Value::Tag::Host;
                v.host.kind = HostKind::Entity;
                v.host.entity = instance.entity;
            } else if (name == "AudioSource" && instance.entity) {
                v.tag = Value::Tag::Host;
                v.host.kind = HostKind::AudioSource;
                v.host.entity = instance.entity;
            }
            Push(v);
            break;
        }
        case OpCode::GetComponent:
        case OpCode::GetComponentOn: {
            const uint16_t nameIdx = ReadU16(code, ip);
            const std::string& className = m_Module->nameConstants[nameIdx];
            Entity* receiver = op == OpCode::GetComponentOn ? ResolveEntity(Pop()) : instance.entity;
            if (!receiver) { Push(Value{}); break; }
            ScriptInstance* found = nullptr;
            if (m_ActiveInstances && receiver) {
                for (ScriptInstance& inst : *m_ActiveInstances) {
                    if (inst.entity == receiver && inst.module &&
                        inst.module->className == className) {
                        found = &inst;
                        break;
                    }
                }
            }
            Value v;
            v.tag = Value::Tag::Host;
            if (found) {
                v.host.kind = HostKind::MipsScript;
                v.host.script = found;
            } else if (className == "Animator" && receiver->GetComponent<AnimatorComponent>()) {
                v.host.kind = HostKind::Animator;
                v.host.entity = receiver;
            } else if (className == "AudioSource" && receiver->GetComponent<AudioSourceComponent>()) {
                v.host.kind = HostKind::AudioSource;
                v.host.entity = receiver;
            } else if (className == "Collider" && receiver->GetComponent<ColliderComponent>()) {
                v.host.kind = HostKind::Collider;
                v.host.entity = receiver;
            } else if (className == "Rigidbody" && receiver->GetComponent<RigidbodyComponent>()) {
                v.host.kind = HostKind::Rigidbody;
                v.host.entity = receiver;
            } else if (className == "Transform" && receiver) {
                if (TransformComponent* t = GetTransform(receiver)) {
                    v.host.kind = HostKind::Transform;
                    v.host.transform = t;
                }
            }
            Push(v);
            break;
        }
        case OpCode::GetMember: {
            const uint16_t memberIdx = ReadU16(code, ip);
            const std::string& member = m_Module->nameConstants[memberIdx];
            Value obj = Pop();
            if (obj.tag == Value::Tag::Host &&
                (obj.host.kind == HostKind::Entity || obj.host.kind == HostKind::MipsScript ||
                 obj.host.kind == HostKind::Transform || obj.host.kind == HostKind::AudioSource ||
                 obj.host.kind == HostKind::Animator || obj.host.kind == HostKind::Collider || obj.host.kind == HostKind::Rigidbody) &&
                (member == "transform" || member == "gameObject")) {
                Entity* entity = ResolveEntity(obj);
                Value v;
                if (entity) {
                    v.tag = Value::Tag::Host;
                    v.host.kind = member == "transform" ? HostKind::Transform : HostKind::Entity;
                    v.host.entity = entity;
                    v.host.transform = entity->GetComponent<TransformComponent>();
                }
                Push(v); break;
            }
            if (obj.tag == Value::Tag::Host && obj.host.kind == HostKind::MipsScript && obj.host.script) {
                const int fieldIdx = obj.host.script->module->FindFieldIndex(member);
                if (fieldIdx >= 0 && static_cast<size_t>(fieldIdx) < obj.host.script->runtimeFields.size())
                    Push(obj.host.script->runtimeFields[static_cast<size_t>(fieldIdx)]);
                else {
                    Value v; v.tag = Value::Tag::Number;
                    v.number = (fieldIdx >= 0 && static_cast<size_t>(fieldIdx) < obj.host.script->fields.size())
                        ? obj.host.script->fields[static_cast<size_t>(fieldIdx)] : 0.0;
                    Push(v);
                }
                break;
            }
            if (obj.tag == Value::Tag::Host && obj.host.kind == HostKind::Transform &&
                member == "worldPosition") {
                Value v;
                v.tag = Value::Tag::Host;
                v.host.kind = HostKind::WorldVec3;
                v.host.transform = obj.host.transform;
                v.host.worldMember = WorldVecMember::Position;
                Push(v);
                break;
            }
            if (obj.tag == Value::Tag::Host && obj.host.kind == HostKind::Transform &&
                (member == "rotation" || member == "position" ||
                 member == "localPosition" || member == "scale")) {
                Value v;
                v.tag = Value::Tag::Host;
                v.host.kind = HostKind::Vec3;
                if (obj.host.transform) {
                    glm::vec3* target = nullptr;
                    if (member == "rotation")      target = &obj.host.transform->rotation;
                    else if (member == "position" || member == "localPosition")
                        target = &obj.host.transform->position;
                    else                            target = &obj.host.transform->scale;
                    v.host.vec3.x = &target->x;
                    v.host.vec3.y = &target->y;
                    v.host.vec3.z = &target->z;
                }
                Push(v);
                break;
            }
            if (obj.tag == Value::Tag::Host && obj.host.kind == HostKind::Entity && obj.host.entity) {
                if (member == "id") {
                    Value v;
                    v.tag = Value::Tag::Number;
                    v.number = static_cast<double>(obj.host.entity->GetID());
                    Push(v);
                    break;
                }
                if (member == "name") {
                    std::string entityName = "Entity";
                    if (auto* tag = obj.host.entity->GetComponent<TagComponent>())
                        entityName = tag->tag;
                    Push(MakeRuntimeString(entityName));
                    break;
                }
            }
            if (obj.tag == Value::Tag::Host && obj.host.kind == HostKind::AudioSource &&
                obj.host.entity) {
                auto* audio = obj.host.entity->GetComponent<AudioSourceComponent>();
                if (!audio) {
                    Push(Value{});
                    break;
                }
                if (member == "clip") {
                    Push(MakeRuntimeString(audio->clipPath));
                    break;
                }
                Value v;
                if (member == "volume") {
                    v.tag = Value::Tag::Number;
                    v.number = audio->volume;
                } else if (member == "loop") {
                    v.tag = Value::Tag::Bool;
                    v.boolValue = audio->loop;
                } else if (member == "mute") {
                    v.tag = Value::Tag::Bool;
                    v.boolValue = audio->mute;
                } else if (member == "playOnAwake") {
                    v.tag = Value::Tag::Bool;
                    v.boolValue = audio->playOnAwake;
                } else if (member == "enabled") {
                    v.tag = Value::Tag::Bool;
                    v.boolValue = audio->enabled;
                } else if (member == "isPlaying") {
                    v.tag = Value::Tag::Bool;
                    v.boolValue = Engine::Get().GetAudioSystem().IsPlaying(obj.host.entity->GetID());
                }
                Push(v);
                break;
            }
            Push(Value{});
            break;
        }
        case OpCode::GetVec3Axis: {
            const uint8_t axis = ReadU8(code, ip);
            Value obj = Pop();
            if (obj.tag == Value::Tag::Host && obj.host.kind == HostKind::MipsScript && obj.host.script) {
                const int field=obj.host.script->module->FindFieldIndex(axis==0?"x":axis==1?"y":"z");
                Push(field>=0 && static_cast<size_t>(field)<obj.host.script->runtimeFields.size()
                    ? obj.host.script->runtimeFields[field] : Value{});
                break;
            }
            Value v;
            v.tag = Value::Tag::Number;
            if (obj.tag == Value::Tag::Host && obj.host.kind == HostKind::Vec3) {
                float* comp = axis == 0 ? obj.host.vec3.x : (axis == 1 ? obj.host.vec3.y : obj.host.vec3.z);
                v.number = comp ? static_cast<double>(*comp) : 0.0;
            } else if (obj.tag == Value::Tag::Host && obj.host.kind == HostKind::ValueVec3) {
                v.number = obj.host.valueVec3[axis];
            } else if (obj.tag == Value::Tag::Host && obj.host.kind == HostKind::WorldVec3 &&
                       m_Scene && obj.host.transform && obj.host.transform->entity) {
                const glm::vec3 world = m_Scene->GetWorldPosition(*obj.host.transform->entity);
                const float comp = axis == 0 ? world.x : (axis == 1 ? world.y : world.z);
                v.number = static_cast<double>(comp);
            }
            Push(v);
            break;
        }
        case OpCode::SetVec3Axis: {
            const uint8_t axis = ReadU8(code, ip);
            // Stack: [value, vec3] with vec3 on top — pop vec3 first, then value.
            Value obj = Pop();
            Value val = Pop();
            if (obj.tag == Value::Tag::Host && obj.host.kind == HostKind::Vec3 &&
                val.tag == Value::Tag::Number) {
                float* comp = axis == 0 ? obj.host.vec3.x : (axis == 1 ? obj.host.vec3.y : obj.host.vec3.z);
                if (comp)
                    *comp = static_cast<float>(val.number);
            } else if (obj.tag == Value::Tag::Host && obj.host.kind == HostKind::WorldVec3 &&
                       val.tag == Value::Tag::Number && m_Scene &&
                       obj.host.transform && obj.host.transform->entity) {
                glm::vec3 world = m_Scene->GetWorldPosition(*obj.host.transform->entity);
                if (axis == 0) world.x = static_cast<float>(val.number);
                else if (axis == 1) world.y = static_cast<float>(val.number);
                else world.z = static_cast<float>(val.number);
                m_Scene->SetWorldPosition(*obj.host.transform->entity, world);
            }
            break;
        }
        case OpCode::SetVec3FromValue: {
            Value target = Pop();
            Value src = Pop();
            double sx = 0.0, sy = 0.0, sz = 0.0;
            if (!ReadVec3(src, sx, sy, sz))
                break;
            if (target.tag == Value::Tag::Host && target.host.kind == HostKind::Vec3) {
                if (target.host.vec3.x) *target.host.vec3.x = static_cast<float>(sx);
                if (target.host.vec3.y) *target.host.vec3.y = static_cast<float>(sy);
                if (target.host.vec3.z) *target.host.vec3.z = static_cast<float>(sz);
            } else if (target.tag == Value::Tag::Host && target.host.kind == HostKind::WorldVec3 &&
                       m_Scene && target.host.transform && target.host.transform->entity) {
                m_Scene->SetWorldPosition(*target.host.transform->entity, glm::vec3(sx,sy,sz));
            }
            break;
        }
        case OpCode::Add: {
            Value b = Pop();
            Value a = Pop();
            if (a.tag == Value::Tag::String && b.tag == Value::Tag::String) {
                Push(MakeRuntimeString(ResolveString(a) + ResolveString(b)));
                break;
            }
            if (a.tag == Value::Tag::String && b.tag == Value::Tag::Number) {
                Push(MakeRuntimeString(ResolveString(a) + std::to_string(b.number)));
                break;
            }
            if (a.tag == Value::Tag::Number && b.tag == Value::Tag::String) {
                Push(MakeRuntimeString(std::to_string(a.number) + ResolveString(b)));
                break;
            }
            Value r;
            r.tag = Value::Tag::Number;
            r.number = (a.tag == Value::Tag::Number ? a.number : 0.0) +
                       (b.tag == Value::Tag::Number ? b.number : 0.0);
            Push(r);
            break;
        }
        case OpCode::Sub: {
            Value b = Pop();
            Value a = Pop();
            Value r;
            r.tag = Value::Tag::Number;
            r.number = (a.tag == Value::Tag::Number ? a.number : 0.0) -
                       (b.tag == Value::Tag::Number ? b.number : 0.0);
            Push(r);
            break;
        }
        case OpCode::Mul: {
            Value b = Pop();
            Value a = Pop();
            Value r;
            r.tag = Value::Tag::Number;
            r.number = (a.tag == Value::Tag::Number ? a.number : 0.0) *
                       (b.tag == Value::Tag::Number ? b.number : 0.0);
            Push(r);
            break;
        }
        case OpCode::Div: {
            Value b = Pop();
            Value a = Pop();
            Value r;
            r.tag = Value::Tag::Number;
            const double denom = (b.tag == Value::Tag::Number ? b.number : 1.0);
            r.number = (denom != 0.0) ? (a.tag == Value::Tag::Number ? a.number : 0.0) / denom : 0.0;
            Push(r);
            break;
        }
        case OpCode::Mod: {
            Value b = Pop();
            Value a = Pop();
            Value r;
            r.tag = Value::Tag::Number;
            const double denom = (b.tag == Value::Tag::Number ? b.number : 1.0);
            const double numer = (a.tag == Value::Tag::Number ? a.number : 0.0);
            r.number = (denom != 0.0) ? std::fmod(numer, denom) : 0.0;
            Push(r);
            break;
        }
        case OpCode::Neg: {
            Value a = Pop();
            Value r;
            r.tag = Value::Tag::Number;
            r.number = -(a.tag == Value::Tag::Number ? a.number : 0.0);
            Push(r);
            break;
        }
        case OpCode::Not: {
            Value a = Pop();
            Value r;
            r.tag = Value::Tag::Number;
            r.number = IsTruthy(a) ? 0.0 : 1.0;
            Push(r);
            break;
        }
        case OpCode::Eq: case OpCode::Ne: case OpCode::Lt: case OpCode::Gt: case OpCode::Le: case OpCode::Ge: {
            Value b = Pop();
            Value a = Pop();
            const double av = NumberValue(a);
            const double bv = NumberValue(b);
            bool result = false;
            switch (op) {
                case OpCode::Eq: result = av == bv; break;
                case OpCode::Ne: result = av != bv; break;
                case OpCode::Lt: result = av < bv; break;
                case OpCode::Gt: result = av > bv; break;
                case OpCode::Le: result = av <= bv; break;
                case OpCode::Ge: result = av >= bv; break;
                default: break;
            }
            if (op == OpCode::Eq || op == OpCode::Ne) {
                const auto reference = [](const Value& value) {
                    return value.tag == Value::Tag::Host && (value.host.kind == HostKind::Entity ||
                        value.host.kind == HostKind::Transform || value.host.kind == HostKind::MipsScript ||
                        value.host.kind == HostKind::AudioSource || value.host.kind == HostKind::Animator ||
                        value.host.kind == HostKind::Collider || value.host.kind == HostKind::Rigidbody);
                };
                if (reference(a) || reference(b)) {
                    result = ResolveEntity(a) == ResolveEntity(b);
                    if (op == OpCode::Ne) result = !result;
                } else if (a.tag == Value::Tag::String && b.tag == Value::Tag::String) {
                    result = ResolveString(a) == ResolveString(b);
                    if (op == OpCode::Ne) result = !result;
                } else if (a.tag == Value::Tag::String || b.tag == Value::Tag::String) {
                    // Asset references (AudioClip/Prefab fields) are paths and
                    // `null` compiles to 0: a reference equals null only while
                    // unassigned. Numeric coercion made every path equal null.
                    const bool stringIsA = a.tag == Value::Tag::String;
                    result = ResolveString(stringIsA ? a : b).empty() &&
                             !IsTruthy(stringIsA ? b : a);
                    if (op == OpCode::Ne) result = !result;
                }
            }
            Value r;
            r.tag = Value::Tag::Number;
            r.number = result ? 1.0 : 0.0;
            Push(r);
            break;
        }
        case OpCode::And: {
            Value b = Pop();
            Value a = Pop();
            Value r;
            r.tag = Value::Tag::Number;
            r.number = (IsTruthy(a) && IsTruthy(b)) ? 1.0 : 0.0;
            Push(r);
            break;
        }
        case OpCode::Or: {
            Value b = Pop();
            Value a = Pop();
            Value r;
            r.tag = Value::Tag::Number;
            r.number = (IsTruthy(a) || IsTruthy(b)) ? 1.0 : 0.0;
            Push(r);
            break;
        }
        case OpCode::CallHost: {
            const uint16_t hostId = ReadU16(code, ip);
            const uint8_t argc = ReadU8(code, ip);
            const HostFunc func = static_cast<HostFunc>(hostId);

            std::vector<Value> args(argc);
            for (int i = static_cast<int>(argc) - 1; i >= 0; --i)
                args[static_cast<size_t>(i)] = Pop();

            auto pushNumber = [&](double n) {
                Value r; r.tag = Value::Tag::Number; r.number = n; Push(r);
            };
            auto activeCameraPlanarAxes = [&]() {
                glm::vec3 right{ 1.0f, 0.0f, 0.0f };
                glm::vec3 forward{ 0.0f, 0.0f, -1.0f };
                Entity* cameraEntity = nullptr;
                if (m_Scene) {
                    const uint32_t activeId = m_Scene->GetActiveCameraEntityId();
                    cameraEntity = activeId != 0 ? m_Scene->FindEntity(activeId) : nullptr;
                    if (!cameraEntity)
                        cameraEntity = m_Scene->GetPrimaryCameraEntity();
                }
                if (cameraEntity) {
                    if (auto* cameraComp = cameraEntity->GetComponent<CameraComponent>()) {
                        right = cameraComp->camera.GetRight();
                        forward = cameraComp->camera.GetForward();
                    }
                }

                right.y = 0.0f;
                forward.y = 0.0f;
                if (glm::dot(right, right) > 1e-8f)
                    right = glm::normalize(right);
                else
                    right = { 1.0f, 0.0f, 0.0f };
                if (glm::dot(forward, forward) > 1e-8f)
                    forward = glm::normalize(forward);
                else
                    forward = { 0.0f, 0.0f, -1.0f };
                return std::pair<glm::vec3, glm::vec3>{ right, forward };
            };

            switch (func) {
            case HostFunc::Log_Info: {
                std::string message;
                for (uint8_t i = 0; i < argc; ++i) {
                    const Value& arg = args[i];
                    if (arg.tag == Value::Tag::String)
                        message += ResolveString(arg);
                    else if (arg.tag == Value::Tag::Number)
                        message += std::to_string(arg.number);
                    else if (arg.tag == Value::Tag::Host && arg.host.kind == HostKind::Entity &&
                             arg.host.entity) {
                        if (auto* tag = arg.host.entity->GetComponent<TagComponent>())
                            message += tag->tag;
                        else
                            message += "Entity";
                    }
                }
                if (!message.empty())
                    MIPSYNC_CONSOLE_INFO("{}", message);
                break;
            }
            case HostFunc::Time_DeltaTime:
                pushNumber(static_cast<double>(m_DeltaTime));
                break;
            case HostFunc::Input_GetButton:
            case HostFunc::Input_GetButtonDown:
            case HostFunc::Input_GetButtonUp: {
                bool pressed = false;
                if (argc >= 1 && args[0].tag == Value::Tag::String) {
                    const auto name = ResolveString(args[0]);
                    pressed = func == HostFunc::Input_GetButtonDown ? Input::GetPS1ButtonDown(name) :
                        func == HostFunc::Input_GetButtonUp ? Input::GetPS1ButtonUp(name) : Input::GetPS1Button(name);
                }
                pushNumber(pressed ? 1.0 : 0.0); break;
            }
            case HostFunc::Input_GetKey:
            case HostFunc::Input_GetKeyDown:
            case HostFunc::Input_GetKeyUp: {
                bool pressed = false;
                if (argc >= 1 && args[0].tag == Value::Tag::String) {
                    const auto name = ResolveString(args[0]);
                    if (Input::IsPS1Button(name)) {
                        pressed = func == HostFunc::Input_GetKeyDown ? Input::GetPS1ButtonDown(name) :
                            func == HostFunc::Input_GetKeyUp ? Input::GetPS1ButtonUp(name) : Input::GetPS1Button(name);
                        pushNumber(pressed ? 1.0 : 0.0); break;
                    }
                    const int code = MapKeyName(name);
                    if (code >= 0) {
                        if (func == HostFunc::Input_GetKeyDown)
                            pressed = Input::IsKeyDown(code);
                        else if (func == HostFunc::Input_GetKeyUp)
                            pressed = Input::IsKeyReleased(code);
                        else
                            pressed = Input::IsKeyPressed(code);
                    }
                }
                pushNumber(pressed ? 1.0 : 0.0);
                break;
            }
            case HostFunc::Input_GetAxis: {
                double axis = 0.0;
                if (argc >= 1 && args[0].tag == Value::Tag::String) {
                    const std::string name = ResolveString(args[0]);
                    axis = Input::GetPS1Axis(name);
                }
                pushNumber(axis);
                break;
            }
            case HostFunc::Input_MouseDeltaX:
                pushNumber(static_cast<double>(Input::GetMouseDelta().x));
                break;
            case HostFunc::Input_MouseDeltaY:
                // Screen Y grows downward; negate so mouse-up = positive (look up).
                pushNumber(static_cast<double>(-Input::GetMouseDelta().y));
                break;
            case HostFunc::Input_SetCursorLocked:
                if (argc >= 1)
                    Input::SetCursorLocked(NumberValue(args[0]) != 0.0);
                break;
            case HostFunc::Input_GetCursorLocked:
                pushNumber(Input::IsCursorLocked() ? 1.0 : 0.0);
                break;
            case HostFunc::Mathf_Sin:
                pushNumber(std::sin(argc >= 1 ? NumberValue(args[0]) : 0.0));
                break;
            case HostFunc::Mathf_Cos:
                pushNumber(std::cos(argc >= 1 ? NumberValue(args[0]) : 0.0));
                break;
            case HostFunc::Mathf_Sqrt: {
                const double v = argc >= 1 ? NumberValue(args[0]) : 0.0;
                pushNumber(v >= 0.0 ? std::sqrt(v) : 0.0);
                break;
            }
            case HostFunc::Mathf_Abs:
                pushNumber(std::fabs(argc >= 1 ? NumberValue(args[0]) : 0.0));
                break;
            case HostFunc::Mathf_Clamp: {
                const double v  = argc >= 1 ? NumberValue(args[0]) : 0.0;
                const double lo = argc >= 2 ? NumberValue(args[1]) : 0.0;
                const double hi = argc >= 3 ? NumberValue(args[2]) : 0.0;
                pushNumber(std::clamp(v, lo, hi));
                break;
            }
            case HostFunc::Mathf_Atan2: {
                const double y = argc >= 1 ? NumberValue(args[0]) : 0.0;
                const double x = argc >= 2 ? NumberValue(args[1]) : 0.0;
                pushNumber(std::atan2(y, x));
                break;
            }
            case HostFunc::Mathf_Min:
                pushNumber(std::min(argc >= 1 ? NumberValue(args[0]) : 0.0,
                                    argc >= 2 ? NumberValue(args[1]) : 0.0));
                break;
            case HostFunc::Mathf_Max:
                pushNumber(std::max(argc >= 1 ? NumberValue(args[0]) : 0.0,
                                    argc >= 2 ? NumberValue(args[1]) : 0.0));
                break;
            case HostFunc::Mathf_Lerp: {
                const double a = argc >= 1 ? NumberValue(args[0]) : 0.0;
                const double b = argc >= 2 ? NumberValue(args[1]) : 0.0;
                const double t = std::clamp(argc >= 3 ? NumberValue(args[2]) : 0.0, 0.0, 1.0);
                pushNumber(a + (b - a) * t);
                break;
            }
            case HostFunc::Mathf_Floor:
                pushNumber(std::floor(argc >= 1 ? NumberValue(args[0]) : 0.0));
                break;
            case HostFunc::Mathf_Ceil:
                pushNumber(std::ceil(argc >= 1 ? NumberValue(args[0]) : 0.0));
                break;
            case HostFunc::Mathf_Round:
                pushNumber(std::round(argc >= 1 ? NumberValue(args[0]) : 0.0));
                break;
            case HostFunc::Mathf_Sign: {
                const double value = argc >= 1 ? NumberValue(args[0]) : 0.0;
                pushNumber(value < 0.0 ? -1.0 : (value > 0.0 ? 1.0 : 0.0));
                break;
            }
            case HostFunc::Entity_FromId:
            case HostFunc::Scene_Find: {
                Entity* entity = nullptr;
                if (argc == 1 && m_Scene) {
                    if (func == HostFunc::Entity_FromId) entity = ResolveEntity(args[0]);
                    else if (args[0].tag == Value::Tag::String)
                        for (const auto& candidate : m_Scene->GetEntities()) {
                            const auto* tag = candidate->GetComponent<TagComponent>();
                            if (tag && tag->tag == ResolveString(args[0])) { entity = candidate.get(); break; }
                        }
                }
                Value value;
                if (entity && !IsDestroyPending(entity->GetID())) {
                    value.tag = Value::Tag::Host; value.host.kind = HostKind::Entity; value.host.entity = entity;
                }
                Push(value); break;
            }
            case HostFunc::Vector3_Distance: {
                double ax=0,ay=0,az=0,bx=0,by=0,bz=0;
                if (argc != 2 || !ReadVec3(args[0],ax,ay,az) || !ReadVec3(args[1],bx,by,bz)) {
                    outErrors.push_back("Vector3.Distance requires two valid vectors"); Push(Value{}); break;
                }
                pushNumber(std::hypot(ax-bx, ay-by, az-bz)); break;
            }
            case HostFunc::Vector3_Create: {
                const double x = argc >= 1 ? NumberValue(args[0]) : 0.0;
                const double y = argc >= 2 ? NumberValue(args[1]) : 0.0;
                const double z = argc >= 3 ? NumberValue(args[2]) : 0.0;
                Push(MakeValueVec3(x, y, z));
                break;
            }
            case HostFunc::Vector3_Add:
            case HostFunc::Vector3_Sub:
            case HostFunc::Vector3_Scale: {
                double ax = 0, ay = 0, az = 0, bx = 0, by = 0, bz = 0;
                ReadVec3(argc >= 1 ? args[0] : Value{}, ax, ay, az);
                if (func == HostFunc::Vector3_Scale) {
                    const double s = argc >= 2 ? NumberValue(args[1]) : 1.0;
                    Push(MakeValueVec3(ax * s, ay * s, az * s));
                } else {
                    ReadVec3(argc >= 2 ? args[1] : Value{}, bx, by, bz);
                    if (func == HostFunc::Vector3_Add)
                        Push(MakeValueVec3(ax + bx, ay + by, az + bz));
                    else
                        Push(MakeValueVec3(ax - bx, ay - by, az - bz));
                }
                break;
            }
            case HostFunc::Vector3_Length: {
                double x = 0, y = 0, z = 0;
                ReadVec3(argc >= 1 ? args[0] : Value{}, x, y, z);
                pushNumber(std::sqrt(x * x + y * y + z * z));
                break;
            }
            case HostFunc::Vector3_Normalize: {
                double x = 0, y = 0, z = 0;
                ReadVec3(argc >= 1 ? args[0] : Value{}, x, y, z);
                const double len = std::sqrt(x * x + y * y + z * z);
                if (len > 1e-8)
                    Push(MakeValueVec3(x / len, y / len, z / len));
                else
                    Push(MakeValueVec3(0.0, 0.0, 0.0));
                break;
            }
            case HostFunc::Vector3_Up:
                Push(MakeValueVec3(0.0, 1.0, 0.0));
                break;
            case HostFunc::Vector3_Forward:
                Push(MakeValueVec3(0.0, 0.0, -1.0));
                break;
            case HostFunc::Vector3_Right:
                Push(MakeValueVec3(1.0, 0.0, 0.0));
                break;
            case HostFunc::Camera_RightX: {
                const auto axes = activeCameraPlanarAxes();
                pushNumber(static_cast<double>(axes.first.x));
                break;
            }
            case HostFunc::Camera_RightZ: {
                const auto axes = activeCameraPlanarAxes();
                pushNumber(static_cast<double>(axes.first.z));
                break;
            }
            case HostFunc::Camera_ForwardX: {
                const auto axes = activeCameraPlanarAxes();
                pushNumber(static_cast<double>(axes.second.x));
                break;
            }
            case HostFunc::Camera_ForwardZ: {
                const auto axes = activeCameraPlanarAxes();
                pushNumber(static_cast<double>(axes.second.z));
                break;
            }
            case HostFunc::Camera_Yaw: {
                const auto axes = activeCameraPlanarAxes();
                const glm::vec3 forward = axes.second;
                pushNumber(static_cast<double>(
                    glm::degrees(std::atan2(-forward.x, -forward.z))));
                break;
            }
            case HostFunc::Camera_RotatePitch: {
                if (argc < 4 || !m_Scene || !m_Instance) { pushNumber(0); break; }
                const double id = NumberValue(args[0]);
                Entity* target = id == 0 ? m_Instance->entity :
                    std::isfinite(id) && id > 0 && id <= UINT32_MAX ?
                    m_Scene->FindEntity(static_cast<uint32_t>(id)) : nullptr;
                auto* transform = GetTransform(target);
                auto* camera = target ? target->GetComponent<CameraComponent>() : nullptr;
                if (!transform || !camera) { pushNumber(0); break; }
                const float minimum = static_cast<float>(NumberValue(args[2]));
                const float maximum = static_cast<float>(NumberValue(args[3]));
                transform->rotation.x = std::clamp(transform->rotation.x +
                    static_cast<float>(NumberValue(args[1])), std::min(minimum, maximum), std::max(minimum, maximum));
                const glm::mat4 world = m_Scene->GetWorldMatrix(*target);
                camera->camera.SyncFromWorldMatrix(glm::vec3(world[3]), world);
                pushNumber(transform->rotation.x);
                break;
            }
            case HostFunc::Camera_Follow: {
                // Camera.Follow(cameraEntityId, controllerYaw, distance,
                //               height, lookHeight, sharpness[, pitchOffset])
                if (argc < 6 || !m_Scene || !m_Instance || !m_Instance->entity) {
                    pushNumber(0.0);
                    break;
                }

                const uint32_t cameraId = static_cast<uint32_t>(
                    std::max(0.0, std::round(NumberValue(args[0]))));
                Entity* cameraEntity = cameraId != 0 ? m_Scene->FindEntity(cameraId) : nullptr;
                auto* cameraTransform = GetTransform(cameraEntity);
                auto* cameraComponent = cameraEntity
                    ? cameraEntity->GetComponent<CameraComponent>() : nullptr;
                auto* targetTransform = GetTransform(m_Instance->entity);
                if (!cameraTransform || !cameraComponent || !targetTransform) {
                    pushNumber(0.0);
                    break;
                }

                const float yaw = static_cast<float>(NumberValue(args[1]));
                const float distance = std::max(0.0f, static_cast<float>(NumberValue(args[2])));
                const float height = static_cast<float>(NumberValue(args[3]));
                const float lookHeight = static_cast<float>(NumberValue(args[4]));
                const float sharpness = std::max(0.0f, static_cast<float>(NumberValue(args[5])));
                const float pitch = argc >= 7
                    ? static_cast<float>(NumberValue(args[6])) : 0.0f;
                const float yawRadians = glm::radians(yaw);
                const float pitchRadians = glm::radians(pitch);
                const float horizontalDistance = std::cos(pitchRadians) * distance;

                const glm::vec3 targetPosition = targetTransform->position;
                const glm::vec3 desiredPosition(
                    targetPosition.x + std::sin(yawRadians) * horizontalDistance,
                    targetPosition.y + height - std::sin(pitchRadians) * distance,
                    targetPosition.z + std::cos(yawRadians) * horizontalDistance);
                const float blend = sharpness <= 0.0f
                    ? 1.0f : std::clamp(sharpness * m_DeltaTime, 0.0f, 1.0f);
                const glm::vec3 lookTarget = targetPosition + glm::vec3(0.0f, lookHeight, 0.0f);
                const glm::vec3 followPosition = glm::mix(
                    cameraTransform->position, desiredPosition, blend);
                cameraTransform->position = m_PhysicsWorld && m_PhysicsWorld->IsActive()
                    ? m_PhysicsWorld->CameraSweep(*m_Scene, *m_Instance->entity, *cameraEntity,
                                                  lookTarget, followPosition, 1.0f / 6.0f)
                    : ConstrainFollowCamera(*m_Scene, *m_Instance->entity, *cameraEntity,
                                            lookTarget, followPosition);

                const glm::vec3 direction = lookTarget - cameraTransform->position;
                const float horizontal = std::sqrt(direction.x * direction.x +
                                                   direction.z * direction.z);
                if (horizontal > 1e-5f || std::abs(direction.y) > 1e-5f) {
                    cameraTransform->rotation.x = glm::degrees(
                        std::atan2(direction.y, horizontal));
                    cameraTransform->rotation.y = glm::degrees(
                        std::atan2(-direction.x, -direction.z));
                    cameraTransform->rotation.z = 0.0f;
                }
                cameraComponent->camera.SyncFromTransform(
                    cameraTransform->position, cameraTransform->rotation);
                pushNumber(1.0);
                break;
            }
            case HostFunc::Physics_IsGrounded: {
                double grounded = 0.0;
                if (m_Scene && m_Instance && m_Instance->entity && m_PhysicsWorld && m_PhysicsWorld->IsActive())
                    grounded = m_PhysicsWorld->IsGrounded(*m_Scene, *m_Instance->entity) ? 1.0 : 0.0;
                pushNumber(grounded);
                break;
            }
            case HostFunc::Physics_IsGroundedWithin: {
                const float distance = argc >= 1
                    ? std::max(0.0f, static_cast<float>(NumberValue(args[0]))) : 0.0f;
                bool grounded = false;
                if (m_Scene && m_Instance && m_Instance->entity) {
                    if (m_PhysicsWorld && m_PhysicsWorld->IsActive())
                        grounded = m_PhysicsWorld->IsGroundedWithin(*m_Scene, *m_Instance->entity, distance);
                    else
                        grounded = IsGroundedWithinDistance(*m_Scene, *m_Instance->entity, distance);
                }
                pushNumber(grounded ? 1.0 : 0.0);
                break;
            }
            case HostFunc::Physics_UseCharacterController: {
                if (m_Instance && m_Instance->entity) {
                    const bool hadCollider = m_Instance->entity->GetComponent<ColliderComponent>() != nullptr;
                    ColliderUtils::EnsureFirstPersonPhysics(*m_Instance->entity);
                    if (!hadCollider && m_Scene && m_PhysicsWorld && m_PhysicsWorld->IsActive())
                        m_PhysicsWorld->RefreshBodies(*m_Scene);
                }
                pushNumber(0.0);
                break;
            }
            case HostFunc::Physics_UseKinematicController: {
                if (m_Instance && m_Instance->entity) {
                    auto* rigidbody =
                        m_Instance->entity->GetComponent<RigidbodyComponent>();
                    if (!rigidbody)
                        rigidbody = &m_Instance->entity->AddComponent<RigidbodyComponent>();
                    rigidbody->characterController = false;
                    rigidbody->bodyType = RigidbodyType::Kinematic;
                    rigidbody->useGravity = false;
                }
                pushNumber(0.0);
                break;
            }
            case HostFunc::Physics_MoveKinematic: {
                if (m_Scene && m_Instance && m_Instance->entity && argc >= 3) {
                    const glm::vec3 velocity{
                        static_cast<float>(NumberValue(args[0])),
                        static_cast<float>(NumberValue(args[1])),
                        static_cast<float>(NumberValue(args[2])),
                    };
                    if (!m_PhysicsWorld || !m_PhysicsWorld->MoveKinematic(
                            *m_Scene, *m_Instance->entity, velocity, m_DeltaTime)) {
                        const glm::vec3 worldPosition =
                            m_Scene->GetWorldPosition(*m_Instance->entity);
                        m_Scene->SetWorldPosition(
                            *m_Instance->entity, worldPosition + velocity * m_DeltaTime);
                    }
                }
                pushNumber(0.0);
                break;
            }
            case HostFunc::Physics_Move: {
                // (vx, vy, vz) — linear velocity in m/s, moved now by the PS1 physics.
                double vx = 0, vy = 0, vz = 0;
                if (argc >= 1) vx = NumberValue(args[0]);
                if (argc >= 2) vy = NumberValue(args[1]);
                if (argc >= 3) vz = NumberValue(args[2]);
                if (m_Instance && m_Instance->entity) {
                    const glm::vec3 velocity(
                        static_cast<float>(vx),
                        static_cast<float>(vy),
                        static_cast<float>(vz));
                    const bool moved = m_Scene && m_PhysicsWorld &&
                        m_PhysicsWorld->Move(*m_Scene, *m_Instance->entity, velocity, m_DeltaTime);
                    if (!moved && m_Scene) {
                        MoveEntityWithSimpleCollision(
                            *m_Scene, *m_Instance->entity, velocity, m_DeltaTime);
                    }
                }
                pushNumber(0.0);
                break;
            }
            case HostFunc::Physics_Raycast: {
                double ox = 0, oy = 0, oz = 0, dx = 0, dy = 0, dz = -1.0, maxDist = 1000.0;
                if (argc >= 1) ox = NumberValue(args[0]);
                if (argc >= 2) oy = NumberValue(args[1]);
                if (argc >= 3) oz = NumberValue(args[2]);
                if (argc >= 4) dx = NumberValue(args[3]);
                if (argc >= 5) dy = NumberValue(args[4]);
                if (argc >= 6) dz = NumberValue(args[5]);
                if (argc >= 7) maxDist = NumberValue(args[6]);
                double hitId = 0.0;
                if (m_Scene && m_PhysicsWorld && m_PhysicsWorld->IsActive()) {
                    hitId = static_cast<double>(m_PhysicsWorld->Raycast(
                        *m_Scene,
                        glm::vec3(static_cast<float>(ox), static_cast<float>(oy), static_cast<float>(oz)),
                        glm::vec3(static_cast<float>(dx), static_cast<float>(dy), static_cast<float>(dz)),
                        static_cast<float>(maxDist)));
                } else if (m_Scene) {
                    const RaycastHit hit = RaycastWorld(
                        *m_Scene,
                        glm::vec3(static_cast<float>(ox), static_cast<float>(oy), static_cast<float>(oz)),
                        glm::vec3(static_cast<float>(dx), static_cast<float>(dy), static_cast<float>(dz)),
                        static_cast<float>(maxDist));
                    if (hit.hit && hit.entity)
                        hitId = static_cast<double>(hit.entity->GetID());
                }
                pushNumber(hitId);
                break;
            }
            case HostFunc::Entity_Destroy: {
                uint32_t id = 0;
                if (m_Scene && argc == 1) {
                    const auto& value = args[0];
                    if (value.tag == Value::Tag::Host && value.host.kind == HostKind::Entity) {
                        // Compare identity before dereferencing a potentially stale host reference.
                        for (const auto& entity : m_Scene->GetEntities())
                            if (entity.get() == value.host.entity) { id = entity->GetID(); break; }
                    } else if (value.tag == Value::Tag::Number && std::isfinite(value.number) &&
                               value.number > 0 && value.number <= UINT32_MAX &&
                               std::floor(value.number) == value.number) {
                        id = static_cast<uint32_t>(value.number);
                    }
                    if (m_Scene->FindEntity(id) && !IsDestroyPending(id))
                        m_DestroyRequests.push_back(id);
                }
                Push(Value{});
                break;
            }
            case HostFunc::Entity_SetActive: {
                Entity* entity = argc >= 1 ? ResolveEntity(args[0]) : nullptr;
                const bool makeActive = argc >= 2 ? NumberValue(args[1]) != 0.0 : false;
                if (entity)
                    SetEntityActive(*entity, makeActive, true);
                pushNumber(entity ? 1.0 : 0.0);
                break;
            }
            case HostFunc::Entity_IsActive: {
                Entity* entity = argc >= 1 ? ResolveEntity(args[0]) : nullptr;
                pushNumber(entity && entity->IsActive() ? 1.0 : 0.0);
                break;
            }
            case HostFunc::Pool_Register: {
                const std::string name = argc >= 1 && args[0].tag == Value::Tag::String
                    ? ResolveString(args[0]) : std::string{};
                pushNumber(static_cast<double>(RegisterRuntimePool(name)));
                break;
            }
            case HostFunc::Pool_Acquire: {
                const std::string name = argc >= 1 && args[0].tag == Value::Tag::String
                    ? ResolveString(args[0]) : std::string{};
                RuntimePool* pool = FindRuntimePool(name);
                if (!pool && !name.empty()) {
                    RegisterRuntimePool(name);
                    pool = FindRuntimePool(name);
                }
                Value result;
                if (pool && m_Scene) {
                    for (size_t i = 0; i < pool->entityIds.size(); ++i) {
                        if (pool->active[i])
                            continue;
                        Entity* entity = m_Scene->FindEntity(pool->entityIds[i]);
                        if (!entity)
                            continue;
                        SetEntityActive(*entity, true, true);
                        pool->active[i] = true;
                        result.tag = Value::Tag::Host;
                        result.host.kind = HostKind::Entity;
                        result.host.entity = entity;
                        break;
                    }
                }
                Push(result);
                break;
            }
            case HostFunc::Pool_Release: {
                Entity* entity = argc >= 1 ? ResolveEntity(args[0]) : nullptr;
                if (entity)
                    SetEntityActive(*entity, false, true);
                pushNumber(entity ? 1.0 : 0.0);
                break;
            }
            case HostFunc::Pool_Count: {
                const std::string name = argc >= 1 && args[0].tag == Value::Tag::String
                    ? ResolveString(args[0]) : std::string{};
                const RuntimePool* pool = FindRuntimePool(name);
                pushNumber(pool ? static_cast<double>(pool->entityIds.size()) : 0.0);
                break;
            }
            case HostFunc::Scene_Prewarm: {
                const std::string path = argc >= 1 && args[0].tag == Value::Tag::String
                    ? ResolveString(args[0]) : std::string{};
                const uint32_t capacity = argc >= 2
                    ? static_cast<uint32_t>(std::max(0.0, NumberValue(args[1]))) : 0u;
                if (path.empty())
                    outErrors.push_back("Scene.Prewarm: prefab is unset.");
                RecordRuntimePrefab(path, capacity, 0);
                pushNumber(argc >= 2 ? NumberValue(args[1]) : 0.0);
                break;
            }
            case HostFunc::Scene_Spawn: {
                const std::string path = argc >= 1 && args[0].tag == Value::Tag::String
                    ? ResolveString(args[0]) : std::string{};
                Entity* entity = nullptr;
                if (path.empty())
                    outErrors.push_back("Scene.Spawn: prefab is unset.");
                else if (m_Scene) {
                    std::string error;
                    entity = SceneIO::InstantiateFromFile(
                        *m_Scene, AssetManager::Get().ToAbsolute(path), error);
                    if (!entity) {
                        outErrors.push_back("Scene.Spawn failed: " + error);
                    } else {
                        const glm::vec3 position(
                            argc >= 2 ? static_cast<float>(NumberValue(args[1])) : 0.0f,
                            argc >= 3 ? static_cast<float>(NumberValue(args[2])) : 0.0f,
                            argc >= 4 ? static_cast<float>(NumberValue(args[3])) : 0.0f);
                        m_Scene->SetWorldPosition(*entity, position);
                        std::function<void(Entity&)> enqueue = [&](Entity& e) {
                            m_SpawnRequests.push_back(e.GetID());
                            for (uint32_t childId : e.GetChildIDs())
                                if (Entity* child = m_Scene->FindEntity(childId))
                                    enqueue(*child);
                        };
                        enqueue(*entity);
                        RecordRuntimePrefab(path, 0, entity->GetID());
                    }
                }
                Value result;
                if (entity) {
                    result.tag = Value::Tag::Host;
                    result.host.kind = HostKind::Entity;
                    result.host.entity = entity;
                }
                Push(result);
                break;
            }
            case HostFunc::Entity_GetId:
                if (argc >= 1 && args[0].tag == Value::Tag::Host &&
                    args[0].host.kind == HostKind::Entity && args[0].host.entity)
                    pushNumber(static_cast<double>(args[0].host.entity->GetID()));
                else
                    pushNumber(0.0);
                break;
            case HostFunc::Entity_GetName:
                if (argc >= 1 && args[0].tag == Value::Tag::Host &&
                    args[0].host.kind == HostKind::Entity && args[0].host.entity) {
                    std::string entityName = "Entity";
                    if (auto* tag = args[0].host.entity->GetComponent<TagComponent>())
                        entityName = tag->tag;
                    Push(MakeRuntimeString(entityName));
                }
                break;
            case HostFunc::Animator_GetNormalizedTime: {
                Entity* entity = m_Instance ? m_Instance->entity : nullptr;
                const bool target = argc >= 1 && args[0].tag == Value::Tag::Host;
                if (target) entity = EntityFromHost(args[0], nullptr);
                const size_t nameIndex = target ? 1 : 0;
                const std::string name = argc > nameIndex ? ResolveString(args[nameIndex]) : std::string{};
                const auto* animator = entity ? entity->GetComponent<AnimatorComponent>() : nullptr;
                pushNumber(animator ? GetAnimatorNormalizedTime(*animator, name) : -1.0);
                break;
            }
            case HostFunc::Animator_SetFloat:
            case HostFunc::Animator_SetBool:
            case HostFunc::Animator_SetInt:
            case HostFunc::Animator_SetTrigger:
            case HostFunc::Animator_SetTriggerHeld:
            case HostFunc::Animator_ReleaseTrigger: {
                if (!m_Instance)
                    break;
                Entity* entity = m_Instance->entity;
                const bool triggerCall = func == HostFunc::Animator_SetTrigger ||
                    func == HostFunc::Animator_SetTriggerHeld ||
                    func == HostFunc::Animator_ReleaseTrigger;
                const bool hasTarget = triggerCall ? argc >= 2 : argc >= 3;
                if (hasTarget)
                    entity = EntityFromHost(args[0], entity);
                const size_t nameIdx = hasTarget ? 1 : 0;
                const size_t valueIdx = hasTarget ? 2 : 1;
                if (!entity || nameIdx >= args.size() || args[nameIdx].tag != Value::Tag::String)
                    break;
                auto* animator = entity->GetComponent<AnimatorComponent>();
                if (!animator)
                    break;
                const std::string paramName = ResolveString(args[nameIdx]);
                switch (func) {
                case HostFunc::Animator_SetFloat:
                    if (valueIdx < args.size())
                        animator->parameters.floats[paramName] =
                            static_cast<float>(NumberValue(args[valueIdx]));
                    break;
                case HostFunc::Animator_SetBool:
                    if (valueIdx < args.size())
                        animator->parameters.bools[paramName] =
                            NumberValue(args[valueIdx]) != 0.0;
                    break;
                case HostFunc::Animator_SetInt:
                    if (valueIdx < args.size())
                        animator->parameters.ints[paramName] =
                            static_cast<int>(NumberValue(args[valueIdx]));
                    break;
                case HostFunc::Animator_SetTrigger:
                    animator->parameters.triggers[paramName] = true;
                    animator->heldTriggers.erase(paramName);
                    break;
                case HostFunc::Animator_SetTriggerHeld:
                    animator->parameters.triggers[paramName] = true;
                    animator->heldTriggers.insert(paramName);
                    break;
                case HostFunc::Animator_ReleaseTrigger:
                    animator->parameters.triggers[paramName] = false;
                    animator->heldTriggers.erase(paramName);
                    break;
                default:
                    break;
                }
                break;
            }
            case HostFunc::AudioSource_Play:
            case HostFunc::AudioSource_Stop:
            case HostFunc::AudioSource_Pause:
            case HostFunc::AudioSource_UnPause: {
                Entity* entity = m_Instance ? m_Instance->entity : nullptr;
                if (argc >= 1)
                    entity = AudioEntityFromHost(args[0], nullptr);
                bool result = false;
                if (entity && entity->GetComponent<AudioSourceComponent>()) {
                    AudioSystem& audioSystem = Engine::Get().GetAudioSystem();
                    if (func == HostFunc::AudioSource_Play) {
                        result = audioSystem.Play(*m_Scene, entity->GetID(),
                                                  Engine::Get().GetProjectPath());
                    } else if (func == HostFunc::AudioSource_Stop) {
                        audioSystem.Stop(entity->GetID());
                        result = true;
                    } else if (func == HostFunc::AudioSource_Pause) {
                        audioSystem.Pause(entity->GetID());
                        result = true;
                    } else {
                        audioSystem.Resume(entity->GetID());
                        result = true;
                    }
                }
                pushNumber(result ? 1.0 : 0.0);
                break;
            }
            case HostFunc::AudioSource_SetClip:
            case HostFunc::AudioSource_SetVolume:
            case HostFunc::AudioSource_SetLoop:
            case HostFunc::AudioSource_SetMute:
            case HostFunc::AudioSource_SetPlayOnAwake:
            case HostFunc::AudioSource_SetEnabled: {
                Entity* entity = argc >= 1 ? AudioEntityFromHost(args[0], nullptr) : nullptr;
                auto* audio = entity ? entity->GetComponent<AudioSourceComponent>() : nullptr;
                if (audio && argc >= 2) {
                    if (func == HostFunc::AudioSource_SetClip && args[1].tag == Value::Tag::String) {
                        Engine::Get().GetAudioSystem().Stop(entity->GetID());
                        audio->clipPath = ResolveString(args[1]);
                    } else if (func == HostFunc::AudioSource_SetVolume) {
                        audio->volume = std::clamp(static_cast<float>(NumberValue(args[1])), 0.0f, 1.0f);
                    } else if (func == HostFunc::AudioSource_SetLoop) {
                        audio->loop = NumberValue(args[1]) != 0.0;
                    } else if (func == HostFunc::AudioSource_SetMute) {
                        audio->mute = NumberValue(args[1]) != 0.0;
                    } else if (func == HostFunc::AudioSource_SetPlayOnAwake) {
                        audio->playOnAwake = NumberValue(args[1]) != 0.0;
                    } else if (func == HostFunc::AudioSource_SetEnabled) {
                        audio->enabled = NumberValue(args[1]) != 0.0;
                        if (!audio->enabled)
                            Engine::Get().GetAudioSystem().Stop(entity->GetID());
                    }
                }
                pushNumber(audio ? 1.0 : 0.0);
                break;
            }
            case HostFunc::Scene_Load: {
                if (argc >= 1 && args[0].tag == Value::Tag::String)
                    Engine::Get().RequestSceneLoad(ResolveString(args[0]));
                break;
            }
            case HostFunc::UI_SetTextVisible: {
                Entity* target = argc >= 2 && m_Scene
                    ? ResolveEntity(args[0]) : nullptr;
                auto* text = target ? target->GetComponent<UITextComponent>() : nullptr;
                if (text) text->enabled = IsTruthy(args[1]);
                pushNumber(text ? 1.0 : 0.0);
                break;
            }
            case HostFunc::UI_SetText:
            case HostFunc::UI_SetTextNumber: {
                Entity* target=argc>=2&&m_Scene?ResolveEntity(args[0]):nullptr;
                auto* text=target?target->GetComponent<UITextComponent>():nullptr;
                std::string value;
                if(func==HostFunc::UI_SetTextNumber&&argc>=2){
                    value=std::to_string(static_cast<int>(std::clamp(NumberValue(args[1]),-32768.,32767.)));
                    // Optional format: the first "{0}" is replaced by the number.
                    if(argc>=3&&args[2].tag==Value::Tag::String){
                        std::string format=ResolveString(args[2]);
                        const size_t slot=format.find("{0}");
                        value=slot==std::string::npos?format:format.replace(slot,3,value);
                    }
                }
                else if(argc>=2&&args[1].tag==Value::Tag::String)value=ResolveString(args[1]);
                else text=nullptr;
                if(value.size()>=MIPSYNC_UI_TEXT_BYTES)text=nullptr;
                if(text)text->text=value;
                pushNumber(text?1:0);break;
            }
            case HostFunc::UI_SetColor: {
                Entity* target=argc>=5&&m_Scene?ResolveEntity(args[0]):nullptr;
                auto* text=target?target->GetComponent<UITextComponent>():nullptr;
                auto* image=target?target->GetComponent<UIImageComponent>():nullptr;
                if(text||image){glm::vec4 color;for(int i=0;i<4;++i)color[i]=static_cast<float>(std::clamp(NumberValue(args[i+1]),0.,1.));if(text)text->color=color;if(image)image->color=color;}
                pushNumber(text||image?1:0);break;
            }
            case HostFunc::UI_SetImageVisible: {
                Entity* target = argc >= 2 && m_Scene
                    ? ResolveEntity(args[0]) : nullptr;
                auto* image = target ? target->GetComponent<UIImageComponent>() : nullptr;
                if (image) image->enabled = IsTruthy(args[1]);
                pushNumber(image ? 1.0 : 0.0);
                break;
            }
            case HostFunc::Scene_LoadBuildIndex: {
                if (argc >= 1)
                    Engine::Get().RequestSceneLoadBuildIndex(static_cast<int>(NumberValue(args[0])));
                break;
            }
            case HostFunc::Application_Quit:
                Engine::Get().RequestQuit();
                break;
            case HostFunc::Save_GetInt: {
                const std::string key = (argc >= 1 && args[0].tag == Value::Tag::String)
                    ? ResolveString(args[0]) : "";
                const int def = (argc >= 2) ? static_cast<int>(NumberValue(args[1])) : 0;
                pushNumber(static_cast<double>(GameSave::Get().GetInt(key, def)));
                break;
            }
            case HostFunc::Save_SetInt: {
                if (argc >= 2 && args[0].tag == Value::Tag::String)
                    GameSave::Get().SetInt(ResolveString(args[0]), static_cast<int>(NumberValue(args[1])));
                break;
            }
            case HostFunc::Save_GetFloat: {
                const std::string key = (argc >= 1 && args[0].tag == Value::Tag::String)
                    ? ResolveString(args[0]) : "";
                const float def = (argc >= 2) ? static_cast<float>(NumberValue(args[1])) : 0.0f;
                pushNumber(static_cast<double>(GameSave::Get().GetFloat(key, def)));
                break;
            }
            case HostFunc::Save_SetFloat: {
                if (argc >= 2 && args[0].tag == Value::Tag::String)
                    GameSave::Get().SetFloat(ResolveString(args[0]),
                                             static_cast<float>(NumberValue(args[1])));
                break;
            }
            case HostFunc::Save_GetBool: {
                const std::string key = (argc >= 1 && args[0].tag == Value::Tag::String)
                    ? ResolveString(args[0]) : "";
                const bool def = (argc >= 2) ? (NumberValue(args[1]) != 0.0) : false;
                pushNumber(GameSave::Get().GetBool(key, def) ? 1.0 : 0.0);
                break;
            }
            case HostFunc::Save_SetBool: {
                if (argc >= 2 && args[0].tag == Value::Tag::String)
                    GameSave::Get().SetBool(ResolveString(args[0]), NumberValue(args[1]) != 0.0);
                break;
            }
            case HostFunc::Save_GetString: {
                const std::string key = (argc >= 1 && args[0].tag == Value::Tag::String)
                    ? ResolveString(args[0]) : "";
                const std::string def = (argc >= 2 && args[1].tag == Value::Tag::String)
                    ? ResolveString(args[1]) : "";
                Push(MakeRuntimeString(GameSave::Get().GetString(key, def)));
                break;
            }
            case HostFunc::Save_SetString: {
                if (argc >= 2 && args[0].tag == Value::Tag::String && args[1].tag == Value::Tag::String)
                    GameSave::Get().SetString(ResolveString(args[0]), ResolveString(args[1]));
                break;
            }
            case HostFunc::Save_Write:
            case HostFunc::Save_Read: {
                bool ok = false;
                if (argc >= 1 && args[0].tag == Value::Tag::String) {
                    const std::string filePath = ResolveSavePath(ResolveString(args[0]));
                    std::error_code ec;
                    std::filesystem::create_directories(
                        PathUtf8::FromString(filePath).parent_path(), ec);
                    std::string err;
                    ok = (func == HostFunc::Save_Write)
                        ? GameSave::Get().SaveToFile(filePath, err)
                        : GameSave::Get().LoadFromFile(filePath, err);
                    if (!ok)
                        MIPSYNC_CONSOLE_WARN("Save {} failed: {}",
                                             func == HostFunc::Save_Write ? "write" : "read",
                                             err);
                }
                pushNumber(ok ? 1.0 : 0.0);
                break;
            }
            case HostFunc::Physics_OtherEntityId:
                pushNumber(static_cast<double>(m_PhysicsOtherEntityId));
                break;
            }
            break;
        }
        case OpCode::Return:
            if (coroutine) coroutine->completed = true;
            return true;
        case OpCode::Jump: {
            const int32_t rel = ReadI32(code, ip);
            ip = static_cast<size_t>(static_cast<int64_t>(ip) + rel);
            break;
        }
        case OpCode::JumpIfFalse: {
            const int32_t rel = ReadI32(code, ip);
            Value cond = Pop();
            if (!IsTruthy(cond))
                ip = static_cast<size_t>(static_cast<int64_t>(ip) + rel);
            break;
        }
        case OpCode::NewArray: {
            const uint16_t count = ReadU16(code, ip);
            if (count > m_Limits.maxArrayElements) {
                outErrors.push_back("array element limit exceeded");
                return false;
            }
            Value result;
            result.tag = Value::Tag::Array;
            result.array = std::make_shared<ArrayValue>();
            result.array->elements.resize(count);
            for (size_t i = count; i > 0; --i)
                result.array->elements[i - 1] = Pop();
            Push(result);
            break;
        }
        case OpCode::NewArraySized: {
            const Value sizeValue = Pop();
            const double requested = NumberValue(sizeValue);
            if (!std::isfinite(requested) || requested < 0.0 ||
                requested > static_cast<double>(m_Limits.maxArrayElements)) {
                outErrors.push_back("array element limit exceeded");
                return false;
            }
            const int requestedSize = static_cast<int>(requested);
            const int size = requestedSize;
            Value result;
            result.tag = Value::Tag::Array;
            result.array = std::make_shared<ArrayValue>();
            result.array->elements.resize(static_cast<size_t>(size));
            Push(result);
            break;
        }
        case OpCode::GetIndex: {
            const int index = static_cast<int>(NumberValue(Pop()));
            const Value array = Pop();
            if (array.tag == Value::Tag::Array && array.array && index >= 0 &&
                static_cast<size_t>(index) < array.array->elements.size())
                Push(array.array->elements[static_cast<size_t>(index)]);
            else {
                outErrors.push_back("array index out of range");
                Push(Value{});
            }
            break;
        }
        case OpCode::SetIndex: {
            const Value value = Pop();
            const int index = static_cast<int>(NumberValue(Pop()));
            const Value array = Pop();
            if (array.tag == Value::Tag::Array && array.array && index >= 0 &&
                static_cast<size_t>(index) < array.array->elements.size())
                array.array->elements[static_cast<size_t>(index)] = value;
            else
                outErrors.push_back("array index out of range");
            break;
        }
        case OpCode::ArrayLength: {
            const Value array = Pop();
            Value length; length.tag = Value::Tag::Number;
            length.number = (array.tag == Value::Tag::Array && array.array)
                ? static_cast<double>(array.array->elements.size()) : 0.0;
            Push(length);
            break;
        }
        case OpCode::ArrayAdd: {
            const Value value = Pop();
            const Value array = Pop();
            if (array.tag == Value::Tag::Array && array.array) {
                if (array.array->elements.size() >= m_Limits.maxArrayElements) {
                    outErrors.push_back("array element limit exceeded");
                    return false;
                }
                array.array->elements.push_back(value);
            }
            else
                outErrors.push_back("Add() target is not an array");
            Push(Value{});
            break;
        }
        case OpCode::ArrayRemoveAt: {
            const int index = static_cast<int>(NumberValue(Pop()));
            const Value array = Pop();
            if (array.tag == Value::Tag::Array && array.array && index >= 0 &&
                static_cast<size_t>(index) < array.array->elements.size())
                array.array->elements.erase(array.array->elements.begin() + index);
            else
                outErrors.push_back("RemoveAt() index out of range");
            Push(Value{});
            break;
        }
        case OpCode::ArrayClear: {
            const Value array = Pop();
            if (array.tag == Value::Tag::Array && array.array)
                array.array->elements.clear();
            else
                outErrors.push_back("Clear() target is not an array");
            Push(Value{});
            break;
        }
        case OpCode::StartCoroutine: {
            const uint16_t nameIndex = ReadU16(code, ip);
            if (nameIndex < m_Module->nameConstants.size() && instance.coroutines.size() < 16) {
                const std::string& methodName = m_Module->nameConstants[nameIndex];
                if (const CompiledMethod* target = m_Module->FindMethod(methodName)) {
                    CoroutineState state;
                    state.methodName = methodName;
                    state.locals.assign(target->localCount, Value{});
                    instance.coroutines.push_back(std::move(state));
                } else {
                    outErrors.push_back("coroutine method not found: " + methodName);
                }
            }
            Push(Value{});
            break;
        }
        case OpCode::StopAllCoroutines:
            if (coroutine) {
                for (CoroutineState& state : instance.coroutines)
                    state.completed = true;
            } else {
                instance.coroutines.clear();
            }
            Push(Value{});
            break;
        case OpCode::YieldNext:
        case OpCode::YieldSeconds:
        case OpCode::YieldBreak: {
            if (!coroutine) {
                outErrors.push_back("yield used outside StartCoroutine");
                return false;
            }
            if (op == OpCode::YieldBreak) {
                coroutine->completed = true;
                return true;
            }
            coroutine->instruction = ip;
            coroutine->stack = m_Stack;
            coroutine->locals = m_Locals;
            coroutine->runtimeStrings = m_RuntimeStrings;
            if (op == OpCode::YieldSeconds) {
                const Value seconds = Pop();
                coroutine->stack = m_Stack;
                coroutine->waitSeconds = std::max(0.0f, static_cast<float>(NumberValue(seconds)));
                coroutine->waitFrames = 0;
            } else {
                coroutine->waitFrames = 1;
                coroutine->waitSeconds = 0.0f;
            }
            return true;
        }
        default:
            outErrors.push_back("unknown opcode");
            return false;
        }
    }

    return true;
}

void VM::ResumeCoroutines(ScriptInstance& instance, float deltaTime,
                          std::vector<std::string>& outErrors) {
    for (size_t i = 0; i < instance.coroutines.size(); ++i) {
        CoroutineState& coroutine = instance.coroutines[i];
        if (coroutine.completed)
            continue;
        if (coroutine.waitFrames > 0) {
            --coroutine.waitFrames;
            continue;
        }
        if (coroutine.waitSeconds > 0.0f) {
            coroutine.waitSeconds -= deltaTime;
            if (coroutine.waitSeconds > 0.0f)
                continue;
            coroutine.waitSeconds = 0.0f;
        }
        const CompiledMethod* method = instance.module
            ? instance.module->FindMethod(coroutine.methodName) : nullptr;
        if (!method) {
            coroutine.completed = true;
            outErrors.push_back("coroutine method not found: " + coroutine.methodName);
            continue;
        }
        Execute(instance, *method, outErrors, &coroutine);
    }
    instance.coroutines.erase(
        std::remove_if(instance.coroutines.begin(), instance.coroutines.end(),
                       [](const CoroutineState& state) { return state.completed; }),
        instance.coroutines.end());
}

const std::string& VM::ResolveString(const Value& value) const {
    if (value.tag == Value::Tag::String && value.runtimeString &&
        value.stringIndex < m_RuntimeStrings.size())
        return m_RuntimeStrings[value.stringIndex];
    if (value.tag == Value::Tag::String &&
        value.stringIndex < m_Module->stringConstants.size())
        return m_Module->stringConstants[value.stringIndex];
    static const std::string kEmpty;
    return kEmpty;
}

Value VM::MakeRuntimeString(const std::string& text) {
    Value v;
    if (m_RuntimeStrings.size() >= m_Limits.maxRuntimeStrings ||
        text.size() > m_Limits.maxRuntimeStringBytes -
            std::min(m_RuntimeStringBytes, m_Limits.maxRuntimeStringBytes)) {
        m_RuntimeStringLimitExceeded = true;
        return v;
    }
    v.tag = Value::Tag::String;
    v.runtimeString = true;
    v.stringIndex = static_cast<uint16_t>(m_RuntimeStrings.size());
    m_RuntimeStrings.push_back(text);
    m_RuntimeStringBytes += text.size();
    return v;
}

Value VM::MakeValueVec3(double x, double y, double z) {
    Value v;
    v.tag = Value::Tag::Host;
    v.host.kind = HostKind::ValueVec3;
    v.host.valueVec3[0] = x;
    v.host.valueVec3[1] = y;
    v.host.valueVec3[2] = z;
    return v;
}

bool VM::ReadVec3(const Value& value, double& x, double& y, double& z) const {
    if (value.tag != Value::Tag::Host)
        return false;
    if (value.host.kind == HostKind::ValueVec3) {
        x = value.host.valueVec3[0];
        y = value.host.valueVec3[1];
        z = value.host.valueVec3[2];
        return true;
    }
    if (value.host.kind == HostKind::Vec3) {
        x = value.host.vec3.x ? *value.host.vec3.x : 0.0;
        y = value.host.vec3.y ? *value.host.vec3.y : 0.0;
        z = value.host.vec3.z ? *value.host.vec3.z : 0.0;
        return true;
    }
    if (value.host.kind == HostKind::WorldVec3 && m_Scene && value.host.transform && value.host.transform->entity) {
        const auto position = m_Scene->GetWorldPosition(*value.host.transform->entity);
        x = position.x; y = position.y; z = position.z; return true;
    }
    return false;
}

} // namespace MipsyncEngine::Mips
