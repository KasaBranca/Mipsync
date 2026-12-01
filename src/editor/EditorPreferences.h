#pragma once
#include <nlohmann/json.hpp>
#include <imgui.h>
#include <imgui_internal.h>
#include <unordered_map>
#include <string>
#include <vector>
#include "../core/PS1PadInput.h"

namespace MipsyncEngine {
enum class PreferenceKind { Toggle, Number, Integer, Choice, Binding };
struct PreferenceDefinition {
    const char* key;
    const char* category;
    const char* label;
    PreferenceKind kind;
    double initial, minimum, maximum;
    const char* choices = nullptr;
    const char* help = nullptr;
};
const std::vector<PreferenceDefinition>& EditorPreferenceDefinitions();
const std::vector<const char*>& EditorPreferenceCategories();
class EditorPreferences {
public:
    void Load(const nlohmann::json& document, float defaultFontSize);
    nlohmann::json Save() const;
    double Get(const char* key) const;
    PS1PadMapping GetPS1PadMapping() const;
    bool Enabled(const char* key) const { return Get(key) != 0; }
    void Set(const char* key, double value);
    void ResetCategory(const char* category);
    void Reset(const char* key);
    double DefaultValue(const char* key) const;
    bool IsModified(const char* key) const;
    bool Matches(const PreferenceDefinition& definition, const char* search) const;
private:
    nlohmann::json m_Document = nlohmann::json::object();
    float m_DefaultFontSize = 13;
};
class EditorPreferencesWindow {
public:
    void Open(const char* category);
    void DrawMenu();
    bool Draw(EditorPreferences& preferences);
    bool IsOpen() const { return m_Open; }
    const std::string& Category() const { return m_Category; }
    /// Screen rect of a control from the last frame ("search", "reset",
    /// "category:<name>", "control:<key>"); empty when not drawn. For tests.
    ImRect ItemRect(const std::string& name) const {
        const auto it = m_ItemRects.find(name);
        return it == m_ItemRects.end() ? ImRect() : it->second;
    }
private:
    std::unordered_map<std::string, ImRect> m_ItemRects;
    bool m_Open = false, m_Focus = false;
    std::string m_Category = "General";
    char m_Search[128]{};
};
} // namespace MipsyncEngine
