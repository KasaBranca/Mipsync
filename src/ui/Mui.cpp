#include "Mui.h"
#include "../mips/Bytecode.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <set>

namespace MipsyncEngine::Mui {
namespace {

// ── Element and attribute tables (validation and `ui.reference`) ──────────

enum class Type { Number, Size, Point, Color, Bool, Enum, Path, Method, Text };

struct AttrSpec {
    const char* name;
    Type type;
    const char* summary;
    const char* defaultValue = "";
    std::vector<const char*> values = {};
};

const std::vector<const char*> kAnchors = {"top-left", "top", "top-right", "left", "center", "right",
                                           "bottom-left", "bottom", "bottom-right", "fill"};

const std::vector<AttrSpec>& PlacementAttrs() {
    static const std::vector<AttrSpec> attrs = {
        {"id", Type::Text, "Entity name, for Scene.Find(\"id\") in Mips#. Unique in the file."},
        {"visible", Type::Text, "true, false, or a binding {Class.field} / {!Class.field} that shows the element while "
                                "the script field is non-zero (or zero).", "true"},
        {"width", Type::Number, "Width in reference pixels. Defaults to the content size."},
        {"height", Type::Number, "Height in reference pixels. Defaults to the content size."},
        {"anchor", Type::Enum, "Corner, edge or centre of a Canvas/Panel/Image parent to attach to. "
                               "Not used inside Column, Row or ButtonGroup.", "top-left", kAnchors},
        {"x", Type::Number, "Offset to the right from the anchor (Canvas/Panel/Image parents).", "0"},
        {"y", Type::Number, "Offset downward from the anchor (Canvas/Panel/Image parents).", "0"},
    };
    return attrs;
}

const std::vector<AttrSpec>& StackAttrs() {
    static const std::vector<AttrSpec> attrs = {
        {"gap", Type::Number, "Space between children.", "0"},
        {"padding", Type::Text, "Inner space: 1, 2 (vertical horizontal) or 4 (top right bottom left) numbers.", "0"},
        {"align", Type::Enum, "Cross-axis placement of children.", "start", {"start", "center", "end", "stretch"}},
        {"justify", Type::Enum, "Main-axis placement of the children as a group.", "start", {"start", "center", "end"}},
    };
    return attrs;
}

struct ElementSpec {
    Kind kind;
    const char* name;
    const char* summary;
    bool container;
    bool hasText;
    std::vector<AttrSpec> attrs;
};

const std::vector<ElementSpec>& Elements() {
    static const std::vector<ElementSpec> elements = [] {
        auto with = [](std::vector<AttrSpec> own, bool placement, bool stack) {
            std::vector<AttrSpec> all;
            if (placement) all = PlacementAttrs();
            if (stack) all.insert(all.end(), StackAttrs().begin(), StackAttrs().end());
            all.insert(all.end(), own.begin(), own.end());
            return all;
        };
        const AttrSpec padding{"padding", Type::Text, "Inner space kept from the edges for anchored children.", "0"};
        return std::vector<ElementSpec>{
            {Kind::Canvas, "Canvas", "Root element. Scales with the screen from its reference resolution.", true, false,
             {{"reference", Type::Size, "Reference resolution, WIDTHxHEIGHT.", "320x240"},
              {"sort", Type::Number, "Draw order among canvases; higher draws later.", "0"},
              padding}},
            {Kind::Panel, "Panel", "Invisible box. Children attach with anchor/x/y. Fills its parent when it has no size.",
             true, false, with({padding}, true, false)},
            {Kind::Column, "Column", "Stacks children top to bottom.", true, false, with({}, true, true)},
            {Kind::Row, "Row", "Stacks children left to right.", true, false, with({}, true, true)},
            {Kind::Text, "Text", "Single-line text; the element content is the text. One {Class.field} in it shows that "
                                 "script field as an integer, e.g. SCORE {GameFlow.score}.", false, true,
             with({{"size", Type::Number, "Font size in reference pixels.", "16"},
                   {"color", Type::Color, "#RGB, #RRGGBB, #RRGGBBAA or a name (white, black, red, ...).", "white"},
                   {"align", Type::Enum, "Horizontal alignment inside the box. Defaults to the side the box is placed on.", "auto", {"left", "center", "right"}}},
                  true, false)},
            {Kind::Image, "Image", "Texture or solid colour. Children attach with anchor/x/y. Fills its parent when it has no size.",
             true, false,
             with({{"src", Type::Path, "Project-relative texture path. Omit for a solid colour."},
                   {"color", Type::Color, "Tint, or the fill colour without src.", "white"},
                   {"preserveAspect", Type::Bool, "Keep the texture's aspect ratio.", "false"},
                   padding},
                  true, false)},
            {Kind::ButtonGroup, "ButtonGroup", "Stacks Buttons and handles d-pad/keyboard selection and confirm.",
             true, false,
             with({{"direction", Type::Enum, "Stack direction.", "column", {"column", "row"}},
                   {"cursor", Type::Path, "Optional cursor texture drawn beside the selected button."},
                   {"cursorSize", Type::Size, "Cursor size, WIDTHxHEIGHT.", "24x24"},
                   {"cursorOffset", Type::Point, "Cursor offset from the button, X,Y (Y up).", "-28,0"},
                   {"wrap", Type::Bool, "Wrap selection from the last button to the first.", "true"}},
                  true, true)},
            {Kind::Button, "Button", "Selectable button inside a ButtonGroup; the element content is the label.", false, true,
             with({{"onClick", Type::Method, "Script method to call, Class.Method. The class must be on an entity in the scene."},
                   {"size", Type::Number, "Label font size.", "16"},
                   {"color", Type::Color, "Normal background colour."},
                   {"selectedColor", Type::Color, "Background while selected."},
                   {"pressedColor", Type::Color, "Background while pressed."},
                   {"textColor", Type::Color, "Label colour.", "white"},
                   {"image", Type::Path, "Optional background texture."},
                   {"preserveAspect", Type::Bool, "Keep the background texture's aspect ratio.", "false"}},
                  true, false)},
        };
    }();
    return elements;
}

const ElementSpec* FindElement(const std::string& name) {
    for (const auto& element : Elements())
        if (name == element.name) return &element;
    return nullptr;
}

const AttrSpec* FindAttr(const ElementSpec& element, const std::string& name) {
    for (const auto& attr : element.attrs)
        if (name == attr.name) return &attr;
    return nullptr;
}

size_t EditDistance(const std::string& a, const std::string& b) {
    std::vector<size_t> row(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) row[j] = j;
    for (size_t i = 1; i <= a.size(); ++i) {
        size_t diagonal = row[0];
        row[0] = i;
        for (size_t j = 1; j <= b.size(); ++j) {
            const size_t above = row[j];
            const bool same = std::tolower(static_cast<unsigned char>(a[i - 1])) ==
                              std::tolower(static_cast<unsigned char>(b[j - 1]));
            row[j] = std::min({row[j] + 1, row[j - 1] + 1, diagonal + (same ? 0 : 1)});
            diagonal = above;
        }
    }
    return row[b.size()];
}

template <class Names>
std::vector<std::string> Closest(const std::string& wanted, const Names& names) {
    std::vector<std::string> result;
    size_t best = std::max<size_t>(2, wanted.size() / 3) + 1;
    for (const auto& candidate : names) {
        const size_t distance = EditDistance(wanted, candidate);
        if (distance < best) { best = distance; result = {candidate}; }
        else if (distance == best) result.push_back(candidate);
    }
    return result;
}

// ── Minimal XML reader with line/column positions ────────────────────────

struct XAttr { std::string name, value; int line, column; };
struct XElem {
    std::string name;
    int line = 0, column = 0;
    std::vector<XAttr> attrs;
    std::vector<XElem> children;
    std::string text;
    int textLine = 0, textColumn = 0;
};

class Reader {
public:
    Reader(const std::string& source, std::vector<Diagnostic>& diagnostics)
        : m_Src(source), m_Diag(diagnostics) {}

