// Canvas window: a flat, 2D editor for one UI Canvas. The canvas is drawn in
// pixel space at the Game View resolution (as a Screen Space - Overlay canvas
// appears in game); elements are picked, moved and resized here, and
// arranged in the Hierarchy.

#include "EditorApp.h"
#include "../core/Engine.h"
#include "../renderer/Renderer.h"
#include "../scene/Scene.h"
#include "../ui/RectTransform.h"
#include "../ui/UICanvasLayout.h"
#include "../ui/UILayout.h"
#include "../ui/UIRenderer.h"
#include <imgui_internal.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace MipsyncEngine {

namespace {

struct CanvasViewItem {
    Entity* entity = nullptr;
    UIRect rect;
    ImVec2 min, max; // screen
};

constexpr float kHandleRadius = 5.0f;

Entity* FirstCanvas(Scene& scene) {
    for (const auto& entity : scene.GetEntities())
        if (entity->GetComponent<CanvasComponent>())
            return entity.get();
    return nullptr;
}

bool Contains(const ImVec2& min, const ImVec2& max, const ImVec2& p) {
    return p.x >= min.x && p.x <= max.x && p.y >= min.y && p.y <= max.y;
}

/// Resize handles: 0-3 corners (bottom-left, bottom-right, top-right,
/// top-left), 4-7 edges (bottom, right, top, left). Side -1/0/+1 per axis,
/// in layout space (+Y up).
constexpr int kHandleSideX[8] = { -1, 1, 1, -1, 0, 1, 0, -1 };
constexpr int kHandleSideY[8] = { -1, -1, 1, 1, -1, 0, 1, 0 };

ImVec2 HandlePosition(const CanvasViewItem& item, int handle) {
    const int sx = kHandleSideX[handle], sy = kHandleSideY[handle];
    return { sx < 0 ? item.min.x : (sx > 0 ? item.max.x : (item.min.x + item.max.x) * 0.5f),
             sy > 0 ? item.min.y : (sy < 0 ? item.max.y : (item.min.y + item.max.y) * 0.5f) };
}

ImGuiMouseCursor HandleCursor(int handle) {
    if (handle == 4 || handle == 6) return ImGuiMouseCursor_ResizeNS;
    if (handle == 5 || handle == 7) return ImGuiMouseCursor_ResizeEW;
    return (handle == 0 || handle == 2) ? ImGuiMouseCursor_ResizeNESW : ImGuiMouseCursor_ResizeNWSE;
}

bool IsSelfOrDescendant(Scene& scene, Entity* entity, uint32_t rootId) {
    for (int depth = 0; entity && depth < 256; ++depth) {
        if (entity->GetID() == rootId)
            return true;
        entity = entity->GetParentID() ? scene.FindEntity(entity->GetParentID()) : nullptr;
    }
    return false;
}

/// Lines of a rect on one axis: min, center, max.
void RectLines(const UIRect& rect, int axis, float out[3]) {
    out[0] = axis == 0 ? rect.minX : rect.minY;
    out[2] = axis == 0 ? rect.maxX : rect.maxY;
    out[1] = (out[0] + out[2]) * 0.5f;
}

} // namespace

