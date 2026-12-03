#pragma once
// Mipsync UI markup (.mui): an HTML-like description of one Canvas. Parsing,
// validation and layout live here without scene dependencies so the CLI can
// validate files; MuiScene turns a Document into ordinary UI entities.

#include <filesystem>
#include <optional>
#include <string>
#include <vector>
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

namespace MipsyncEngine::Mui {

struct Diagnostic {
    int line = 0;
    int column = 0;
    std::string message;
    std::vector<std::string> suggestions;
};

enum class Kind { Canvas, Panel, Column, Row, Text, Image, Button, ButtonGroup };

/// RectTransform values produced by layout (Y up, as in RectTransformComponent).
struct Rect {
    glm::vec2 anchorMin{0.5f}, anchorMax{0.5f}, pivot{0.5f}, position{0.0f}, size{100.0f};
};

struct Node {
    Kind kind = Kind::Panel;
    std::string name;      // entity name: `id`, or the element name
    std::string key;       // stable path used to keep entity IDs across regeneration
    int line = 0, column = 0;
    bool visible = true;
    Rect rect;
    // Canvas
    glm::vec2 reference{320.0f, 240.0f};
    int sortOrder = 0;
    // Text, Button
    std::string text;
    float fontSize = 16.0f;
    int align = 0;                       // UITextAlignment: 0 left, 1 center, 2 right
    std::optional<glm::vec4> color;      // Text/Image colour, Button normal colour
    std::optional<glm::vec4> selectedColor, pressedColor, textColor;
    std::string image;                   // Image texture, Button background, ButtonGroup cursor
    bool preserveAspect = false;
    std::string onClickScript, onClickMethod;
    // Script bindings, resolved by MuiScene into a generated controller script.
    struct Binding { std::string script, field; bool invert = false; };
    std::optional<Binding> textBinding;   // `text` holds the format, e.g. "SCORE {0}"
    std::optional<Binding> visibleBinding;
    // ButtonGroup
    std::optional<glm::vec2> cursorSize, cursorOffset;
    bool wrap = true;
    std::vector<Node> children;
};

struct Document {
    Node root;
    std::vector<Diagnostic> diagnostics;
    bool Ok() const { return diagnostics.empty(); }
    size_t ElementCount() const;
};

/// Text shown in the Editor for a bound Text before Play: the format with 0.
std::string PreviewText(const Node& node);

Document Parse(const std::string& source);
Document Load(const std::filesystem::path& file);

/// Elements, attributes, defaults and an example, generated from the same
/// tables the validator uses.
nlohmann::json Reference();

/// Stable FNV-1a hash of the source text, used to detect edits.
std::string Hash(const std::string& source);

} // namespace MipsyncEngine::Mui
