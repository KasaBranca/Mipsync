#include "MuiScene.h"

#include "../assets/AssetManager.h"
#include "../mips/MipsRuntime.h"
#include "../mips/MipsScriptLoader.h"
#include "../mips/PS1Export.h"
#include "../scene/Scene.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace MipsyncEngine::MuiScene {
namespace {
namespace fs = std::filesystem;

struct ScriptRef {
    uint32_t entity = 0;
    std::string path;
    std::shared_ptr<Mips::CompiledModule> module;
    std::vector<double> fieldValues; // serialized values, aligned to module fields when present
};

// The first scene entity running `className`. Uncompiled scripts are compiled
// when their file name matches, so this works before the first Play.
std::optional<ScriptRef> FindScript(Scene& scene, const std::string& className,
                                    const std::string& clickMethod = {}) {
    std::optional<ScriptRef> firstMatch;
    for (const auto& entity : scene.GetEntities()) {
        for (auto* script : entity->GetComponents<MipsScriptComponent>()) {
            std::shared_ptr<Mips::CompiledModule> module = script->module;
            if (!module && fs::path(PathUtf8::FromString(script->scriptPath)).stem() == className) {
                std::vector<std::string> ignored;
                module = Mips::MipsRuntime::CompileScriptFile(script->scriptPath, ignored);
            }
            if (!module || module->className != className) continue;
            ScriptRef ref{entity->GetID(), script->scriptPath, module, script->fieldValues};
            if (clickMethod.empty()) return ref;
            const auto* method = module->FindMethod(clickMethod);
            if (method && method->isPublic && method->parameterCount == 0 && method->returnType == "void")
                return ref;
            if (!firstMatch) firstMatch = std::move(ref);
        }
    }
    return firstMatch;
}

std::string MissingScript(const std::string& className) {
    return "no entity in the scene has a " + className + " script. Add the script to an entity first.";
}

struct Resolved {
    std::map<std::string, ScriptRef> clicks;    // Class.Method
    std::map<std::string, ScriptRef> sources;   // Class
};

bool ResolveBinding(Scene& scene, const Mui::Node& node, const Mui::Node::Binding& binding, Resolved& out, std::string& error) {
    const std::string where = "line " + std::to_string(node.line) + ": {" + binding.script + "." + binding.field + "}: ";
    if (!out.sources.count(binding.script)) {
        auto script = FindScript(scene, binding.script);
        if (!script) { error = where + MissingScript(binding.script); return false; }
        out.sources[binding.script] = *script;
    }
    const auto& module = *out.sources[binding.script].module;
    const int index = module.FindFieldIndex(binding.field);
    if (index < 0) { error = where + "class " + binding.script + " has no field " + binding.field + "."; return false; }
    const auto& field = module.fields[static_cast<size_t>(index)];
    if (!field.isPublic || (field.typeName != "int" && field.typeName != "float" && field.typeName != "double" && field.typeName != "bool")) {
        error = where + "bind a public int, float, double or bool field; " + binding.field + " is " +
                (field.isPublic ? field.typeName : "private") + ".";
        return false;
    }
    return true;
}

// Every script target in the file, checked before any scene change.
bool Resolve(Scene& scene, const Mui::Node& node, bool strict, Resolved& out, std::string& error) {
    const std::string click = node.onClickScript + "." + node.onClickMethod;
    if (strict && !node.onClickScript.empty() && !out.clicks.count(click)) {
        auto script = FindScript(scene, node.onClickScript, node.onClickMethod);
        const auto* method = script ? script->module->FindMethod(node.onClickMethod) : nullptr;
        const std::string where = "line " + std::to_string(node.line) + ": onClick=\"" + click + "\": ";
        if (!script) { error = where + MissingScript(node.onClickScript); return false; }
        if (!method) { error = where + "class " + node.onClickScript + " has no method " + node.onClickMethod + "."; return false; }
        // Same rule as MipsRuntime::InvokeButtonEvent.
        if (!method->isPublic || method->parameterCount != 0 || method->returnType != "void") {
            error = where + click + " must be declared as public void " + node.onClickMethod + "() to be called by a button.";
            return false;
        }
        out.clicks[click] = *script;
    }
    for (const auto* binding : {node.textBinding ? &*node.textBinding : nullptr, node.visibleBinding ? &*node.visibleBinding : nullptr}) {
        std::string ignored;
        if (binding && !ResolveBinding(scene, node, *binding, out, strict ? error : ignored) && strict) return false;
    }
    for (const auto& child : node.children)
        if (!Resolve(scene, child, strict, out, error)) return false;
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

// What the generated controller script has to do at runtime.
struct Dynamic {
    std::vector<const Mui::Node*> texts;
    std::vector<const Mui::Node*> visibles;
    bool Empty() const { return texts.empty() && visibles.empty(); }

    void Collect(const Mui::Node& node) {
        if (node.textBinding) texts.push_back(&node);
        if (node.visibleBinding) visibles.push_back(&node);
        for (const auto& child : node.children) Collect(child);
    }
};

struct Builder {
    Scene& scene;
    const ApplyOptions& options;
    const Resolved& resolved;
    std::map<std::string, uint32_t>& ids;
    std::map<std::string, uint32_t> boundIds;
    size_t count = 0;

    // Scene value of a bound field: its serialized value, else its default.
    double FieldValue(const Mui::Node::Binding& binding) const {
        if (auto value = options.values.find(binding.script + "." + binding.field); value != options.values.end())
            return value->second;
        const auto it = resolved.sources.find(binding.script);
        if (it == resolved.sources.end()) return 0.0;
        const auto& module = *it->second.module;
        const int index = module.FindFieldIndex(binding.field);
        if (index < 0) return 0.0;
        if (static_cast<size_t>(index) < it->second.fieldValues.size()) return it->second.fieldValues[static_cast<size_t>(index)];
        const auto constant = module.fields[static_cast<size_t>(index)].defaultConstIndex;
        return constant < module.numberConstants.size() ? module.numberConstants[constant] : 0.0;
    }

    Entity* Create(const Mui::Node& node, Entity* parent) {
        const auto reused = ids.find(node.key);
        Entity* entity = reused != ids.end() && !scene.FindEntity(reused->second)
            ? scene.CreateEntityWithId(reused->second, node.name) : scene.CreateEntity(node.name);
        ++count;
        if (node.textBinding || node.visibleBinding) boundIds[node.key] = entity->GetID();
        if (parent) scene.SetParent(entity, parent, false);

        // The scene holds the state Play starts with; PS1 builds keep inactive UI.
        bool shown = node.visible;
        if (node.visibleBinding) {
            shown = (FieldValue(*node.visibleBinding) != 0.0) != node.visibleBinding->invert;
        }
        entity->SetActive(shown || (options.preview && options.showHidden));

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
            text.text = Mui::PreviewText(node);
            if (node.textBinding) { // show the value Play starts with
                const size_t slot = node.text.find("{0}");
                text.text = node.text.substr(0, slot) +
                            std::to_string(static_cast<int>(std::clamp(FieldValue(*node.textBinding), -32768.0, 32767.0))) +
                            node.text.substr(slot + 3);
            }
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
            if (auto it = resolved.clicks.find(node.onClickScript + "." + node.onClickMethod); it != resolved.clicks.end())
                button.onClick.push_back({true, it->second.entity, it->second.path, node.onClickMethod});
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
            Create(label, entity);
            break;
        }
        default:
            break;
        }
        for (const auto& child : node.children)
            Create(child, entity);
        return entity;
    }
};

