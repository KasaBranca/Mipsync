#pragma once

// Bitmap fonts for UI text. A TTF/OTF asset is baked to a bitmap atlas at
// a fixed pixel size: the editor draws that atlas and the PS1 build uploads
// it to VRAM as a 4-bit CLUT texture, so both show the same pixels. The
// layout here mirrors the PS1 runtime's draw_font_text (ui.c) exactly.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace MipsyncEngine {

enum class FontCharset : uint8_t {
    Ascii = 0,  ///< printable ASCII
    AsciiKana,  ///< + hiragana, katakana and Japanese punctuation
    UsedText,   ///< + every character the scene's texts with this font use
    Custom,     ///< + the characters listed in the settings
};

enum class FontRenderMode : uint8_t {
    Monochrome = 0, ///< 1-bit: a texel is on or off
    Smooth,         ///< edge texels drawn with PS1 50% semi-transparency
};

/// Import settings, stored beside the font as ".<file>.fontimport" (JSON).
struct FontImportSettings {
    int size = 16;    ///< em size in PS1 screen pixels (320 x 240)
    FontCharset charset = FontCharset::Ascii;
    FontRenderMode renderMode = FontRenderMode::Monochrome;
    int padding = 1;  ///< atlas gap between glyphs, in texels
    std::string customCharacters;
    std::string previewText = "Hello, MipSync!";

    std::string CacheKey() const;
};

std::string FontImportSettingsPath(const std::string& fontAbsolutePath);
FontImportSettings LoadFontImportSettings(const std::string& fontAbsolutePath);
bool SaveFontImportSettings(const std::string& fontAbsolutePath, const FontImportSettings& settings);
bool IsFontAssetPath(const std::string& path);

constexpr int kFontAtlasSize = 256;   ///< one 4-bit PS1 texture page
constexpr int kFontMinSize = 6;
constexpr int kFontMaxSize = 64;

struct BakedGlyph {
    uint32_t codepoint = 0;
    uint8_t page = 0;
    uint8_t x = 0, y = 0, w = 0, h = 0; ///< atlas rect (w or h 0: nothing drawn)
    int8_t xoff = 0;                    ///< left bearing
    int8_t yoff = 0;                    ///< top relative to the baseline (negative = above)
    uint8_t advance = 0;
};

struct BakedFont {
    int size = 16;
    int ascent = 12;
    int lineHeight = 16;
    bool smooth = false;
    std::string familyName;
    std::vector<BakedGlyph> glyphs;          ///< sorted by codepoint
    std::vector<std::vector<uint8_t>> pages; ///< kFontAtlasSize^2 texels: 0 none, 1 full, 2 half
    std::vector<uint32_t> missing;           ///< requested, but not in the font

    const BakedGlyph* Find(uint32_t codepoint) const;
    int MissingAdvance() const { return size / 2 > 1 ? size / 2 : 1; }
};

/// The characters a font is baked with. `usedText` is the UTF-8 text of the
/// texts that use the font (FontCharset::UsedText).
std::vector<uint32_t> FontCodepoints(const FontImportSettings& settings, const std::string& usedText);

bool BakeFont(const std::string& fontAbsolutePath, const FontImportSettings& settings,
              const std::vector<uint32_t>& codepoints, BakedFont& out, std::string& error);

/// The font's family name, or the file name.
std::string FontFamilyName(const std::string& fontAbsolutePath);

bool DecodeUtf8(const std::string& text, size_t& index, uint32_t& codepoint);

/// Integer scale a text is drawn at: its PS1 font size over the baked size.
int FontTextScale(const BakedFont& font, int ps1FontSize);

/// One glyph to draw, in PS1 screen pixels (top-left origin).
struct FontQuad {
    const BakedGlyph* glyph = nullptr;
    int x = 0, y = 0, scale = 1;
};

/// Lays a text out in a PS1 screen rect exactly as the PS1 runtime does.
/// alignment: 0 left, 1 center, 2 right.
void LayoutFontText(const BakedFont& font, const std::string& utf8, int rectX, int rectY,
                    int rectW, int rectH, int alignment, int ps1FontSize, std::vector<FontQuad>& out);

/// A UI element's rect in PS1 screen pixels, as the PS1 export converts it
/// from layout space (origin bottom-left).
bool Ps1UiRectFromLayout(float minX, float minY, float maxX, float maxY, float layoutW, float layoutH,
                         int& outX, int& outY, int& outW, int& outH);
/// UITextComponent::fontSize (layout pixels) to PS1 pixels, as exported.
int Ps1UiFontSize(float fontSize, float layoutH);

} // namespace MipsyncEngine
