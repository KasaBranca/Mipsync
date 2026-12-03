#include "EditorApp.h"

#include "EditorCanvasGizmo.h"
#include "EditorCameraGizmo.h"
#include "EditorColliderGizmo.h"
#include "EditorIcons.h"
#include "EditorIconSet.h"
#include "EditorLightGizmo.h"
#include "EditorRectTransformGizmo.h"
#include "EditorSceneFraming.h"
#include "EditorTheme.h"
#include "EditorToolbar.h"
#include "../core/Engine.h"
#include "../mips/MipsRuntime.h"
#include "../physics/PhysicsWorld.h"
#include "../scene/Scene.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <unordered_set>
#include <imgui.h>
#include <imgui_internal.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

namespace MipsyncEngine {

namespace {

bool MatrixNearlyEqual(const glm::mat4& a, const glm::mat4& b, float epsilon = 1e-5f) {
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            if (std::abs(a[column][row] - b[column][row]) > epsilon)
                return false;
        }
    }
    return true;
}

float NearestEquivalentDegrees(float value, float reference) {
    while (value - reference > 180.0f)
        value -= 360.0f;
    while (value - reference < -180.0f)
        value += 360.0f;
    return value;
}

glm::vec3 ExtractYXZEulerDegrees(const glm::mat4& transform,
                                 const glm::vec3& referenceDegrees) {
    glm::mat4 rotation(1.0f);
    for (int column = 0; column < 3; ++column) {
        glm::vec3 axis(transform[column]);
        const float length = glm::length(axis);
        if (length > 1e-6f)
            axis /= length;
        rotation[column] = glm::vec4(axis, 0.0f);
    }

    float yaw = 0.0f;
    float pitch = 0.0f;
    float roll = 0.0f;
    yaw = std::atan2(rotation[2][0], rotation[2][2]);
    const float pitchCos = std::sqrt(rotation[0][1] * rotation[0][1] +
                                     rotation[1][1] * rotation[1][1]);
    pitch = std::atan2(-rotation[2][1], pitchCos);
    const float sinYaw = std::sin(yaw);
    const float cosYaw = std::cos(yaw);
    roll = std::atan2(
        sinYaw * rotation[1][2] - cosYaw * rotation[1][0],
        cosYaw * rotation[0][0] - sinYaw * rotation[0][2]);

    glm::vec3 result = glm::degrees(glm::vec3(pitch, yaw, roll));
    result.x = NearestEquivalentDegrees(result.x, referenceDegrees.x);
    result.y = NearestEquivalentDegrees(result.y, referenceDegrees.y);
    result.z = NearestEquivalentDegrees(result.z, referenceDegrees.z);
    return result;
}

} // namespace

void EditorApp::DrawGizmoToolbar() {
    // Transform tools and Local/World live in the Scene View's tool strip
    // (DrawSceneToolStrip).
    EditorToolbar toolbar;
    DrawRenderModeSelector(toolbar);
}

