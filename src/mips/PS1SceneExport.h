#pragma once
#include "../ps1/Ps1ColorGrading.h"

#include "../build/BuildManifest.h"
#include "Bytecode.h"
#include "../audio/MidiFile.h"
#include "PS1Export.h"
#include "../ui/BitmapFont.h"
#include <array>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include <glm/glm.hpp>

namespace MipsyncEngine {
class Mesh;
struct Vertex;
struct SkeletalModelAsset;
class SkinnedMesh;
}

namespace MipsyncEngine::Mips {

struct Ps1ExportedScript {
    std::string path;
    std::string className;
    std::unordered_map<std::string, double> fieldOverrides;
    std::unordered_map<std::string, std::string> assetFieldOverrides;
    std::vector<int32_t> fieldValuesQ16;
    std::vector<std::string> assetFieldPaths;
};

struct Ps1TransformAnimKey {
    uint16_t frame = 0;
    float position[3] = { 0, 0, 0 };
    float rotation[3] = { 0, 0, 0 };
    float scale[3] = { 1, 1, 1 };
};

/// Flattened entity record extracted from a `.nscene` file for PS1 runtime.
struct Ps1ExportedEntity {
    uint32_t id = 0;
    uint32_t sourceEntityId = 0;
    bool active = true;
    std::string name;
    // Source-scene hierarchy. Transforms below remain flattened world-space
    // values for the renderer; the PS1 runtime uses this relationship to
    // propagate runtime parent transform changes to flattened descendants.
    uint32_t parentEntityId = 0;
    int parentEntityIndex = -1;
    float position[3] = { 0, 0, 0 };
    float rotation[3] = { 0, 0, 0 };
    float scale[3]    = { 1, 1, 1 };

    /// 0=none, 1=Cube, 2=Plane, 3=Sphere
    int meshKind = 0;
    float meshSize = 1.0f;
    std::string meshPath; // project-relative (for custom meshes)
    /// Source of a concave collider's mesh when it is not meshPath (terrains
    /// collide with their full-resolution grid, not the render mesh).
    std::string colliderMeshPath;
    uint16_t meshIndex = 0;
    uint8_t color[3] = { 180, 180, 180 };
    std::string materialPath;
    std::string texturePath; // project-relative, from meshRenderer or .nmat
    float textureTiling[2] = { 1.0f, 1.0f };
    float textureOffset[2] = { 0.0f, 0.0f };
    uint8_t textureIndex = 0; // 0 = none; 1+ into texturePaths
    bool meshEnabled = false;
    /// 0=Prop, 1=Corridor, 2=Character, 3=Viewmodel, 4=Floor.
    uint8_t renderPreset = 0;
    bool renderUnlit = false;
    bool prerenderOccluder = false;
    bool seamFill = false;
    /// MeshRenderer.ps1DepthBias in ordering-table slots (32 per metre).
    int16_t depthBiasOt = 0;
    uint8_t meshSubdivisionLevels = 0;
    float meshSubdivisionMaxEdgeLength = 0.0f;
    bool meshSubdivisionExplicit = false;
    uint16_t vertexAnimFirstMeshIndex = 0;
    uint16_t vertexAnimFrameCount = 0;
    uint8_t vertexAnimFps = 0;
    std::string vertexIdleMeshPath;
    uint16_t vertexIdleFirstMeshIndex = 0;
    uint16_t vertexIdleFrameCount = 0;
    uint8_t vertexIdleFps = 0;
    std::string vertexWalkMeshPath;
    uint16_t vertexWalkFirstMeshIndex = 0;
    uint16_t vertexWalkFrameCount = 0;
    uint8_t vertexWalkFps = 0;
    std::string vertexAimMeshPath;
    uint16_t vertexAimFirstMeshIndex = 0;
    uint16_t vertexAimFrameCount = 0;
    uint8_t vertexAimFps = 0;
    std::string vertexTriggerMeshPath;
    uint16_t vertexTriggerFirstMeshIndex = 0;
    uint16_t vertexTriggerFrameCount = 0;
    uint8_t vertexTriggerFps = 0;
    uint16_t vertexAnimTargetTris = 320;
    uint16_t vertexAnimTargetVerts = 1000;
    uint16_t rigidAnimFirstFrame = 0;
    uint16_t rigidAnimFrameCount = 0;
    uint8_t rigidAnimFps = 0;
    uint16_t rigidIdleFirstFrame = 0;
    uint16_t rigidIdleFrameCount = 0;
    uint8_t rigidIdleFps = 0;
    uint16_t rigidWalkFirstFrame = 0;
    uint16_t rigidWalkFrameCount = 0;
    uint8_t rigidWalkFps = 0;
    uint16_t rigidAimFirstFrame = 0;
    uint16_t rigidAimFrameCount = 0;
    uint8_t rigidAimFps = 0;
    uint16_t rigidTriggerFirstFrame = 0;
    uint16_t rigidTriggerFrameCount = 0;
    uint8_t rigidTriggerFps = 0;
    uint16_t animatorStateHashes[4] = {0,0,0,0}; // idle, walk, aim, trigger
    uint8_t animatorActionCondition = 0; // 0: trigger; 1..6: numeric/bool condition
    float animatorActionThreshold = 0.0f;
    uint16_t animatorTriggerParameterHash = 0;
    /// Effective time from trigger-state entry to its first Exit Time,
    /// unsigned 8.8 seconds. Zero keeps the legacy full-clip one-shot length.
    uint16_t animatorTriggerExitDurationQ8 = 0;
    /// Outgoing Animator transition blend duration, unsigned 8.8 seconds.
    uint16_t animatorTriggerTransitionDurationQ8 = 0;
    uint32_t rigidRootEntityId = 0;
    int rigidRootEntityIndex = -1;

