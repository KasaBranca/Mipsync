#pragma once

#include "BitmapFont.h"
#include <memory>
#include <string>
#include <vector>

namespace MipsyncEngine {

class Scene;
class Texture;

/// A font asset baked for the editor: the same atlas the PS1 build uploads,
/// as GL textures (white texels; alpha 1, 0.5 for Smooth edges, 0).
struct FontRenderData {
    FontImportSettings settings;
    BakedFont font;
    std::vector<std::shared_ptr<Texture>> pages;
    std::string error;
};

/// Baked font for a project-relative font path. `usedText` feeds
/// FontCharset::UsedText. Rebakes when the font, its settings or the used
/// text change. Null when the file cannot be read.
/// `sizeOverride` > 0 bakes at that size instead of the import setting (the
/// default font follows each Text's Font Size).
const FontRenderData* GetFontRenderData(const std::string& projectRelPath, const std::string& usedText,
                                        int sizeOverride = 0);

/// The font a Text draws with: its own, or the built-in default.
std::string EffectiveTextFontPath(const std::string& fontPath);
/// Bake size for a Text's PS1 font size: the default font matches it.
int DefaultFontBakeSize(int ps1FontSize);

/// Drop a cached font (its settings were edited).
void InvalidateFontRenderData(const std::string& projectRelPath);

/// The text of every Text in the scene that draws with this font.
std::string CollectFontUsedText(Scene& scene, const std::string& projectRelPath);

} // namespace MipsyncEngine