bool EditorApp::DrawSceneToolStrip(ImVec2 imageMin, ImVec2 imageSize) {
    struct Tool { GizmoIcon icon; ImGuizmo::OPERATION operation; const char* tooltip; };
    static constexpr Tool kTools[] = {
        { GizmoIcon::Translate, ImGuizmo::TRANSLATE, "Move (W)" },
        { GizmoIcon::Rotate, ImGuizmo::ROTATE, "Rotate (E)" },
        { GizmoIcon::Scale, ImGuizmo::SCALE, "Scale (R)" },
    };
    constexpr int kToolCount = static_cast<int>(sizeof(kTools) / sizeof(kTools[0]));

    const float button = std::round(ImGui::GetFrameHeight() + 4.0f);
    const float pad = 4.0f, gap = 2.0f, grip = 12.0f, groupGap = 9.0f;
    // Transform tools, then a separate group with the Local/World toggle.
    const ImVec2 size(button + pad * 2.0f,
                      pad + grip + kToolCount * button + (kToolCount - 1) * gap + groupGap + button + pad);

    // Keep the strip inside the image, also after the dock shrinks.
    const ImVec2 maxOffset(std::max(0.0f, imageSize.x - size.x), std::max(0.0f, imageSize.y - size.y));
    m_SceneToolStripOffset.x = std::clamp(m_SceneToolStripOffset.x, 0.0f, maxOffset.x);
    m_SceneToolStripOffset.y = std::clamp(m_SceneToolStripOffset.y, 0.0f, maxOffset.y);
    const ImVec2 min(std::round(imageMin.x + m_SceneToolStripOffset.x), std::round(imageMin.y + m_SceneToolStripOffset.y));
    const ImVec2 max(min.x + size.x, min.y + size.y);
    m_SceneToolStripRight = max.x - imageMin.x;

    ImDrawList* draw = ImGui::GetWindowDrawList();
    auto u32 = [](const ImVec4& c) { return ImGui::ColorConvertFloat4ToU32(c); };
    draw->AddRectFilled(ImVec2(min.x, min.y + 1.0f), ImVec2(max.x, max.y + 2.0f), IM_COL32(0, 0, 0, 70),
                        EditorTheme::ShapeCornerMedium);
    draw->AddRectFilled(min, max, u32(UiTokens::Rgba(0x232323, 0xF2)), EditorTheme::ShapeCornerMedium);
    draw->AddRect(min, max, u32(UiTokens::Border), EditorTheme::ShapeCornerMedium);

    const ImVec2 savedCursor = ImGui::GetCursorScreenPos();
    ImGui::PushID("SceneToolStrip");

    // Grip: two short lines; drag to move the strip around the Scene View.
    ImGui::SetCursorScreenPos(ImVec2(min.x, min.y));
    ImGui::InvisibleButton("##grip", ImVec2(size.x, pad + grip));
    const bool gripHovered = ImGui::IsItemHovered(), gripHeld = ImGui::IsItemActive();
    if (gripHeld && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
        const ImVec2 delta = ImGui::GetIO().MouseDelta;
        m_SceneToolStripOffset.x = std::clamp(m_SceneToolStripOffset.x + delta.x, 0.0f, maxOffset.x);
        m_SceneToolStripOffset.y = std::clamp(m_SceneToolStripOffset.y + delta.y, 0.0f, maxOffset.y);
    }
    if (gripHovered || gripHeld) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    const ImU32 gripColor = u32(gripHovered || gripHeld ? UiTokens::Icon : UiTokens::IconSecondary);
    const float gripY = min.y + pad + grip * 0.5f;
    for (float dy : { -1.5f, 1.5f })
        draw->AddLine(ImVec2(min.x + size.x * 0.5f - 7.0f, std::floor(gripY + dy) + 0.5f),
                      ImVec2(min.x + size.x * 0.5f + 7.0f, std::floor(gripY + dy) + 0.5f), gripColor, 1.0f);

    // Square plates stacked vertically; an active tool uses the brand plate.
    const float glyph = std::round(ImGui::GetFontSize() * 1.25f);
    auto plate = [&](const char* id, float top, bool active, const char* tooltip,
                     const std::function<void(ImVec2, ImU32)>& drawGlyph) {
        const ImVec2 bmin(min.x + pad, top), bmax(min.x + pad + button, top + button);
        ImGui::SetCursorScreenPos(bmin);
        const bool clicked = ImGui::InvisibleButton(id, ImVec2(button, button));
        const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
        const ImVec4 face = active ? UiTokens::BgSelectedStrong
                          : held   ? UiTokens::BgPressed
                          : hovered ? UiTokens::BgHover
                                    : UiTokens::BgTertiary;
        draw->AddRectFilled(bmin, bmax, u32(face), EditorTheme::ShapeCornerExtraSmall);
        if (!active)
            draw->AddLine(ImVec2(bmin.x + 2.0f, bmin.y + 0.5f), ImVec2(bmax.x - 2.0f, bmin.y + 0.5f),
                          IM_COL32(255, 255, 255, 18));
        drawGlyph(ImVec2((bmin.x + bmax.x) * 0.5f, (bmin.y + bmax.y) * 0.5f),
                  u32(active ? UiTokens::TextOnBrand : hovered ? UiTokens::Icon : UiTokens::IconSecondary));
        if (hovered) ImGui::SetTooltip("%s", tooltip);
        return clicked;
    };

    float y = min.y + pad + grip;
    for (const Tool& tool : kTools) {
        ImGui::PushID(static_cast<int>(tool.operation));
        if (plate("##tool", y, m_GizmoOperation == tool.operation, tool.tooltip,
                  [&](ImVec2 c, ImU32 color) { DrawGizmoIcon(tool.icon, draw, c, glyph, color); }))
            m_GizmoOperation = tool.operation;
        ImGui::PopID();
        y += button + gap;
    }

    // Hairline between the groups, then the orientation toggle. It shows the
    // current space, like the button it replaces in the top toolbar.
    y += groupGap - gap;
    const float rule = std::floor(y - groupGap * 0.5f) + 0.5f;
    draw->AddLine(ImVec2(min.x + pad + 3.0f, rule), ImVec2(max.x - pad - 3.0f, rule), u32(UiTokens::Border));
    const bool worldMode = m_GizmoMode == ImGuizmo::WORLD;
    if (plate("##space", y, false, worldMode ? "World space (click for Local)" : "Local space (click for World)",
              [&](ImVec2 c, ImU32 color) {
                  DrawEditorIcon(draw, worldMode ? EditorIcon::World : EditorIcon::Local, c, glyph, color);
              }))
        m_GizmoMode = worldMode ? ImGuizmo::LOCAL : ImGuizmo::WORLD;

    ImGui::PopID();
    ImGui::SetCursorScreenPos(savedCursor);
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    return gripHeld || (ImGui::IsWindowHovered() &&
                        mouse.x >= min.x && mouse.x < max.x && mouse.y >= min.y && mouse.y < max.y);
}

