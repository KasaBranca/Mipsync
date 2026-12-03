#include "ui/Mui.h"
#include <cmath>
#include <iostream>

using namespace MipsyncEngine;

namespace {
int failures = 0;
void Check(bool condition, const std::string& message) {
    if (!condition) { std::cerr << "FAILED: " << message << '\n'; ++failures; }
}
bool Near(glm::vec2 a, glm::vec2 b) { return std::abs(a.x - b.x) < 0.01f && std::abs(a.y - b.y) < 0.01f; }
bool HasError(const Mui::Document& document, int line, const std::string& text) {
    for (const auto& diagnostic : document.diagnostics)
        if (diagnostic.line == line && diagnostic.message.find(text) != std::string::npos) return true;
    return false;
}
} // namespace

int main() {
    // Anchored placement with parent padding, and a stacked column.
    auto document = Mui::Parse(R"(<Canvas reference="320x240" padding="10">
  <Column id="hud" anchor="top-right" x="-4" y="6" gap="2" padding="4 8">
    <Text id="score" size="16">SCORE 0</Text>
    <Text size="12" width="40" align="right">x3</Text>
  </Column>
  <Image anchor="bottom" width="64" height="16" color="#ff000080" />
</Canvas>)");
    Check(document.Ok(), "valid document parses");
    if (document.Ok()) {
        const auto& canvas = document.root;
        Check(canvas.reference == glm::vec2(320, 240), "canvas reference resolution");
        const auto& hud = canvas.children[0];
        Check(hud.name == "hud" && hud.key == "/Canvas/hud", "ids become entity names and keys");
        Check(Near(hud.rect.anchorMin, {1, 1}) && Near(hud.rect.pivot, {1, 1}), "top-right anchor and pivot");
        Check(Near(hud.rect.position, {-10 - 4, -10 - 6}), "padding, x and y offset the anchor");
        // width = 8+8 + max(text widths); height = 4+4 + 20 + 2 + 15
        const float scoreWidth = std::ceil(7 * 0.56f * 16);
        Check(Near(hud.rect.size, {16 + scoreWidth, 8 + 20 + 2 + 15}), "column fits its content");
        const auto& score = hud.children[0];
        Check(Near(score.rect.anchorMin, {0, 1}) && Near(score.rect.position, {8, -4}), "first column child at top-left padding");
        Check(Near(hud.children[1].rect.position, {8, -4 - 20 - 2}), "second child after height and gap");
        Check(hud.children[1].align == 2, "text alignment");
        Check(score.align == 0, "text in a left-aligned column is left-aligned");
        const auto& image = canvas.children[1];
        Check(Near(image.rect.anchorMin, {0.5f, 0}) && Near(image.rect.position, {0, 10}), "bottom anchor keeps padding");
        Check(image.color && std::abs(image.color->a - 128.0f / 255.0f) < 0.01f, "colour with alpha");
    }

    // Row with centred justification and stretched buttons in a group.
    document = Mui::Parse(R"(<Canvas>
  <Row anchor="center" justify="center" gap="10" width="200" height="40">
    <Text width="50">A</Text><Text width="30">B</Text>
  </Row>
  <ButtonGroup anchor="center" width="100" align="stretch" gap="4">
    <Button onClick="Game.Start">Start</Button>
    <Button onClick="Game.Quit">Quit</Button>
  </ButtonGroup>
</Canvas>)");
    Check(document.Ok(), "row and button group parse");
    if (document.Ok()) {
        const auto& row = document.root.children[0];
        Check(Near(row.children[0].rect.anchorMin, {0.5f, 1}) && Near(row.children[0].rect.position, {-45, 0}), "centred row start");
        Check(Near(row.children[1].rect.position, {15, 0}), "centred row second child");
        const auto& group = document.root.children[1];
        Check(group.rect.size.x == 100, "explicit width overrides content");
        const auto& start = group.children[0];
        Check(Near(start.rect.anchorMin, {0, 1}) && Near(start.rect.anchorMax, {1, 1}) && start.rect.size.x == 0, "stretched buttons");
        Check(start.onClickScript == "Game" && start.onClickMethod == "Start" && start.text == "Start", "button label and onClick");
        Check(row.children[0].align == 1, "text placed by a centre anchor is centred");
        Check(group.children[1].name == "Quit" && group.children[1].key == "/Canvas/ButtonGroup/Quit", "buttons are named by label");
    }

    // Errors are reported together, with positions and suggestions.
    document = Mui::Parse(R"(<Canvas>
  <Colum gap="4" />
  <Text sise="12">Hi</Text>
  <Column><Text anchor="center">x</Text></Column>
  <Button onClick="Game.Start">Go</Button>
  <Text color="purpleish">{Game.score}</Text>
  <Panel id="a" /><Panel id="a" />
</Canvas>)");
    Check(!document.Ok(), "invalid document fails");
    Check(HasError(document, 2, "Unknown element <Colum>") && document.diagnostics[0].suggestions == std::vector<std::string>{"Column"},
          "unknown element with suggestion");
    Check(HasError(document, 3, "no attribute 'sise'"), "unknown attribute");
    Check(HasError(Mui::Parse("<Canvas><Colum><Text sise=\"1\">a</Text></Colum></Canvas>"), 1, "'sise'"),
          "children of an unknown element are still checked");
    Check(HasError(document, 4, "no effect inside <Column>"), "anchor inside a stack");
    Check(HasError(document, 5, "direct child of <ButtonGroup>"), "button outside group");
    Check(HasError(document, 6, "must be a colour"), "bad colour");
    Check(!HasError(document, 6, "binding"), "a single field binding is accepted");
    Check(HasError(document, 7, "Duplicate id"), "duplicate id");
    Check(HasError(Mui::Parse("<Canvas><Text>a</Txt></Canvas>"), 1, "closes <Text>"), "mismatched closing tag");
    Check(Mui::Parse("<Canvas>\n<Text>&lt;3 &amp; &#x41;</Text></Canvas>").root.children[0].text == "<3 & A", "entities decode");
    Check(Mui::Reference()["elements"].size() == 8, "reference lists every element");

    // Field bindings: one per Text, with literal text around it; visibility with optional negation.
    document = Mui::Parse(R"(<Canvas>
  <Text id="score">SCORE {GameFlow.score} PTS</Text>
  <Panel id="pause" visible="{GameFlow.paused}"><Text visible="{!GameFlow.paused}">GO</Text></Panel>
</Canvas>)");
    Check(document.Ok(), "bindings parse");
    if (document.Ok()) {
        const auto& score = document.root.children[0];
        Check(score.textBinding && score.textBinding->script == "GameFlow" && score.textBinding->field == "score", "text binding target");
        Check(score.text == "SCORE {0} PTS" && Mui::PreviewText(score) == "SCORE 0 PTS", "text binding format and preview");
        const auto& pause = document.root.children[1];
        Check(pause.visibleBinding && !pause.visibleBinding->invert, "visible binding");
        Check(pause.children[0].visibleBinding && pause.children[0].visibleBinding->invert, "negated visible binding");
    }
    Check(HasError(Mui::Parse("<Canvas><Text>{A.b} and {A.c}</Text></Canvas>"), 1, "one field"), "two bindings in one Text");
    Check(HasError(Mui::Parse("<Canvas><Text>{A}</Text></Canvas>"), 1, "{Class.field}"), "malformed binding");
    Check(HasError(Mui::Parse("<Canvas><Text visible=\"maybe\">x</Text></Canvas>"), 1, "{!Class.field}"), "bad visible value");
    std::string many = "<Canvas>";
    for (int i = 0; i < 65; ++i) many += "<Text>{A.b}</Text>";
    Check(HasError(Mui::Parse(many + "</Canvas>"), 1, "at most 64"), "PS1 dynamic text cap");
    Check(Mui::Hash("a") != Mui::Hash("b") && Mui::Hash("a") == Mui::Hash("a"), "stable hash");

    if (failures) return 1;
    std::cout << "Mui tests passed.\n";
    return 0;
}
