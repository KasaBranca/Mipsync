#include "PhysicsWorld.h"
#include "../core/Log.h"
#include "../mips/PS1Export.h"
#include "../mips/PS1SceneExport.h"
#include "../renderer/Mesh.h"
#include "../scene/Scene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <deque>
#include <limits>
#include <unordered_map>
#include <vector>

// The PS1 runtime's physics, compiled for the host (see src/CMakeLists.txt).
#ifndef MIPSYNC_HOST_PHYSICS
#define MIPSYNC_HOST_PHYSICS 1
#endif
extern "C" {
#include "../../templates/ps1/starter/runtime/physics.h"
#include "../../templates/ps1/starter/runtime/scene.h"
}

namespace MipsyncEngine {

namespace {

/// The physics scene physics.c reads through the ps1_scene_* accessors below:
/// one entry per scene entity, in scene order, like the PS1's flattened scene.
struct HostPs1Scene {
    std::vector<ps1_entity> source;   ///< as the scene was when play began
    std::vector<ps1_entity> runtime;  ///< mutable copies (PS1 runtime entities)
    std::vector<uint8_t> isRuntime;
    std::vector<uint8_t> dead;
    std::vector<ps1_mesh> meshes;
    std::deque<std::vector<SVECTOR>> vertexStore;
    std::deque<std::vector<ps1_mesh_tri>> triangleStore;
    std::deque<Mips::Ps1Heightfield> heightfieldStore;
    std::deque<ps1_heightfield> heightfields;
    unsigned int revision = 1;
};

HostPs1Scene g_host;

fix16_t Fix(float value) { return static_cast<fix16_t>(Mips::ToFixed16(value)); }
float Unfix(fix16_t value) { return static_cast<float>(static_cast<double>(value) / 65536.0); }

} // namespace

} // namespace MipsyncEngine

using MipsyncEngine::g_host;

extern "C" {

unsigned int ps1_scene_runtime_revision(void) { return g_host.revision; }

int ps1_scene_destroy_pending(unsigned int index) {
    return index >= g_host.source.size() || g_host.dead[index] != 0;
}

const ps1_entity* ps1_scene_entity(unsigned int index) {
    if (index >= g_host.source.size() || g_host.dead[index])
        return nullptr;
    return g_host.isRuntime[index] ? &g_host.runtime[index] : &g_host.source[index];
}

ps1_entity* ps1_scene_mutable_entity(unsigned int index) {
    if (index >= g_host.source.size() || g_host.dead[index])
        return nullptr;
    if (!g_host.isRuntime[index]) {
        g_host.isRuntime[index] = 1;
        g_host.runtime[index] = g_host.source[index];
        ++g_host.revision;
    }
    return &g_host.runtime[index];
}

const ps1_entity* ps1_scene_source_entity(unsigned int index) {
    return index < g_host.source.size() ? &g_host.source[index] : nullptr;
}

unsigned int ps1_scene_entity_count(void) { return static_cast<unsigned int>(g_host.source.size()); }

const ps1_mesh* ps1_scene_meshes(void) { return g_host.meshes.empty() ? nullptr : g_host.meshes.data(); }

unsigned int ps1_scene_mesh_count(void) { return static_cast<unsigned int>(g_host.meshes.size()); }

} // extern "C"

namespace MipsyncEngine {

struct PhysicsWorld::Impl {
    bool active = false;
    PhysicsContactCallback contactCallback;

    /// Scene entity ID -> table index.
    std::unordered_map<uint32_t, unsigned int> indexOf;
    std::vector<uint32_t> entityIds;
    /// Local transforms the table was last built from, to notice script and
    /// gizmo edits without re-quantizing positions physics itself wrote.
    std::vector<std::array<glm::vec3, 3>> syncedLocals;
    /// Contact state per (script entity, other entity).
    std::unordered_map<uint64_t, bool> touching;