    // Default Animator state when it references an editable .nanim clip.
    uint16_t transformAnimFirstKey = 0;
    uint16_t transformAnimKeyCount = 0;
    uint16_t transformAnimLengthFrames = 0;
    uint16_t transformAnimStartFrame = 0;
    uint8_t transformAnimFps = 0;
    bool transformAnimLoop = false;

    bool hasCamera = false;
    bool cameraPrimary = false;
    float cameraFov = 60.0f;
    float cameraNear = 0.1f;
    float cameraFar = 100.0f;
    bool cameraDistanceCullEnabled = false;
    float cameraDistanceCullDistance = 0.0f;
    bool cameraDistanceCullMeshes = true;
    bool cameraDistanceCullSkinned = true;
    bool cameraFrustumCullEnabled = false;
    float cameraFrustumCullMargin = 0.0f;
    bool cameraFrustumCullMeshes = true;
    bool cameraFrustumCullSkinned = true;
    std::string prerenderedBackgroundPath; // project-relative PNG for pre-rendered BG
    uint8_t cameraBackgroundTextureIndex = 0; // 0 = none; 1+ into texturePaths

    /// Collider data parsed from .nscene
    int colliderShape = -1; // -1=none, 0=box, 1=sphere, 2=capsule, 3=mesh-plane
    float colliderCenter[3] = { 0, 0, 0 };
    float colliderHalfExtents[3] = { 0, 0, 0 };
    float colliderRadius = 0.0f;
    float colliderCapsuleHeight = 0.0f;
    bool colliderIsTrigger = false;
    bool colliderConvex = true;
    uint16_t colliderMeshIndex = 0;

    std::string audioClipPath;
    bool audioSfx = false;
    bool audioSample = false;
    uint8_t audioClipIndex = 0; // 0=none, 1+ into generated audio table
    bool audioEnabled = false;
    bool audioPlayOnAwake = true;
    bool audioLoop = false;
    bool audioMute = false;
    float audioVolume = 1.0f;