    bool ReadDocument(XElem& root) {
        SkipMisc();
        if (AtEnd() || Peek() != '<') { Error("Expected the <Canvas> element."); return false; }
        if (!ReadElement(root)) return false;
        SkipMisc();
        if (!AtEnd()) { Error("Only one root element is allowed."); return false; }
        return true;
    }

private:
    const std::string& m_Src;
    std::vector<Diagnostic>& m_Diag;
    size_t m_Pos = 0;
    int m_Line = 1, m_Column = 1;

    bool AtEnd() const { return m_Pos >= m_Src.size(); }
    char Peek(size_t ahead = 0) const { return m_Pos + ahead < m_Src.size() ? m_Src[m_Pos + ahead] : '\0'; }
    bool StartsWith(const char* text) const { return m_Src.compare(m_Pos, std::char_traits<char>::length(text), text) == 0; }
    void Advance(size_t count = 1) {
        while (count-- && !AtEnd()) {
            if (m_Src[m_Pos++] == '\n') { ++m_Line; m_Column = 1; }
            else if ((static_cast<unsigned char>(m_Src[m_Pos - 1]) & 0xC0) != 0x80) ++m_Column;
        }
    }
    void Error(const std::string& message, int line = 0, int column = 0) {
        m_Diag.push_back({line ? line : m_Line, line ? column : m_Column, message, {}});
    }
    void SkipSpace() { while (!AtEnd() && std::isspace(static_cast<unsigned char>(Peek()))) Advance(); }
    void SkipMisc() {
        for (;;) {
            SkipSpace();
            if (StartsWith("<!--")) {
                const size_t end = m_Src.find("-->", m_Pos + 4);
                if (end == std::string::npos) { Error("Unterminated comment."); m_Pos = m_Src.size(); return; }
                Advance(end + 3 - m_Pos);
            } else if (StartsWith("<?")) {
                const size_t end = m_Src.find("?>", m_Pos);
                Advance((end == std::string::npos ? m_Src.size() : end + 2) - m_Pos);
            } else return;
        }
    }
    std::string ReadName() {
        std::string name;
        while (!AtEnd() && (std::isalnum(static_cast<unsigned char>(Peek())) || Peek() == '-' || Peek() == '_' || Peek() == ':'))
            { name += Peek(); Advance(); }
        return name;
    }
    std::string Decode(const std::string& raw, int line, int column) {
        std::string out;
        for (size_t i = 0; i < raw.size(); ++i) {
            if (raw[i] != '&') { out += raw[i]; continue; }
            const size_t end = raw.find(';', i);
            const std::string entity = end == std::string::npos ? "" : raw.substr(i + 1, end - i - 1);
            static const std::map<std::string, std::string> named = {
                {"lt", "<"}, {"gt", ">"}, {"amp", "&"}, {"quot", "\""}, {"apos", "'"}};
            if (auto it = named.find(entity); it != named.end()) out += it->second;
            else if (entity.size() > 1 && entity[0] == '#') {
                unsigned long cp = 0;
                try { cp = entity[1] == 'x' ? std::stoul(entity.substr(2), nullptr, 16) : std::stoul(entity.substr(1)); }
                catch (...) { cp = 0; }
                if (!cp || cp > 0x10FFFF) { Error("Invalid character reference &" + entity + ";", line, column); continue; }
                if (cp < 0x80) out += static_cast<char>(cp);
                else if (cp < 0x800) { out += static_cast<char>(0xC0 | (cp >> 6)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
                else if (cp < 0x10000) { out += static_cast<char>(0xE0 | (cp >> 12)); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
                else { out += static_cast<char>(0xF0 | (cp >> 18)); out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F)); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
            } else { Error("Unknown entity '&" + entity + ";'. Use &lt; &gt; &amp; &quot; or &apos;.", line, column); continue; }
            i = end;
        }
        return out;
    }
    bool ReadElement(XElem& element) {
        element.line = m_Line; element.column = m_Column;
        Advance(); // <
        element.name = ReadName();
        if (element.name.empty()) { Error("Expected an element name after '<'."); return false; }
        for (;;) {
            SkipSpace();
            if (AtEnd()) { Error("Unterminated <" + element.name + "> tag.", element.line, element.column); return false; }
            if (StartsWith("/>")) { Advance(2); return true; }
            if (Peek() == '>') { Advance(); break; }
            XAttr attr{ReadName(), "", m_Line, m_Column};
            attr.column -= static_cast<int>(attr.name.size());
            if (attr.name.empty()) { Error("Unexpected '" + std::string(1, Peek()) + "' in <" + element.name + ">."); return false; }
            SkipSpace();
            if (Peek() != '=') { Error("Attribute '" + attr.name + "' needs a value, e.g. " + attr.name + "=\"...\"."); return false; }
            Advance(); SkipSpace();
            const char quote = Peek();
            if (quote != '"' && quote != '\'') { Error("Quote the value of '" + attr.name + "'."); return false; }
            Advance();
            const size_t end = m_Src.find(quote, m_Pos);
            if (end == std::string::npos) { Error("Unterminated value of '" + attr.name + "'."); return false; }
            attr.value = Decode(m_Src.substr(m_Pos, end - m_Pos), attr.line, attr.column);
            Advance(end + 1 - m_Pos);
            for (const auto& existing : element.attrs)
                if (existing.name == attr.name) Error("Duplicate attribute '" + attr.name + "'.", attr.line, attr.column);
            element.attrs.push_back(std::move(attr));
        }
        for (;;) {
            if (AtEnd()) { Error("Missing </" + element.name + ">.", element.line, element.column); return false; }
            if (StartsWith("<!--")) { SkipMisc(); continue; }
            if (StartsWith("</")) {
                const int line = m_Line, column = m_Column;
                Advance(2);
                const std::string name = ReadName();
                SkipSpace();
                if (Peek() != '>') { Error("Expected '>' after </" + name + "."); return false; }
                Advance();
                if (name != element.name) {
                    Error("</" + name + "> closes <" + element.name + "> opened at line " + std::to_string(element.line) + ".", line, column);
                    return false;
                }
                return true;
            }
            if (Peek() == '<') {
                XElem child;
                if (!ReadElement(child)) return false;
                element.children.push_back(std::move(child));
                continue;
            }
            const int line = m_Line, column = m_Column;
            std::string raw;
            while (!AtEnd() && Peek() != '<') { raw += Peek(); Advance(); }
            if (element.text.empty()) { element.textLine = line; element.textColumn = column; }
            element.text += Decode(raw, line, column);
        }
    }
};

// ── Values ────────────────────────────────────────────────────────────────

std::string Trim(const std::string& value) {
    const size_t begin = value.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) return {};
    return value.substr(begin, value.find_last_not_of(" \t\r\n") - begin + 1);
}

std::string CollapseSpace(const std::string& value) {
    std::string out;
    bool space = false;
    for (char c : Trim(value)) {
        if (std::isspace(static_cast<unsigned char>(c))) space = true;
        else { if (space) out += ' '; out += c; space = false; }
    }
    return out;
}

bool ParseNumber(const std::string& text, float& out) {
    const std::string value = Trim(text);
    if (value.empty()) return false;
    char* end = nullptr;
    out = std::strtof(value.c_str(), &end);
    return end == value.c_str() + value.size() && std::isfinite(out);
}

bool ParsePair(const std::string& text, char separator, glm::vec2& out) {
    const size_t split = text.find(separator);
    return split != std::string::npos && ParseNumber(text.substr(0, split), out.x) &&
           ParseNumber(text.substr(split + 1), out.y);
}

bool ParseColor(const std::string& text, glm::vec4& out) {
    static const std::map<std::string, std::string> names = {
        {"white", "#ffffff"}, {"black", "#000000"}, {"red", "#ed1b24"}, {"green", "#14ae5c"},
        {"blue", "#0d99ff"}, {"yellow", "#f6c522"}, {"gray", "#8c8c8c"}, {"grey", "#8c8c8c"},
        {"transparent", "#00000000"}};
    std::string value = Trim(text);
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return std::tolower(c); });
    if (auto it = names.find(value); it != names.end()) value = it->second;
    if (value.size() < 2 || value[0] != '#') return false;
    std::string hex = value.substr(1);
    if (!std::all_of(hex.begin(), hex.end(), [](unsigned char c) { return std::isxdigit(c); })) return false;
    if (hex.size() == 3 || hex.size() == 4) {
        std::string wide;
        for (char c : hex) { wide += c; wide += c; }
        hex = wide;
    }
    if (hex.size() == 6) hex += "ff";
    if (hex.size() != 8) return false;
    for (int i = 0; i < 4; ++i)
        out[i] = static_cast<float>(std::stoi(hex.substr(i * 2, 2), nullptr, 16)) / 255.0f;
    return true;
}

bool ParsePadding(const std::string& text, glm::vec4& out) { // top right bottom left
    std::istringstream stream(text);
    std::vector<float> values;
    std::string part;
    while (stream >> part) {
        float value = 0.0f;
        if (!ParseNumber(part, value) || value < 0.0f) return false;
        values.push_back(value);
    }
    if (values.size() == 1) out = glm::vec4(values[0]);
    else if (values.size() == 2) out = {values[0], values[1], values[0], values[1]};
    else if (values.size() == 4) out = {values[0], values[1], values[2], values[3]};
    else return false;
    return true;
}

// Text width without a font: Inter averages ~0.55em; CJK and other wide
// characters take a full em. Set `width` for an exact box.
float EstimateTextWidth(const std::string& text, float size) {
    float width = 0.0f;
    for (size_t i = 0; i < text.size();) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        const size_t length = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        width += (length >= 3 ? 1.0f : 0.56f) * size;
        i += length;
    }
    return std::ceil(width);
}