std::string ControllerClass(const std::string& source) {
    std::string stem = PathUtf8::ToString(PathUtf8::FromString(source).stem()), name;
    for (char c : stem) if (std::isalnum(static_cast<unsigned char>(c))) name += c;
    if (name.empty() || std::isdigit(static_cast<unsigned char>(name[0]))) name = "Mui" + name;
    name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
    const std::string suffix = "UI" + Mui::Hash(source);
    return name.substr(0, VM_CLASS_NAME_LEN - 1 - suffix.size()) + suffix;
}

std::string ControllerPath(const std::string& source) { return "assets/scripts/ui/" + ControllerClass(source) + ".mips"; }

// Plain Mips# so Play and the PS1 exporter treat it like any other script.
// Values are pushed only when they change, to keep PS1 frame cost low.
std::string ControllerSource(const std::string& source, const Dynamic& dynamic, const Resolved& resolved,
                             std::map<std::string, std::string>& uiReferences) {
    std::ostringstream s;
    std::map<std::string, std::string> sourceVars;
    for (const auto& [className, ref] : resolved.sources) {
        (void)ref;
        sourceVars[className] = "source" + std::to_string(sourceVars.size());
    }
    s << "// Generated from " << source << " by ui.apply. Edit the .mui file instead.\n"
      << "class " << ControllerClass(source) << " : MipsBehaviour\n{\n";
    auto declareReference = [&](const std::string& name) {
        s << "    [HideInInspector] public Entity " << name << ";\n";
    };
    for (const auto& entry : sourceVars) declareReference(entry.second);
    for (size_t i = 0; i < dynamic.texts.size(); ++i) {
        const std::string name = "text" + std::to_string(i);
        uiReferences.emplace(name, dynamic.texts[i]->key);
        declareReference(name);
        s << "    private float shownText" << i << ";\n";
    }
    for (size_t i = 0; i < dynamic.visibles.size(); ++i) {
        const std::string name = "element" + std::to_string(i);
        uiReferences.emplace(name, dynamic.visibles[i]->key);
        declareReference(name);
        s << "    private float shownElement" << i << " = -1;\n";
    }
    if (!dynamic.texts.empty()) s << "    private bool initialized;\n";
    s << "\n    void LateUpdate()\n    {\n";
    for (size_t i = 0; i < dynamic.texts.size(); ++i) {
        const auto& binding = *dynamic.texts[i]->textBinding;
        std::string format = dynamic.texts[i]->text;
        for (size_t p = 0; (p = format.find_first_of("\"\\", p)) != std::string::npos; p += 2) format.insert(p, "\\");
        const std::string value = "value" + std::to_string(i);
        const auto& module = *resolved.sources.at(binding.script).module;
        const auto& field = module.fields[static_cast<size_t>(module.FindFieldIndex(binding.field))];
        s << "        float " << value << " = " << sourceVars.at(binding.script) << ".GetComponent<"
          << binding.script << ">()." << binding.field << ";\n";
        if (field.typeName == "bool")
            s << "        " << value << " = " << value << " ? 1 : 0;\n";
        else
            s << "        " << value << " = " << value << " < 0 ? Mathf.Ceil(" << value << ") : Mathf.Floor(" << value << ");\n";
        s << "        if (!initialized || " << value << " != shownText" << i << ")\n        {\n"
          << "            shownText" << i << " = " << value << ";\n"
          << "            UI.SetTextNumber(Scene.FindById(text" << i << "), " << value << ", \"" << format << "\");\n        }\n";
    }
    for (size_t i = 0; i < dynamic.visibles.size(); ++i) {
        const auto& binding = *dynamic.visibles[i]->visibleBinding;
        s << "        float state" << i << " = 0;\n"
          << "        if (" << (binding.invert ? "" : "!") << "(" << sourceVars.at(binding.script) << ".GetComponent<"
          << binding.script << ">()." << binding.field << " == 0)) state" << i << " = 1;\n"
          << "        if (state" << i << " != shownElement" << i << ")\n        {\n"
          << "            shownElement" << i << " = state" << i << ";\n"
          << "            element" << i << ".SetActive(state" << i << " == 1, false);\n        }\n";
    }
    if (!dynamic.texts.empty()) s << "        initialized = true;\n";
    s << "    }\n}\n";
    return s.str();
}

