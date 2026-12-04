#include "BitmapFont.h"

#include "../assets/AssetManager.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <set>

// A private copy of stb_truetype (Dear ImGui's compiles its own as static).
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include <imstb_truetype.h>

namespace MipsyncEngine {

namespace {

const char* CharsetName(FontCharset charset) {
    switch (charset) {
    case FontCharset::AsciiKana: return "asciiKana";
    case FontCharset::UsedText: return "usedText";
    case FontCharset::Custom: return "custom";
    default: return "ascii";
    }
}

FontCharset CharsetFromName(const std::string& name) {
    if (name == "asciiKana") return FontCharset::AsciiKana;
    if (name == "usedText") return FontCharset::UsedText;
    if (name == "custom") return FontCharset::Custom;
    return FontCharset::Ascii;
}

bool ReadFile(const std::string& path, std::vector<unsigned char>& out) {
    std::ifstream in(PathUtf8::FromString(path), std::ios::binary);
    if (!in.is_open())
        return false;
    out.assign(std::istreambuf_iterator<char>(in), {});
    return !out.empty();
}

std::string NameFromFile(const std::string& path) {
    return PathUtf8::ToString(PathUtf8::FromString(path).stem());
}

/// UTF-16BE name record to UTF-8.
std::string Utf16BeToUtf8(const char* data, int length) {
    std::string out;
    for (int i = 0; i + 1 < length; i += 2) {
        const uint32_t c = (static_cast<uint8_t>(data[i]) << 8) | static_cast<uint8_t>(data[i + 1]);
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else {
            out += static_cast<char>(0xE0 | (c >> 12));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return out;
}

std::string FamilyFromInfo(const stbtt_fontinfo& info) {
    int length = 0;
    const char* name = stbtt_GetFontNameString(&info, &length, STBTT_PLATFORM_ID_MICROSOFT,
                                               STBTT_MS_EID_UNICODE_BMP, STBTT_MS_LANG_ENGLISH, 1);
    if (name && length > 0)
        return Utf16BeToUtf8(name, length);
    name = stbtt_GetFontNameString(&info, &length, STBTT_PLATFORM_ID_MAC, STBTT_MAC_EID_ROMAN,
                                   STBTT_MAC_LANG_ENGLISH, 1);
    if (name && length > 0)
        return std::string(name, static_cast<size_t>(length));
    return {};
}

} // namespace

std::string FontImportSettings::CacheKey() const {
    return std::to_string(size) + "|" + CharsetName(charset) + "|" +
           std::to_string(static_cast<int>(renderMode)) + "|" + std::to_string(padding) + "|" +
           customCharacters;
}

std::string FontImportSettingsPath(const std::string& fontAbsolutePath) {
    // A dotfile beside the font, so the Project window does not list it.
    const auto path = PathUtf8::FromString(fontAbsolutePath);
    return PathUtf8::ToString(path.parent_path() /
                              PathUtf8::FromString("." + PathUtf8::ToString(path.filename()) + ".fontimport"));
}

bool IsFontAssetPath(const std::string& path) {
    std::string lower = path;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    auto ends = [&](const char* suffix) {
        const size_t n = std::char_traits<char>::length(suffix);
        return lower.size() >= n && lower.compare(lower.size() - n, n, suffix) == 0;
    };
    return ends(".ttf") || ends(".otf");
}

FontImportSettings LoadFontImportSettings(const std::string& fontAbsolutePath) {
    FontImportSettings settings;
    std::ifstream in(PathUtf8::FromString(FontImportSettingsPath(fontAbsolutePath)));
    if (!in.is_open())
        return settings;
    try {
        const nlohmann::json j = nlohmann::json::parse(in);
        settings.size = std::clamp(j.value("size", settings.size), kFontMinSize, kFontMaxSize);
        settings.charset = CharsetFromName(j.value("charset", std::string("ascii")));
        settings.renderMode = j.value("renderMode", std::string("monochrome")) == "smooth"
            ? FontRenderMode::Smooth : FontRenderMode::Monochrome;
        settings.padding = std::clamp(j.value("padding", settings.padding), 0, 4);
        settings.customCharacters = j.value("customCharacters", std::string{});
        settings.previewText = j.value("previewText", settings.previewText);
    } catch (...) {
    }
    return settings;
}

bool SaveFontImportSettings(const std::string& fontAbsolutePath, const FontImportSettings& settings) {
    nlohmann::json j = {
        { "size", settings.size },
        { "charset", CharsetName(settings.charset) },
        { "renderMode", settings.renderMode == FontRenderMode::Smooth ? "smooth" : "monochrome" },
        { "padding", settings.padding },
        { "customCharacters", settings.customCharacters },
        { "previewText", settings.previewText },
    };
    std::ofstream out(PathUtf8::FromString(FontImportSettingsPath(fontAbsolutePath)), std::ios::trunc);
    if (!out.is_open())
        return false;
    out << j.dump(2) << "\n";
    return out.good();
}

bool DecodeUtf8(const std::string& text, size_t& index, uint32_t& codepoint) {
    if (index >= text.size())
        return false;
    const uint8_t c0 = static_cast<uint8_t>(text[index++]);
    int extra = 0;
    if (c0 < 0x80) { codepoint = c0; return true; }
    if ((c0 & 0xE0) == 0xC0) { codepoint = c0 & 0x1F; extra = 1; }
    else if ((c0 & 0xF0) == 0xE0) { codepoint = c0 & 0x0F; extra = 2; }
    else if ((c0 & 0xF8) == 0xF0) { codepoint = c0 & 0x07; extra = 3; }
    else { codepoint = '?'; return true; }
    // Same recovery as the PS1 runtime's utf8_next: a truncated or broken
    // sequence reads as '?'.
    if (index + static_cast<size_t>(extra) > text.size()) { index = text.size(); codepoint = '?'; return true; }
    for (int i = 0; i < extra; ++i) {
        const uint8_t cx = static_cast<uint8_t>(text[index++]);
        if ((cx & 0xC0) != 0x80) { codepoint = '?'; return true; }
        codepoint = (codepoint << 6) | (cx & 0x3F);
    }
    return true;
}

std::vector<uint32_t> FontCodepoints(const FontImportSettings& settings, const std::string& usedText) {
    std::set<uint32_t> set;
    for (uint32_t c = 0x20; c <= 0x7E; ++c)
        set.insert(c);
    auto addText = [&](const std::string& text) {
        size_t index = 0;
        uint32_t cp = 0;
        while (DecodeUtf8(text, index, cp))
            if (cp >= 0x20 && cp != 0x7F)
                set.insert(cp);
    };
    switch (settings.charset) {
    case FontCharset::AsciiKana:
        for (uint32_t c = 0x3041; c <= 0x3096; ++c) set.insert(c); // hiragana
        for (uint32_t c = 0x30A1; c <= 0x30FA; ++c) set.insert(c); // katakana
        for (uint32_t c : { 0x3000u, 0x3001u, 0x3002u, 0x300Cu, 0x300Du, 0x300Eu, 0x300Fu, 0x30FBu,
                            0x30FCu, 0xFF01u, 0xFF1Fu, 0xFF5Eu, 0x2026u })
            set.insert(c);
        break;
    case FontCharset::UsedText:
        addText(usedText);
        break;
    case FontCharset::Custom:
        addText(settings.customCharacters);
        break;
    default:
        break;
    }
    return { set.begin(), set.end() };
}

std::string FontFamilyName(const std::string& fontAbsolutePath) {
    std::vector<unsigned char> data;
    stbtt_fontinfo info;
    if (ReadFile(fontAbsolutePath, data) &&
        stbtt_InitFont(&info, data.data(), stbtt_GetFontOffsetForIndex(data.data(), 0))) {
        const std::string family = FamilyFromInfo(info);
        if (!family.empty())
            return family;
    }
    return NameFromFile(fontAbsolutePath);
}

bool BakeFont(const std::string& fontAbsolutePath, const FontImportSettings& settings,
              const std::vector<uint32_t>& codepoints, BakedFont& out, std::string& error) {
    out = BakedFont{};
    std::vector<unsigned char> data;
    if (!ReadFile(fontAbsolutePath, data)) {
        error = "cannot read font: " + fontAbsolutePath;
        return false;
    }
    stbtt_fontinfo info;
    const int offset = stbtt_GetFontOffsetForIndex(data.data(), 0);
    if (offset < 0 || !stbtt_InitFont(&info, data.data(), offset)) {
        error = "not a TrueType/OpenType font: " + fontAbsolutePath;
        return false;
    }
    out.familyName = FamilyFromInfo(info);
    if (out.familyName.empty())
        out.familyName = NameFromFile(fontAbsolutePath);
    out.size = std::clamp(settings.size, kFontMinSize, kFontMaxSize);
    out.smooth = settings.renderMode == FontRenderMode::Smooth;
    const float scale = stbtt_ScaleForMappingEmToPixels(&info, static_cast<float>(out.size));
    int ascent = 0, descent = 0, lineGap = 0;
    stbtt_GetFontVMetrics(&info, &ascent, &descent, &lineGap);
    out.ascent = static_cast<int>(std::lround(ascent * scale));
    out.lineHeight = std::max(1, static_cast<int>(std::lround((ascent - descent + lineGap) * scale)));

    const int padding = std::clamp(settings.padding, 0, 4);
    int penX = padding, penY = padding, rowHeight = 0;
    auto newPage = [&]() {
        out.pages.emplace_back(static_cast<size_t>(kFontAtlasSize * kFontAtlasSize), 0);
        penX = padding;
        penY = padding;
        rowHeight = 0;
    };

    for (uint32_t cp : codepoints) {
        const int glyphIndex = stbtt_FindGlyphIndex(&info, static_cast<int>(cp));
        if (glyphIndex == 0 && cp != ' ') {
            out.missing.push_back(cp);
            continue;
        }
        BakedGlyph glyph;
        glyph.codepoint = cp;
        int advance = 0, bearing = 0;
        stbtt_GetGlyphHMetrics(&info, glyphIndex, &advance, &bearing);
        glyph.advance = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(advance * scale)), 0, 255));

        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        stbtt_GetGlyphBitmapBox(&info, glyphIndex, scale, scale, &x0, &y0, &x1, &y1);
        const int w = std::clamp(x1 - x0, 0, kFontAtlasSize - 2 * padding - 1);
        const int h = std::clamp(y1 - y0, 0, kFontAtlasSize - 2 * padding - 1);
        glyph.xoff = static_cast<int8_t>(std::clamp(x0, -128, 127));
        glyph.yoff = static_cast<int8_t>(std::clamp(y0, -128, 127));
        if (w > 0 && h > 0) {
            std::vector<unsigned char> coverage(static_cast<size_t>(w * h));
            stbtt_MakeGlyphBitmap(&info, coverage.data(), w, h, w, scale, scale, glyphIndex);
            // Trim empty borders so the atlas and the draw are tight.
            int left = w, right = -1, top = h, bottom = -1;
            const int threshold = out.smooth ? 64 : 128;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                    if (coverage[static_cast<size_t>(y * w + x)] >= threshold) {
                        left = std::min(left, x); right = std::max(right, x);
                        top = std::min(top, y); bottom = std::max(bottom, y);
                    }
            if (right >= left) {
                const int tw = right - left + 1, th = bottom - top + 1;
                if (out.pages.empty())
                    newPage();
                // PS1 UVs are 8-bit: a glyph's far edge (x + w) must stay <= 255.
                const int edge = std::max(padding, 1);
                if (penX + tw + edge > kFontAtlasSize) {
                    penX = padding;
                    penY += rowHeight + padding;
                    rowHeight = 0;
                }
                if (penY + th + edge > kFontAtlasSize)
                    newPage();
                glyph.page = static_cast<uint8_t>(out.pages.size() - 1);
                glyph.x = static_cast<uint8_t>(penX);
                glyph.y = static_cast<uint8_t>(penY);
                glyph.w = static_cast<uint8_t>(tw);
                glyph.h = static_cast<uint8_t>(th);
                glyph.xoff = static_cast<int8_t>(std::clamp(x0 + left, -128, 127));
                glyph.yoff = static_cast<int8_t>(std::clamp(y0 + top, -128, 127));
                std::vector<uint8_t>& page = out.pages.back();
                for (int y = 0; y < th; ++y)
                    for (int x = 0; x < tw; ++x) {
                        const unsigned char c = coverage[static_cast<size_t>((top + y) * w + left + x)];
                        uint8_t texel = 0;
                        if (out.smooth)
                            texel = c >= 192 ? 1 : (c >= 64 ? 2 : 0);
                        else
                            texel = c >= 128 ? 1 : 0;
                        page[static_cast<size_t>((penY + y) * kFontAtlasSize + penX + x)] = texel;
                    }
                penX += tw + padding;
                rowHeight = std::max(rowHeight, th);
            }
        }
        out.glyphs.push_back(glyph);
    }
    std::sort(out.glyphs.begin(), out.glyphs.end(),
              [](const BakedGlyph& a, const BakedGlyph& b) { return a.codepoint < b.codepoint; });
    return true;
}

