#include "EditorOrientationGizmo.h"
#include "EditorTheme.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace MipsyncEngine::EditorOrientationGizmo {
namespace {

struct Cone {
    int axis;
    glm::vec3 dir;    // view space, unit
    ImU32 color;
    const char* label; // positive axes only
};

ImU32 Shade(ImU32 color, float factor) {
    ImVec4 c = ImGui::ColorConvertU32ToFloat4(color);
    c.x = std::clamp(c.x * factor, 0.0f, 1.0f);
    c.y = std::clamp(c.y * factor, 0.0f, 1.0f);
    c.z = std::clamp(c.z * factor, 0.0f, 1.0f);
    return ImGui::ColorConvertFloat4ToU32(c);
}

float Cross(ImVec2 o, ImVec2 a, ImVec2 b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); }

// Monotone-chain convex hull, counter-clockwise in screen space.
std::vector<ImVec2> Hull(std::vector<ImVec2> points) {
    std::sort(points.begin(), points.end(), [](ImVec2 a, ImVec2 b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    std::vector<ImVec2> hull(points.size() * 2);
    size_t k = 0;
    for (size_t i = 0; i < points.size(); ++i) {
        while (k >= 2 && Cross(hull[k - 2], hull[k - 1], points[i]) <= 0.0f) --k;
        hull[k++] = points[i];
    }
    for (size_t i = points.size() - 1, t = k + 1; i-- > 0;) {
        while (k >= t && Cross(hull[k - 2], hull[k - 1], points[i]) <= 0.0f) --k;
        hull[k++] = points[i];
    }
    hull.resize(k > 1 ? k - 1 : k);
    return hull;
}

bool Inside(const std::vector<ImVec2>& poly, ImVec2 p) {
    if (poly.size() < 3) return false;
    bool positive = false, negative = false;
    for (size_t i = 0; i < poly.size(); ++i) {
        const float c = Cross(poly[i], poly[(i + 1) % poly.size()], p);
        positive |= c > 0.0f;
        negative |= c < 0.0f;
    }
    return !(positive && negative);
}

ImVec2 Project(ImVec2 center, glm::vec3 v, float scale) { return ImVec2(center.x + v.x * scale, center.y - v.y * scale); }

} // namespace

Result Draw(ImDrawList* draw, ImVec2 center, float radius, const glm::mat4& view, bool allowInput) {
    Result result;
    const glm::mat3 rotation(view);
    const ImU32 grey = IM_COL32(190, 190, 194, 255);
    std::array<Cone, AxisCount> cones = {{
        { PosX, rotation * glm::vec3(1, 0, 0), IM_COL32(228, 82, 70, 255), "x" },
        { NegX, rotation * glm::vec3(-1, 0, 0), grey, nullptr },
        { PosY, rotation * glm::vec3(0, 1, 0), IM_COL32(150, 206, 72, 255), "y" },
        { NegY, rotation * glm::vec3(0, -1, 0), grey, nullptr },
        { PosZ, rotation * glm::vec3(0, 0, 1), IM_COL32(72, 128, 232, 255), "z" },
        { NegZ, rotation * glm::vec3(0, 0, -1), grey, nullptr },
    }};

    // Cone geometry in units of `radius`: the tip points at the cube (0.3) and
    // the wide base sits outside (1.0).
    const float tipDistance = 0.3f, baseDistance = 1.0f, baseRadius = 0.27f;
    auto conePolygon = [&](const Cone& cone, std::vector<ImVec2>* baseRing) {
        const glm::vec3 d = cone.dir;
        // Two unit vectors spanning the base disc (perpendicular to d).
        const glm::vec3 helper = std::abs(d.z) < 0.9f ? glm::vec3(0, 0, 1) : glm::vec3(1, 0, 0);
        const glm::vec3 u = glm::normalize(glm::cross(d, helper));
        const glm::vec3 w = glm::cross(d, u);
        std::vector<ImVec2> points;
        points.push_back(Project(center, d * tipDistance, radius));
        for (int i = 0; i < 20; ++i) {
            const float a = 6.2831853f * i / 20.0f;
            const glm::vec3 p = d * baseDistance + (u * std::cos(a) + w * std::sin(a)) * baseRadius;
            const ImVec2 s = Project(center, p, radius);
            points.push_back(s);
            if (baseRing) baseRing->push_back(s);
        }
        return Hull(points);
    };

    // Hit test front-most first.
    std::array<int, AxisCount> order;
    for (int i = 0; i < AxisCount; ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](int a, int b) { return cones[a].dir.z < cones[b].dir.z; });
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    int hoveredAxis = -1;
    if (allowInput) {
        for (int i = AxisCount - 1; i >= 0 && hoveredAxis < 0; --i)
            if (Inside(conePolygon(cones[order[i]], nullptr), mouse)) hoveredAxis = cones[order[i]].axis;
        const float dx = mouse.x - center.x, dy = mouse.y - center.y;
        result.hovered = hoveredAxis >= 0 || dx * dx + dy * dy <= radius * radius * 1.1f;
        if (hoveredAxis >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) result.clickedAxis = hoveredAxis;
    }

    // Back cones, cube, front cones.
    auto drawCone = [&](const Cone& cone) {
        std::vector<ImVec2> ring;
        const std::vector<ImVec2> hull = conePolygon(cone, &ring);
        const bool hot = cone.axis == hoveredAxis;
        const ImU32 color = hot ? Shade(cone.color, 1.25f) : cone.color;
        draw->AddConvexPolyFilled(hull.data(), static_cast<int>(hull.size()), Shade(color, 0.82f));
        // Lit side: the half of the silhouette facing the upper-left light.
        const ImVec2 tip = Project(center, cone.dir * tipDistance, radius);
        std::vector<ImVec2> lit{ tip };
        for (const ImVec2& p : ring) {
            const glm::vec2 offset(p.x - tip.x, p.y - tip.y);
            if (offset.x * -0.6f + offset.y * -0.8f > -1.0f) lit.push_back(p);
        }
        if (lit.size() >= 3) {
            const std::vector<ImVec2> litHull = Hull(lit);
            draw->AddConvexPolyFilled(litHull.data(), static_cast<int>(litHull.size()), color);
        }
        // The base cap faces outward, so it shows when the axis points at the viewer.
        if (cone.dir.z > 0.05f) {
            const std::vector<ImVec2> cap = Hull(ring);
            draw->AddConvexPolyFilled(cap.data(), static_cast<int>(cap.size()), Shade(color, 0.62f));
        }
    };
    for (int i = 0; i < AxisCount; ++i) if (cones[order[i]].dir.z < 0.0f) drawCone(cones[order[i]]);

    // Small cube, lit faces only.
    const float half = 0.2f;
    const glm::vec3 normals[6] = { {1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1} };
    for (const glm::vec3& n : normals) {
        const glm::vec3 nv = rotation * n;
        if (nv.z <= 0.0f) continue;
        const glm::vec3 a = std::abs(n.x) > 0.5f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
        const glm::vec3 b = glm::cross(n, a);
        ImVec2 quad[4];
        const float s[4][2] = { {-1,-1}, {1,-1}, {1,1}, {-1,1} };
        for (int i = 0; i < 4; ++i)
            quad[i] = Project(center, rotation * ((n + a * s[i][0] + b * s[i][1]) * half), radius);
        const float light = 0.62f + 0.38f * std::max(0.0f, glm::dot(nv, glm::normalize(glm::vec3(-0.4f, 0.7f, 0.6f))));
        const int g = static_cast<int>(205 * light);
        std::vector<ImVec2> face(quad, quad + 4);
        face = Hull(face);
        draw->AddConvexPolyFilled(face.data(), static_cast<int>(face.size()), IM_COL32(g, g, g + 4, 255));
    }
    for (int i = 0; i < AxisCount; ++i) if (cones[order[i]].dir.z >= 0.0f) drawCone(cones[order[i]]);

    // Labels beyond the tips of the positive axes, unless the axis points at the viewer.
    for (const Cone& cone : cones) {
        if (!cone.label) continue;
        const float spread = std::sqrt(cone.dir.x * cone.dir.x + cone.dir.y * cone.dir.y);
        if (spread < 0.2f) continue;
        const ImVec2 at = Project(center, cone.dir * 1.42f, radius);
        const ImVec2 size = ImGui::CalcTextSize(cone.label);
        const ImU32 text = ImGui::GetColorU32(EditorTheme::TextPrimary);
        draw->AddText(ImVec2(std::round(at.x - size.x * 0.5f), std::round(at.y - size.y * 0.5f)),
                      cone.axis == hoveredAxis ? text : (text & 0x00FFFFFF) | (215u << 24), cone.label);
    }
    if (hoveredAxis >= 0) {
        static const char* kNames[AxisCount] = { "+X", "-X", "+Y (top)", "-Y (bottom)", "+Z", "-Z" };
        ImGui::SetTooltip("View from %s", kNames[hoveredAxis]);
    }
    return result;
}

void ViewAngles(int axis, float currentYaw, float& yaw, float& pitch) {
    // EditorSceneCamera places the camera at pivot + (cos p cos y, sin p, cos p sin y).
    yaw = currentYaw;
    pitch = 0.0f;
    switch (axis) {
    case PosX: yaw = 0.0f; break;
    case NegX: yaw = 180.0f; break;
    case PosZ: yaw = 90.0f; break;
    case NegZ: yaw = -90.0f; break;
    case PosY: pitch = 89.0f; break;
    case NegY: pitch = -89.0f; break;
    default: break;
    }
}

} // namespace MipsyncEngine::EditorOrientationGizmo