// {Class.field} or {!Class.field}; returns false when `text` is not exactly that.
bool ParseBinding(const std::string& text, Node::Binding& out) {
    if (text.size() < 5 || text.front() != '{' || text.back() != '}') return false;
    std::string inner = text.substr(1, text.size() - 2);
    out.invert = !inner.empty() && inner[0] == '!';
    if (out.invert) inner.erase(0, 1);
    const size_t dot = inner.find('.');
    auto identifier = [](const std::string& s) {
        return !s.empty() && !std::isdigit(static_cast<unsigned char>(s[0])) &&
               std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; });
    };
    if (dot == std::string::npos || !identifier(inner.substr(0, dot)) || !identifier(inner.substr(dot + 1))) return false;
    out.script = inner.substr(0, dot);
    out.field = inner.substr(dot + 1);
    return true;
}

// ── Building and layout ──────────────────────────────────────────────────

struct Build {
    std::vector<Diagnostic>& diagnostics;
    std::map<std::string, std::pair<int, int>> ids;

    void Error(int line, int column, std::string message, std::vector<std::string> suggestions = {}) {
        diagnostics.push_back({line, column, std::move(message), std::move(suggestions)});
    }

    struct Pending { // layout inputs that are not part of Node
        std::optional<float> width, height, x, y;
        std::string anchor = "top-left";
        glm::vec4 padding{0.0f};
        float gap = 0.0f;
        std::string align = "start", justify = "start";
        bool textAlignSet = false;
        bool row = false;
        std::vector<Pending> children;
    };