void EditorApp::DrawRenderModeSelector(EditorToolbar& toolbar) {
    static const char* kModeLabels[] = {
        "Shaded",
        "Wireframe",
        "Shaded Wireframe",
        "Unlit",
        "Normals",
    };
    constexpr int kModeCount = (int)(sizeof(kModeLabels) / sizeof(kModeLabels[0]));

    const int currentIndex = (int)m_SceneRenderMode;
    const char* currentLabel = (currentIndex >= 0 && currentIndex < kModeCount)
        ? kModeLabels[currentIndex] : kModeLabels[0];

    if (toolbar.BeginCombo("##SceneRenderMode", currentLabel, 140.0f)) {
        for (int i = 0; i < kModeCount; ++i) {
            const bool selected = (i == currentIndex);
            if (EditorDropdown::Selectable(kModeLabels[i], selected))
                m_SceneRenderMode = static_cast<RenderMode>(i);
            if (selected)
                ImGui::SetItemDefaultFocus();
        }
        EditorDropdown::EndCombo();
    }
}

void EditorApp::DrawGizmoControls(const ImVec2& imageMin, const ImVec2& imageSize, const Camera& camera) {
    ImGuizmo::SetAlternativeWindow(ImGui::GetCurrentWindow());
    ImGuizmo::SetDrawlist();
    ImGuizmo::SetRect(imageMin.x, imageMin.y, imageSize.x, imageSize.y);

    if (DrawProModelerSubobjectGizmo(imageMin, imageSize, camera))
        return;

    Entity* selected = GetSelectedEntity();
    if (!selected)
        return;

    ImGuizmo::SetOrthographic(false);

    Scene& scene = m_Engine->GetScene();
    glm::mat4 view = camera.GetViewMatrix();
    glm::mat4 proj = camera.GetProjectionMatrix();

    const float viewportAspect = imageSize.y > 0.0f ? (imageSize.x / imageSize.y) : 1.0f;
    const int layoutW = m_GameViewSettings.renderWidth;
    const int layoutH = m_GameViewSettings.renderHeight;

    std::vector<Entity*> transformTargets;
    for (uint32_t id : GetSelectedHierarchyRootIDs(selected->GetID())) {
        if (Entity* target = scene.FindEntity(id)) {
            if (target->GetComponent<TransformComponent>())
                transformTargets.push_back(target);
        }
    }
    if (transformTargets.empty())
        transformTargets.push_back(selected);
    const bool multiTransform = transformTargets.size() > 1;

    glm::mat4 worldMat(1.0f);
    const bool useRectGizmo =
        !multiTransform &&
        EditorRectTransformGizmo::ShouldUseRectGizmo(scene, *selected) &&
        EditorRectTransformGizmo::BuildGizmoMatrix(scene, *selected, camera, layoutW, layoutH,
                                                   viewportAspect, worldMat);

    if (multiTransform) {
        glm::vec3 pivot(0.0f);
        for (Entity* target : transformTargets)
            pivot += glm::vec3(scene.GetWorldMatrix(*target)[3]);
        pivot /= static_cast<float>(transformTargets.size());
        worldMat = scene.GetWorldMatrix(*selected);
        for (int column = 0; column < 3; ++column) {
            glm::vec3 axis(worldMat[column]);
            const float axisLength = glm::length(axis);
            worldMat[column] = glm::vec4(
                axisLength > 1e-6f ? axis / axisLength
                                   : glm::vec3(column == 0, column == 1, column == 2),
                0.0f);
        }
        worldMat[3] = glm::vec4(pivot, 1.0f);
    } else if (!useRectGizmo) {
        auto* transformComp = selected->GetComponent<TransformComponent>();
        if (!transformComp)
            return;

        const glm::mat4 parentWorld = scene.GetParentWorldMatrix(*selected);
        worldMat = parentWorld * transformComp->GetTransform();
    }

    float matrix[16];
    std::memcpy(matrix, glm::value_ptr(worldMat), sizeof(matrix));

    static bool wasGizmoUsing = false;
    const bool gizmoUsing = ImGuizmo::IsUsing();
    const bool gizmoStarted = gizmoUsing && !wasGizmoUsing;
    wasGizmoUsing = gizmoUsing;

    const ImGuizmo::OPERATION gizmoOp = static_cast<ImGuizmo::OPERATION>(m_GizmoOperation);
    const glm::mat4 originalWorldMat = worldMat;

    const bool changed = ImGuizmo::Manipulate(
        glm::value_ptr(view),
        glm::value_ptr(proj),
        gizmoOp,
        m_GizmoMode,
        matrix
    );

    if (useRectGizmo) {
        if (changed || gizmoUsing) {
            EditorRectTransformGizmo::ApplyGizmoDrag(scene, *selected, camera, layoutW, layoutH,
                                                     viewportAspect, gizmoOp, originalWorldMat,
                                                     glm::make_mat4(matrix),
                                                     gizmoUsing, gizmoStarted);
            m_Engine->GetMipsRuntime().SyncEditSnapshot(scene);
        }
        return;
    }

    if (multiTransform && (changed || gizmoUsing)) {
        const glm::mat4 newGroupWorld = glm::make_mat4(matrix);
        const glm::mat4 deltaWorld = newGroupWorld * glm::inverse(originalWorldMat);
        if (!changed && MatrixNearlyEqual(deltaWorld, glm::mat4(1.0f)))
            return;

        for (Entity* target : transformTargets) {
            auto* transformComp = target->GetComponent<TransformComponent>();
            if (!transformComp)
                continue;
            const glm::mat4 oldWorld = scene.GetWorldMatrix(*target);
            const glm::mat4 parentWorld = scene.GetParentWorldMatrix(*target);
            const glm::mat4 newLocal = glm::inverse(parentWorld) * deltaWorld * oldWorld;
            glm::vec3 translation, rotation, scale;
            ImGuizmo::DecomposeMatrixToComponents(
                glm::value_ptr(newLocal),
                glm::value_ptr(translation),
                glm::value_ptr(rotation),
                glm::value_ptr(scale));
            transformComp->position = glm::vec3(newLocal[3]);
            transformComp->rotation = ExtractYXZEulerDegrees(
                newLocal, transformComp->rotation);
            transformComp->scale = scale;
            SyncSelectedCameraFromTransform(target);
            if (changed)
                SyncPhysicsAfterTransformEdit(target);
        }
        m_Engine->GetMipsRuntime().SyncEditSnapshot(scene);
        return;
    }

    if (changed || gizmoUsing) {
        auto* transformComp = selected->GetComponent<TransformComponent>();
        if (!transformComp)
            return;

        const glm::mat4 parentWorld = scene.GetParentWorldMatrix(*selected);
        const glm::mat4 newWorld = glm::make_mat4(matrix);
        const glm::mat4 newLocal = glm::inverse(parentWorld) * newWorld;
        const glm::mat4 currentLocal = transformComp->GetTransform();
        if (!changed && MatrixNearlyEqual(newLocal, currentLocal))
            return;

        glm::vec3 translation, rotation, scale;
        ImGuizmo::DecomposeMatrixToComponents(
            glm::value_ptr(newLocal),
            glm::value_ptr(translation),
            glm::value_ptr(rotation),
            glm::value_ptr(scale));

        if (gizmoOp == ImGuizmo::TRANSLATE) {
            transformComp->position = glm::vec3(newLocal[3]);
        } else if (gizmoOp == ImGuizmo::ROTATE) {
            // TransformComponent composes rotations as Y * X * Z. ImGuizmo's
            // generic decomposition uses a different Euler convention, which
            // could turn a character by 90 degrees around X/Z while dragging
            // the yaw ring. Decode the matrix using the engine's convention.
            transformComp->rotation = ExtractYXZEulerDegrees(
                newLocal, transformComp->rotation);
        } else if (gizmoOp == ImGuizmo::SCALE) {
            transformComp->scale = scale;
        } else {
            transformComp->position = translation;
            transformComp->rotation = rotation;
            transformComp->scale = scale;
        }
        SyncSelectedCameraFromTransform(selected);
        m_Engine->GetMipsRuntime().SyncEditSnapshot(scene);
        if (changed)
            SyncPhysicsAfterTransformEdit(selected);
    }
}