bool WriteIfChanged(const fs::path& file, const std::string& text, std::string& error) {
    std::ifstream in(file, std::ios::binary);
    std::ostringstream current;
    if (in) current << in.rdbuf();
    if (in && current.str() == text) return true;
    in.close();

    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    fs::path temporary = file;
    temporary += ".tmp";
    if (!ec) {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out << text;
        out.close();
        if (out) {
            fs::rename(temporary, file, ec);
            if (!ec) return true;
        }
        fs::remove(temporary, ec);
    }
    error = "Cannot write " + PathUtf8::ToString(file);
    return false;
}

Entity* FindRoot(Scene& scene, const std::string& source) {
    for (const auto& entity : scene.GetEntities())
        if (auto* document = entity->GetComponent<UIDocumentComponent>(); document && document->source == source)
            return entity.get();
    return nullptr;
}

} // namespace

bool Apply(Scene& scene, const std::string& source, const Mui::Document& document, const std::string& hash,
           ApplyResult& result, std::string& error, const ApplyOptions& options) {
    if (!document.Ok()) {
        error = "The UI file has errors; run ui.validate.";
        return false;
    }
    Resolved resolved;
    if (!Resolve(options.scriptScene ? *options.scriptScene : scene, document.root, !options.preview, resolved, error))
        return false;

    std::map<std::string, uint32_t> ids;
    Entity* parent = nullptr;
    Entity* previous = options.preview ? nullptr : FindRoot(scene, source);
    result.created = !previous;
    if (previous) {
        parent = scene.FindEntity(previous->GetParentID());
        CollectIds(scene, *previous, document.root.key, ids);
        ids[document.root.key] = previous->GetID(); // the root keeps its ID even when renamed
    }

    Dynamic dynamic;
    if (!options.preview) dynamic.Collect(document.root);
    MipsScriptComponent controller;
    std::map<std::string, std::string> uiReferences;
    if (!dynamic.Empty()) {
        controller.scriptPath = ControllerPath(source);
        const fs::path controllerFile = PathUtf8::FromString(AssetManager::Get().ToAbsolute(controller.scriptPath));
        if (std::ifstream existing{controllerFile}; existing) {
            std::string firstLine;
            std::getline(existing, firstLine);
            if (firstLine != "// Generated from " + source + " by ui.apply. Edit the .mui file instead.") {
                error = controller.scriptPath + " belongs to another source; rename the .mui file or that script.";
                return false;
            }
        }
        const std::string code = ControllerSource(source, dynamic, resolved, uiReferences);
        std::vector<std::string> errors;
        controller.module = Mips::MipsScriptLoader::CompileSource(code, controller.scriptPath, errors);
        if (!controller.module || !Mips::MipsRuntime::EnsureScriptReady(controller, errors)) {
            error = "Generated controller " + controller.scriptPath + " does not compile: " +
                (errors.empty() ? "unknown error" : errors.front());
            return false;
        }
        if (!Mips::ValidatePs1Target({*controller.module}, 1, error) ||
            !WriteIfChanged(controllerFile, code, error)) return false;
    }

    if (previous) scene.DestroyEntity(previous);
    Builder builder{scene, options, resolved, ids, {}};
    Entity* root = builder.Create(document.root, parent);
    result.entities = builder.count;
    auto& link = root->AddComponent<UIDocumentComponent>();
    link.source = source;
    link.hash = hash;
    if (controller.module) {
        size_t i = 0;
        for (const auto& entry : resolved.sources) controller.fieldValues[i++] = entry.second.entity;
        for (const auto& [name, key] : uiReferences)
            controller.fieldValues[static_cast<size_t>(controller.module->FindFieldIndex(name))] = builder.boundIds.at(key);
        result.controller = controller.scriptPath;
        auto& script = root->AddComponent<MipsScriptComponent>();
        script.scriptPath = std::move(controller.scriptPath);
        script.module = std::move(controller.module);
        script.fieldValues = std::move(controller.fieldValues);
        script.fieldAssetPaths = std::move(controller.fieldAssetPaths);
    }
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