    bool Convert(const XElem& x, Node& node, Pending& layout, const std::string& parentKey,
                 std::map<std::string, int>& siblingCounts, const ElementSpec* parent) {
        const ElementSpec* spec = FindElement(x.name);
        if (!spec) {
            std::vector<std::string> names;
            for (const auto& element : Elements()) names.push_back(element.name);
            Error(x.line, x.column, "Unknown element <" + x.name + ">.", Closest(x.name, names));
            // Keep checking the contents so one run reports every problem.
            for (const XElem& childX : x.children) {
                Node child; Pending childLayout; std::map<std::string, int> counts;
                Convert(childX, child, childLayout, "", counts, FindElement("Panel"));
            }
            return false;
        }
        if (!parent && spec->kind != Kind::Canvas) Error(x.line, x.column, "The root element must be <Canvas>.");
        if (parent && spec->kind == Kind::Canvas) Error(x.line, x.column, "<Canvas> can only be the root element.");
        if (spec->kind == Kind::Button && (!parent || parent->kind != Kind::ButtonGroup))
            Error(x.line, x.column, "<Button> must be a direct child of <ButtonGroup>.");
        if (parent && parent->kind == Kind::ButtonGroup && spec->kind != Kind::Button)
            Error(x.line, x.column, "<ButtonGroup> can only contain <Button> elements.");

        node.kind = spec->kind;
        node.line = x.line;
        node.column = x.column;
        node.name = spec->name;
        layout.row = spec->kind == Kind::Row;
        const bool parentStacks = parent && (parent->kind == Kind::Column || parent->kind == Kind::Row ||
                                            parent->kind == Kind::ButtonGroup);

        for (const XAttr& attr : x.attrs) {
            const AttrSpec* a = FindAttr(*spec, attr.name);
            if (!a) {
                std::vector<std::string> names;
                for (const auto& known : spec->attrs) names.push_back(known.name);
                Error(attr.line, attr.column, "<" + x.name + "> has no attribute '" + attr.name + "'.", Closest(attr.name, names));
                continue;
            }
            auto bad = [&](const std::string& expected) {
                Error(attr.line, attr.column, "'" + attr.name + "' must be " + expected + "; got \"" + attr.value + "\".");
            };
            const std::string& v = attr.value;
            const std::string n = attr.name;
            float number = 0.0f;
            glm::vec2 pair{0.0f};
            glm::vec4 color{0.0f};
            switch (a->type) {
            case Type::Number:
                if (!ParseNumber(v, number)) { bad("a number"); continue; }
                if ((n == "width" || n == "height" || n == "size" || n == "gap") && number < 0.0f) { bad("zero or more"); continue; }
                if (n == "size" && (number < 4.0f || number > 128.0f)) { bad("between 4 and 128"); continue; }
                break;
            case Type::Size:
                if (!ParsePair(v, 'x', pair) || pair.x <= 0.0f || pair.y <= 0.0f) { bad("WIDTHxHEIGHT, e.g. 320x240"); continue; }
                break;
            case Type::Point:
                if (!ParsePair(v, ',', pair)) { bad("X,Y, e.g. -28,0"); continue; }
                break;
            case Type::Color:
                if (!ParseColor(v, color)) { bad("a colour like #ffcc00, #ffcc0080 or white"); continue; }
                break;
            case Type::Bool:
                if (v != "true" && v != "false") { bad("true or false"); continue; }
                break;
            case Type::Enum:
                if (std::find_if(a->values.begin(), a->values.end(), [&](const char* option) { return v == option; }) == a->values.end()) {
                    std::string options;
                    for (const char* option : a->values) options += std::string(options.empty() ? "" : ", ") + option;
                    Error(attr.line, attr.column, "'" + n + "' must be one of: " + options + ".", Closest(v, a->values));
                    continue;
                }
                break;
            case Type::Path:
                if (Trim(v).empty()) { bad("a project-relative path"); continue; }
                break;
            case Type::Method: {
                const size_t dot = v.find('.');
                auto identifier = [](const std::string& s) {
                    return !s.empty() && !std::isdigit(static_cast<unsigned char>(s[0])) &&
                           std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; });
                };
                if (dot == std::string::npos || !identifier(v.substr(0, dot)) || !identifier(v.substr(dot + 1))) {
                    bad("Class.Method, e.g. GameFlow.Retry");
                    continue;
                }
                node.onClickScript = v.substr(0, dot);
                node.onClickMethod = v.substr(dot + 1);
                break;
            }
            case Type::Text:
                break;
            }
            if ((n == "anchor" || n == "x" || n == "y") && parentStacks) {
                Error(attr.line, attr.column, "'" + n + "' has no effect inside <" + std::string(parent->name) +
                      ">; use the parent's align/justify/gap, or wrap the element in a <Panel>.");
                continue;
            }
            if (n == "id") {
                if (Trim(v).empty()) { bad("a name"); continue; }
                if (auto it = ids.find(v); it != ids.end())
                    Error(attr.line, attr.column, "Duplicate id \"" + v + "\" (first used at line " + std::to_string(it->second.first) + ").");
                else ids[v] = {attr.line, attr.column};
                node.name = v;
            }
            else if (n == "visible") {
                Node::Binding binding;
                if (v == "true" || v == "false") node.visible = v == "true";
                else if (ParseBinding(Trim(v), binding)) node.visibleBinding = binding;
                else bad("true, false, {Class.field} or {!Class.field}");
            }
            else if (n == "width") layout.width = number;
            else if (n == "height") layout.height = number;
            else if (n == "x") layout.x = number;
            else if (n == "y") layout.y = number;
            else if (n == "anchor") layout.anchor = v;
            else if (n == "gap") layout.gap = number;
            else if (n == "padding") { if (!ParsePadding(v, layout.padding)) bad("1, 2 or 4 non-negative numbers"); }
            else if (n == "align") {
                if (spec->kind == Kind::Text) { node.align = v == "center" ? 1 : v == "right" ? 2 : 0; layout.textAlignSet = true; }
                else layout.align = v;
            }
            else if (n == "justify") layout.justify = v;
            else if (n == "direction") layout.row = v == "row";
            else if (n == "reference") node.reference = pair;
            else if (n == "sort") node.sortOrder = static_cast<int>(number);
            else if (n == "size") node.fontSize = number;
            else if (n == "color") node.color = color;
            else if (n == "selectedColor") node.selectedColor = color;
            else if (n == "pressedColor") node.pressedColor = color;
            else if (n == "textColor") node.textColor = color;
            else if (n == "src" || n == "image" || n == "cursor") node.image = Trim(v);
            else if (n == "preserveAspect") node.preserveAspect = v == "true";
            else if (n == "cursorSize") node.cursorSize = pair;
            else if (n == "cursorOffset") node.cursorOffset = pair;
            else if (n == "wrap") node.wrap = v == "true";
        }
        if (parentStacks && FillsByDefault(spec->kind) && !(layout.width && layout.height))
            Error(x.line, x.column, "<" + x.name + "> inside <" + std::string(parent->name) + "> needs width and height.");
        if (layout.anchor == "fill" && (layout.width || layout.height))
            Error(x.line, x.column, "anchor=\"fill\" sizes the element from its parent; remove width/height.");

        const std::string text = CollapseSpace(x.text);
        if (spec->hasText) {
            if (!x.children.empty()) Error(x.children[0].line, x.children[0].column, "<" + x.name + "> contains only text.");
            node.text = text;
            const size_t open = text.find('{');
            if (open != std::string::npos) {
                const size_t close = text.find('}', open);
                Node::Binding binding;
                if (spec->kind != Kind::Text)
                    Error(x.textLine, x.textColumn, "Only <Text> can show a script field; button labels are fixed.");
                else if (close == std::string::npos || !ParseBinding(text.substr(open, close - open + 1), binding) || binding.invert)
                    Error(x.textLine, x.textColumn, "Write a field binding as {Class.field}, e.g. SCORE {GameFlow.score}.");
                else if (text.find('{', close) != std::string::npos)
                    Error(x.textLine, x.textColumn, "A <Text> can show one field. Split the line into several <Text> elements.");
                else {
                    node.textBinding = binding;
                    node.text = text.substr(0, open) + "{0}" + text.substr(close + 1);
                    // PS1 dynamic text holds MIPSYNC_UI_TEXT_BYTES-1 bytes including the number.
                    if (node.text.size() - 3 + 6 >= MIPSYNC_UI_TEXT_BYTES)
                        Error(x.textLine, x.textColumn, "Bound text is too long for PS1 (" +
                              std::to_string(MIPSYNC_UI_TEXT_BYTES - 1) + " bytes including the number).");
                }
            }
            if (text.empty() && spec->kind == Kind::Button) Error(x.line, x.column, "<Button> needs a label, e.g. <Button>Start</Button>.");
        } else if (!text.empty()) {
            Error(x.textLine, x.textColumn, "<" + x.name + "> cannot contain text; wrap it in <Text>.");
        }
        if (spec->kind == Kind::Button && node.onClickMethod.empty())
            Error(x.line, x.column, "<Button> needs onClick=\"Class.Method\".");

        if (spec->kind == Kind::Button && node.name == "Button" && !text.empty()) node.name = text;
        const int index = siblingCounts[node.name]++;
        node.key = parentKey + "/" + node.name + (index ? "#" + std::to_string(index) : "");

        std::map<std::string, int> childCounts;
        for (const XElem& childX : x.children) {
            Node child;
            Pending childLayout;
            if (Convert(childX, child, childLayout, node.key, childCounts, spec)) {
                node.children.push_back(std::move(child));
                layout.children.push_back(std::move(childLayout));
            }
        }
        return true;
    }

    static bool Stacks(Kind kind) { return kind == Kind::Column || kind == Kind::Row || kind == Kind::ButtonGroup; }
    static bool FillsByDefault(Kind kind) { return kind == Kind::Panel || kind == Kind::Image; }

    // Content size; nullopt for elements that fill their parent.
    std::optional<glm::vec2> Measure(const Node& node, const Pending& layout) {
        if (layout.anchor == "fill") return std::nullopt;
        glm::vec2 size{0.0f};
        switch (node.kind) {
        case Kind::Text:
            // Leave room for five digits where a number is shown.
            size = {EstimateTextWidth(node.textBinding ? PreviewText(node) + "0000" : node.text, node.fontSize),
                    std::round(node.fontSize * 1.25f)};
            break;
        case Kind::Button:
            size = {EstimateTextWidth(node.text, node.fontSize) + std::round(node.fontSize * 1.5f),
                    std::round(node.fontSize * 1.75f)};
            break;
        case Kind::Column: case Kind::Row: case Kind::ButtonGroup: {
            const bool row = layout.row;
            float main = 0.0f, cross = 0.0f;
            for (size_t i = 0; i < node.children.size(); ++i) {
                const glm::vec2 child = ChildSize(node.children[i], layout.children[i]).value_or(glm::vec2(0.0f));
                main += (row ? child.x : child.y) + (i ? layout.gap : 0.0f);
                cross = std::max(cross, row ? child.y : child.x);
            }
            const glm::vec2 inner = row ? glm::vec2(main, cross) : glm::vec2(cross, main);
            size = inner + glm::vec2(layout.padding.y + layout.padding.w, layout.padding.x + layout.padding.z);
            break;
        }
        default:
            if (!layout.width && !layout.height) return std::nullopt;
            break;
        }
        if (layout.width) size.x = *layout.width;
        if (layout.height) size.y = *layout.height;
        return size;
    }

    std::optional<glm::vec2> ChildSize(const Node& node, const Pending& layout) { return Measure(node, layout); }

    static float AnchorX(const std::string& anchor) {
        if (anchor.find("left") != std::string::npos) return 0.0f;
        if (anchor.find("right") != std::string::npos) return 1.0f;
        return 0.5f;
    }
    static float AnchorY(const std::string& anchor) { // Y up
        if (anchor.rfind("top", 0) == 0) return 1.0f;
        if (anchor.rfind("bottom", 0) == 0) return 0.0f;
        return 0.5f;
    }

    void Place(Node& node, Pending& layout, Node* parent, Pending* parentLayout, size_t index) {
        Rect& r = node.rect;
        if (!parent) { // Canvas
            r.anchorMin = {0, 0}; r.anchorMax = {1, 1}; r.pivot = {0.5f, 0.5f}; r.position = {0, 0}; r.size = {0, 0};
        } else if (Stacks(parent->kind)) {
            const Pending& p = *parentLayout;
            const glm::vec4 pad = p.padding; // top right bottom left
            const bool row = p.row;
            float total = 0.0f, before = 0.0f;
            std::vector<glm::vec2> sizes;
            for (size_t i = 0; i < parent->children.size(); ++i)
                sizes.push_back(ChildSize(parent->children[i], p.children[i]).value_or(glm::vec2(0.0f)));
            for (size_t i = 0; i < sizes.size(); ++i) {
                const float main = row ? sizes[i].x : sizes[i].y;
                if (i < index) before += main + p.gap;
                total += main + (i ? p.gap : 0.0f);
            }
            const glm::vec2 size = sizes[index];
            const bool stretch = p.align == "stretch" && !(row ? layout.height : layout.width);
            const float crossAnchor = p.align == "end" ? 1.0f : p.align == "center" || stretch ? 0.5f : 0.0f;
            if (!row) {
                const float ay = p.justify == "end" ? 0.0f : p.justify == "center" ? 0.5f : 1.0f;
                const float start = p.justify == "end" ? pad.z + total : p.justify == "center" ? total * 0.5f + (pad.z - pad.x) * 0.5f : -pad.x;
                r.anchorMin.y = r.anchorMax.y = ay;
                r.pivot.y = 1.0f;
                r.position.y = start - before;
                r.size.y = size.y;
                r.anchorMin.x = r.anchorMax.x = r.pivot.x = crossAnchor;
                r.position.x = crossAnchor == 0.0f ? pad.w : crossAnchor == 1.0f ? -pad.y : (pad.w - pad.y) * 0.5f;
                r.size.x = size.x;
                if (stretch) { r.anchorMin.x = 0.0f; r.anchorMax.x = 1.0f; r.size.x = -(pad.w + pad.y); }
            } else {
                const float ax = p.justify == "end" ? 1.0f : p.justify == "center" ? 0.5f : 0.0f;
                const float start = p.justify == "end" ? -pad.y - total : p.justify == "center" ? -total * 0.5f + (pad.w - pad.y) * 0.5f : pad.w;
                r.anchorMin.x = r.anchorMax.x = ax;
                r.pivot.x = 0.0f;
                r.position.x = start + before;
                r.size.x = size.x;
                const float ay = 1.0f - crossAnchor; // start = top
                r.anchorMin.y = r.anchorMax.y = r.pivot.y = ay;
                r.position.y = ay == 1.0f ? -pad.x : ay == 0.0f ? pad.z : (pad.z - pad.x) * 0.5f;
                r.size.y = size.y;
                if (stretch) { r.anchorMin.y = 0.0f; r.anchorMax.y = 1.0f; r.size.y = -(pad.x + pad.z); }
            }
        } else { // Canvas, Panel or Image parent: anchored placement
            const glm::vec4 pad = parentLayout->padding;
            const auto size = Measure(node, layout);
            if (!size) { // fill the parent's padded area
                r.anchorMin = {0, 0}; r.anchorMax = {1, 1}; r.pivot = {0.5f, 0.5f};
                r.size = {-(pad.w + pad.y), -(pad.x + pad.z)};
                r.position = {(pad.w - pad.y) * 0.5f + layout.x.value_or(0.0f), (pad.z - pad.x) * 0.5f - layout.y.value_or(0.0f)};
            } else {
                const float ax = AnchorX(layout.anchor), ay = AnchorY(layout.anchor);
                r.anchorMin = r.anchorMax = r.pivot = {ax, ay};
                r.size = *size;
                const float padX = ax == 0.0f ? pad.w : ax == 1.0f ? -pad.y : (pad.w - pad.y) * 0.5f;
                const float padY = ay == 1.0f ? -pad.x : ay == 0.0f ? pad.z : (pad.z - pad.x) * 0.5f;
                r.position = {padX + layout.x.value_or(0.0f), padY - layout.y.value_or(0.0f)};
            }
        }
        // Estimated text widths are approximate; align the glyphs to the side
        // the box is placed on so they stay where the layout put them.
        if (node.kind == Kind::Text && !layout.textAlignSet) {
            const float side = r.anchorMax.x - r.anchorMin.x > 0.5f ? 0.0f : r.anchorMin.x; // stretched: left
            node.align = side < 0.25f ? 0 : side > 0.75f ? 2 : 1;
        }
        for (size_t i = 0; i < node.children.size(); ++i)
            Place(node.children[i], layout.children[i], &node, &layout, i);
    }
};

