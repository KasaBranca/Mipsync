#pragma once
// ─────────────────────────────────────────────────
// Mipsync Engine — Editor icon set
//
// One family of line icons authored as SVG (resources/icons/ui, 24 px grid,
// 1.75 stroke, round caps/joins, currentColor). Icons are rasterized with
// nanosvg at the exact pixel size they are drawn at, cached as white
// alpha masks, and tinted per draw call, so every size stays crisp.
// ─────────────────────────────────────────────────

#include <imgui.h>

namespace MipsyncEngine {

enum class EditorIcon {
    // Scene tools
    Move, Rotate, Scale, Local, World, Stats, Gizmos,
    // Transport
    Play, Pause, Stop, Step, First, Last, Previous, Next,
    // Objects / components
    Transform, Mesh, Skinned, Camera, Sun, Bulb, Spot, Audio, Script, Rigidbody,
    ColliderBox, ColliderSphere, ColliderCapsule, ColliderMesh, Animator, PostProcess,
    Canvas, Text, Image, Button, ButtonGroup, Spectrum, Cull, Terrain, Subdivide,
    Empty, Prefab,
    // Assets
    Folder, Material, Scene, Clip, File, Model, Texture,
    // ProModeler
    PmObject, PmVertex, PmEdge, PmFace,
    ShapeBox, ShapePlane, ShapeRamp, ShapeStairs, ShapeCylinder, ShapeCone, ShapePyramid, ShapeCustom,
    Extrude, Flip, Trash, Bevel, Loop,
    // Generic
    More,
    Plus, Minus, Sidebar, Arrange, Frame, Link, Search, Flag, ArrowRight, Help,
    Sliders, Palette, Console, Gamepad, Reset,
    Monitor, Hammer, Grip, FolderOpen, CheckCircle, XCircle,
    // Terrain tools
    TerrainSculpt, TerrainPaint, TerrainSettings,
    Count
};

/// Draws `icon` centered at `center`, `size` pixels square, tinted `color`.
/// The bitmap is aligned to the pixel grid at the requested size.
void DrawEditorIcon(ImDrawList* drawList, EditorIcon icon, ImVec2 center, float size,
                    ImU32 color);

/// Full-color component icons (resources/icons/components, 16 px grid), drawn
/// in the Hierarchy and Inspector. Each category has one hue (see the README
/// there); `currentColor` parts follow the theme. Icons without a full-color
/// file fall back to the line icon tinted with the theme's secondary text.
/// `tint` multiplies the colors; lower its alpha for disabled components.
void DrawEditorComponentIcon(ImDrawList* drawList, EditorIcon icon, ImVec2 center, float size,
                             ImU32 tint = IM_COL32_WHITE);

/// Full-color Project window icons (resources/icons/assets, 64 px grid).
/// Unlike EditorIcon these keep their authored colors: they label files in
/// the asset grid, where a tinted line glyph would read as UI chrome.
enum class EditorAssetIcon {
    Folder, Scene, Script, Texture, Material, Animator, Prefab, Model, Clip, Audio, File,
    FolderFull, // folder with something inside
    Count
};

/// Draws `icon` centered at `center`, `size` pixels square. `tint` multiplies
/// the authored colors (white keeps them; lower alpha dims read-only items).
void DrawEditorAssetIcon(ImDrawList* drawList, EditorAssetIcon icon, ImVec2 center, float size,
                         ImU32 tint = IM_COL32_WHITE);

/// Releases the cached textures while the editor's graphics context is active.
void ReleaseEditorIconTextures();

} // namespace MipsyncEngine
