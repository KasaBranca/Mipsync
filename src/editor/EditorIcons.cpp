#include "EditorIcons.h"
#include "EditorIconSet.h"
#include "EditorTheme.h"
#include "../scene/Scene.h"
#include <cmath>

namespace MipsyncEngine {

namespace {

EditorIcon IconForComponent(const Component& component) {
    if (dynamic_cast<const TransformComponent*>(&component)) return EditorIcon::Transform;
    if (dynamic_cast<const MipsScriptComponent*>(&component)) return EditorIcon::Script;
    if (dynamic_cast<const AudioSourceComponent*>(&component)) return EditorIcon::Audio;
    if (const auto* light = dynamic_cast<const LightComponent*>(&component)) {
        switch (light->type) {
        case LightType::Point: return EditorIcon::Bulb;
        case LightType::Spot: return EditorIcon::Spot;
        default: return EditorIcon::Sun;
        }
    }
    if (dynamic_cast<const CameraComponent*>(&component)) return EditorIcon::Camera;
    if (dynamic_cast<const RigidbodyComponent*>(&component)) return EditorIcon::Rigidbody;
    if (dynamic_cast<const SkinnedMeshRendererComponent*>(&component)) return EditorIcon::Skinned;
    if (dynamic_cast<const MeshRendererComponent*>(&component)) return EditorIcon::Mesh;
    if (const auto* collider = dynamic_cast<const ColliderComponent*>(&component)) {
        switch (collider->shape) {
        case ColliderShape::Sphere: return EditorIcon::ColliderSphere;
        case ColliderShape::Capsule: return EditorIcon::ColliderCapsule;
        case ColliderShape::Mesh: return EditorIcon::ColliderMesh;
        default: return EditorIcon::ColliderBox;
        }
    }
    if (dynamic_cast<const AnimatorComponent*>(&component)) return EditorIcon::Animator;
    if (dynamic_cast<const PostProcessVolumeComponent*>(&component)) return EditorIcon::PostProcess;
    if (dynamic_cast<const UIAudioSpectrumComponent*>(&component)) return EditorIcon::Spectrum;
    if (dynamic_cast<const UITextComponent*>(&component)) return EditorIcon::Text;
    if (dynamic_cast<const UIImageComponent*>(&component)) return EditorIcon::Image;
    if (dynamic_cast<const CanvasComponent*>(&component) ||
        dynamic_cast<const RectTransformComponent*>(&component)) return EditorIcon::Canvas;
    if (dynamic_cast<const UIButtonComponent*>(&component)) return EditorIcon::Button;
    if (dynamic_cast<const UIButtonGroupComponent*>(&component)) return EditorIcon::ButtonGroup;
    if (dynamic_cast<const DistanceCullComponent*>(&component) ||
        dynamic_cast<const FrustumCullComponent*>(&component)) return EditorIcon::Cull;
    if (dynamic_cast<const TerrainComponent*>(&component)) return EditorIcon::Terrain;
    if (dynamic_cast<const MeshSubdividerComponent*>(&component)) return EditorIcon::Subdivide;
    return EditorIcon::Model;
}

void DrawTintedComponentIcon(const Component& component, ImDrawList* dl,
                             ImVec2 center, float size, bool muted) {
    const bool dim = muted || !component.enabled;
    DrawEditorComponentIcon(dl, IconForComponent(component), center, size,
                            dim ? IM_COL32(255, 255, 255, 122) : IM_COL32_WHITE);
}

} // namespace

void DrawComponentIcon(const Component& component, ImDrawList* dl, ImVec2 center, float size) {
    DrawTintedComponentIcon(component, dl, center, size, false);
}

void DrawEntityIcon(Entity& entity, ImDrawList* dl, ImVec2 center, float size,
                    bool muted, bool /*selected*/) {
    // Most descriptive component first, mirroring how users name objects.
    const Component* primary = nullptr;
    auto pick = [&](const Component* component) {
        if (!primary && component) primary = component;
    };
    pick(entity.GetComponent<CameraComponent>());
    pick(entity.GetComponent<LightComponent>());
    pick(entity.GetComponent<SkinnedMeshRendererComponent>());
    pick(entity.GetComponent<TerrainComponent>());
    pick(entity.GetComponent<MeshRendererComponent>());
    pick(entity.GetComponent<AudioSourceComponent>());
    pick(entity.GetComponent<CanvasComponent>());
    pick(entity.GetComponent<UIButtonComponent>());
    pick(entity.GetComponent<UITextComponent>());
    pick(entity.GetComponent<UIImageComponent>());
    pick(entity.GetComponent<PostProcessVolumeComponent>());
    pick(entity.GetComponent<ColliderComponent>());
    pick(entity.GetComponent<MipsScriptComponent>());
    if (primary)
        DrawTintedComponentIcon(*primary, dl, center, size, muted);
    else
        DrawEditorComponentIcon(dl, EditorIcon::Empty, center, size,
                                muted ? IM_COL32(255, 255, 255, 122) : IM_COL32_WHITE);
}

void DrawToolbarIcon(ToolbarIcon icon, ImDrawList* dl, ImVec2 center, float size, ImU32 color) {
    switch (icon) {
    case ToolbarIcon::Statistics: DrawEditorIcon(dl, EditorIcon::Stats, center, size, color); break;
    case ToolbarIcon::Gizmos: DrawEditorIcon(dl, EditorIcon::Gizmos, center, size, color); break;
    case ToolbarIcon::Local: DrawEditorIcon(dl, EditorIcon::Local, center, size, color); break;
    case ToolbarIcon::World: DrawEditorIcon(dl, EditorIcon::World, center, size, color); break;
    }
}

void DrawGizmoIcon(GizmoIcon icon, ImDrawList* drawList, ImVec2 center, float size, ImU32 color) {
    switch (icon) {
    case GizmoIcon::Translate: DrawEditorIcon(drawList, EditorIcon::Move, center, size, color); break;
    case GizmoIcon::Rotate: DrawEditorIcon(drawList, EditorIcon::Rotate, center, size, color); break;
    case GizmoIcon::Scale: DrawEditorIcon(drawList, EditorIcon::Scale, center, size, color); break;
    }
}

bool DrawGizmoIconButton(GizmoIcon icon, ImGuizmo::OPERATION operation, ImGuizmo::OPERATION current, ImGuizmo::OPERATION& selected) {
    const float side = ImGui::GetFrameHeight();
    const ImVec2 buttonSize{ side + 2.0f, side };
    const bool active = current == operation;

    ImGui::PushID(static_cast<int>(operation));
    // Active tool: translucent-blue plate with a white glyph (Figma tool state).
    ImGui::PushStyleColor(ImGuiCol_Button, active ? UiTokens::BgSelected : ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? UiTokens::BgSelected : UiTokens::BgRowHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, active ? UiTokens::BgSelected : UiTokens::BgPressed);
    const bool pressed = ImGui::Button("##gizmo", buttonSize);
    const ImVec2 rectMin = ImGui::GetItemRectMin();
    const ImVec2 rectMax = ImGui::GetItemRectMax();
    const ImVec2 center{ (rectMin.x + rectMax.x) * 0.5f, (rectMin.y + rectMax.y) * 0.5f };
    const ImU32 iconColor = ImGui::ColorConvertFloat4ToU32(
        active ? UiTokens::TextOnBrand : ImGui::IsItemHovered() ? UiTokens::Icon : UiTokens::IconSecondary);
    DrawGizmoIcon(icon, ImGui::GetWindowDrawList(), center, std::round(ImGui::GetFontSize() * 1.25f), iconColor);
    ImGui::PopStyleColor(3);
    ImGui::PopID();

    if (pressed)
        selected = operation;
    return pressed;
}

} // namespace MipsyncEngine
