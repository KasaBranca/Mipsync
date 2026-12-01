#include "EditorAnimatorControllerInspector.h"
#include "EditorAnimatorUi.h"
#include "EditorAnimatorGraph.h"
#include "EditorApp.h"
#include "../core/Engine.h"
#include "EditorTheme.h"
#include "EditorMenu.h"
#include "EditorToolbar.h"
#include "AssetBrowserPanel.h"
#include "../animation/AnimatorControllerIO.h"
#include "../animation/AnimatorRuntime.h"
#include "../animation/SkeletalModel.h"
#include "../scene/Scene.h"
#include "../renderer/Texture.h"
#include "../assets/AssetManager.h"
#include "../core/Log.h"
#include <imgui.h>
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <memory>
#include <string>
#include <unordered_set>

namespace MipsyncEngine {

namespace {

std::string DefaultControllerRelForModel(const std::string& modelPath) {
    const size_t slash = modelPath.find_last_of('/');
    std::string base = slash == std::string::npos ? modelPath : modelPath.substr(slash + 1);
    const size_t dot = base.find_last_of('.');
    if (dot != std::string::npos)
        base = base.substr(0, dot);
    if (base.empty())
        base = "Controller";
    return "assets/animations/" + base + ".ncontroller";
}

} // namespace

void CommitAnimatorController(const std::string& projectRelPath, AnimatorControllerAsset& asset,
                              Scene* scene) {
    if (asset.defaultState.empty() && !asset.states.empty())
        asset.defaultState = asset.states[0].name;
    std::string err;
    if (SaveAnimatorController(AssetManager::Get().ToAbsolute(projectRelPath), asset, err)) {
        AssetManager::Get().DropAnimatorController(projectRelPath);
        if (scene)
            ReloadAnimatorsUsingController(*scene, projectRelPath);
        MIPSYNC_INFO("Animator controller saved: {}", projectRelPath);
    } else {
        MIPSYNC_WARN("Animator controller save failed: {}", err);
    }
}

std::vector<std::string> LoadAnimationClipNames(const std::string& modelProjectPath) {
    if (modelProjectPath.empty())
        return {};
    auto model = AssetManager::Get().GetSkeletalModel(modelProjectPath);
    if (!model)
        return {};
    return model->animationNames;
}

bool AnimatorStateUsesClip(const AnimatorControllerAsset& asset, const std::string& clipName) {
    for (const auto& st : asset.states) {
        if (st.clipName == clipName)
            return true;
    }
    return false;
}

std::string MakeUniqueAnimatorStateName(const AnimatorControllerAsset& asset,
                                        const std::string& preferredIn) {
    const std::string preferred = preferredIn;
    auto nameTaken = [&](const std::string& candidate) {
        for (const auto& st : asset.states) {
            if (st.name == candidate)
                return true;
        }
        return false;
    };

    const std::string base = preferred.empty() ? "New State" : preferred;
    if (!nameTaken(base))
        return base;

    for (int suffix = 2; suffix < 10000; ++suffix) {
        const std::string candidate = base + " (" + std::to_string(suffix) + ")";
        if (!nameTaken(candidate))
            return candidate;
    }
    return base + "_" + std::to_string(asset.states.size());
}

bool StateUsesAnimStack(const AnimatorControllerAsset& asset, const std::string& modelPath,
                        int stackIndex) {
    if (stackIndex < 0 || modelPath.empty())
        return false;
    for (const auto& st : asset.states) {
        if (st.clipStackIndex != stackIndex)
            continue;
        const std::string stModel =
            st.clipSourceModelPath.empty() ? asset.sourceModelPath : st.clipSourceModelPath;
        if (stModel == modelPath)
            return true;
    }
    return false;
}

void AddAnimatorStateForClip(AnimatorControllerAsset& asset, const std::string& clipName,
                              glm::vec2 graphPosition, int clipStackIndex) {
    if (clipName.empty())
        return;

    AnimatorStateDef st{};
    st.name = MakeUniqueAnimatorStateName(asset, clipName);
    st.clipName = clipName;
    st.clipSourceModelPath = asset.sourceModelPath;
    st.clipStackIndex = clipStackIndex;
    if (st.clipStackIndex < 0 && !asset.sourceModelPath.empty()) {
        if (const auto model = AssetManager::Get().GetSkeletalModel(asset.sourceModelPath))
            st.clipStackIndex = model->ClipStackIndex(clipName);
    }
    if (graphPosition.x >= 0.0f && graphPosition.y >= 0.0f) {
        st.graphPosition = graphPosition;
    } else {
        st.graphPosition = glm::vec2(40.0f + static_cast<float>(asset.states.size()) * 40.0f,
                                     40.0f + static_cast<float>(asset.states.size()) * 20.0f);
    }
    asset.states.push_back(st);
    if (asset.defaultState.empty())
        asset.defaultState = st.name;
}

void ImportAllAnimatorClipsAsStatesAt(AnimatorControllerAsset& asset,
                                      const std::vector<std::string>& clips, glm::vec2 origin,
                                      bool& changed) {
    const size_t before = asset.states.size();
    float x = 0.0f;
    float y = 0.0f;
    const auto model = asset.sourceModelPath.empty()
        ? nullptr
        : AssetManager::Get().GetSkeletalModel(asset.sourceModelPath);

    for (const std::string& clip : clips) {
        const int stackIdx = model ? model->ClipStackIndex(clip) : -1;
        if (stackIdx >= 0 && StateUsesAnimStack(asset, asset.sourceModelPath, stackIdx))
            continue;
        if (stackIdx < 0 && AnimatorStateUsesClip(asset, clip))
            continue;
        AddAnimatorStateForClip(asset, clip, origin + glm::vec2(x, y), stackIdx);
        x += 220.0f;
        if (x > 660.0f) {
            x = 0.0f;
            y += 90.0f;
        }
    }
    if (asset.states.size() != before)
        changed = true;
}

void ImportAllAnimatorClipsAsStates(AnimatorControllerAsset& asset,
                                    const std::vector<std::string>& clips, bool& changed) {
    ImportAllAnimatorClipsAsStatesAt(asset, clips, glm::vec2{ 40.0f, 40.0f }, changed);
}

bool ApplyAnimatorModelToController(AnimatorControllerAsset& asset,
                                    const std::string& modelProjectPath,
                                    std::vector<std::string>& outClips, glm::vec2 graphOrigin,
                                    bool& changed) {
    if (modelProjectPath.empty())
        return false;

    asset.sourceModelPath = modelProjectPath;
    outClips = LoadAnimationClipNames(modelProjectPath);
    if (outClips.empty())
        return false;

    ImportAllAnimatorClipsAsStatesAt(asset, outClips, graphOrigin, changed);
    changed = true;
    return true;
}

bool DrawAnimatorClipField(const char* label, std::string& clipName, int& clipStackIndex,
                           std::string* clipSourceModelPath, const std::string& modelProjectPath,
                           const std::shared_ptr<SkeletalModelAsset>& model,
                           const std::vector<std::string>& clips, bool& changed,
                           bool showCustomName) {
    if (model && !model->animationNames.empty()) {
        std::string preview = clipName.empty() ? "<select clip>" : clipName;
        if (clipStackIndex >= 0)
            preview += " [stack " + std::to_string(clipStackIndex) + "]";
        if (EditorDropdown::BeginCombo(label, preview.c_str())) {
            for (size_t i = 0; i < model->animationNames.size(); ++i) {
                const std::string& clip = model->animationNames[i];
                const int stack = static_cast<int>(model->animationStackIndices[i]);
                const bool selected = clip == clipName && clipStackIndex == stack;
                const std::string row = clip + "  [stack " + std::to_string(stack) + "]";
                if (EditorDropdown::Selectable(row.c_str(), selected)) {
                    clipName = clip;
                    clipStackIndex = stack;
                    if (clipSourceModelPath && !modelProjectPath.empty())
                        *clipSourceModelPath = modelProjectPath;
                    changed = true;
                }
            }
            EditorDropdown::EndCombo();
        }
    } else if (clips.empty()) {
        char clipBuf[256] = {};
        std::strncpy(clipBuf, clipName.c_str(), sizeof(clipBuf) - 1);
        if (ImGui::InputText(label, clipBuf, sizeof(clipBuf))) {
            clipName = clipBuf;
            clipStackIndex = -1;
            if (clipSourceModelPath)
                clipSourceModelPath->clear();
            changed = true;
            return true;
        }
        return false;
    } else {
        const char* preview = clipName.empty() ? "<select clip>" : clipName.c_str();
        if (EditorDropdown::BeginCombo(label, preview)) {
            for (const std::string& clip : clips) {
                if (EditorDropdown::Selectable(clip.c_str(), clip == clipName)) {
                    clipName = clip;
                    clipStackIndex = -1;
                    if (clipSourceModelPath)
                        clipSourceModelPath->clear();
                    changed = true;
                }
            }
            EditorDropdown::EndCombo();
        }
    }

    if (!showCustomName)
        return changed;
    char clipBuf[256] = {};
    std::strncpy(clipBuf, clipName.c_str(), sizeof(clipBuf) - 1);
    ImGui::TextColored(EditorTheme::TextSecondary, "Custom Clip Name");
    if (ImGui::InputText("##CustomClipName", clipBuf, sizeof(clipBuf))) {
        clipName = clipBuf;
        changed = true;
    }
    return changed;
}

namespace {

bool RenameAnimatorParameter(AnimatorControllerAsset& asset, size_t index, const std::string& next) {
    if (index >= asset.parameters.size() || next.empty())
        return false;
    auto& p = asset.parameters[index];
    if (next == p.name)
        return false;
    const bool duplicate = std::any_of(asset.parameters.begin(), asset.parameters.end(),
        [&](const AnimatorParameterDef& other) { return &other != &p && other.name == next; });
    if (duplicate)
        return false;
    const std::string old = p.name;
    p.name = next;
    for (auto& transition : asset.transitions)
        for (auto& condition : transition.conditions)
            if (condition.parameter == old)
                condition.parameter = next;
    return true;
}

void SetAnimatorParameterType(AnimatorControllerAsset& asset, size_t index, AnimatorParamType type) {
    auto& p = asset.parameters[index];
    p.type = type;
    const bool flag = type == AnimatorParamType::Bool || type == AnimatorParamType::Trigger;
    for (auto& transition : asset.transitions)
        for (auto& condition : transition.conditions)
            if (condition.parameter == p.name)
                condition.mode = flag ? AnimatorConditionMode::IfTrue : AnimatorConditionMode::Greater;
}

std::string UniqueAnimatorParameterName(const AnimatorControllerAsset& asset, const std::string& preferred) {
    auto used = [&](const std::string& candidate) {
        return std::any_of(asset.parameters.begin(), asset.parameters.end(),
                           [&](const AnimatorParameterDef& p) { return p.name == candidate; });
    };
    if (!used(preferred))
        return preferred;
    for (int suffix = 1; suffix < 10000; ++suffix) {
        std::string candidate = preferred + " " + std::to_string(suffix);
        if (!used(candidate))
            return candidate;
    }
    return preferred + " New";
}

constexpr AnimatorParamType kParameterTypes[] = {
    AnimatorParamType::Float, AnimatorParamType::Int, AnimatorParamType::Bool, AnimatorParamType::Trigger,
};

// Menu row with a colored type badge.
bool ParameterTypeMenuItem(AnimatorParamType type, bool selected = false) {
    const std::string label = std::string("      ") + AnimatorUi::ParameterTypeName(type);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool clicked = EditorMenu::MenuItem(label.c_str(), nullptr, selected);
    const float h = ImGui::GetItemRectSize().y;
    const float badge = std::round(ImGui::GetFontSize() * 1.05f);
    AnimatorUi::DrawParameterBadge(ImGui::GetWindowDrawList(),
                                   ImVec2(ImGui::GetItemRectMin().x + 8.0f, at.y + std::floor((h - badge) * 0.5f)),
                                   badge, type);
    return clicked;
}

} // namespace

void DrawAnimatorParametersSidebar(AnimatorControllerAsset& asset, bool& changed) {
    using namespace AnimatorUi;
    static int selectedParameter = -1;
    static int renamingParameter = -1;
    static bool focusRename = false;
    static char renameBuf[96] = {};
    static ImGuiTextFilter nameFilter;
    selectedParameter = std::clamp(selectedParameter, -1, static_cast<int>(asset.parameters.size()) - 1);
    if (renamingParameter >= static_cast<int>(asset.parameters.size()))
        renamingParameter = -1;

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float fontSize = ImGui::GetFontSize();
    const float rowH = std::round(fontSize * 2.0f);
    const float btn = ImGui::GetFrameHeight();
    int paramRemove = -1;
    int paramDuplicate = -1;

    auto addParameter = [&](AnimatorParamType type) {
        AnimatorParameterDef parameter{};
        parameter.name = UniqueAnimatorParameterName(asset, ParameterTypeName(type));
        parameter.type = type;
        asset.parameters.push_back(std::move(parameter));
        selectedParameter = static_cast<int>(asset.parameters.size()) - 1;
        renamingParameter = selectedParameter;
        std::strncpy(renameBuf, asset.parameters.back().name.c_str(), sizeof(renameBuf) - 1);
        focusRename = true;
        changed = true;
    };
    auto beginRename = [&](int index) {
        renamingParameter = index;
        selectedParameter = index;
        std::memset(renameBuf, 0, sizeof(renameBuf));
        std::strncpy(renameBuf, asset.parameters[static_cast<size_t>(index)].name.c_str(), sizeof(renameBuf) - 1);
        focusRename = true;
    };

    // ── Header: title, count, add ─────────────────────────────────────────
    {
        const ImVec2 start = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x;
        ImGui::AlignTextToFramePadding();
        ImGui::PushFont(EditorTheme::FontSemiBold());
        ImGui::TextUnformatted("Parameters");
        ImGui::PopFont();
        if (!asset.parameters.empty()) {
            ImGui::SameLine(0.0f, 6.0f);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(UiTokens::TextTertiary, "%d", static_cast<int>(asset.parameters.size()));
        }
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::SetCursorScreenPos(ImVec2(start.x + width - btn, start.y));
        if (IconButton("##add_parameter", EditorIcon::Plus, ImVec2(btn, btn), "Add parameter"))
            ImGui::OpenPopup("##AddAnimatorParameter");
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 6.0f));
        if (EditorMenu::BeginPopup("##AddAnimatorParameter")) {
            for (const AnimatorParamType type : kParameterTypes)
                if (ParameterTypeMenuItem(type))
                    addParameter(type);
            EditorMenu::EndPopup();
        }
        ImGui::PopStyleVar();
    }

    // ── Search ─────────────────────────────────────────────────────────────
    if (!asset.parameters.empty()) {
        ImGui::Dummy(ImVec2(0.0f, 2.0f));
        const float iconSize = IconSize();
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                            ImVec2(iconSize + 12.0f, ImGui::GetStyle().FramePadding.y));
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::InputTextWithHint("##ParameterSearch", "Search", nameFilter.InputBuf,
                                     sizeof(nameFilter.InputBuf)))
            nameFilter.Build();
        ImGui::PopStyleVar();
        DrawEditorIcon(dl, EditorIcon::Search, ImVec2(at.x + 6.0f + iconSize * 0.5f, at.y + btn * 0.5f),
                       iconSize, U32(UiTokens::IconTertiary));
        ImGui::Dummy(ImVec2(0.0f, 2.0f));
    }

    // ── Rows ───────────────────────────────────────────────────────────────
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 2.0f));
    for (size_t i = 0; i < asset.parameters.size(); ++i) {
        auto& p = asset.parameters[i];
        if (!nameFilter.PassFilter(p.name.c_str()))
            continue;
        const int index = static_cast<int>(i);
        ImGui::PushID(index);
        const bool selected = selectedParameter == index;
        const bool renaming = renamingParameter == index;
        const ImVec2 rowMin = ImGui::GetCursorScreenPos();
        const float rowWidth = ImGui::GetContentRegionAvail().x;
        const ImVec2 rowMax(rowMin.x + rowWidth, rowMin.y + rowH);
        const float valueWidth = std::clamp(std::floor(rowWidth * 0.34f), 44.0f, 72.0f);
        const float valueX = rowMax.x - valueWidth - 4.0f;
        const float badge = std::round(fontSize * 1.05f);
        const float nameX = rowMin.x + 8.0f + badge + 8.0f;

        ImGui::SetNextItemAllowOverlap();
        ImGui::InvisibleButton("##row", ImVec2(rowWidth, rowH));
        const bool rowHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenOverlappedByItem);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left) || ImGui::IsItemClicked(ImGuiMouseButton_Right))
            selectedParameter = index;
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            beginRename(index);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal) && !renaming)
            ImGui::SetTooltip("%s  (%s)\nDouble-click to rename \xC2\xB7 right-click for more",
                              p.name.c_str(), ParameterTypeName(p.type));
        if (EditorMenu::BeginPopupContextItem("##ParameterActions")) {
            if (EditorMenu::MenuItem("Rename")) beginRename(index);
            if (EditorMenu::BeginMenu("Type")) {
                for (const AnimatorParamType type : kParameterTypes)
                    if (ParameterTypeMenuItem(type, p.type == type) && p.type != type) {
                        SetAnimatorParameterType(asset, i, type);
                        changed = true;
                    }
                EditorMenu::EndMenu();
            }
            if (EditorMenu::MenuItem("Duplicate")) paramDuplicate = index;
            ImGui::Separator();
            if (EditorMenu::MenuItem("Delete", "Del")) paramRemove = index;
            EditorMenu::EndPopup();
        }

        if (selected || rowHovered)
            dl->AddRectFilled(rowMin, rowMax, U32(selected ? UiTokens::BgSelected : UiTokens::BgRowHover),
                              EditorTheme::ShapeCornerSmall);
        DrawParameterBadge(dl, ImVec2(rowMin.x + 8.0f, rowMin.y + std::floor((rowH - badge) * 0.5f)), badge, p.type);

        if (renaming) {
            ImGui::SetCursorScreenPos(ImVec2(nameX - 4.0f, rowMin.y + std::floor((rowH - btn) * 0.5f)));
            ImGui::SetNextItemWidth(valueX - nameX);
            if (focusRename) {
                ImGui::SetKeyboardFocusHere();
                focusRename = false;
            }
            const bool enter = ImGui::InputText("##rename", renameBuf, sizeof(renameBuf),
                                                ImGuiInputTextFlags_EnterReturnsTrue |
                                                ImGuiInputTextFlags_AutoSelectAll);
            if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                renamingParameter = -1;
            } else if (enter || ImGui::IsItemDeactivated()) {
                changed |= RenameAnimatorParameter(asset, i, renameBuf);
                renamingParameter = -1;
            }
        } else {
            const ImVec2 ts = ImGui::CalcTextSize(p.name.c_str());
            ImGui::RenderTextEllipsis(dl, ImVec2(nameX, rowMin.y + std::floor((rowH - ts.y) * 0.5f)),
                                      ImVec2(valueX - 6.0f, rowMax.y), valueX - 6.0f, p.name.c_str(), nullptr,
                                      &ts);
        }

        // Default value, right-aligned.
        ImGui::SetCursorScreenPos(ImVec2(valueX, rowMin.y + std::floor((rowH - btn) * 0.5f)));
        ImGui::SetNextItemWidth(valueWidth);
        bool valueChanged = false;
        ImGui::PushStyleColor(ImGuiCol_FrameBg, UiTokens::WithAlpha(UiTokens::Bg, 0.65f));
        if (p.type == AnimatorParamType::Float) {
            valueChanged = ImGui::DragFloat("##DefaultValue", &p.defaultFloat, 0.01f, 0, 0, "%.3g");
        } else if (p.type == AnimatorParamType::Int) {
            valueChanged = ImGui::DragInt("##DefaultValue", &p.defaultInt);
        } else if (p.type == AnimatorParamType::Bool) {
            ImGui::SetCursorScreenPos(ImVec2(rowMax.x - btn - 2.0f, rowMin.y + std::floor((rowH - btn) * 0.5f)));
            valueChanged = EditorTheme::Checkbox("##DefaultValue", &p.defaultBool);
        } else {
            const char* pulse = "Trigger";
            const ImVec2 ts = ImGui::CalcTextSize(pulse);
            dl->AddText(ImVec2(rowMax.x - ts.x - 10.0f, rowMin.y + std::floor((rowH - ts.y) * 0.5f)),
                        U32(UiTokens::TextTertiary), pulse);
        }
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal) && p.type != AnimatorParamType::Trigger)
            ImGui::SetTooltip("Default value saved in this controller");
        changed |= valueChanged;
        if (valueChanged || ImGui::IsItemActivated())
            selectedParameter = index;

        ImGui::SetCursorScreenPos(ImVec2(rowMin.x, rowMax.y));
        ImGui::Dummy(ImVec2(rowWidth, 0.0f));
        ImGui::PopID();
    }
    ImGui::PopStyleVar();

    if (asset.parameters.empty()) {
        ImGui::Dummy(ImVec2(0.0f, 10.0f));
        Hint("No parameters yet. Parameters drive transitions from Mips# scripts.");
        ImGui::Dummy(ImVec2(0.0f, 4.0f));
        if (ActionButton("##first_parameter", EditorIcon::Plus, "Add Parameter"))
            ImGui::OpenPopup("##AddAnimatorParameter");
    }

    // Delete / F2 when the rail has focus.
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !ImGui::GetIO().WantTextInput &&
        selectedParameter >= 0 && renamingParameter < 0) {
        if (ImGui::IsKeyPressed(ImGuiKey_Delete))
            paramRemove = selectedParameter;
        if (ImGui::IsKeyPressed(ImGuiKey_F2))
            beginRename(selectedParameter);
    }

    if (paramDuplicate >= 0 && paramDuplicate < static_cast<int>(asset.parameters.size())) {
        AnimatorParameterDef copy = asset.parameters[static_cast<size_t>(paramDuplicate)];
        copy.name = UniqueAnimatorParameterName(asset, copy.name);
        asset.parameters.insert(asset.parameters.begin() + paramDuplicate + 1, std::move(copy));
        selectedParameter = paramDuplicate + 1;
        changed = true;
    }
    if (paramRemove >= 0 && paramRemove < static_cast<int>(asset.parameters.size())) {
        const std::string removedName = asset.parameters[static_cast<size_t>(paramRemove)].name;
        asset.parameters.erase(asset.parameters.begin() + paramRemove);
        for (auto& transition : asset.transitions) {
            transition.conditions.erase(
                std::remove_if(transition.conditions.begin(), transition.conditions.end(),
                               [&](const AnimatorTransitionCondition& condition) {
                                   return condition.parameter == removedName;
                               }),
                transition.conditions.end());
        }
        selectedParameter = std::min(paramRemove, static_cast<int>(asset.parameters.size()) - 1);
        renamingParameter = -1;
        changed = true;
    }
}

