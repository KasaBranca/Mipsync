#include "MuiScene.h"

#include "../assets/AssetManager.h"
#include "../mips/MipsRuntime.h"
#include "../scene/Scene.h"
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace MipsyncEngine::MuiScene {
namespace {
namespace fs = std::filesystem;

struct ClickTarget { uint32_t entity = 0; std::string script; };

// Class.Method -> the scene entity that runs the class, checked before any change.
bool ResolveClicks(Scene& scene, const Mui::Node& node, std::map<std::string, ClickTarget>& targets, std::string& error) {
    if (!node.onClickScript.empty() && !targets.count(node.onClickScript + "." + node.onClickMethod)) {
        bool foundClass = false;
        std::string badSignature;
        for (const auto& entity : scene.GetEntities()) {
            for (auto* script : entity->GetComponents<MipsScriptComponent>()) {
                std::shared_ptr<Mips::CompiledModule> module = script->module;
                if (!module && fs::path(PathUtf8::FromString(script->scriptPath)).stem() == node.onClickScript) {
                    std::vector<std::string> ignored;
                    module = Mips::MipsRuntime::CompileScriptFile(script->scriptPath, ignored);
                }
                if (!module || module->className != node.onClickScript) continue;
                foundClass = true;
                const auto* method = module->FindMethod(node.onClickMethod);
                if (!method) continue;
                // Same rule as MipsRuntime::InvokeButtonEvent.
                if (!method->isPublic || method->parameterCount != 0 || method->returnType != "void") {
                    badSignature = node.onClickScript + "." + node.onClickMethod + " must be declared as public void " +
                                   node.onClickMethod + "() to be called by a button.";
                    continue;
                }
                targets[node.onClickScript + "." + node.onClickMethod] = {entity->GetID(), script->scriptPath};
                break;
            }
            if (targets.count(node.onClickScript + "." + node.onClickMethod)) break;
        }
        if (!targets.count(node.onClickScript + "." + node.onClickMethod)) {
            error = "line " + std::to_string(node.line) + ": onClick=\"" + node.onClickScript + "." + node.onClickMethod + "\": " +
                    (!badSignature.empty() ? badSignature : foundClass ? "class " + node.onClickScript + " has no method " + node.onClickMethod + "."
                                : "no entity in the scene has a " + node.onClickScript + " script. Add the script to an entity first.");
            return false;
        }
    }
    for (const auto& child : node.children)
        if (!ResolveClicks(scene, child, targets, error)) return false;
    return true;
}

void CollectIds(Scene& scene, Entity& entity, const std::string& key, std::map<std::string, uint32_t>& ids) {
    ids[key] = entity.GetID();
    std::map<std::string, int> counts;
    for (uint32_t childId : entity.GetChildIDs()) {
        Entity* child = scene.FindEntity(childId);
        if (!child) continue;
        const std::string name = child->GetComponent<TagComponent>() ? child->GetComponent<TagComponent>()->tag : "Entity";
        const int index = counts[name]++;
        CollectIds(scene, *child, key + "/" + name + (index ? "#" + std::to_string(index) : ""), ids);
    }
}

Entity* Create(Scene& scene, const Mui::Node& node, Entity* parent, std::map<std::string, uint32_t>& ids,
               const std::map<std::string, ClickTarget>& targets, size_t& count) {
    const auto reused = ids.find(node.key);
    Entity* entity = reused != ids.end() && !scene.FindEntity(reused->second)
        ? scene.CreateEntityWithId(reused->second, node.name) : scene.CreateEntity(node.name);
    ++count;
    if (parent) scene.SetParent(entity, parent, false);
    entity->SetActive(node.visible);

    if (node.kind == Mui::Kind::Canvas) {
        auto& canvas = entity->AddComponent<CanvasComponent>();
        canvas.scaleMode = UICanvasScaleMode::ScaleWithScreenSize;
        canvas.referenceResolution = node.reference;
        canvas.sortOrder = node.sortOrder;
    } else {
        auto& rect = entity->AddComponent<RectTransformComponent>();
        rect.anchorMin = node.rect.anchorMin;
        rect.anchorMax = node.rect.anchorMax;
        rect.pivot = node.rect.pivot;
        rect.anchoredPosition = node.rect.position;
        rect.sizeDelta = node.rect.size;
    }
    auto texture = [](const std::string& path) {
        return path.empty() ? nullptr : AssetManager::Get().GetTexture(path);
    };
    switch (node.kind) {
    case Mui::Kind::Text: {
        auto& text = entity->AddComponent<UITextComponent>();
        text.text = node.text;
        text.fontSize = node.fontSize;
        text.alignment = static_cast<UITextAlignment>(node.align);
        text.color = node.color.value_or(glm::vec4(1.0f));
        break;
    }
    case Mui::Kind::Image: {
        auto& image = entity->AddComponent<UIImageComponent>();
        image.color = node.color.value_or(glm::vec4(1.0f));
        image.texturePath = node.image;
        image.texture = texture(node.image);
        image.preserveAspect = node.preserveAspect;
        break;
    }
    case Mui::Kind::ButtonGroup: {
        auto& group = entity->AddComponent<UIButtonGroupComponent>();
        group.wrapNavigation = node.wrap;
        group.cursorTexturePath = node.image;
        group.cursorTexture = texture(node.image);
        if (node.cursorSize) group.cursorSize = *node.cursorSize;
        if (node.cursorOffset) group.cursorOffset = *node.cursorOffset;
        break;
    }
    case Mui::Kind::Button: {
        auto& button = entity->AddComponent<UIButtonComponent>();
        button.label = node.text;
        button.fontSize = node.fontSize;
        if (node.color) button.normalColor = *node.color;
        if (node.selectedColor) button.selectedColor = *node.selectedColor;
        if (node.pressedColor) button.pressedColor = *node.pressedColor;
        if (node.textColor) button.textColor = *node.textColor;
        button.backgroundTexturePath = node.image;
        button.backgroundTexture = texture(node.image);
        button.preserveAspect = node.preserveAspect;
        const ClickTarget& target = targets.at(node.onClickScript + "." + node.onClickMethod);
        button.onClick.push_back({true, target.entity, target.script, node.onClickMethod});
        // Buttons draw their label through a child Text, as Editor-created buttons do.
        Mui::Node label;
        label.kind = Mui::Kind::Text;
        label.name = "Label";
        label.key = node.key + "/Label";
        label.text = node.text;
        label.fontSize = node.fontSize;
        label.align = 1;
        label.color = node.textColor.value_or(glm::vec4(1.0f));
        label.rect.anchorMin = {0.0f, 0.0f};
        label.rect.anchorMax = {1.0f, 1.0f};
        label.rect.size = {0.0f, 0.0f};
        Create(scene, label, entity, ids, targets, count);
        break;
    }
    default:
        break;
    }
    for (const auto& child : node.children)
        Create(scene, child, entity, ids, targets, count);
    return entity;
}

Entity* FindRoot(Scene& scene, const std::string& source) {
    for (const auto& entity : scene.GetEntities())
        if (auto* document = entity->GetComponent<UIDocumentComponent>(); document && document->source == source)
            return entity.get();
    return nullptr;
}

} // namespace

bool Apply(Scene& scene, const std::string& source, const Mui::Document& document, const std::string& hash,
           ApplyResult& result, std::string& error) {
    if (!document.Ok()) {
        error = "The UI file has errors; run ui.validate.";
        return false;
    }
    std::map<std::string, ClickTarget> targets;
    if (!ResolveClicks(scene, document.root, targets, error)) return false;

    std::map<std::string, uint32_t> ids;
    Entity* parent = nullptr;
    Entity* previous = FindRoot(scene, source);
    result.created = !previous;
    if (previous) {
        parent = scene.FindEntity(previous->GetParentID());
        CollectIds(scene, *previous, document.root.key, ids);
        ids[document.root.key] = previous->GetID(); // the root keeps its ID even when renamed
        scene.DestroyEntity(previous);
    }
    Entity* root = Create(scene, document.root, parent, ids, targets, result.entities);
    auto& link = root->AddComponent<UIDocumentComponent>();
    link.source = source;
    link.hash = hash;
    result.rootId = root->GetID();
    Entity::NotifyStructureChanged();
    return true;
}

std::vector<std::string> ReloadChanged(Scene& scene, const std::function<void()>& beforeChange) {
    struct Seen { fs::file_time_type time; std::string hash; };
    static std::map<std::string, Seen> seen;
    std::vector<std::string> messages;
    bool notified = false;

    std::vector<std::pair<std::string, std::string>> documents;
    for (const auto& entity : scene.GetEntities())
        if (auto* document = entity->GetComponent<UIDocumentComponent>())
            documents.emplace_back(document->source, document->hash);

    for (const auto& [source, storedHash] : documents) {
        const fs::path file = PathUtf8::FromString(AssetManager::Get().ToAbsolute(source));
        std::error_code ec;
        const auto time = fs::last_write_time(file, ec);
        if (ec) continue;
        auto& state = seen[file.string()];
        if (state.time == time) continue; // also keeps a broken file from being reported every frame
        state.time = time;
        std::ifstream in(file, std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        const std::string hash = Mui::Hash(text.str());
        state.hash = hash;
        if (hash == storedHash) continue;

        const Mui::Document document = Mui::Parse(text.str());
        if (!document.Ok()) {
            const auto& first = document.diagnostics.front();
            messages.push_back(source + "(" + std::to_string(first.line) + "," + std::to_string(first.column) + "): " +
                               first.message + (document.diagnostics.size() > 1
                                   ? " (+" + std::to_string(document.diagnostics.size() - 1) + " more; run ui.validate)" : ""));
            continue;
        }
        if (!notified && beforeChange) { beforeChange(); notified = true; }
        ApplyResult result;
        std::string error;
        if (Apply(scene, source, document, hash, result, error))
            messages.push_back("Regenerated " + source + " (" + std::to_string(result.entities) + " entities).");
        else
            messages.push_back(source + ": " + error);
    }
    return messages;
}

} // namespace MipsyncEngine::MuiScene