    std::vector<Ps1ExportedScript> scripts;
};

struct Ps1ExportedUiElement {
    uint32_t entityId = 0;
    bool visible = true;
    uint8_t kind = 0; // 1=image, 2=text, 3=audio spectrum
    int16_t x = 0;
    int16_t y = 0;
    int16_t w = 0;
    int16_t h = 0;
    uint8_t color[4] = { 255, 255, 255, 255 };
    std::string texturePath;
    uint8_t textureIndex = 0; // 0 = none; 1+ into texturePaths
    uint8_t preserveAspect = 0;
    uint8_t alignment = 1; // 0=left, 1=center, 2=right
    uint8_t fontSize = 8;
    uint16_t textOffset = 0;
    uint16_t textLength = 0;
    uint8_t spectrumBackground[4] = { 0, 0, 0, 0 };
    uint8_t spectrumBars = 16;
    uint8_t spectrumGap = 1;
    uint16_t spectrumSensitivityQ8 = 256;
    int16_t rotationDegrees = 0;
    std::string fontPath;   // project-relative .ttf/.otf; empty = built-in font
    uint8_t fontIndex = 0;  // 0 = built-in; 1+ into uiFonts
};

/// A TTF/OTF font baked for the PS1: 4-bit CLUT atlas pages in VRAM.
struct Ps1ExportedUiFont {
    std::string path;
    int sizeOverride = 0; // the default font bakes at each Text's size
    BakedFont font;
    std::vector<uint8_t> pageTextureIndices; // 1+ into texturePaths
};

struct Ps1ExportedUiButtonRect {
    uint32_t sourceEntityId = 0;
    int16_t x = 0;
    int16_t y = 0;
    int16_t w = 0;
    int16_t h = 0;
    uint16_t actionOffset = 0;
    uint8_t actionCount = 0;
    uint8_t interactable = 1;
};

struct Ps1ExportedUiButtonAction {
    uint32_t targetSourceEntityId = 0;
    std::string scriptPath;
    std::string methodName;
    uint16_t targetEntityIndex = 0;
    uint8_t moduleIndex = 0;
};

struct Ps1ExportedUiButtonGroup {
    uint32_t navigationAudioSourceId = 0, confirmAudioSourceId = 0;
    uint16_t navigationAudioSourceIndex = 0, confirmAudioSourceIndex = 0;
    uint8_t selectedIndex = 0;
    uint8_t wrapNavigation = 1;
    uint8_t gamepadNavigation = 1;
    uint8_t gamepadConfirm = 1;
    uint8_t confirmButton = 0;
    uint16_t buttonRectOffset = 0;
    uint8_t buttonCount = 0;
    int16_t cursorOffsetX = -28;
    int16_t cursorOffsetY = 0;
    int16_t cursorW = 24;
    int16_t cursorH = 24;
    std::string cursorTexturePath;
    uint8_t cursorTextureIndex = 0;
    uint16_t cursorUiOffset = 0;
};

struct Ps1ExportedUiGlyph {
    uint32_t codepoint = 0;
    uint8_t width = 0;
    uint8_t height = 0;
    uint8_t advance = 0;
    uint16_t rowOffset = 0;
};

struct Ps1ExportedAudioClip {
    bool sfx = false;
    bool sample = false;
    MidiSequence midi;
    std::string path;
    bool loop = false;
    uint32_t sampleRate = 0;
    std::vector<uint8_t> data;
};

struct Ps1TerrainMeshData {
    std::string key;
    float size = 32.0f;
    int subdivisions = 32;
    float heightScale = 2.0f;
    float noiseScale = 0.18f;
    int seed = 1337;
    bool flat = false;
    std::vector<float> heights;
    std::vector<uint32_t> colors;
};

struct Ps1ProModelerMeshData {
    std::string key;
    std::vector<float> positions; // xyz triplets
    std::vector<float> normals;   // xyz triplets
    std::vector<float> uvs;       // uv pairs
    std::vector<uint32_t> colors;  // RGBA packed
    std::vector<uint32_t> indices;
    // Local material slot N is stored as vertex alpha N+1 during export.
    std::vector<std::string> faceMaterialPaths;
    std::vector<uint8_t> faceMaterialTextureIndices;
    /// UVs are laid out for eight-repeat textures even where no material
    /// repeats (terrain blend atlases), so every texture uses that UV space.
    bool bakedRepeatUvs = false;
    /// Every face's UVs lie within one texture repeat (aligned terrain cells),
    /// so textures are used whole, never packed eight repeats to a texture.
    bool tileAlignedUvs = false;
    /// A painted terrain: lit per vertex and Gouraud shaded on the PS1.
    bool terrainVertexLight = false;
};

struct Ps1SkinnedAnimMeshData {
    std::string key;
    std::vector<float> positions; // xyz triplets
    std::vector<float> normals;   // xyz triplets
    std::vector<float> uvs;       // uv pairs
    std::vector<uint32_t> colors;  // RGBA packed
    std::vector<uint32_t> indices;
};

struct Ps1RigidBoneMeshData {
    std::string key;
    std::vector<float> positions; // xyz triplets, bone-local bind pose
    std::vector<float> normals;   // xyz triplets
    std::vector<float> uvs;       // uv pairs
    std::vector<uint32_t> colors;  // RGBA packed
    std::vector<uint32_t> indices;
};

struct Ps1RigidAnimFrame {
    float position[3] = { 0.0f, 0.0f, 0.0f };
    int16_t matrix[3][3] = {
        { 4096, 0, 0 },
        { 0, 4096, 0 },
        { 0, 0, 4096 },
    };
};

struct Ps1ExportedLight {
    int entityIndex = -1;
    uint8_t type = 0;
    float position[3] = {};
    int16_t direction[3] = { 0, 0, 4096 }; // surface to light
    int32_t colorQ12[3] = { 4096, 4096, 4096 }; // includes intensity, no LDR clamp
    float range = 0;
    int16_t cosOuter = 0, cosInner = 4096;
};

inline constexpr uint32_t kPs1PrefabRootCap = 32;

struct Ps1ExportedPrefab {
    std::string path;
    std::vector<uint32_t> rootSourceIds;
    std::vector<uint16_t> rootIndices;
};

struct Ps1SceneExportResult {
    unsigned int buildSceneIndex = 0;
    std::vector<Ps1ExportedEntity> entities;
    std::vector<Ps1ExportedPrefab> prefabs;
    int cameraEntityIndex = -1;
    std::vector<CompiledModule> modules; // unique, scene-referenced scripts only
    std::vector<std::string> moduleClassNames;
    uint32_t bindingCount = 0;