void EditorApp::SyncSelectedCameraFromTransform(Entity* entity) {
    if (!entity)
        return;

    auto* cameraComp = entity->GetComponent<CameraComponent>();
    auto* transformComp = entity->GetComponent<TransformComponent>();
    if (!cameraComp || !transformComp)
        return;

    cameraComp->camera.SyncFromTransform(transformComp->position, transformComp->rotation);
}

void EditorApp::SyncPhysicsAfterTransformEdit(Entity* entity) {
    if (!m_Engine || !entity || !m_IsPlaying)
        return;
    PhysicsWorld& physics = m_Engine->GetPhysicsWorld();
    if (!physics.IsActive())
        return;
    physics.SyncEntityFromScene(m_Engine->GetScene(), *entity);
}

void EditorApp::DrawLightGizmos(const ImVec2& imageMin, const ImVec2& imageSize, const Camera& sceneCamera) {
    EditorLightGizmo::Draw(m_Engine->GetScene(), sceneCamera, imageMin, imageSize);
}

void EditorApp::DrawColliderGizmos(const ImVec2& imageMin, const ImVec2& imageSize, const Camera& sceneCamera) {
    EditorColliderGizmo::DrawSceneColliders(
        m_Engine->GetScene(),
        sceneCamera.GetViewMatrix(),
        sceneCamera.GetProjectionMatrix(),
        imageMin,
        imageSize,
        ImGui::GetWindowDrawList(),
        m_SelectedEntityIDs);
}