void EditorApp::DrawCanvasViewPanel() {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{ 0, 0 });
    if (!ImGui::Begin("Canvas")) {
        ImGui::End();
        ImGui::PopStyleVar();
        return;
    }

    Scene& scene = m_Engine->GetScene();
    CanvasViewState& view = m_CanvasView;
    Entity* selected = m_SelectedEntityID ? scene.FindEntity(m_SelectedEntityID) : nullptr;
    if (Entity* owner = FindCanvasAncestor(scene, selected))
        view.canvasId = owner->GetID();
    Entity* canvasEntity = view.canvasId ? scene.FindEntity(view.canvasId) : nullptr;
    if (!canvasEntity || !canvasEntity->GetComponent<CanvasComponent>()) {
        canvasEntity = FirstCanvas(scene);
        view.canvasId = canvasEntity ? canvasEntity->GetID() : 0;
    }

    const int layoutW = std::max(m_GameViewSettings.renderWidth, 16);
    const int layoutH = std::max(m_GameViewSettings.renderHeight, 16);

    // Toolbar.
    ImGui::Dummy(ImVec2(0.0f, 2.0f));
    ImGui::Indent(8.0f);
    if (!canvasEntity) {
        ImGui::TextDisabled("No Canvas in the scene. Create one from the Hierarchy (UI > Canvas).");
        ImGui::Unindent(8.0f);
        ImGui::End();
        ImGui::PopStyleVar();
        return;
    }
    const auto* tag = canvasEntity->GetComponent<TagComponent>();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(tag ? tag->tag.c_str() : "Canvas");
    ImGui::SameLine();
    ImGui::TextDisabled("%d x %d", layoutW, layoutH);
    ImGui::SameLine();
    if (ImGui::SmallButton("Fit")) {
        view.zoom = 0.0f;
        view.pan = ImVec2(0.0f, 0.0f);
    }
    ImGui::Unindent(8.0f);

    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    const ImVec2 areaMin = ImGui::GetCursorScreenPos();
    const ImVec2 area = ImGui::GetContentRegionAvail();
    if (area.x < 8.0f || area.y < 8.0f) {
        ImGui::End();
        ImGui::PopStyleVar();
        return;
    }
    const ImVec2 areaMax(areaMin.x + area.x, areaMin.y + area.y);
    const float fit = std::min(area.x / layoutW, area.y / layoutH) * 0.94f;
    const float scale = view.zoom > 0.0f ? view.zoom : fit;
    const ImVec2 imageSize(layoutW * scale, layoutH * scale);
    const ImVec2 imageMin(areaMin.x + (area.x - imageSize.x) * 0.5f + view.pan.x,
                          areaMin.y + (area.y - imageSize.y) * 0.5f + view.pan.y);
    const ImVec2 imageMax(imageMin.x + imageSize.x, imageMin.y + imageSize.y);

    // Render the canvas flat at the Game View resolution.
    if (m_CanvasViewFBO.GetWidth() != layoutW || m_CanvasViewFBO.GetHeight() != layoutH)
        m_CanvasViewFBO.Resize(layoutW, layoutH);
    {
        GLint viewport[4];
        glGetIntegerv(GL_VIEWPORT, viewport);
        m_CanvasViewFBO.Bind();
        glViewport(0, 0, layoutW, layoutH);
        glClearColor(0.20f, 0.21f, 0.23f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        m_Engine->GetUIRenderer().RenderCanvasFlat(scene, canvasEntity->GetID(), layoutW, layoutH,
                                                   &m_CanvasViewFBO);
        Renderer::RestoreDefaultOpenGLState();
        glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    }

    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(areaMin, areaMax, true);
    draw->AddRectFilled(areaMin, areaMax, IM_COL32(28, 28, 30, 255));
    draw->AddImage((ImTextureID)(intptr_t)m_CanvasViewFBO.GetColorAttachment(), imageMin, imageMax,
                   ImVec2{ 0, 1 }, ImVec2{ 1, 0 });
    draw->AddRect(imageMin, imageMax, IM_COL32(255, 255, 255, 90));

    // Element rects, in draw order (last = on top).
    auto* canvas = canvasEntity->GetComponent<CanvasComponent>();
    const float scaleFactor = std::max(ComputeCanvasScaleFactor(*canvas, layoutW, layoutH), 0.0001f);
    UILayoutContext ctx;
    ctx.viewportWidth = static_cast<float>(layoutW);
    ctx.viewportHeight = static_cast<float>(layoutH);
    ctx.scaleFactor = scaleFactor;
    ctx.pixelSpace = true;
    std::vector<CanvasViewItem> items;
    VisitCanvasUI(scene, *canvasEntity, *canvas, ctx, [&](Entity& entity, const UIRect& rect) {
        CanvasViewItem item;
        item.entity = &entity;
        item.rect = rect;
        UIRectToScreenOverlay(rect, ctx.viewportWidth, ctx.viewportHeight, imageMin, imageSize, item.min,
                              item.max);
        items.push_back(item);
    });
    const CanvasViewItem* selectedItem = nullptr;
    for (const CanvasViewItem& item : items) {
        if (item.entity == canvasEntity)
            continue;
        if (item.entity->GetID() == m_SelectedEntityID)
            selectedItem = &item;
        else
            draw->AddRect(item.min, item.max, IM_COL32(255, 255, 255, 55));
    }

    // Interaction.
    ImGui::InvisibleButton("##canvas_area", area,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    const bool editable = !m_IsPlaying || m_IsPaused;

    const bool snapping = !(io.KeyCtrl || io.KeySuper); // Cmd/Ctrl: no snapping
    auto hoveredHandle = [&]() -> int {
        if (!selectedItem || selectedItem->entity == canvasEntity)
            return -1;
        const float grab = kHandleRadius + 2.0f;
        for (int handle = 0; handle < 4; ++handle) {
            const ImVec2 p = HandlePosition(*selectedItem, handle);
            if (std::abs(mouse.x - p.x) <= grab && std::abs(mouse.y - p.y) <= grab)
                return handle;
        }
        // Edges can be grabbed anywhere along their length, like Figma.
        const ImVec2 mn = selectedItem->min, mx = selectedItem->max;
        const bool inX = mouse.x > mn.x + grab && mouse.x < mx.x - grab;
        const bool inY = mouse.y > mn.y + grab && mouse.y < mx.y - grab;
        if (inX && std::abs(mouse.y - mx.y) <= 4.0f) return 4;
        if (inY && std::abs(mouse.x - mx.x) <= 4.0f) return 5;
        if (inX && std::abs(mouse.y - mn.y) <= 4.0f) return 6;
        if (inY && std::abs(mouse.x - mn.x) <= 4.0f) return 7;
        return -1;
    };
    auto pick = [&]() -> Entity* {
        for (auto it = items.rbegin(); it != items.rend(); ++it)
            if (it->entity != canvasEntity && Contains(it->min, it->max, mouse))
                return it->entity;
        return canvasEntity;
    };

    if (ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        view.dragMode = CanvasViewState::DragNone;
        const int handle = editable ? hoveredHandle() : -1;
        Entity* target = handle >= 0 ? selectedItem->entity : pick();
        if (target->GetID() != m_SelectedEntityID) {
            SelectSingleEntity(target->GetID());
            selectedItem = nullptr;
            for (const CanvasViewItem& item : items)
                if (item.entity == target)
                    selectedItem = &item;
        }
        auto* rectTransform = target->GetComponent<RectTransformComponent>();
        if (editable && rectTransform && target != canvasEntity && selectedItem) {
            view.dragMode = handle >= 0 ? CanvasViewState::DragResize : CanvasViewState::DragMove;
            ++view.dragSerial; // each drag is its own undo step
            RecordUndoSnapshot();
            view.dragCorner = handle;
            view.dragEntityId = target->GetID();
            view.dragStartMouse = mouse;
            view.startAnchored = rectTransform->anchoredPosition;
            view.startSizeDelta = rectTransform->sizeDelta;
            view.startRectMin = { selectedItem->rect.minX, selectedItem->rect.minY };
            view.startRectMax = { selectedItem->rect.maxX, selectedItem->rect.maxY };
        }
    }

    // Snap targets: the canvas and every other element (not the dragged one
    // or its children): their edges and centers.
    struct SnapGuide { int axis; float value; float from, to; };
    std::vector<SnapGuide> guides;
    const float snapDistance = 6.0f / scale; // layout pixels
    auto snapTargets = [&](uint32_t draggedId) {
        std::vector<const CanvasViewItem*> targets;
        for (const CanvasViewItem& item : items)
            if (!IsSelfOrDescendant(scene, item.entity, draggedId))
                targets.push_back(&item);
        return targets;
    };
    // Best offset moving any of `lines` onto a target line on `axis`.
    auto snapOffset = [&](const std::vector<const CanvasViewItem*>& targets, int axis,
                          const float* lines, int lineCount, float& outOffset) {
        bool found = false;
        float best = snapDistance;
        for (const CanvasViewItem* target : targets) {
            float values[3];
            RectLines(target->rect, axis, values);
            for (float value : values)
                for (int i = 0; i < lineCount; ++i) {
                    const float d = value - lines[i];
                    if (std::abs(d) <= best) {
                        best = std::abs(d);
                        outOffset = d;
                        found = true;
                    }
                }
        }
        return found;
    };

    if (ImGui::IsItemActive() && view.dragMode != CanvasViewState::DragNone &&
        ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        Entity* entity = scene.FindEntity(view.dragEntityId);
        auto* rectTransform = entity ? entity->GetComponent<RectTransformComponent>() : nullptr;
        if (rectTransform) {
            const auto targets = snapping ? snapTargets(view.dragEntityId)
                                          : std::vector<const CanvasViewItem*>{};
            // Screen pixels -> whole layout pixels (+Y up).
            glm::vec2 delta(std::round((mouse.x - view.dragStartMouse.x) / scale),
                            std::round(-(mouse.y - view.dragStartMouse.y) / scale));
            glm::vec2 newMin = view.startRectMin, newMax = view.startRectMax;
            if (view.dragMode == CanvasViewState::DragMove) {
                if (io.KeyShift) { // constrain to the dominant axis
                    if (std::abs(delta.x) > std::abs(delta.y)) delta.y = 0.0f;
                    else delta.x = 0.0f;
                }
                for (int axis = 0; axis < 2; ++axis) {
                    if (io.KeyShift && delta[axis] == 0.0f)
                        continue;
                    const float lo = view.startRectMin[axis] + delta[axis];
                    const float hi = view.startRectMax[axis] + delta[axis];
                    const float lines[3] = { lo, (lo + hi) * 0.5f, hi };
                    float offset = 0.0f;
                    if (snapOffset(targets, axis, lines, 3, offset))
                        delta[axis] += offset;
                }
                newMin += delta;
                newMax += delta;
            } else {
                const int handle = view.dragCorner;
                const int side[2] = { kHandleSideX[handle], kHandleSideY[handle] };
                const glm::vec2 startSize = view.startRectMax - view.startRectMin;
                for (int axis = 0; axis < 2; ++axis) {
                    if (side[axis] == 0)
                        continue;
                    float edge = (side[axis] > 0 ? view.startRectMax[axis] : view.startRectMin[axis]) + delta[axis];
                    float offset = 0.0f;
                    if (!(io.KeyShift && handle < 4) && snapOffset(targets, axis, &edge, 1, offset))
                        edge += offset;
                    if (side[axis] > 0) newMax[axis] = std::max(edge, newMin[axis] + 1.0f);
                    else newMin[axis] = std::min(edge, newMax[axis] - 1.0f);
                }
                if (io.KeyShift && handle < 4 && startSize.x > 0.0f && startSize.y > 0.0f) {
                    // Keep the aspect ratio: follow the larger relative change.
                    const glm::vec2 size = newMax - newMin;
                    const float s = std::max(size.x / startSize.x, size.y / startSize.y);
                    const glm::vec2 keep = startSize * s;
                    if (side[0] > 0) newMax.x = newMin.x + keep.x; else newMin.x = newMax.x - keep.x;
                    if (side[1] > 0) newMax.y = newMin.y + keep.y; else newMin.y = newMax.y - keep.y;
                }
                if (io.KeyAlt) { // resize around the center
                    for (int axis = 0; axis < 2; ++axis) {
                        if (side[axis] > 0) newMin[axis] = view.startRectMin[axis] - (newMax[axis] - view.startRectMax[axis]);
                        if (side[axis] < 0) newMax[axis] = view.startRectMax[axis] - (newMin[axis] - view.startRectMin[axis]);
                    }
                }
            }
            const glm::vec2 deltaMin = newMin - view.startRectMin;
            const glm::vec2 deltaMax = newMax - view.startRectMax;
            const glm::vec2 pivot = rectTransform->pivot;
            rectTransform->sizeDelta = view.startSizeDelta + (deltaMax - deltaMin) / scaleFactor;
            rectTransform->anchoredPosition =
                view.startAnchored + (deltaMin * (1.0f - pivot) + deltaMax * pivot) / scaleFactor;
            m_PointerEditGesture = (uint64_t(2) << 56) | (uint64_t(view.dragSerial & 0xFFFFFF) << 32) |
                                   view.dragEntityId;

            // Guides: every target line the new rect lines up with.
            const UIRect moved{ newMin.x, newMin.y, newMax.x, newMax.y };
            for (int axis = 0; axis < 2; ++axis) {
                float lines[3];
                RectLines(moved, axis, lines);
                for (const CanvasViewItem* target : targets) {
                    float values[3];
                    RectLines(target->rect, axis, values);
                    for (float value : values)
                        for (float line : lines)
                            if (std::abs(value - line) < 0.01f) {
                                const int other = 1 - axis;
                                const float a0 = other == 0 ? std::min(moved.minX, target->rect.minX)
                                                            : std::min(moved.minY, target->rect.minY);
                                const float a1 = other == 0 ? std::max(moved.maxX, target->rect.maxX)
                                                            : std::max(moved.maxY, target->rect.maxY);
                                guides.push_back({ axis, value, a0, a1 });
                            }
                }
            }
        }
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        view.dragMode = CanvasViewState::DragNone;

    // Pan (right / middle drag) and zoom (wheel, around the pointer).
    if (ImGui::IsItemActive() &&
        (ImGui::IsMouseDragging(ImGuiMouseButton_Right, 0.0f) ||
         ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f))) {
        if (view.zoom <= 0.0f)
            view.zoom = fit;
        view.pan.x += io.MouseDelta.x;
        view.pan.y += io.MouseDelta.y;
    }
    if (hovered && io.MouseWheel != 0.0f) {
        const float newScale = std::clamp(scale * std::pow(1.15f, io.MouseWheel), 0.05f, 16.0f);
        const ImVec2 newSize(layoutW * newScale, layoutH * newScale);
        const ImVec2 newMin(mouse.x - (mouse.x - imageMin.x) * newScale / scale,
                            mouse.y - (mouse.y - imageMin.y) * newScale / scale);
        view.zoom = newScale;
        view.pan = ImVec2(newMin.x - (areaMin.x + (area.x - newSize.x) * 0.5f),
                          newMin.y - (areaMin.y + (area.y - newSize.y) * 0.5f));
    }

    // Arrow keys nudge the selection by one layout pixel (Shift: 10).
    if (editable && ImGui::IsWindowFocused() && !io.WantTextInput && selectedItem &&
        selectedItem->entity != canvasEntity) {
        if (auto* rectTransform = selectedItem->entity->GetComponent<RectTransformComponent>()) {
            const float step = io.KeyShift ? 10.0f : 1.0f;
            glm::vec2 nudge(0.0f);
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) nudge.x -= step;
            if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) nudge.x += step;
            if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) nudge.y += step;
            if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) nudge.y -= step;
            if (nudge != glm::vec2(0.0f)) {
                RecordUndoSnapshot();
                rectTransform->anchoredPosition += nudge;
            }
        }
    }

    // Layout point -> screen.
    auto toScreen = [&](float x, float y) {
        return ImVec2(imageMin.x + x / layoutW * imageSize.x, imageMin.y + (1.0f - y / layoutH) * imageSize.y);
    };
    const ImU32 guideColor = IM_COL32(242, 72, 34, 255);
    for (const SnapGuide& guide : guides) {
        const ImVec2 a = guide.axis == 0 ? toScreen(guide.value, guide.from) : toScreen(guide.from, guide.value);
        const ImVec2 b = guide.axis == 0 ? toScreen(guide.value, guide.to) : toScreen(guide.to, guide.value);
        draw->AddLine(a, b, guideColor, 1.0f);
        for (const ImVec2& end : { a, b }) { // Figma-style end marks
            draw->AddLine(ImVec2(end.x - 3, end.y - 3), ImVec2(end.x + 3, end.y + 3), guideColor);
            draw->AddLine(ImVec2(end.x - 3, end.y + 3), ImVec2(end.x + 3, end.y - 3), guideColor);
        }
    }

    // Selection outline, handles and labels (drawn last, over everything).
    if (selectedItem && selectedItem->entity != canvasEntity) {
        // The selection's rect may have changed this frame: recompute it.
        CanvasViewItem current = *selectedItem;
        VisitCanvasUI(scene, *canvasEntity, *canvas, ctx, [&](Entity& entity, const UIRect& rect) {
            if (&entity == current.entity) {
                current.rect = rect;
                UIRectToScreenOverlay(rect, ctx.viewportWidth, ctx.viewportHeight, imageMin, imageSize,
                                      current.min, current.max);
            }
        });
        const ImU32 accent = IM_COL32(24, 160, 251, 255);
        draw->AddRect(current.min, current.max, accent, 0.0f, 0, 1.5f);
        if (editable) {
            const int active = view.dragMode == CanvasViewState::DragResize ? view.dragCorner
                             : (hovered ? hoveredHandle() : -1);
            for (int handle = 0; handle < 4; ++handle) {
                const ImVec2 p = HandlePosition(current, handle);
                const float r = kHandleRadius - 1.0f;
                draw->AddRectFilled(ImVec2(p.x - r, p.y - r), ImVec2(p.x + r, p.y + r), IM_COL32(255, 255, 255, 255));
                draw->AddRect(ImVec2(p.x - r, p.y - r), ImVec2(p.x + r, p.y + r), accent, 0.0f, 0, 1.5f);
            }
            if (active >= 0)
                ImGui::SetMouseCursor(HandleCursor(active));
            else if (view.dragMode == CanvasViewState::DragMove)
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        }
        if (const auto* selectedTag = current.entity->GetComponent<TagComponent>()) {
            const ImVec2 labelPos(current.min.x, current.min.y - ImGui::GetTextLineHeight() - 3.0f);
            draw->AddText(labelPos, accent, selectedTag->tag.c_str());
        }
        // Size badge under the selection, like Figma.
        char size[64];
        std::snprintf(size, sizeof(size), "%g \xC3\x97 %g", std::round(current.rect.Width() * 10.0f) / 10.0f,
                      std::round(current.rect.Height() * 10.0f) / 10.0f);
        const ImVec2 textSize = ImGui::CalcTextSize(size);
        const ImVec2 badgeMin((current.min.x + current.max.x - textSize.x) * 0.5f - 5.0f, current.max.y + 6.0f);
        const ImVec2 badgeMax(badgeMin.x + textSize.x + 10.0f, badgeMin.y + textSize.y + 4.0f);
        draw->AddRectFilled(badgeMin, badgeMax, accent, 3.0f);
        draw->AddText(ImVec2(badgeMin.x + 5.0f, badgeMin.y + 2.0f), IM_COL32(255, 255, 255, 255), size);
    }
    draw->PopClipRect();

    ImGui::End();
    ImGui::PopStyleVar();
}

} // namespace MipsyncEngine