namespace {

std::string ResolveControllerModelPath(EditorApp* editor, const std::string& controllerRelPath,
                                       const AnimatorControllerAsset& asset) {
    if (!asset.sourceModelPath.empty())
        return asset.sourceModelPath;
    if (editor)
        return editor->FindModelPathForController(controllerRelPath);
    return {};
}

void DrawAnimatorClipSourceHint(EditorApp* editor, const std::string& controllerRelPath,
                                const AnimatorControllerAsset& asset,
                                std::vector<std::string>& outClips) {
    const std::string modelPath = ResolveControllerModelPath(editor, controllerRelPath, asset);
    if (!modelPath.empty()) {
        outClips = LoadAnimationClipNames(modelPath);
    }
}

void DrawAnimatorControllerListEditor(AnimatorControllerAsset& asset,
                                      const std::shared_ptr<SkeletalModelAsset>& model,
                                      const std::vector<std::string>& clips, bool& changed) {
    if (EditorDropdown::BeginCombo("Default State", asset.defaultState.empty() ? "<none>" : asset.defaultState.c_str())) {
        for (const auto& st : asset.states) {
            if (EditorDropdown::Selectable(st.name.c_str(), st.name == asset.defaultState)) {
                asset.defaultState = st.name;
                changed = true;
            }
        }
        EditorDropdown::EndCombo();
    }

    ImGui::Spacing();
    ImGui::TextColored(EditorTheme::TextSecondary, "Parameters");
    int paramRemove = -1;
    for (size_t i = 0; i < asset.parameters.size(); ++i) {
        auto& p = asset.parameters[i];
        ImGui::PushID(static_cast<int>(i));
        char nameBuf[128] = {};
        std::strncpy(nameBuf, p.name.c_str(), sizeof(nameBuf) - 1);
        if (ImGui::InputText("Name", nameBuf, sizeof(nameBuf))) {
            p.name = nameBuf;
            changed = true;
        }
        int typeIdx = static_cast<int>(p.type);
        if (EditorDropdown::Combo("Type", &typeIdx, "float\0bool\0int\0trigger\0")) {
            p.type = static_cast<AnimatorParamType>(typeIdx);
            changed = true;
        }
        if (p.type == AnimatorParamType::Float) {
            if (ImGui::DragFloat("Default", &p.defaultFloat, 0.01f))
                changed = true;
        } else if (p.type == AnimatorParamType::Bool) {
            if (EditorTheme::Checkbox("Default", &p.defaultBool))
                changed = true;
        } else if (p.type == AnimatorParamType::Int) {
            if (ImGui::DragInt("Default", &p.defaultInt))
                changed = true;
        }
        if (ImGui::SmallButton("Remove"))
            paramRemove = static_cast<int>(i);
        ImGui::Separator();
        ImGui::PopID();
    }
    if (paramRemove >= 0) {
        asset.parameters.erase(asset.parameters.begin() + paramRemove);
        changed = true;
    }
    if (ImGui::SmallButton("+ Parameter")) {
        asset.parameters.push_back({ "NewParam", AnimatorParamType::Float, 0.0f, false, 0 });
        changed = true;
    }

    ImGui::Spacing();
    ImGui::TextColored(EditorTheme::TextSecondary, "States");
    int stateRemove = -1;
    for (size_t i = 0; i < asset.states.size(); ++i) {
        auto& st = asset.states[i];
        ImGui::PushID(static_cast<int>(1000 + i));
        char nameBuf[128] = {};
        std::strncpy(nameBuf, st.name.c_str(), sizeof(nameBuf) - 1);
        if (ImGui::InputText("State", nameBuf, sizeof(nameBuf))) {
            st.name = nameBuf;
            changed = true;
        }
        DrawAnimatorClipField("Clip", st.clipName, st.clipStackIndex, &st.clipSourceModelPath,
                              asset.sourceModelPath, model, clips, changed);
        if (ImGui::DragFloat("Speed", &st.speed, 0.01f, 0.0f, 10.0f))
            changed = true;
        if (ImGui::DragFloat("Start Offset", &st.startOffset, 0.01f, 0.0f, 1.0f, "%.3f",
                             ImGuiSliderFlags_AlwaysClamp))
            changed = true;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Normalized clip position used when this state begins (0 to 1).");
        if (EditorTheme::Checkbox("Loop", &st.loop))
            changed = true;
        if (ImGui::SmallButton("Remove"))
            stateRemove = static_cast<int>(i);
        ImGui::Separator();
        ImGui::PopID();
    }
    if (stateRemove >= 0) {
        asset.states.erase(asset.states.begin() + stateRemove);
        changed = true;
    }
    if (ImGui::SmallButton("+ State")) {
        AnimatorStateDef st{};
        st.name = "NewState";
        st.clipName = "Take 001";
        st.graphPosition = glm::vec2(40.0f, 40.0f);
        asset.states.push_back(st);
        changed = true;
    }

    ImGui::Spacing();
    ImGui::TextColored(EditorTheme::TextSecondary, "Transitions");
    int trRemove = -1;
    for (size_t i = 0; i < asset.transitions.size(); ++i) {
        auto& tr = asset.transitions[i];
        ImGui::PushID(static_cast<int>(2000 + i));
        char fromBuf[128] = {};
        char toBuf[128] = {};
        std::strncpy(fromBuf, tr.fromState.c_str(), sizeof(fromBuf) - 1);
        std::strncpy(toBuf, tr.toState.c_str(), sizeof(toBuf) - 1);
        if (ImGui::InputText("From", fromBuf, sizeof(fromBuf))) {
            tr.fromState = fromBuf;
            changed = true;
        }
        if (ImGui::InputText("To", toBuf, sizeof(toBuf))) {
            tr.toState = toBuf;
            changed = true;
        }
        if (ImGui::DragFloat("Duration", &tr.duration, 0.01f, 0.0f, 5.0f))
            changed = true;
        if (EditorTheme::Checkbox("Has Exit Time", &tr.hasExitTime))
            changed = true;
        if (tr.hasExitTime && ImGui::DragFloat("Exit Time", &tr.exitTime, 0.01f, 0.0f, 1.0f))
            changed = true;

        for (size_t ci = 0; ci < tr.conditions.size(); ++ci) {
            auto& c = tr.conditions[ci];
            ImGui::PushID(static_cast<int>(3000 + ci));
            char paramBuf[128] = {};
            std::strncpy(paramBuf, c.parameter.c_str(), sizeof(paramBuf) - 1);
            if (ImGui::InputText("Param", paramBuf, sizeof(paramBuf))) {
                c.parameter = paramBuf;
                changed = true;
            }
            int modeIdx = static_cast<int>(c.mode);
            if (EditorDropdown::Combo("Mode", &modeIdx,
                             "greater\0less\0equals\0notEquals\0ifTrue\0ifFalse\0")) {
                c.mode = static_cast<AnimatorConditionMode>(modeIdx);
                changed = true;
            }
            if (ImGui::DragFloat("Threshold", &c.threshold, 0.01f))
                changed = true;
            if (ImGui::SmallButton("X")) {
                tr.conditions.erase(tr.conditions.begin() + static_cast<std::ptrdiff_t>(ci));
                changed = true;
            }
            ImGui::PopID();
        }
        if (!tr.conditions.empty() && ImGui::SmallButton("Clear All Conditions")) {
            tr.conditions.clear();
            changed = true;
        }
        if (ImGui::SmallButton("+ Condition")) {
            tr.conditions.push_back({ "Speed", AnimatorConditionMode::Greater, 0.1f });
            changed = true;
        }

        if (ImGui::SmallButton("Remove Transition"))
            trRemove = static_cast<int>(i);
        ImGui::Separator();
        ImGui::PopID();
    }
    if (trRemove >= 0) {
        asset.transitions.erase(asset.transitions.begin() + trRemove);
        changed = true;
    }
    if (ImGui::SmallButton("+ Transition")) {
        std::string a = asset.states.empty() ? "A" : asset.states[0].name;
        std::string b = asset.states.size() > 1 ? asset.states[1].name : a;
        asset.transitions.push_back({ a, b, 0.15f, 0.9f, false, {} });
        changed = true;
    }
}

} // namespace