void EditorApp::DrawMeshSubdivisionPreview(const ImVec2& imageMin, const ImVec2& imageSize,
                                           const Camera& sceneCamera) {
    if (!m_Engine || m_SelectedEntityIDs.empty())
        return;

    Scene& scene = m_Engine->GetScene();
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const glm::mat4& view = sceneCamera.GetViewMatrix();
    const glm::mat4& projection = sceneCamera.GetProjectionMatrix();
    constexpr ImU32 kSubdivisionColor = IM_COL32(35, 210, 255, 225);

    for (uint32_t entityId : m_SelectedEntityIDs) {
        Entity* entity = scene.FindEntity(entityId);
        if (!entity)
            continue;

        auto* subdivider = entity->GetComponent<MeshSubdividerComponent>();
        if (!subdivider || !subdivider->enabled || !subdivider->preview ||
            subdivider->maxLevels <= 0 || !subdivider->previewMesh)
            continue;

        const std::vector<Vertex>& vertices = subdivider->previewMesh->GetVertices();
        const std::vector<uint32_t>& indices = subdivider->previewMesh->GetIndices();
        if (vertices.empty() || indices.size() < 3)
            continue;

        const glm::mat4 world = scene.GetWorldMatrix(*entity);
        std::unordered_set<uint64_t> drawnEdges;
        drawnEdges.reserve(indices.size());

        const auto drawEdge = [&](uint32_t first, uint32_t second) {
            if (first >= vertices.size() || second >= vertices.size() || first == second)
                return;
            const uint32_t lo = std::min(first, second);
            const uint32_t hi = std::max(first, second);
            const uint64_t key = (static_cast<uint64_t>(lo) << 32u) | hi;
            if (!drawnEdges.insert(key).second)
                return;

            const glm::vec3 a = glm::vec3(world * glm::vec4(vertices[first].position, 1.0f));
            const glm::vec3 b = glm::vec3(world * glm::vec4(vertices[second].position, 1.0f));
            EditorCameraGizmo::DrawWorldLine(
                drawList, a, b, view, projection, imageMin, imageSize,
                kSubdivisionColor, 1.15f);
        };

        for (size_t i = 0; i + 2 < indices.size(); i += 3) {
            drawEdge(indices[i], indices[i + 1]);
            drawEdge(indices[i + 1], indices[i + 2]);
            drawEdge(indices[i + 2], indices[i]);
        }
    }
}