    std::vector<Ps1ExportedLight> lights; // same eight-light limit as the editor
    // Legacy template compatibility; new runtimes use lights above.
    bool     hasLight = false;
    int16_t  lightDirXYZ12_4[3] = { 0, -2048, -2048 }; // default-ish
    uint8_t  lightColor[3] = { 255, 255, 255 };
    uint8_t  ambientColor[3] = { 32, 32, 32 };

    // Highest-priority enabled Post Process Volume. Distances stay in editor
    // world units here and are emitted as 16.16 fixed for the PS1 runtime.
    bool     fogEnabled = true;
    uint8_t  fogColor[3] = { 13, 13, 20 };
    float    fogStart = 10.0f;
    float    fogEnd = 40.0f;
    Ps1::ColorGrading colorGrading;
    // Procedural gradient sky from the same volume (zenith / horizon / ground).
    bool     skyEnabled = false;
    uint8_t  skyTop[3] = { 56, 115, 217 };
    uint8_t  skyHorizon[3] = { 179, 214, 245 };
    uint8_t  skyGround[3] = { 92, 87, 79 };

    // Custom mesh export.
    std::vector<std::string> meshPaths; // unique project-relative
    std::vector<bool> meshViewModelVariants; // parallel to meshPaths; true = first-person variant
    std::vector<bool> meshOccluderVariants; // parallel to meshPaths; true = pre-render mask variant
    std::vector<uint8_t> meshSubdivisionLevels; // parallel to meshPaths
    std::vector<float> meshSubdivisionMaxEdges; // parallel to meshPaths, world units
    std::vector<glm::vec3> meshSubdivisionScales; // parallel to meshPaths
    std::vector<bool> meshSubdivisionExplicit; // parallel to meshPaths
    std::vector<Ps1TerrainMeshData> terrainMeshes;
    std::vector<Ps1ProModelerMeshData> proModelerMeshes;
    std::vector<Ps1SkinnedAnimMeshData> skinnedAnimMeshes;
    std::vector<Ps1RigidBoneMeshData> rigidBoneMeshes;
    std::vector<Ps1RigidAnimFrame> rigidAnimFrames;
    std::vector<Ps1TransformAnimKey> transformAnimKeys;

    // Textures referenced by entities (project-relative paths).
    std::vector<std::string> texturePaths;
    std::vector<int> textureMaxSizes;

    // Pre-rendered background image (project-relative path, empty = none).
    std::string backgroundImagePath;
    std::vector<std::string> backgroundImagePaths;
    uint8_t backgroundTextureIndex = 0; // 0 = none; 1+ into texturePaths

    // Screen-space Canvas UI rendered by the PS1 runtime.
    std::vector<Ps1ExportedUiElement> uiElements;
    std::vector<Ps1ExportedUiButtonGroup> uiButtonGroups;
    std::vector<Ps1ExportedUiButtonRect> uiButtonRects;
    std::vector<Ps1ExportedUiButtonAction> uiButtonActions;
    std::string uiTextBlob;
    std::vector<Ps1ExportedUiGlyph> uiGlyphs;
    std::vector<uint16_t> uiGlyphRows;
    std::vector<Ps1ExportedUiFont> uiFonts;
    /// Font atlas pages by texture path: 256x256 CLUT indices.
    std::unordered_map<std::string, std::vector<uint8_t>> indexedTexturePages;

