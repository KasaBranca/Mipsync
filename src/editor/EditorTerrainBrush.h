#pragma once
// Terrain brush helpers for the Editor: brush thumbnails for the Inspector,
// picking the heightfield under the mouse, and the Scene View's 3D brush
// preview (a translucent stamp draped over the terrain).

#include <imgui.h>
#include <glm/glm.hpp>

namespace MipsyncEngine {
struct TerrainComponent;

namespace EditorTerrainBrush {

/// White brush mask (alpha = influence) for `shape`, cached as a texture.
ImTextureID Thumbnail(int shape);
/// Releases the cached thumbnails while the editor's graphics context is active.
void ReleaseTextures();

/// Casts the mouse ray at the terrain heightfield. `world` is the terrain's
/// world matrix. Returns the hit in terrain-local space; near the edges, where
/// the ray misses the surface, it falls back to the terrain's base plane.
bool Pick(const TerrainComponent& terrain, const glm::mat4& world, const glm::mat4& viewProjection,
          ImVec2 mouse, ImVec2 imageMin, ImVec2 imageSize, glm::vec3& localHit);

/// Draws the brush stamp at `localCenter`. Sculpt modes lift (or, when
/// `lowering`, sink) the stamp by the brush shape so its volume reads in 3D;
/// Smooth and Paint drape it flat on the surface.
void DrawPreview(ImDrawList* drawList, const TerrainComponent& terrain, const glm::mat4& world,
                 const glm::mat4& viewProjection, ImVec2 imageMin, ImVec2 imageSize,
                 const glm::vec3& localCenter, bool lowering);

} // namespace EditorTerrainBrush
} // namespace MipsyncEngine