size_t Count(const Node& node) {
    size_t count = 1;
    for (const auto& child : node.children) count += Count(child);
    return count;
}

const char* TypeName(Type type) {
    switch (type) {
    case Type::Number: return "number";
    case Type::Size: return "WIDTHxHEIGHT";
    case Type::Point: return "X,Y";
    case Type::Color: return "color";
    case Type::Bool: return "true|false";
    case Type::Enum: return "enum";
    case Type::Path: return "project path";
    case Type::Method: return "Class.Method";
    default: return "text";
    }
}

} // namespace

size_t Document::ElementCount() const { return Count(root); }

std::string PreviewText(const Node& node) {
    std::string text = node.text;
    if (node.textBinding) {
        const size_t slot = text.find("{0}");
        if (slot != std::string::npos) text.replace(slot, 3, "0");
    }
    return text;
}

Document Parse(const std::string& source) {
    Document document;
    XElem xml;
    if (!Reader(source, document.diagnostics).ReadDocument(xml)) return document;
    Build build{document.diagnostics, {}};
    Build::Pending layout;
    std::map<std::string, int> counts;
    if (!build.Convert(xml, document.root, layout, "", counts, nullptr)) return document;
    if (document.diagnostics.empty()) build.Place(document.root, layout, nullptr, nullptr, 0);
    // Each bound Text is a PS1 dynamic UI element (MIPSYNC_UI_DYNAMIC_CAP).
    size_t bound = 0, visibility = 0;
    std::set<std::string> scripts;
    std::function<void(const Node&)> countBound = [&](const Node& node) {
        if (node.textBinding) {
            ++bound;
            scripts.insert(node.textBinding->script);
        }
        if (node.visibleBinding) {
            ++visibility;
            scripts.insert(node.visibleBinding->script);
        }
        for (const auto& child : node.children) countBound(child);
    };
    countBound(document.root);
    if (bound > MIPSYNC_UI_DYNAMIC_CAP)
        document.diagnostics.push_back({document.root.line, document.root.column,
            std::to_string(bound) + " Text elements show script fields; PS1 can update at most " +
            std::to_string(MIPSYNC_UI_DYNAMIC_CAP) + ".", {}});
    else if ((bound + visibility) * 2 + scripts.size() + (bound != 0) > VM_FIELD_CAP)
        document.diagnostics.push_back({document.root.line, document.root.column,
            "These bindings exceed the PS1 script field limit. Split them across multiple .mui files.", {}});
    std::stable_sort(document.diagnostics.begin(), document.diagnostics.end(),
                     [](const Diagnostic& a, const Diagnostic& b) { return std::tie(a.line, a.column) < std::tie(b.line, b.column); });
    return document;
}