bool CreateAndAssignControllerFromModel(EditorApp* editor, AnimatorComponent& animator,
                                        const std::string& modelProjectPath,
                                        SkinnedMeshRendererComponent* skinned) {
    if (modelProjectPath.empty())
        return false;

    if (skinned)
        skinned->SetModelFile(modelProjectPath);

    auto model = AssetManager::Get().GetSkeletalModel(modelProjectPath);
    if (!model) {
        MIPSYNC_WARN("Create controller: model not loaded: {}", modelProjectPath);
        return false;
    }
    if (model->animationNames.empty()) {
        MIPSYNC_WARN("Create controller: no animation clips on {}", modelProjectPath);
        return false;
    }

    auto asset = CreateDefaultControllerForModel(*model);
    asset->sourceModelPath = modelProjectPath;
    for (auto& st : asset->states)
        st.clipSourceModelPath = modelProjectPath;
    SyncControllerStateClipStacks(*asset);
    const std::string rel = DefaultControllerRelForModel(modelProjectPath);
    std::string err;
    if (editor && !editor->RecordAssetUndoSnapshot(AssetManager::Get().ToAbsolute(rel))) return false;
    if (!SaveAnimatorController(AssetManager::Get().ToAbsolute(rel), *asset, err)) {
        MIPSYNC_WARN("Create controller save failed: {}", err);
        return false;
    }

    AssetManager::Get().DropAnimatorController(rel);
    animator.modelPath = modelProjectPath;
    animator.controllerPath = rel;
    animator.ReloadAssets();
    if (editor)
        editor->RecordUndoSnapshot();
    if (editor)
        editor->OpenAnimatorControllerWindow(rel);
    MIPSYNC_INFO("Created animator controller: {}", rel);
    return true;
}