    void Clear() {
        g_host = HostPs1Scene{};
        indexOf.clear();
        entityIds.clear();
        syncedLocals.clear();
        touching.clear();
    }
};

namespace {

std::array<glm::vec3, 3> LocalOf(const Entity& entity) {
    if (const auto* transform = const_cast<Entity&>(entity).GetComponent<TransformComponent>())
        return { transform->position, transform->rotation, transform->scale };
    return { glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(1.0f) };
}

/// World transform as the PS1 export composes it.
Mips::Ps1EntityWorldTransform WorldOf(const Scene& scene, const Entity& entity) {
    std::vector<std::array<glm::vec3, 3>> chain;
    const Entity* cursor = &entity;
    for (int depth = 0; cursor && depth < 128; ++depth) {
        chain.push_back(LocalOf(*cursor));
        cursor = cursor->GetParentID() != 0 ? scene.FindEntity(cursor->GetParentID()) : nullptr;
    }
    std::reverse(chain.begin(), chain.end());
    return Mips::Ps1WorldTransformFromLocals(chain);
}

void WriteTransform(ps1_entity& e, const Mips::Ps1EntityWorldTransform& world) {
    for (int axis = 0; axis < 3; ++axis) {
        e.position[axis] = Fix(world.position[axis]);
        e.rotation[axis] = Fix(world.rotation[axis]);
        e.scale[axis] = Fix(world.scale[axis]);
    }
}

uint16_t AddMesh(const Mips::Ps1CollisionMesh& mesh) {
    std::vector<SVECTOR>& verts = g_host.vertexStore.emplace_back();
    std::vector<ps1_mesh_tri>& tris = g_host.triangleStore.emplace_back();
    for (const auto& v : mesh.verts)
        verts.push_back(SVECTOR{ v[0], v[1], v[2], 0 });
    for (size_t i = 0; i < mesh.tris.size(); ++i) {
        ps1_mesh_tri tri{};
        tri.i0 = mesh.tris[i][0];
        tri.i1 = mesh.tris[i][1];
        tri.i2 = mesh.tris[i][2];
        tri.nx = mesh.triNormals[i][0];
        tri.ny = mesh.triNormals[i][1];
        tri.nz = mesh.triNormals[i][2];
        tri.shade = 128;
        tri.color_r = tri.color_g = tri.color_b = 255;
        tris.push_back(tri);
    }
    ps1_mesh m{};
    m.verts = verts.data();
    m.vert_count = static_cast<uint16_t>(verts.size());
    m.tris = tris.empty() ? nullptr : tris.data();
    m.tri_count = static_cast<uint16_t>(tris.size());
    m.scale_q12 = static_cast<int16_t>(mesh.scaleQ12);
    m.bounds_center_x = mesh.boundsCenter[0];
    m.bounds_center_y = mesh.boundsCenter[1];
    m.bounds_center_z = mesh.boundsCenter[2];
    m.bounds_radius = mesh.boundsRadius;
    g_host.meshes.push_back(m);
    return static_cast<uint16_t>(g_host.meshes.size()); // 1-based, like collider_mesh_index
}

/// Render-mesh bounds for raycasts: the eight corners of the mesh's box, in
/// the export's normalized vertex space.
uint16_t AddBoundsMesh(const Mesh& source, bool alignBottom) {
    const auto& vertices = source.GetVertices();
    if (vertices.empty())
        return 0;
    glm::vec3 lo = vertices[0].position, hi = lo;
    for (const Vertex& v : vertices) {
        lo = glm::min(lo, v.position);
        hi = glm::max(hi, v.position);
    }
    if (alignBottom) {
        hi.y -= lo.y;
        lo.y = 0.0f;
    }
    const float half = 0.5f * std::max({ hi.x - lo.x, hi.y - lo.y, hi.z - lo.z });
    if (half < 1e-6f)
        return 0;
    Mips::Ps1CollisionMesh box;
    box.scaleQ12 = std::clamp(static_cast<int>(std::lround(half * 64.0f / 1024.0f * 4096.0f)), 1, 32767);
    const float toTemplate = 1024.0f / half;
    auto q = [](float v) { return static_cast<int16_t>(std::clamp(std::lround(v), -32768L, 32767L)); };
    for (int corner = 0; corner < 8; ++corner) {
        const glm::vec3 p((corner & 1) ? hi.x : lo.x, (corner & 2) ? hi.y : lo.y, (corner & 4) ? hi.z : lo.z);
        box.verts.push_back({ q(p.x * toTemplate), q(p.y * toTemplate), q(p.z * toTemplate) });
    }
    return AddMesh(box);
}

/// A terrain's collision heightfield, as exported.
uint16_t AddHeightfieldMesh(const TerrainComponent& terrain) {
    static const SVECTOR kVertex = { 0, 0, 0, 0 };
    static const ps1_mesh_tri kTriangle = { 0, 0, 0, 0, 4096, 0, 128, 255, 255, 255, 0 };
    const Mips::Ps1Heightfield& field = g_host.heightfieldStore.emplace_back(
        Mips::BuildPs1Heightfield(terrain.size, terrain.subdivisions, terrain.heights));
    ps1_heightfield& runtime = g_host.heightfields.emplace_back();
    runtime.grid = static_cast<uint16_t>(field.grid);
    runtime.half_size = field.halfSize;
    runtime.cell_size = field.cellSize;
    runtime.height_unit = field.heightUnit;
    runtime.heights = field.heights.data();
    ps1_mesh m{};
    m.verts = &kVertex;
    m.vert_count = 1;
    m.tris = &kTriangle;
    m.tri_count = 1;
    m.scale_q12 = 1;
    m.heightfield = &runtime;
    g_host.meshes.push_back(m);
    return static_cast<uint16_t>(g_host.meshes.size());
}

bool ActiveInHierarchy(const Scene& scene, const Entity& entity) {
    const Entity* cursor = &entity;
    for (int depth = 0; cursor && depth < 128; ++depth) {
        if (!cursor->IsActive())
            return false;
        cursor = cursor->GetParentID() != 0 ? scene.FindEntity(cursor->GetParentID()) : nullptr;
    }
    return true;
}

/// One entity in PS1 form, mirroring the export (FlattenEntityJson).
ps1_entity BuildEntity(Scene& scene, Entity& entity, const std::unordered_map<uint32_t, unsigned int>& indexOf) {
    ps1_entity e;
    std::memset(&e, 0, sizeof(e));
    e.id = entity.GetID();
    e.parent_entity_index = -1;
    if (entity.GetParentID() != 0) {
        const auto it = indexOf.find(entity.GetParentID());
        if (it != indexOf.end())
            e.parent_entity_index = static_cast<int16_t>(it->second);
    }
    WriteTransform(e, WorldOf(scene, entity));
    e.rigid_root_entity_index = -1;
    e.collider_shape = -1;
    e.inactive = ActiveInHierarchy(scene, entity) ? 0 : 1;
    e.source_entity_id = entity.GetID();
    if (auto* camera = entity.GetComponent<CameraComponent>())
        e.has_camera = camera->enabled ? 1 : 0;

    auto* renderer = entity.GetComponent<MeshRendererComponent>();
    if (renderer && renderer->enabled && renderer->mesh) {
        e.mesh_enabled = 1;
        e.mesh_size = Fix(renderer->meshSize);
        if (renderer->meshPrimitive == "Cube") {
            e.mesh = PS1_MESH_CUBE;
        } else if (renderer->meshPrimitive == "Plane") {
            e.mesh = PS1_MESH_PLANE;
        } else if (const uint16_t bounds = AddBoundsMesh(*renderer->mesh, renderer->meshPrimitive == "File")) {
            e.mesh = PS1_MESH_CUSTOM;
            e.mesh_index = static_cast<uint16_t>(bounds - 1u);
        }
    }

    auto* collider = entity.GetComponent<ColliderComponent>();
    auto* terrain = entity.GetComponent<TerrainComponent>();
    auto* terrainCollider = entity.GetComponent<TerrainColliderComponent>();
    std::vector<Vertex> collisionVertices;
    std::vector<uint32_t> collisionIndices;
    bool alignBottom = false;
    if (collider && collider->enabled) {
        e.collider_shape = static_cast<int16_t>(collider->shape);
        for (int axis = 0; axis < 3; ++axis) {
            e.collider_center[axis] = Fix(collider->center[axis]);
            e.collider_half_extents[axis] = Fix(collider->halfExtents[axis]);
        }
        e.collider_radius = Fix(collider->radius);
        e.collider_capsule_height = Fix(collider->capsuleHeight);
        e.collider_is_trigger = collider->isTrigger ? 1 : 0;
        e.collider_convex = collider->convex ? 1 : 0;
        if (collider->shape == ColliderShape::Mesh && !collider->convex && terrain) {
            e.collider_mesh_index = AddHeightfieldMesh(*terrain);
        } else if (collider->shape == ColliderShape::Mesh && !collider->convex && renderer && renderer->mesh) {
            collisionVertices = renderer->mesh->GetVertices();
            collisionIndices = renderer->mesh->GetIndices();
            alignBottom = renderer->meshPrimitive == "File";
        }
    } else if (terrain && terrainCollider && terrainCollider->enabled) {
        // As exported: the terrain grid as a concave mesh, boxed by its extent.
        float minY = 0.0f, maxY = 0.0f;
        for (size_t i = 0; i < terrain->heights.size(); ++i) {
            minY = i ? std::min(minY, terrain->heights[i]) : terrain->heights[i];
            maxY = i ? std::max(maxY, terrain->heights[i]) : terrain->heights[i];
        }
        minY -= 0.05f;
        maxY += 0.05f;
        const float half = std::max(terrain->size, 0.01f) * 0.5f;
        e.collider_shape = 3;
        e.collider_convex = 0;
        e.collider_center[1] = Fix((minY + maxY) * 0.5f);
        e.collider_half_extents[0] = Fix(half);
        e.collider_half_extents[1] = Fix((maxY - minY) * 0.5f);
        e.collider_half_extents[2] = Fix(half);
        e.collider_mesh_index = AddHeightfieldMesh(*terrain);
    }
    if (!collisionVertices.empty()) {
        Mips::Ps1CollisionMesh mesh;
        if (Mips::BuildPs1CollisionMesh(collisionVertices, collisionIndices, alignBottom, mesh))
            e.collider_mesh_index = AddMesh(mesh);
    }
    return e;
}

/// Entities the PS1 runtime keeps a mutable copy of from the start.
bool StartsAsRuntime(Entity& entity) {
    if (entity.GetParentID() != 0 || entity.GetComponent<CameraComponent>() ||
        entity.GetComponent<AnimatorComponent>())
        return true;
    if (auto* script = entity.GetComponent<MipsScriptComponent>())
        return script->enabled;
    return false;
}

/// Pick up transforms scripts, animation or gizmos changed since the table
/// was last written. Moved static entities become runtime entities, as on the
/// PS1 when a script takes a mutable reference.
void SyncTransforms(Scene& scene, PhysicsWorld::Impl& impl) {
    bool anyChanged = false;
    auto& entities = scene.GetEntities();
    std::vector<uint8_t> changed(g_host.source.size(), 0);
    for (const auto& entityPtr : entities) {
        const auto it = impl.indexOf.find(entityPtr->GetID());
        if (it == impl.indexOf.end())
            continue;
        if (LocalOf(*entityPtr) != impl.syncedLocals[it->second]) {
            changed[it->second] = 1;
            anyChanged = true;
        }
    }
    if (!anyChanged)
        return;
    // A moved parent moves its descendants: recompute every changed chain.
    for (const auto& entityPtr : entities) {
        const auto it = impl.indexOf.find(entityPtr->GetID());
        if (it == impl.indexOf.end())
            continue;
        bool affected = false;
        const Entity* cursor = entityPtr.get();
        for (int depth = 0; cursor && depth < 128 && !affected; ++depth) {
            const auto c = impl.indexOf.find(cursor->GetID());
            affected = c != impl.indexOf.end() && changed[c->second];
            cursor = cursor->GetParentID() != 0 ? scene.FindEntity(cursor->GetParentID()) : nullptr;
        }
        if (!affected)
            continue;
        ps1_entity* e = ps1_scene_mutable_entity(it->second);
        if (!e)
            continue;
        WriteTransform(*e, WorldOf(scene, *entityPtr));
        impl.syncedLocals[it->second] = LocalOf(*entityPtr);
    }
}

/// Write a position physics moved back to the scene.
void WriteBack(Scene& scene, PhysicsWorld::Impl& impl, Entity& entity, unsigned int index) {
    const ps1_entity* e = ps1_scene_entity(index);
    if (!e)
        return;
    scene.SetWorldPosition(entity, glm::vec3(Unfix(e->position[0]), Unfix(e->position[1]), Unfix(e->position[2])));
    impl.syncedLocals[index] = LocalOf(entity);
    // Children follow on the PS1 through ps1_scene_resolve_hierarchy; here
    // their world transforms are recomputed from the moved parent.
    for (const auto& childPtr : scene.GetEntities()) {
        if (childPtr->GetParentID() != entity.GetID())
            continue;
        const auto child = impl.indexOf.find(childPtr->GetID());
        if (child == impl.indexOf.end())
            continue;
        if (ps1_entity* c = ps1_scene_mutable_entity(child->second))
            WriteTransform(*c, WorldOf(scene, *childPtr));
    }
}

} // namespace

PhysicsWorld::PhysicsWorld() : m_Impl(std::make_unique<Impl>()) {}
PhysicsWorld::~PhysicsWorld() {
    if (m_Impl->active)
        m_Impl->Clear();
}

void PhysicsWorld::BeginPlay(Scene& scene) {
    m_Impl->active = true;
    RefreshBodies(scene);
    size_t colliders = 0;
    for (const ps1_entity& e : g_host.source)
        colliders += e.collider_shape >= 0 ? 1u : 0u;
    MIPSYNC_INFO("Physics play (PS1 physics): {} entities, {} colliders, {} meshes",
                 g_host.source.size(), colliders, g_host.meshes.size());
}

void PhysicsWorld::EndPlay() {
    m_Impl->active = false;
    m_Impl->Clear();
}

bool PhysicsWorld::IsActive() const { return m_Impl->active; }

void PhysicsWorld::RefreshBodies(Scene& scene) {
    if (!m_Impl->active)
        return;
    const unsigned int revision = g_host.revision;
    // Keep runtime copies of entities still present: positions physics wrote
    // stay exact instead of being re-quantized from floats.
    std::unordered_map<uint32_t, ps1_entity> previousRuntime;
    std::unordered_map<uint32_t, std::array<glm::vec3, 3>> previousLocals;
    for (size_t i = 0; i < g_host.source.size(); ++i) {
        if (g_host.isRuntime[i] && !g_host.dead[i])
            previousRuntime[m_Impl->entityIds[i]] = g_host.runtime[i];
        previousLocals[m_Impl->entityIds[i]] = m_Impl->syncedLocals[i];
    }
    auto touching = std::move(m_Impl->touching);
    m_Impl->Clear();
    m_Impl->touching = std::move(touching);
    g_host.revision = revision + 1;

    auto& entities = scene.GetEntities();
    for (size_t i = 0; i < entities.size(); ++i) {
        m_Impl->indexOf[entities[i]->GetID()] = static_cast<unsigned int>(i);
        m_Impl->entityIds.push_back(entities[i]->GetID());
    }
    for (const auto& entityPtr : entities) {
        Entity& entity = *entityPtr;
        const ps1_entity e = BuildEntity(scene, entity, m_Impl->indexOf);
        const auto locals = LocalOf(entity);
        bool runtime = StartsAsRuntime(entity);
        ps1_entity runtimeCopy = e;
        const auto previous = previousRuntime.find(entity.GetID());
        if (previous != previousRuntime.end()) {
            runtime = true;
            const auto previousLocal = previousLocals.find(entity.GetID());
            if (previousLocal != previousLocals.end() && previousLocal->second == locals) {
                std::memcpy(runtimeCopy.position, previous->second.position, sizeof(runtimeCopy.position));
                std::memcpy(runtimeCopy.rotation, previous->second.rotation, sizeof(runtimeCopy.rotation));
                std::memcpy(runtimeCopy.scale, previous->second.scale, sizeof(runtimeCopy.scale));
            }
        }
        g_host.source.push_back(e);
        g_host.runtime.push_back(runtimeCopy);
        g_host.isRuntime.push_back(runtime ? 1 : 0);
        g_host.dead.push_back(0);
        m_Impl->syncedLocals.push_back(locals);
    }
}

void PhysicsWorld::RemoveEntity(uint32_t entityId) {
    const auto it = m_Impl->indexOf.find(entityId);
    if (it == m_Impl->indexOf.end())
        return;
    g_host.dead[it->second] = 1;
    ++g_host.revision;
}

void PhysicsWorld::BeginFrame(Scene& scene) {
    if (!m_Impl->active)
        return;
    SyncTransforms(scene, *m_Impl);
    ps1_physics_begin_frame();
}

void PhysicsWorld::Simulate(Scene& scene, float, float) {
    if (!m_Impl->active)
        return;
    SyncTransforms(scene, *m_Impl);
    // Contact events, as the PS1 main loop dispatches them (DispatchContactEvents).
    if (!m_Impl->contactCallback)
        return;
    const unsigned int count = ps1_scene_entity_count();
    for (const auto& entityPtr : scene.GetEntities()) {
        auto* script = entityPtr->GetComponent<MipsScriptComponent>();
        const auto self = m_Impl->indexOf.find(entityPtr->GetID());
        if (!script || !script->enabled || self == m_Impl->indexOf.end() || ps1_scene_destroy_pending(self->second))
            continue;
        for (unsigned int other = 0; other < count; ++other) {
            const uint64_t key = (static_cast<uint64_t>(self->second) << 32) | other;
            const bool now = ps1_physics_contact_kind(self->second, other) != 0;
            bool& was = m_Impl->touching[key];
            if (now == was)
                continue;
            was = now;
            const ps1_entity* a = ps1_scene_entity(self->second);
            const ps1_entity* b = ps1_scene_entity(other);
            if (!a || !b || ps1_scene_destroy_pending(other))
                continue;
            m_Impl->contactCallback(a->id, b->id, a->collider_is_trigger || b->collider_is_trigger, now);
        }
    }
}

void PhysicsWorld::SyncEntityFromScene(Scene& scene, Entity&) {
    if (m_Impl->active)
        SyncTransforms(scene, *m_Impl);
}

bool PhysicsWorld::Move(Scene& scene, Entity& entity, const glm::vec3& velocity, float deltaTime) {
    const auto it = m_Impl->indexOf.find(entity.GetID());
    if (!m_Impl->active || it == m_Impl->indexOf.end())
        return false;
    SyncTransforms(scene, *m_Impl);
    ps1_physics_set_active_entity(it->second);
    ps1_physics_move(Fix(velocity.x), Fix(velocity.y), Fix(velocity.z), Fix(deltaTime));
    WriteBack(scene, *m_Impl, entity, it->second);
    return true;
}

bool PhysicsWorld::MoveKinematic(Scene& scene, Entity& entity, const glm::vec3& velocity, float deltaTime) {
    const auto it = m_Impl->indexOf.find(entity.GetID());
    if (!m_Impl->active || it == m_Impl->indexOf.end())
        return false;
    SyncTransforms(scene, *m_Impl);
    // Remember where everything was: the platform may carry passengers.
    std::vector<std::array<fix16_t, 3>> before(g_host.source.size());
    for (unsigned int i = 0; i < before.size(); ++i)
        if (const ps1_entity* e = ps1_scene_entity(i))
            before[i] = { e->position[0], e->position[1], e->position[2] };
    ps1_physics_set_active_entity(it->second);
    ps1_physics_move_kinematic(Fix(velocity.x), Fix(velocity.y), Fix(velocity.z), Fix(deltaTime));
    for (const auto& entityPtr : scene.GetEntities()) {
        const auto other = m_Impl->indexOf.find(entityPtr->GetID());
        if (other == m_Impl->indexOf.end())
            continue;
        const ps1_entity* e = ps1_scene_entity(other->second);
        if (e && (other->second == it->second ||
                  before[other->second] != std::array<fix16_t, 3>{ e->position[0], e->position[1], e->position[2] }))
            WriteBack(scene, *m_Impl, *entityPtr, other->second);
    }
    return true;
}

bool PhysicsWorld::IsGrounded(Scene& scene, Entity& entity) {
    const auto it = m_Impl->indexOf.find(entity.GetID());
    if (!m_Impl->active || it == m_Impl->indexOf.end())
        return false;
    SyncTransforms(scene, *m_Impl);
    ps1_physics_set_active_entity(it->second);
    return ps1_physics_is_grounded() != 0;
}

bool PhysicsWorld::IsGroundedWithin(Scene& scene, Entity& entity, float distance) {
    const auto it = m_Impl->indexOf.find(entity.GetID());
    if (!m_Impl->active || it == m_Impl->indexOf.end())
        return false;
    SyncTransforms(scene, *m_Impl);
    ps1_physics_set_active_entity(it->second);
    return ps1_physics_is_grounded_within(Fix(distance)) != 0;
}

uint32_t PhysicsWorld::Raycast(Scene& scene, const glm::vec3& origin, const glm::vec3& direction, float maxDistance) {
    if (!m_Impl->active)
        return 0;
    SyncTransforms(scene, *m_Impl);
    const fix16_t o[3] = { Fix(origin.x), Fix(origin.y), Fix(origin.z) };
    const fix16_t d[3] = { Fix(direction.x), Fix(direction.y), Fix(direction.z) };
    return ps1_physics_raycast(o, d, Fix(maxDistance));
}

glm::vec3 PhysicsWorld::CameraSweep(Scene& scene, Entity& target, Entity& camera,
                                    const glm::vec3& from, const glm::vec3& desired, float radius) {
    const auto t = m_Impl->indexOf.find(target.GetID());
    const auto c = m_Impl->indexOf.find(camera.GetID());
    if (!m_Impl->active || t == m_Impl->indexOf.end() || c == m_Impl->indexOf.end())
        return desired;
    SyncTransforms(scene, *m_Impl);
    const fix16_t f[3] = { Fix(from.x), Fix(from.y), Fix(from.z) };
    const fix16_t want[3] = { Fix(desired.x), Fix(desired.y), Fix(desired.z) };
    fix16_t result[3] = { want[0], want[1], want[2] };
    ps1_physics_camera_sweep(t->second, c->second, f, want, Fix(radius), result);
    return glm::vec3(Unfix(result[0]), Unfix(result[1]), Unfix(result[2]));
}

void PhysicsWorld::SetContactCallback(PhysicsContactCallback callback) {
    m_Impl->contactCallback = std::move(callback);
}

} // namespace MipsyncEngine