    std::vector<Ps1ExportedAudioClip> audioClips;
};

/// Parse the startup scene from `bootManifest`, compile referenced `.mips`
/// scripts, and write `generated/scene_data.c` + refresh `scripts_data.c`.
bool ExportPs1SceneAndScripts(const std::string& projectRoot,
                              const BuildManifest& bootManifest,
                              const std::string& generatedDir,
                              Ps1SceneExportResult& outResult,
                              std::string& outError);

/// Builds the same reduced static mesh used by PS1 export, but uploads it for editor preview.
std::shared_ptr<Mesh> BuildPs1PreviewMesh(const Mesh& sourceMesh, bool preserveUvSeams = true);

/// Stable clustered topology shared with vertex-animation export. Pose vertices
/// are averaged after skinning, preserving influences across articulated joints.
struct Ps1SkinnedPreview {
    std::shared_ptr<SkinnedMesh> mesh;
    std::vector<std::vector<uint32_t>> sourceClusters;
    std::vector<uint32_t> indices;
    std::shared_ptr<SkeletalModelAsset> sourceModel;
    int meshPart = -1, targetTris = 0, targetVerts = 0;
    std::string controllerPath, state;
    uint64_t poseHash = 0;
    bool poseValid = false;
};
std::shared_ptr<Ps1SkinnedPreview> BuildPs1SkinnedPreview(
    const std::shared_ptr<SkeletalModelAsset>& model, int meshPartIndex, int targetTris, int targetVerts,
    const std::string& controllerPath, const std::string& state, bool viewModel = true);
void UpdatePs1SkinnedPreview(Ps1SkinnedPreview& preview, const SkeletalModelAsset& model,
                              const glm::mat4* bones);



/// Terrain export grid (cells per side) at which every cell holds whole
/// texture repeats of every texture, given per texture its repeats across the
/// terrain and offset {u, v, offsetU, offsetV}. The PS1 then maps each texture
/// whole onto a cell, at its full PS1 size, as PS1 terrains do. The largest
/// such grid up to `maxGrid` (vertex budget), or 0 if none.
int Ps1TerrainTileAlignedGrid(const std::vector<std::array<float, 4>>& repeats,
                              int maxGrid = 25, int minGrid = 4);

/// A concave (non-convex Mesh / Terrain) collider as the PS1 runtime gets it:
/// welded, reduced to the collision budget and quantized to PSX units. The
/// PS1 export and the editor's play-mode physics both build it here, so both
/// collide against identical triangles.
struct Ps1CollisionMesh {
    std::vector<std::array<int16_t, 3>> verts;      ///< normalized to +/-1024
    std::vector<std::array<int16_t, 3>> normals;    ///< per vertex, ONE = 4096
    std::vector<std::array<uint16_t, 3>> tris;
    std::vector<std::array<int16_t, 3>> triNormals; ///< ONE = 4096
    int scaleQ12 = 128;                             ///< ps1_mesh.scale_q12
    std::array<int16_t, 3> boundsCenter{ 0, 0, 0 };
    uint16_t boundsRadius = 1;
};
/// `alignBottom` mirrors imported (File) meshes, whose bottom the export
/// moves to y = 0.
bool BuildPs1CollisionMesh(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices,
                           bool alignBottom, Ps1CollisionMesh& out);

/// A terrain's collision heightfield (physics.c ps1_heightfield): its heights
/// as edited, quantized for the PS1. Shared by the export and the editor.
struct Ps1Heightfield {
    int grid = 0;            ///< cells per side
    int32_t halfSize = 0;    ///< Q16.16 world units
    int32_t cellSize = 0;    ///< Q16.16 world units
    int32_t heightUnit = 1;  ///< Q16.16 world units per height step
    std::vector<int16_t> heights;
};
Ps1Heightfield BuildPs1Heightfield(float size, int subdivisions, const std::vector<float>& heights);

/// The world transform the PS1 export gives an entity: local euler angles
/// composed in Y-X-Z order down the hierarchy, decomposed back to
/// {position, euler degrees, scale}.
struct Ps1EntityWorldTransform {
    glm::vec3 position{ 0.0f };
    glm::vec3 rotation{ 0.0f };
    glm::vec3 scale{ 1.0f };
};
Ps1EntityWorldTransform Ps1WorldTransformFromLocals(const std::vector<std::array<glm::vec3, 3>>& rootToLeafLocals);

/// Build a simplified SkinnedMesh for editor preview mirroring the PS1
/// rigid bone pipeline.
std::shared_ptr<MipsyncEngine::SkinnedMesh> BuildPs1RigidBonePreview(
    const MipsyncEngine::SkeletalModelAsset& model, int meshPartIndex, bool seamFill,
    int targetTris, int targetVerts);

} // namespace MipsyncEngine::Mips