namespace {

// Single header bar: parameter rail toggle, controller name, source model, help.
void DrawAnimatorControllerHeader(const std::string& projectRelPath, const char* fileName,
                                  const AnimatorControllerAsset& asset, bool& showParameters) {
    using namespace AnimatorUi;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float btn = ImGui::GetFrameHeight();
    const float barH = btn + 8.0f;
    const float left = ImGui::GetWindowPos().x;
    const float right = left + ImGui::GetWindowWidth();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float top = start.y;
    dl->AddRectFilled(ImVec2(left, top), ImVec2(right, top + barH), U32(UiTokens::BgSecondary));
    dl->AddLine(ImVec2(left, top + barH - 0.5f), ImVec2(right, top + barH - 0.5f), U32(UiTokens::Border));
    const float y = top + 4.0f;
    float x = start.x;

    ImGui::SetCursorScreenPos(ImVec2(x, y));
    if (IconButton("##toggle_parameters", EditorIcon::Sidebar, ImVec2(btn, btn),
                   showParameters ? "Hide parameters" : "Show parameters", nullptr, false, showParameters))
        showParameters = !showParameters;
    x += btn + 10.0f;

    const float iconSize = IconSize();
    DrawEditorIcon(dl, EditorIcon::Animator, ImVec2(x + iconSize * 0.5f, y + btn * 0.5f), iconSize,
                   U32(UiTokens::Icon));
    x += iconSize + 6.0f;
    std::string title = fileName;
    if (const size_t dot = title.rfind('.'); dot != std::string::npos) title.resize(dot);
    ImGui::PushFont(EditorTheme::FontSemiBold());
    const ImVec2 titleSize = ImGui::CalcTextSize(title.c_str());
    dl->AddText(ImVec2(x, std::floor(y + (btn - titleSize.y) * 0.5f)), U32(UiTokens::Text), title.c_str());
    ImGui::PopFont();
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::InvisibleButton("##controller_title", ImVec2(std::max(1.0f, titleSize.x), btn));
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        ImGui::SetTooltip("%s", projectRelPath.c_str());
    x += titleSize.x + 12.0f;

    // Source model chip.
    const float helpX = right - ImGui::GetStyle().WindowPadding.x - btn;
    std::string model = asset.sourceModelPath;
    const bool hasModel = !model.empty();
    if (hasModel) {
        if (const size_t slash = model.find_last_of("/\\"); slash != std::string::npos) model.erase(0, slash + 1);
    } else {
        model = "No model";
    }
    const float chipRoom = helpX - 8.0f - x;
    if (chipRoom > 60.0f) {
        const float chipIcon = std::round(iconSize * 0.85f);
        const ImVec2 ts = ImGui::CalcTextSize(model.c_str());
        const float chipW = std::min(chipRoom, ts.x + chipIcon + 22.0f);
        const ImVec2 cmin(x, y + 2.0f), cmax(x + chipW, y + btn - 2.0f);
        dl->AddRectFilled(cmin, cmax, U32(UiTokens::BgTertiary), EditorTheme::ShapeCornerSmall);
        DrawEditorIcon(dl, EditorIcon::Skinned, ImVec2(cmin.x + 7.0f + chipIcon * 0.5f, (cmin.y + cmax.y) * 0.5f),
                       chipIcon, U32(UiTokens::IconSecondary));
        const float tx = cmin.x + 12.0f + chipIcon;
        ImGui::PushStyleColor(ImGuiCol_Text, hasModel ? UiTokens::TextSecondary : UiTokens::TextTertiary);
        ImGui::RenderTextEllipsis(dl, ImVec2(tx, std::floor((cmin.y + cmax.y - ts.y) * 0.5f)),
                                  ImVec2(cmax.x - 6.0f, cmax.y), cmax.x - 6.0f, model.c_str(), nullptr, &ts);
        ImGui::PopStyleColor();
        ImGui::SetCursorScreenPos(cmin);
        ImGui::InvisibleButton("##model_chip", ImVec2(chipW, cmax.y - cmin.y));
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
            if (hasModel)
                ImGui::SetTooltip("Clip source: %s\nDrop another model on the graph to switch.",
                                  asset.sourceModelPath.c_str());
            else
                ImGui::SetTooltip("Drop a model (FBX/GLB) on the graph to import its clips.");
        }
    }