Document Load(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        Document document;
        document.diagnostics.push_back({0, 0, "Cannot read the UI file.", {}});
        return document;
    }
    std::ostringstream text;
    text << in.rdbuf();
    return Parse(text.str());
}

std::string Hash(const std::string& source) {
    uint64_t hash = 1469598103934665603ull;
    for (unsigned char c : source) { hash ^= c; hash *= 1099511628211ull; }
    char buffer[17];
    std::snprintf(buffer, sizeof(buffer), "%016llx", static_cast<unsigned long long>(hash));
    return buffer;
}

nlohmann::json Reference() {
    using nlohmann::json;
    json elements = json::array();
    for (const auto& element : Elements()) {
        json attrs = json::array();
        for (const auto& attr : element.attrs) {
            json entry = {{"name", attr.name}, {"type", TypeName(attr.type)}, {"summary", attr.summary}};
            if (*attr.defaultValue) entry["default"] = attr.defaultValue;
            if (!attr.values.empty()) entry["values"] = attr.values;
            attrs.push_back(std::move(entry));
        }
        elements.push_back({{"element", element.name}, {"summary", element.summary},
                            {"children", element.container}, {"text", element.hasText}, {"attributes", attrs}});
    }
    return {
        {"file", "Project-relative .mui file, one <Canvas> per file. Apply it with ui.apply; the Editor regenerates the "
                 "UI entities whenever the file changes. Generated entities are overwritten, so edit the .mui instead."},
        {"layout", "Column/Row/ButtonGroup stack their children (gap, padding, align, justify) and size themselves to fit. "
                   "Inside Canvas, Panel and Image, children attach with anchor plus x (right) and y (down). Sizes are in "
                   "reference pixels. Text width is estimated; set width for an exact box."},
        {"scripts", "Bind instead of writing update code: <Text>SCORE {GameFlow.score}</Text> shows a public int/float/bool "
                    "field as an integer, visible=\"{GameFlow.paused}\" or \"{!GameFlow.paused}\" shows an element while the field "
                    "is non-zero or zero, and visible=\"false\" hides it at start. ui.apply generates a controller script for these "
                    "(assets/scripts/ui/<Name>UI.mips), which works in Play and PS1 builds. Buttons call onClick=\"Class.Method\". "
                    "Scripts can still use UI.SetText(Scene.Find(\"id\"), ...) and Entity.SetActive."},
        {"elements", elements},
        {"example",
         "<Canvas reference=\"320x240\">\n"
         "  <Column anchor=\"top-left\" x=\"8\" y=\"8\" gap=\"4\">\n"
         "    <Text id=\"score\" size=\"16\">SCORE {GameFlow.score}</Text>\n"
         "    <Text id=\"lives\" size=\"12\" color=\"#f6c522\">LIVES 3</Text>\n"
         "  </Column>\n"
         "  <Panel id=\"gameOver\" visible=\"{GameFlow.isOver}\">\n"
         "    <Image color=\"#000000a0\" />\n"
         "    <Column anchor=\"center\" align=\"center\" gap=\"8\">\n"
         "      <Text size=\"24\">GAME OVER</Text>\n"
         "      <ButtonGroup gap=\"4\" align=\"stretch\" width=\"120\">\n"
         "        <Button onClick=\"GameFlow.Retry\">Retry</Button>\n"
         "        <Button onClick=\"GameFlow.Quit\">Quit</Button>\n"
         "      </ButtonGroup>\n"
         "    </Column>\n"
         "  </Panel>\n"
         "</Canvas>\n"},
    };
}

} // namespace MipsyncEngine::Mui
