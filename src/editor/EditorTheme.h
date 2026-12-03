#pragma once
/*
 * Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md).
 * Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

// ─────────────────────────────────────────────────
// Mipsync Engine — Editor Theme (Figma-style design system)
// ─────────────────────────────────────────────────

#include <imgui.h>

namespace MipsyncEngine {

namespace UiTokens {

constexpr ImVec4 Hex(unsigned rgb) {
    const float r = ((rgb >> 16) & 0xFF) / 255.0f;
    const float g = ((rgb >> 8) & 0xFF) / 255.0f;
    const float b = (rgb & 0xFF) / 255.0f;
    return { r, g, b, 1.0f };
}

constexpr ImVec4 Rgba(unsigned rgb, unsigned a) {
    const float r = ((rgb >> 16) & 0xFF) / 255.0f;
    const float g = ((rgb >> 8) & 0xFF) / 255.0f;
    const float b = (rgb & 0xFF) / 255.0f;
    return { r, g, b, static_cast<float>(a) / 255.0f };
}

constexpr ImVec4 WithAlpha(ImVec4 c, float a) {
    return { c.x, c.y, c.z, a };
}

// Figma-style dark chrome. The app canvas sits behind floating panels; panels
// share one surface tone; controls are one step lighter and borderless. Blue is
// reserved for selection, focus and the primary action only.
static constexpr ImVec4 Bg                = Hex(0x1E1E1E); // canvas, panel gaps
static constexpr ImVec4 BgSecondary       = Hex(0x2C2C2C); // panel surface
static constexpr ImVec4 BgTertiary        = Hex(0x383838); // controls, inputs
static constexpr ImVec4 BgHover           = Hex(0x424242);
static constexpr ImVec4 BgPressed         = Hex(0x303030);
static constexpr ImVec4 BgRowHover        = Rgba(0xFFFFFF, 0x0F);
static constexpr ImVec4 BgSelected        = Rgba(0x0D99FF, 0x4D); // list selection
static constexpr ImVec4 BgSelectedStrong  = Hex(0x0D99FF);
static constexpr ImVec4 BgMenu            = Hex(0x1F1F1F);

// brand / interactive
static constexpr ImVec4 Brand             = Hex(0x0D99FF);
static constexpr ImVec4 BrandHover        = Hex(0x3AA9FF);
static constexpr ImVec4 BrandPressed      = Hex(0x0A84DB);
static constexpr ImVec4 BrandSecondary    = Hex(0x0D99FF);
static constexpr ImVec4 BrandTertiary     = Hex(0x1B3A52);

// Mipsync mark colors (logo bars). Used sparingly as identity accents.
static constexpr ImVec4 MarkYellow        = Hex(0xF6C522);
static constexpr ImVec4 MarkRed           = Hex(0xED1B24);
static constexpr ImVec4 MarkTeal          = Hex(0x2CB7A4);
static constexpr ImVec4 MarkBlue          = Hex(0x0185C6);

// accent purple (variants / components)
static constexpr ImVec4 Component         = Hex(0x9747FF);
static constexpr ImVec4 ComponentHover    = Hex(0x8638E5);

// text
static constexpr ImVec4 Text              = Hex(0xEDEDED);
static constexpr ImVec4 TextSecondary     = Hex(0xB4B4B4);
static constexpr ImVec4 TextTertiary      = Hex(0x8C8C8C);
static constexpr ImVec4 TextDisabled      = Hex(0x626262);
static constexpr ImVec4 TextOnBrand       = Hex(0xFFFFFF);
static constexpr ImVec4 TextBrand         = Hex(0x4CB3FF);

// borders: dividers only; surfaces are separated by tone, not outlines
static constexpr ImVec4 Border            = Hex(0x3A3A3A);
static constexpr ImVec4 BorderHighlight   = Hex(0x4A4A4A);
static constexpr ImVec4 BorderStrong      = Hex(0x575757);
static constexpr ImVec4 BorderSelected    = Hex(0x0D99FF);

// feedback
static constexpr ImVec4 Danger            = Hex(0xF24822);
static constexpr ImVec4 DangerHover       = Hex(0xDC3412);
static constexpr ImVec4 DangerBg          = Hex(0x3A2018);
static constexpr ImVec4 Success           = Hex(0x14AE5C);
static constexpr ImVec4 SuccessHover      = Hex(0x009951);
static constexpr ImVec4 SuccessBg         = Hex(0x142A1E);
static constexpr ImVec4 Warning           = Hex(0xFFCD29);
static constexpr ImVec4 WarningText       = Hex(0xFAB815);

// icons: one monochrome family; color only carries state
static constexpr ImVec4 Icon              = Rgba(0xFFFFFF, 0xE0);
static constexpr ImVec4 IconSecondary     = Rgba(0xFFFFFF, 0x99);
static constexpr ImVec4 IconTertiary      = Rgba(0xFFFFFF, 0x66);
static constexpr ImVec4 IconBrand         = Hex(0x0D99FF);

} // namespace UiTokens

enum class AeroButtonKind {
    Primary,
    Secondary,
    Success,
    Danger,
};

class EditorTheme {
public:
    static void Apply();
    /// Switch the runtime palette. The engine keeps dark as its default;
    /// individual tools may opt into the light palette before calling Apply().
    static void SetDarkMode(bool dark);
    static bool IsDarkMode();
    /// Returns a font size appropriate for the primary monitor's DPI/resolution.
    /// ~13px on 1080p, ~14px on 1440p, ~16px+ on 4K.
    static float GetDefaultFontSizeForDisplay();
    /// Load fonts at the given pixel size. Call once at startup.
    static void LoadFonts(float fontSize = 0.0f); // 0 = auto-detect
    /// Rebuild the font atlas at a new size (clears old atlas). Must be called
    /// before ImGui renders the next frame; call io.Fonts->Build() afterwards.
    static void RebuildFonts(float fontSize);

    static void DrawCanvasBackground(ImDrawList* drawList, ImVec2 min, ImVec2 max);
    static void DrawTitleBar(ImDrawList* drawList, ImVec2 min, ImVec2 max, const char* title);
    /// Draw the same outside focus outline used by Godot's editor controls.
    /// This never changes widget geometry, so existing panel layouts stay intact.
    static void DrawFocusRing(ImDrawList* drawList, ImVec2 min, ImVec2 max,
                              float rounding = ShapeCornerSmall);
    static bool StyledButton(const char* label, const ImVec2& size, AeroButtonKind kind = AeroButtonKind::Primary);
    static bool Checkbox(const char* label, bool* value);
    /// Thin track, circular handle and a separate editable numeric field.
    static bool SliderFloat(const char* label, float* value, float min, float max,
                            const char* format = "%.3f", ImGuiSliderFlags flags = 0);
    static bool SliderInt(const char* label, int* value, int min, int max,
                          const char* format = "%d", ImGuiSliderFlags flags = 0);

    static ImVec4 GetClearColor();

    /// Inter weights loaded at the editor size. Regular is the default font;
    /// Medium marks tab-like/section labels, SemiBold marks headings.
    static ImFont* FontMedium();
    static ImFont* FontSemiBold();
    /// A down/right chevron stroke, the single disclosure glyph of the editor.
    static void DrawChevron(ImDrawList* drawList, ImVec2 center, float size, ImU32 color,
                            bool open);
    /// Centered title + explanation for a panel with nothing to show.
    static void DrawEmptyState(const char* title, const char* body);

    // ── Semantic aliases (used across editor panels) ──
    static ImVec4 BtnFace;
    static ImVec4 BtnFaceLight;
    static ImVec4 BtnShadow;
    static ImVec4 BtnDarkShadow;
    static ImVec4 BtnHighlight;

    static ImVec4 PanelFace;
    static ImVec4 PanelAlt;
    static ImVec4 WorkArea;
    static ImVec4 Desktop;
    static ImVec4 InputBg;

    static ImVec4 TitleBarTop;
    static ImVec4 TitleBarBottom;
    static ImVec4 TitleBarText;

    static ImVec4 Selection;
    static ImVec4 SelectionText;

    static ImVec4 PsAccent;
    static ImVec4 LinkCyan;
    static ImVec4 TextBrand;

    static ImVec4 TextPrimary;
    static ImVec4 TextSecondary;
    static ImVec4 TextMuted;
    static ImVec4 TextDisabled;

    static ImVec4 Error;
    static ImVec4 ErrorBg;
    static ImVec4 SuccessLabel;
    static ImVec4 DangerFace;
    static ImVec4 DangerText;
    static ImVec4 Warning;

    static ImVec4 BorderLight;
    static ImVec4 BorderDark;

    static constexpr float FramePaddingY         = 5.0f;
    static constexpr float ButtonHeight          = 28.0f;
    static constexpr float ShapeCornerExtraSmall = 3.0f;
    static constexpr float ShapeCornerSmall      = 5.0f;
    static constexpr float ShapeCornerMedium     = 6.0f;
    static constexpr float ShapeCornerLarge      = 8.0f;
    static constexpr float ShapeCornerExtraLarge = 12.0f;

    // Legacy aliases
    static ImVec4 Background;
    static ImVec4 Accent;
    static ImVec4 AccentHover;
    static ImVec4 AccentActive;
    static ImVec4 AccentMuted;
    static ImVec4 Primary;
    static ImVec4 OnPrimary;
    static ImVec4 SurfaceContainer;
    static ImVec4 SurfaceContainerHigh;
    static ImVec4 SurfaceRaised;
    static ImVec4 SurfaceHover;
    static ImVec4 OnSurface;
    static ImVec4 OnSurfaceVariant;
    static ImVec4 Outline;
    static ImVec4 OutlineVariant;
    static ImVec4 PanelBackground;
    static ImVec4 GlassPanel;
    static ImVec4 Border;
    static ImVec4 BorderStrong;
    static ImVec4 Success;
    static ImVec4 SuccessHover;
    static ImVec4 Danger;
    static ImVec4 DangerHover;

    static void DrawSkyGradient(ImDrawList* drawList, ImVec2 min, ImVec2 max) {
        DrawCanvasBackground(drawList, min, max);
    }

    static bool AeroButton(const char* label, const ImVec2& size, AeroButtonKind kind = AeroButtonKind::Primary) {
        return StyledButton(label, size, kind);
    }

};

} // namespace MipsyncEngine