    ImGui::SetCursorScreenPos(ImVec2(helpX, y));
    IconButton("##animator_help", EditorIcon::Help, ImVec2(btn, btn),
               "Graph\n"
               "  Drag from a state's edge: make a transition\n"
               "  Middle mouse / Alt+drag: pan    Wheel: zoom\n"
               "  A: frame all    F: frame selected\n"
               "  Ctrl+D: duplicate    Delete: remove    Esc: cancel\n\n"
               "Parameters\n"
               "  Double-click or F2: rename\n"
               "  Right-click: change type, duplicate, delete");

    ImGui::SetCursorScreenPos(ImVec2(start.x, top + barH));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
}

} // namespace

void DrawAnimatorControllerEditor(EditorApp* editor, const std::string& projectRelPath) {
    if (editor && !editor->RecordAssetUndoSnapshot(AssetManager::Get().ToAbsolute(projectRelPath))) return;
    static uint64_t loadedRevision = UINT64_MAX;
    static std::string loadedPath;
    static std::shared_ptr<AnimatorControllerAsset> asset;
    static bool loadFailed = false;

    if (loadedPath != projectRelPath || (editor && loadedRevision != editor->GetHistoryRevision())) {
        loadedRevision = editor ? editor->GetHistoryRevision() : 0;
        loadedPath = projectRelPath;
        loadFailed = false;
        asset.reset();
        std::string err;
        asset = LoadAnimatorController(AssetManager::Get().ToAbsolute(projectRelPath), err);
        if (!asset) {
            MIPSYNC_WARN("Animator controller load failed: {}", err);
            loadFailed = true;
        } else if (SyncControllerStateClipStacks(*asset)) {
            // Persist clip-stack repairs once when opening (not every inspector frame).
            Scene* scene = editor ? &editor->GetEngine()->GetScene() : nullptr;
            CommitAnimatorController(projectRelPath, *asset, scene);
        }
    }

    if (loadFailed || !asset) {
        ImGui::TextColored(EditorTheme::Error, "Failed to load animator controller.");
        return;
    }

    const size_t slash = projectRelPath.find_last_of('/');
    const char* fileName = slash == std::string::npos
        ? projectRelPath.c_str()
        : projectRelPath.c_str() + slash + 1;

    static bool showParameters = true;
    DrawAnimatorControllerHeader(projectRelPath, fileName, *asset, showParameters);

    SyncControllerStateClipStacks(*asset);
    bool userChanged = false;
    std::vector<std::string> availableClips;
    DrawAnimatorClipSourceHint(editor, projectRelPath, *asset, availableClips);
    std::shared_ptr<SkeletalModelAsset> sourceModel;
    if (!asset->sourceModelPath.empty())
        sourceModel = AssetManager::Get().GetSkeletalModel(asset->sourceModelPath);
    const float bodyH = std::max(80.0f, ImGui::GetContentRegionAvail().y);
    const float kParamSidebarW = std::clamp(ImGui::GetContentRegionAvail().x * 0.24f, 190.0f, 260.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);

    if (showParameters) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, UiTokens::BgSecondary);
        ImGui::BeginChild("AnimatorParamRail", ImVec2(kParamSidebarW, bodyH),
                          ImGuiChildFlags_AlwaysUseWindowPadding);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 4.0f));
        DrawAnimatorParametersSidebar(*asset, userChanged);
        ImGui::PopStyleVar();
        ImGui::EndChild();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        const ImVec2 railMax = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddLine(ImVec2(railMax.x - 0.5f, ImGui::GetItemRectMin().y),
                                            ImVec2(railMax.x - 0.5f, railMax.y),
                                            AnimatorUi::U32(UiTokens::Border));
        ImGui::SameLine();
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("AnimatorMainRail", ImVec2(0.0f, bodyH), false);
    DrawAnimatorControllerGraphEditor(editor, projectRelPath, asset, availableClips, userChanged);
    ImGui::EndChild();
    ImGui::PopStyleVar(3);

    Scene* scene = editor ? &editor->GetEngine()->GetScene() : nullptr;
    if (userChanged)
        CommitAnimatorController(projectRelPath, *asset, scene);
}

} // namespace MipsyncEngine