void EditorApp::FrameEntityInSceneView(Entity& entity) {
    MipsyncEngine::FrameEntityInSceneView(m_Engine->GetScene(), entity, m_SceneCamera, m_LastSceneViewAspect,
                                          m_GameViewSettings.renderWidth, m_GameViewSettings.renderHeight);
}

void EditorApp::DrawCanvasGizmo(const ImVec2& imageMin, const ImVec2& imageSize, const Camera& sceneCamera) {
    if (!m_Preferences.Enabled("gizmoCanvases")) return;
    EditorCanvasGizmo::DrawSceneCanvases(
        m_Engine->GetScene(),
        sceneCamera,
        sceneCamera.GetViewMatrix(),
        sceneCamera.GetProjectionMatrix(),
        imageMin,
        imageSize,
        ImGui::GetWindowDrawList(),
        m_SelectedEntityID,
        m_GameViewSettings.renderWidth,
        m_GameViewSettings.renderHeight);
}

void EditorApp::DrawCameraFrustumGizmo(const ImVec2& imageMin, const ImVec2& imageSize,
                                       const Camera& sceneCamera, uint32_t excludeCameraId) {
    if (!m_Engine)
        return;

    Scene& scene = m_Engine->GetScene();
    Entity* selected = GetSelectedEntity();
    const float aspect = (m_GameViewSettings.renderHeight > 0)
        ? ((float)m_GameViewSettings.renderWidth / (float)m_GameViewSettings.renderHeight)
        : (imageSize.y > 0 ? imageSize.x / imageSize.y : 1.0f);

    for (const auto& entity : scene.GetEntities()) {
        if (!entity || !entity->IsActive() || entity->GetID() == excludeCameraId)
            continue;
        const auto* cameraComp = entity->GetComponent<CameraComponent>();
        if (!cameraComp || !cameraComp->enabled || !entity->HasComponent<TransformComponent>())
            continue;
        const glm::mat4 world = scene.GetWorldMatrix(*entity);
        Camera other = cameraComp->camera;
        other.SyncFromWorldMatrix(glm::vec3(world[3]), world);
        EditorCameraGizmo::DrawFrustum(
            other, glm::inverse(other.GetViewMatrix()), aspect,
            sceneCamera.GetViewMatrix(), sceneCamera.GetProjectionMatrix(),
            imageMin, imageSize, ImGui::GetWindowDrawList(), IsEntitySelected(entity->GetID()));
    }

    // Draw Distance Cull gizmos for active entities in scene
    for (auto& entity : scene.GetEntities()) {
        if (!entity || !entity->IsActive())
            continue;
        auto* cullComp = entity->GetComponent<DistanceCullComponent>();
        if (!cullComp || !cullComp->enabled || cullComp->cullDistance <= 0.0f)
            continue;

        glm::vec3 center(0.0f);
        if (cullComp->targetEntityId != 0) {
            if (const Entity* target = scene.FindEntity(cullComp->targetEntityId)) {
                center = glm::vec3(scene.GetWorldMatrix(*target)[3]);
            } else {
                center = glm::vec3(scene.GetWorldMatrix(*entity)[3]);
            }
        } else {
            center = glm::vec3(scene.GetWorldMatrix(*entity)[3]);
        }

        const bool isSelected = (entity.get() == selected);
        EditorCameraGizmo::DrawDistanceCullGizmo(
            center,
            cullComp->cullDistance,
            sceneCamera.GetViewMatrix(),
            sceneCamera.GetProjectionMatrix(),
            imageMin,
            imageSize,
            ImGui::GetWindowDrawList(),
            isSelected);
    }
}

} // namespace MipsyncEngine
