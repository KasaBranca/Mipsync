#pragma once

#include <glm/glm.hpp>
#include <cstdint>
#include <functional>
#include <memory>

namespace MipsyncEngine {

/// Physics contact callback: selfEntity, otherEntity, isTrigger, isEnter (false = exit).
using PhysicsContactCallback = std::function<void(uint32_t selfEntityId, uint32_t otherEntityId,
                                                  bool isTrigger, bool isEnter)>;

class Scene;
class Entity;

/// Play-mode physics. Runs the PS1 runtime's own physics (physics.c, Q16.16
/// fixed point) on the scene as the PS1 export flattens it, so collision,
/// sliding, grounding, raycasts and contact events in the editor are the ones
/// the PS1 build gets. Like the PS1 runtime there is no free rigid-body
/// simulation: entities move through Physics.Move / MoveKinematic.
class PhysicsWorld {
public:
    PhysicsWorld();
    ~PhysicsWorld();

    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    void BeginPlay(Scene& scene);
    void EndPlay();
    bool IsActive() const;

    /// Rebuild the physics scene (entities or colliders were added/changed).
    void RefreshBodies(Scene& scene);
    /// Remove one entity (destroyed during play).
    void RemoveEntity(uint32_t entityId);

    /// Start of a game frame, before scripts run (PS1: ps1_physics_begin_frame).
    void BeginFrame(Scene& scene);
    /// After scripts: pick up transform changes and dispatch contact events.
    void Simulate(Scene& scene, float deltaTime, float maxFrameDeltaTime = 1.0f / 20.0f);

    /// Pick up one entity's edited transform (e.g. after a gizmo edit).
    void SyncEntityFromScene(Scene& scene, Entity& entity);

    /// Physics.Move: swept, sliding move of the entity's collider (PS1 ps1_physics_move).
    bool Move(Scene& scene, Entity& entity, const glm::vec3& velocity, float deltaTime);
    /// Physics.MoveKinematic (PS1 ps1_physics_move_kinematic).
    bool MoveKinematic(Scene& scene, Entity& entity, const glm::vec3& velocity, float deltaTime);
    bool IsGrounded(Scene& scene, Entity& entity);
    bool IsGroundedWithin(Scene& scene, Entity& entity, float distance);
    /// Physics.Raycast: entity ID of the nearest render-mesh hit, 0 for none.
    uint32_t Raycast(Scene& scene, const glm::vec3& origin, const glm::vec3& direction, float maxDistance);
    /// Follow-camera sweep from `from` toward `desired`; returns the allowed position.
    glm::vec3 CameraSweep(Scene& scene, Entity& target, Entity& camera,
                          const glm::vec3& from, const glm::vec3& desired, float radius);

    /// Called when contacts begin or end (play mode only).
    void SetContactCallback(PhysicsContactCallback callback);

    struct Impl;

private:
    std::unique_ptr<Impl> m_Impl;
};

} // namespace MipsyncEngine