const BakedGlyph* BakedFont::Find(uint32_t codepoint) const {
    auto it = std::lower_bound(glyphs.begin(), glyphs.end(), codepoint,
                               [](const BakedGlyph& g, uint32_t cp) { return g.codepoint < cp; });
    return it != glyphs.end() && it->codepoint == codepoint ? &*it : nullptr;
}

int FontTextScale(const BakedFont& font, int ps1FontSize) {
    const int scale = (ps1FontSize + font.size / 2) / std::max(font.size, 1);
    return scale < 1 ? 1 : scale;
}

void LayoutFontText(const BakedFont& font, const std::string& utf8, int rectX, int rectY,
                    int rectW, int rectH, int alignment, int ps1FontSize, std::vector<FontQuad>& out) {
    out.clear();
    const int scale = FontTextScale(font, ps1FontSize);
    // Decode once; lines split on '\n'.
    std::vector<uint32_t> cps;
    size_t index = 0;
    uint32_t cp = 0;
    while (DecodeUtf8(utf8, index, cp))
        cps.push_back(cp);
    int lines = 1;
    for (uint32_t c : cps)
        if (c == '\n')
            ++lines;
    const int lineHeight = font.lineHeight * scale;
    int y = rectY + (rectH - lines * lineHeight) / 2;
    size_t start = 0;
    while (start <= cps.size()) {
        size_t end = start;
        while (end < cps.size() && cps[end] != '\n')
            ++end;
        int width = 0;
        for (size_t i = start; i < end; ++i) {
            const BakedGlyph* g = font.Find(cps[i]);
            width += (g ? g->advance : font.MissingAdvance()) * scale;
        }
        int x = rectX;
        if (alignment == 1)
            x = rectX + (rectW - width) / 2;
        else if (alignment == 2)
            x = rectX + rectW - width;
        for (size_t i = start; i < end; ++i) {
            const BakedGlyph* g = font.Find(cps[i]);
            if (!g) {
                x += font.MissingAdvance() * scale;
                continue;
            }
            if (g->w && g->h)
                out.push_back({ g, x + g->xoff * scale, y + (font.ascent + g->yoff) * scale, scale });
            x += g->advance * scale;
        }
        y += lineHeight;
        start = end + 1;
    }
}

bool Ps1UiRectFromLayout(float minX, float minY, float maxX, float maxY, float layoutW, float layoutH,
                         int& outX, int& outY, int& outW, int& outH) {
    const float safeW = std::max(layoutW, 1.0f);
    const float safeH = std::max(layoutH, 1.0f);
    const int x0 = static_cast<int>(std::floor((minX / safeW) * 320.0f + 0.5f));
    const int x1 = static_cast<int>(std::floor((maxX / safeW) * 320.0f + 0.5f));
    const int y0 = static_cast<int>(std::floor((1.0f - maxY / safeH) * 240.0f + 0.5f));
    const int y1 = static_cast<int>(std::floor((1.0f - minY / safeH) * 240.0f + 0.5f));
    outX = x0;
    outY = y0;
    outW = x1 - x0;
    outH = y1 - y0;
    return outW > 0 && outH > 0;
}

int Ps1UiFontSize(float fontSize, float layoutH) {
    return std::clamp(static_cast<int>(std::round(fontSize * 240.0f / std::max(layoutH, 1.0f))), 4, 64);
}

} // namespace MipsyncEngine
