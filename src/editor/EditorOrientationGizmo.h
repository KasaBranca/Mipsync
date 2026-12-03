#pragma once
// Scene View orientation gizmo: axis cones around a small cube, drawn in the
// Scene View's top-right corner. Clicking a cone asks for a view down that axis.

#include <imgui.h>
#include <glm/glm.hpp>

namespace MipsyncEngine::EditorOrientationGizmo {

enum Axis { PosX, NegX, PosY, NegY, PosZ, NegZ, AxisCount };

struct Result {
    bool hovered = false;  // mouse is over the gizmo (the scene below should ignore it)
    int clickedAxis = -1;  // Axis clicked this frame, or -1
};

/// Draws the gizmo centred at `center`; `radius` is the cone tip distance.
Result Draw(ImDrawList* drawList, ImVec2 center, float radius, const glm::mat4& view, bool allowInput);

/// Orbit yaw/pitch (EditorSceneCamera convention) that looks at the pivot from
/// the `axis` side. Top and bottom views keep `currentYaw`.
void ViewAngles(int axis, float currentYaw, float& yaw, float& pitch);

} // namespace MipsyncEngine::EditorOrientationGizmo
