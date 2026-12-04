#pragma once
// ─────────────────────────────────────────────────
// Mipsync Engine — Entity/Component System (Simplified ECS)
// ─────────────────────────────────────────────────

#include <string>
#include <vector>
#include <memory>
#include <algorithm>
#include <typeinfo>
#include <unordered_map>
#include <unordered_set>
#include <cstdint>
#include <optional>

#include "../mips/PS1SceneExport.h"
#include <glm/glm.hpp>
#include "../renderer/Camera.h"
#include "../assets/BuiltinAssets.h"

namespace MipsyncEngine {

class Entity;

// ─────────────────────────────────────────────────
// Components
// ─────────────────────────────────────────────────

struct Component {
    Entity* entity = nullptr;
    bool enabled = true;
    virtual ~Component() = default;
};

struct TagComponent : public Component {
    std::string tag = "Entity";
    TagComponent(const std::string& t) : tag(t) {}
};

struct TransformComponent : public Component {
    glm::vec3 position = { 0.0f, 0.0f, 0.0f };
    /// Euler degrees: X = pitch, Y = yaw, Z = roll. Composed as yaw → pitch → roll (Ry·Rx·Rz).
    glm::vec3 rotation = { 0.0f, 0.0f, 0.0f };
    glm::vec3 scale    = { 1.0f, 1.0f, 1.0f };

    static glm::mat4 RotationMatrixFromEuler(const glm::vec3& eulerDegrees);
    glm::mat4 GetTransform() const;
};

class Mesh;
class Texture;

struct SkeletalModelAsset;
struct AnimatorControllerAsset;
struct SkinnedMesh;

struct AnimatorRuntimeValues {
    std::unordered_map<std::string, float> floats;
    std::unordered_map<std::string, bool> bools;
    std::unordered_map<std::string, int> ints;
    std::unordered_map<std::string, bool> triggers;
};

/// Selects the renderer path used for PS1 caching, clipping and draw priority.
/// Shared by rigid and skinned mesh renderers so both serialize and export the
/// same Mesh Type contract.
enum class MeshTypePreset : uint8_t {
    Prop = 0,
    Corridor = 1,
    Character = 2,
    Viewmodel = 3,
    Floor = 4,
};

struct SkinnedMeshRendererComponent : public Component {
    bool legacyRenderUnlit = false;
    std::optional<bool> materialRenderUnlit;
    bool IsUnlit() const { return materialRenderUnlit.value_or(legacyRenderUnlit); }
    using TypePreset = MeshTypePreset;

    enum class Ps1ExportMode : uint8_t {
        Off = 0,
        StaticPose,
        RigidBones,
    };

    std::shared_ptr<SkinnedMesh> mesh;
    std::shared_ptr<Texture> texture;
    glm::vec4 color = { 1.0f, 1.0f, 1.0f, 1.0f };
    std::string modelPath;
    std::string texturePath;
    std::string materialPath;
    glm::vec2 textureTiling = { 1.0f, 1.0f };
    glm::vec2 textureOffset = { 0.0f, 0.0f };
    /// Skinned renderers default to the dynamic Character path.
    TypePreset typePreset = TypePreset::Character;
    /// Index into SkeletalModelAsset::meshParts (-1 = draw all submeshes).
    int meshPartIndex = -1;
    Ps1ExportMode ps1ExportMode = Ps1ExportMode::RigidBones;
    int ps1VertexAnimFps = 30;
    int ps1VertexAnimMaxFrames = 96;
    int ps1VertexAnimTargetTris = 320;
    int ps1VertexAnimTargetVerts = 1000;
    float ps1VertexAnimMaxSourceMB = 4.0f;
    bool ps1SeamFill = false;

    std::shared_ptr<SkinnedMesh> ps1RigidPreviewMesh;
    uint32_t ps1RigidPreviewVersion = 0;
    std::shared_ptr<Mips::Ps1SkinnedPreview> ps1VertexPreview;

    void SetModelFile(const std::string& projectRelPath);
};

/// References a bone in a shared skeletal model (hierarchy display / future gizmos).
struct BoneComponent : public Component {
    std::string modelPath;
    int boneIndex = -1;
};

struct AnimatorComponent : public Component {
    std::string modelPath;
    std::string controllerPath;
    std::shared_ptr<SkeletalModelAsset> model;
    std::shared_ptr<AnimatorControllerAsset> controller;

    std::string currentState;
    std::string nextState;
    float stateTime = 0.0f;
    float transitionDuration = 0.0f;
    float transitionTime = 0.0f;
    bool inTransition = false;

    AnimatorRuntimeValues parameters;
    /// Trigger parameters explicitly held by Mips# until ReleaseTrigger.
    std::unordered_set<std::string> heldTriggers;
    glm::mat4 boneMatrices[128]{};

    /// Global playback speed multiplier (default 1).
    float speed = 1.0f;
    /// Animation sampling rate used by baked/exported runtimes. It does not alter playback speed.
    float animationFps = 30.0f;

    /// Inspector debug: ignore controller and always skin with bind pose.
    bool debugBindPoseOnly = false;

    void ReloadAssets();
    void ResetToDefaultState();
};

struct MeshRendererComponent : public Component {
    bool legacyRenderUnlit = false;
    std::optional<bool> materialRenderUnlit;
    bool IsUnlit() const { return materialRenderUnlit.value_or(legacyRenderUnlit); }
    using TypePreset = MeshTypePreset;

    std::shared_ptr<Mesh> mesh;
    std::shared_ptr<Mesh> ps1PreviewMesh;
    uint32_t ps1PreviewMeshVersion = 0;
    std::shared_ptr<Texture> texture;
    std::shared_ptr<Texture> ps1PreviewTexture;
    std::string ps1PreviewTexturePath;
    /// Resolved material color used by the renderer. Not a per-object property.
    glm::vec4 color = { 1.0f, 1.0f, 1.0f, 1.0f };
    std::string meshPrimitive = "Cube";
    float meshSize = 1.0f;
    /// Project-relative path when meshPrimitive == "File" (e.g. assets/models/foo.fbx).
    std::string meshPath;
    /// Imported mesh instance; -1 keeps the legacy combined model.
    int meshPartIndex = -1;

    /// Error-shader color for "None (Material)" or an unreadable material.
    static inline const glm::vec4 kErrorColor{ 1.0f, 0.0f, 1.0f, 1.0f };

    /// Resolved texture of the assigned material (project-relative path).
    std::string texturePath;
    /// The renderer's material, the only serialized appearance property.
    /// New renderers use the read-only built-in default (checkerboard);
    /// empty means "None (Material)".
    std::string materialPath = BuiltinAssets::kDefaultMaterial;
    /// materialPath whose values color/texture/tiling/offset currently hold.
    /// Empty optional means not resolved yet; the renderer resolves on draw.
    std::optional<std::string> resolvedMaterialPath;
    /// Resolved UV scale/offset from the assigned material.
    glm::vec2 textureTiling = { 1.0f, 1.0f };
    glm::vec2 textureOffset = { 0.0f, 0.0f };
    /// Selects the PS1 runtime path used for caching, clipping and draw priority.
    TypePreset typePreset = TypePreset::Prop;
    /// Visible only in editor Scene View; skipped by Game View, player, and PS1 export.
    bool editorOnly = false;
    /// Writes depth over a pre-rendered background without drawing color.
    bool prerenderOccluder = false;
    bool ps1SeamFill = false;
    /// PS1 has no depth buffer. Positive metres sort this mesh farther away so
    /// objects standing on or wrapped around it paint over it (roads, wheels
    /// inside arches); negative values sort it nearer. Desktop ignores it.
    float ps1DepthBias = 0.0f;

    void RebuildMesh();
    void SetPrimitive(const std::string& primitive, float size);
    void SetMeshFile(const std::string& projectRelPath);
};

/// Adds render-only triangle density to control affine texture warping on PS1.
/// Collider geometry is intentionally left untouched.
struct MeshSubdividerComponent : public Component {
    int maxLevels = 1;
    float maxEdgeLength = 1.0f;
    bool preview = true;

    std::shared_ptr<Mesh> previewMesh;
    const Mesh* previewSource = nullptr;
    int previewLevels = -1;
    float previewMaxEdgeLength = -1.0f;
    glm::vec3 previewWorldScale{ 0.0f };

    void InvalidatePreview() {
        previewMesh.reset();
        previewSource = nullptr;
        previewLevels = -1;
    }
};

struct TerrainComponent : public Component {
    enum class BrushMode : uint8_t {
        Raise = 0,
        Lower,
        Smooth,
        Paint,
    };

    float size = 100.0f;
    int subdivisions = 32;
    float heightScale = 2.0f;
    float noiseScale = 0.18f;
    int seed = 1337;
    bool flat = false;

    std::vector<float> heights;
    std::vector<glm::vec4> paintColors;

    bool brushEnabled = true; // new terrains open with Raise or Lower selected
    BrushMode brushMode = BrushMode::Raise;
    float brushRadius = 2.0f;
    float brushStrength = 10.0f; // Opacity, 0..10
    glm::vec4 brushColor = { 0.42f, 0.30f, 0.16f, 1.0f };
    int brushShape = 0; // index into BrushShapeName / BrushFalloff
    /// Paint Texture layers, drawn over the MeshRenderer's material in order.
    /// Each layer has a 0..255 weight per grid vertex; weights fade across a
    /// cell, so painted textures blend into each other. `tileSize` is the world
    /// size of one texture repeat.
    struct TextureLayer {
        std::string material;
        float tileSize = 4.0f;
        std::vector<uint8_t> weights; // (subdivisions + 1)^2, empty = unpainted
    };
    static constexpr int kMaxTextureLayers = 32;
    std::vector<TextureLayer> textureLayers;
    int paintLayer = 0;              // selected textureLayers index
    bool brushErase = false;         // Paint: fade layers back to the base material (Shift)
    /// One mesh per painted layer, vertex alpha = weight (RebuildMesh; not saved).
    std::vector<std::shared_ptr<Mesh>> layerMeshes;

    static constexpr int kBrushShapeCount = 7;
    static const char* BrushShapeName(int shape);
    /// Brush influence (0..1) at `p`, in brush space: the unit disc spans [-1, 1].
    static float BrushFalloff(int shape, glm::vec2 p);
    /// Height at a local XZ position, bilinear between grid vertices.
    float SampleHeight(float localX, float localZ) const;

    void EnsureData();
    /// One brush dab at `localPoint`. `amount` scales the effect; the Editor
    /// passes elapsed seconds × 2 so a held or dragged brush works at a steady rate.
    bool ApplyBrush(const glm::vec3& localPoint, float amount = 1.0f);
    void ResetProcedural();
    void ClearPaint();
    /// Cover the whole terrain with `layer` (layers above it are cleared).
    void FillLayer(int layer);
    void RemoveLayer(int layer);
    /// Older scenes stored one layer id per cell (0 = base); turn that into weights.
    void ImportCellLayers(const std::vector<uint8_t>& cells);
    void RebuildMesh(MeshRendererComponent& renderer);
};

/// Static collision following the terrain surface. Every Terrain has one
/// (added automatically and not removable while the Terrain exists).
struct TerrainColliderComponent : public Component {
};

struct ProModelerVertex {
    glm::vec3 position{ 0.0f };
    glm::vec3 normal{ 0.0f, 1.0f, 0.0f };
    glm::vec2 uv{ 0.0f };
    glm::vec4 color{ 1.0f };
};

struct ProModelerComponent : public Component {
    enum class Shape : uint8_t {
        Box = 0,
        Plane,
        Ramp,
        Stairs,
        Custom,
        Cylinder,
        Cone,
        Pyramid,
    };

    Shape shape = Shape::Box;
    glm::vec3 size{ 1.0f, 1.0f, 1.0f };
    int steps = 4;
    int sides = 16;
    float extrudeAmount = 0.25f;
    float bevelAmount = 0.1f;
    std::vector<ProModelerVertex> vertices;
    std::vector<uint32_t> indices;
    // Rendering still uses triangles, but editing uses stable polygon face IDs.
    // Two triangles with the same ID are one quad face; a loop cut assigns
    // different IDs so each side remains independently selectable.
    std::vector<uint32_t> triangleFaceIds;
    uint32_t nextFaceId = 1;
    // Per semantic face material overrides. Faces without an entry use the
    // MeshRenderer material.
    std::unordered_map<uint32_t, std::string> faceMaterialPaths;

    void ResetBox();
    void ResetPlane();
    void ResetRamp();
    void ResetStairs();
    void ResetCylinder();
    void ResetCone(bool pyramid = false);
    void RecalculatePlanarUVs();
    void RecalculateNormals();
    void EnsureFaceTopology();
    void MoveFaceVertices(const glm::vec3& direction, float amount);
    void ExtrudeFaces(const std::vector<size_t>& faceTriangles, std::vector<uint32_t>& outSelectedVertices, std::vector<size_t>& outSelectedFaceTriangles);
    bool ConnectOppositeEdges(const std::pair<uint32_t, uint32_t>& first,
                              const std::pair<uint32_t, uint32_t>& second,
                              std::vector<uint32_t>& outSelectedVertices);
    bool BevelEdge(const std::pair<uint32_t, uint32_t>& edge, float amount,
                   std::vector<uint32_t>& outSelectedVertices,
                   std::vector<std::pair<uint32_t, uint32_t>>& outSelectedEdges);
    bool DeleteFaces(const std::vector<size_t>& faceTriangles);
    void FlipFaces(const std::vector<size_t>& faceTriangles);
    void RebuildMesh(MeshRendererComponent& renderer, bool preserveVertexData = false);
};

struct CameraComponent : public Component {
    Camera camera;
    bool primary = true;
    std::string prerenderedBackgroundPath;
    /// Optional trigger entity that selects this pre-rendered shot.
};

/// Culls/hides distant meshes, characters, or lights beyond a specified radius.
/// Can be attached to a Camera (or any entity), with an optional target entity (e.g. Player character).
struct DistanceCullComponent : public Component {
    float cullDistance = 30.0f;
    /// Optional target entity ID used as the distance reference center (0 = this entity / camera).
    uint32_t targetEntityId = 0;
    bool cullMeshRenderers = true;
    bool cullSkinnedMeshes = true;
    bool cullLights = true;
    /// When true, culling is also visible in the editor scene view (not just play/build).
    bool previewInEditor = false;
};

/// Culls/hides meshes, characters, or lights that are outside the camera's view frustum.
struct FrustumCullComponent : public Component {
    float margin = 1.5f; ///< Safety margin in meters to prevent clipping at screen borders.
    bool cullMeshRenderers = true;
    bool cullSkinnedMeshes = true;
    bool cullLights = true;
    /// When true, culling is also visible in the editor scene view (not just play/build).
    bool previewInEditor = false;
};

struct MipsScriptComponent : public Component {
    std::string scriptPath;
    std::shared_ptr<Mips::CompiledModule> module;
    /// Inspector values per compiled field index (float/int).
    std::vector<double> fieldValues;
    /// Project-relative asset paths for AudioClip fields, aligned to module fields.
    std::vector<std::string> fieldAssetPaths;
};

enum class ColliderShape : uint8_t {
    Box = 0,
    Sphere,
    Capsule,
    Mesh, ///< MeshRenderer geometry; convex hull or static triangle mesh.
};

struct ColliderComponent : public Component {
    ColliderShape shape = ColliderShape::Box;
    glm::vec3 center{ 0.0f, 0.0f, 0.0f };
    /// Box half-extents (local space, before transform scale).
    glm::vec3 halfExtents{ 0.5f, 0.5f, 0.5f };
    float radius = 0.5f;
    /// Capsule: height of cylindrical section (excluding hemisphere caps).
    float capsuleHeight = 1.0f;
    /// Mesh only. When false, preserve the source triangles as a concave static collider.
    bool convex = true;
    bool isTrigger = false;
};

enum class RigidbodyType : uint8_t {
    Static = 0,
    Kinematic,
    Dynamic,
};

struct RigidbodyComponent : public Component {
    RigidbodyType bodyType = RigidbodyType::Dynamic;
    float mass = 1.0f;
    bool useGravity = true;
    float linearDrag = 0.05f;
    float bounciness = 0.2f;
    bool freezeRotation = false;
    /// When true, uses Jolt CharacterVirtual instead of a kinematic rigid body.
    bool characterController = false;
};

enum class LightType : uint8_t {
    Directional = 0,
    Point,
    Spot,
};

struct LightComponent : public Component {
    LightType type = LightType::Point;
    glm::vec3 color = { 1.0f, 1.0f, 1.0f };
    float intensity = 1.0f;
    /// Attenuation range for point/spot lights (world units).
    float range = 10.0f;
    /// Spot outer cone angle in degrees (half-angle from forward axis).
    float spotAngle = 45.0f;
    /// Spot inner cone angle in degrees (fully bright inside this cone).
    float spotInnerAngle = 30.0f;
};

/// Unity-style global post process volume. The highest-priority enabled volume
/// drives the renderer's fog / color grading / vignette settings for the scene.
struct PostProcessVolumeComponent : public Component {
    bool isGlobal = true;
    int priority = 0;

    bool fogEnabled = true;
    glm::vec3 fogColor{ 0.70f, 0.84f, 0.96f }; // matches the default sky horizon
    float fogStart = 10.0f;
    float fogEnd = 40.0f;

    bool colorGradingEnabled = false;
    float exposure = 0.0f;
    float contrast = 1.0f;
    float saturation = 1.0f;
    glm::vec3 colorFilter{ 1.0f, 1.0f, 1.0f };

    bool vignetteEnabled = false;
    glm::vec3 vignetteColor{ 0.0f, 0.0f, 0.0f };
    float vignetteIntensity = 0.35f;
    float vignetteSmoothness = 0.45f;

    /// Procedural gradient sky drawn behind the scene on PC and PS1. The
    /// colour is a function of tan(elevation): zenith at 45 degrees and above,
    /// ground from ~18 degrees below the horizon. When disabled the background
    /// is cleared to the fog colour (legacy behaviour).
    bool skyboxEnabled = true;
    glm::vec3 skyTopColor{ 0.22f, 0.45f, 0.85f };
    glm::vec3 skyHorizonColor{ 0.70f, 0.84f, 0.96f };
    glm::vec3 skyGroundColor{ 0.36f, 0.34f, 0.31f };
};

/// Unity-style audio emitter. Clip paths are project-relative and currently
/// support WAV/MP3 playback in the Windows editor/player.
enum class AudioSourceType { BGM = 0, SFX = 1, SampleSFX = 2 };

struct AudioSourceComponent : public Component {
  AudioSourceType type = AudioSourceType::BGM;
    std::string clipPath;
    bool playOnAwake = true;
    bool loop = false;
    bool mute = false;
    float volume = 1.0f;
};

// ─────────────────────────────────────────────────
// UI (Unity-style Canvas)
// ─────────────────────────────────────────────────

enum class UICanvasRenderMode : uint8_t {
    ScreenSpaceOverlay = 0,
    ScreenSpaceCamera,
    WorldSpace,
};

enum class UICanvasScaleMode : uint8_t {
    ConstantPixelSize = 0,
    ScaleWithScreenSize,
};

struct CanvasComponent : public Component {
    UICanvasRenderMode renderMode = UICanvasRenderMode::ScreenSpaceOverlay;
    UICanvasScaleMode scaleMode = UICanvasScaleMode::ConstantPixelSize;
    int sortOrder = 0;
    /// Entity ID of the camera used when renderMode == ScreenSpaceCamera (0 = primary).
    uint32_t eventCameraEntityId = 0;
    glm::vec2 referenceResolution{ 1920.0f, 1080.0f };
    float matchWidthOrHeight = 0.5f;
    float planeDistance = 1.0f;
};

struct RectTransformComponent : public Component {
    glm::vec2 anchorMin{ 0.5f, 0.5f };
    glm::vec2 anchorMax{ 0.5f, 0.5f };
    glm::vec2 pivot{ 0.5f, 0.5f };
    glm::vec2 anchoredPosition{ 0.0f, 0.0f };
    glm::vec2 sizeDelta{ 100.0f, 100.0f };
};

struct UIImageComponent : public Component {
    glm::vec4 color{ 1.0f, 1.0f, 1.0f, 1.0f };
    std::string texturePath;
    std::shared_ptr<Texture> texture;
    bool preserveAspect = false;
};

enum class UITextAlignment : uint8_t {
    Left = 0,
    Center,
    Right,
};

struct UITextComponent : public Component {
    std::string text = "New Text";
    glm::vec4 color{ 1.0f, 1.0f, 1.0f, 1.0f };
    float fontSize = 18.0f;
    UITextAlignment alignment = UITextAlignment::Center;
    /// Project-relative .ttf/.otf; empty = the built-in PS1 font.
    std::string fontPath;
};

enum class UIConfirmKey : uint8_t {
    Enter = 0,
    Space,
    Z,
    X,
    E,
    F,
};

enum class UIConfirmGamepadButton : uint8_t {
    South = 0,  // Cross / A
    East,       // Circle / B
    West,       // Square / X
    North,      // Triangle / Y
    Start,
};

/// Navigation scope for child UIButtonComponents. It owns the selected index,
/// cursor sprite, and keyboard/gamepad confirm bindings.
struct UIButtonGroupComponent : public Component {
  uint32_t navigationAudioSourceId = 0;
  uint32_t confirmAudioSourceId = 0;
    int selectedIndex = 0;
    bool wrapNavigation = true;
    bool keyboardNavigation = true;
    bool gamepadNavigation = true;
    bool keyboardConfirm = true;
    bool gamepadConfirm = true;
    UIConfirmKey confirmKey = UIConfirmKey::Enter;
    UIConfirmGamepadButton confirmButton = UIConfirmGamepadButton::South;
    std::string cursorTexturePath;
    std::shared_ptr<Texture> cursorTexture;
    glm::vec2 cursorOffset{ -28.0f, 0.0f };
    glm::vec2 cursorSize{ 24.0f, 24.0f };
    bool pressedThisFrame = false;
};

/// Selectable UI button. Buttons are intended to live under a Button Group;
/// editor creation helpers automatically create / reparent into one.
struct UIButtonClickEvent {
    bool enabled = true;
    uint32_t targetEntityId = 0;
    std::string scriptPath;
    std::string methodName;
};

struct UIButtonComponent : public Component {
    bool interactable = true;
    std::string label = "Button";
    std::string backgroundTexturePath;
    std::shared_ptr<Texture> backgroundTexture;
    bool preserveAspect = false;
    glm::vec4 normalColor{ 0.18f, 0.20f, 0.23f, 0.94f };
    glm::vec4 selectedColor{ 0.18f, 0.45f, 0.90f, 0.96f };
    glm::vec4 pressedColor{ 0.10f, 0.70f, 0.45f, 1.0f };
    glm::vec4 textColor{ 1.0f, 1.0f, 1.0f, 1.0f };
    float fontSize = 24.0f;
    std::vector<UIButtonClickEvent> onClick;
};

/// Runtime audio visualizer. A sourceEntityId of 0 follows the first playing
/// AudioSource, which is also the single streamed voice used by the PS1 build.
struct UIAudioSpectrumComponent : public Component {
    uint32_t sourceEntityId = 0;
    glm::vec4 color{ 0.1f, 0.9f, 0.65f, 1.0f };
    glm::vec4 backgroundColor{ 0.02f, 0.03f, 0.04f, 0.65f };
    int barCount = 16;
    float barGap = 4.0f;
    float sensitivity = 1.4f;
    float smoothing = 0.72f;
    std::vector<float> displayBands;
};

/// Root of UI generated from a .mui file. The Editor regenerates the subtree
/// when the file's hash differs from `hash`.
struct UIDocumentComponent : public Component {
    std::string source; // project-relative .mui path
    std::string hash;
};

// ─────────────────────────────────────────────────
// Entity
// ─────────────────────────────────────────────────

class Entity {
public:
    /// Monotonic counter for entity/component structure changes. Runtime
    /// systems use it to avoid rescanning every entity on every frame.
    static uint64_t GetStructureRevision() { return s_StructureRevision; }
    static void NotifyStructureChanged() { ++s_StructureRevision; }

    Entity(uint32_t id, const std::string& name = "Entity") : m_ID(id) {
        AddComponent<TagComponent>(name);
        AddComponent<TransformComponent>();
    }

    uint32_t GetID() const { return m_ID; }
    bool IsActive() const { return m_Active; }
    void SetActive(bool active) { m_Active = active; }
    bool IsStatic() const { return m_Static; }
    void SetStatic(bool value) { m_Static = value; }
    const std::string& GetEditorTag() const { return m_EditorTag; }
    void SetEditorTag(std::string value) { m_EditorTag = std::move(value); }
    const std::string& GetEditorLayer() const { return m_EditorLayer; }
    void SetEditorLayer(std::string value) { m_EditorLayer = std::move(value); }

    template<typename T, typename... Args>
    T& AddComponent(Args&&... args) {
        auto comp = std::make_unique<T>(std::forward<Args>(args)...);
        comp->entity = this;
        T* rawPtr = comp.get();
        m_Components.push_back(std::move(comp));
        ++s_StructureRevision;
        return *rawPtr;
    }

    template<typename T>
    T* GetComponent() {
        for (auto& comp : m_Components) {
            T* ptr = dynamic_cast<T*>(comp.get());
            if (ptr) return ptr;
        }
        return nullptr;
    }

    /// Adopt an independently owned value snapshot without changing its type.
    Component* AdoptComponent(std::unique_ptr<Component> component) {
        if (!component) return nullptr;
        component->entity = this;
        Component* result = component.get();
        m_Components.push_back(std::move(component));
        ++s_StructureRevision;
        return result;
    }

    template<typename T>
    std::vector<T*> GetComponents() {
        std::vector<T*> result;
        for (auto& comp : m_Components) {
            if (T* ptr = dynamic_cast<T*>(comp.get()))
                result.push_back(ptr);
        }
        return result;
    }

    template<typename T>
    bool HasComponent() {
        return GetComponent<T>() != nullptr;
    }

    std::vector<Component*> GetComponentsInOrder() {
        std::vector<Component*> result;
        result.reserve(m_Components.size());
        for (auto& component : m_Components)
            result.push_back(component.get());
        return result;
    }

    std::vector<const Component*> GetComponentsInOrder() const {
        std::vector<const Component*> result;
        result.reserve(m_Components.size());
        for (const auto& component : m_Components)
            result.push_back(component.get());
        return result;
    }

    void SetComponentOrder(const std::vector<Component*>& order) {
        std::vector<std::unique_ptr<Component>> reordered;
        reordered.reserve(m_Components.size());
        for (Component* requested : order) {
            auto it = std::find_if(m_Components.begin(), m_Components.end(),
                                   [&](const std::unique_ptr<Component>& component) {
                                       return component.get() == requested;
                                   });
            if (it == m_Components.end())
                continue;
            reordered.push_back(std::move(*it));
            m_Components.erase(it);
        }
        for (auto& component : m_Components)
            reordered.push_back(std::move(component));
        m_Components = std::move(reordered);
    }

    void MatchComponentOrder(const Entity& source) {
        std::vector<Component*> remaining = GetComponentsInOrder();
        std::vector<Component*> ordered;
        ordered.reserve(remaining.size());
        for (const Component* sourceComponent : source.GetComponentsInOrder()) {
            auto it = std::find_if(remaining.begin(), remaining.end(),
                                   [&](Component* component) {
                                       return typeid(*component) == typeid(*sourceComponent);
                                   });
            if (it == remaining.end())
                continue;
            ordered.push_back(*it);
            remaining.erase(it);
        }
        ordered.insert(ordered.end(), remaining.begin(), remaining.end());
        SetComponentOrder(ordered);
    }

    template<typename T>
    void RemoveComponent() {
        for (auto it = m_Components.begin(); it != m_Components.end(); ++it) {
            if (dynamic_cast<T*>(it->get())) {
                m_Components.erase(it);
                ++s_StructureRevision;
                return;
            }
        }
    }

    template<typename T>
    void RemoveComponent(T* target) {
        if (!target) return;
        for (auto it = m_Components.begin(); it != m_Components.end(); ++it) {
            if (it->get() == target) {
                m_Components.erase(it);
                ++s_StructureRevision;
                return;
            }
        }
    }

    /// 0 = no parent (root entity).
    uint32_t GetParentID() const { return m_ParentID; }
    void SetParentID(uint32_t id) { m_ParentID = id; }
    const std::vector<uint32_t>& GetChildIDs() const { return m_ChildIDs; }
    std::vector<uint32_t>& GetChildIDs() { return m_ChildIDs; }

    /// Non-empty when this entity was instantiated from a .nprefab file.
    const std::string& GetPrefabSourcePath() const { return m_PrefabSourcePath; }
    void SetPrefabSourcePath(const std::string& path) { m_PrefabSourcePath = path; }
    bool IsPrefabInstance() const { return !m_PrefabSourcePath.empty(); }

private:
    inline static uint64_t s_StructureRevision = 0;
    uint32_t m_ID;
    bool m_Active = true;
    bool m_Static = false;
    std::string m_EditorTag = "Untagged";
    std::string m_EditorLayer = "Default";
    uint32_t m_ParentID = 0;
    std::vector<uint32_t> m_ChildIDs;
    std::string m_PrefabSourcePath;
    std::vector<std::unique_ptr<Component>> m_Components;
};

/// Give a Terrain entity its TerrainCollider, and drop the collider from an
/// entity that no longer has a Terrain.
void EnsureTerrainCollider(Entity& entity);

class Scene;

/// Highest terrain surface (world Y) under a world XZ point, from every enabled
/// TerrainCollider. False when no terrain lies under the point.
bool SampleTerrainColliderHeight(const Scene& scene, const glm::vec3& worldPoint, float& outY,
                                 const Entity* ignore = nullptr);

// ─────────────────────────────────────────────────
// Scene
// ─────────────────────────────────────────────────

class Renderer;
class Framebuffer;
class Texture;

class Scene {
public:
    Scene() = default;
    ~Scene() = default;
    Scene(Scene&&) noexcept = default;
    Scene& operator=(Scene&&) noexcept = default;

    Entity* CreateEntity(const std::string& name = "Entity");
    Entity* CreateEntityWithId(uint32_t id, const std::string& name = "Entity");
    void DestroyEntity(Entity* entity);
    void Clear();
    
    void Update(float deltaTime);
    /// When false, animator clips are not advanced (edit mode); skinning uses bind pose.
    void SetAnimateCharacters(bool animate) { m_AnimateCharacters = animate; }
    bool GetAnimateCharacters() const { return m_AnimateCharacters; }
    void UploadLightsToRenderer(Renderer& renderer, bool editorSceneView = false) const;

    void Render(Renderer& renderer, const Camera& camera, Framebuffer* targetFBO = nullptr,
                uint32_t highlightEntityId = 0, bool usePs1PreviewMeshes = false,
                bool includeEditorOnlyMeshes = false, const Texture* backgroundTexture = nullptr);
    /// Renders Unity-style UI canvases on top of the 3D pass (same FBO / viewport).
    void RenderUI(class UIRenderer& uiRenderer, const Camera& camera, int viewportWidth, int viewportHeight,
                  Framebuffer* targetFBO, uint32_t activeCameraEntityId = 0,
                  bool sceneView3D = false, int layoutWidth = 0, int layoutHeight = 0);
    Camera* GetPrimaryCamera();
    Entity* GetPrimaryCameraEntity();
    void SetActiveCameraEntityId(uint32_t id) { m_ActiveCameraEntityId = id; }
    uint32_t GetActiveCameraEntityId() const { return m_ActiveCameraEntityId; }

    /// Exactly one enabled camera is marked primary (for Game View).
    void SetPrimaryCamera(Entity& entity);
    void NormalizePrimaryCameras();

    std::vector<std::unique_ptr<Entity>>& GetEntities() { return m_Entities; }
    const std::vector<std::unique_ptr<Entity>>& GetEntities() const { return m_Entities; }

    Entity* FindEntity(uint32_t id);
    const Entity* FindEntity(uint32_t id) const;

    /// True only when the entity and every parent in its hierarchy are active.
    /// Rendering and runtime systems should use this instead of checking only
    /// Entity::IsActive(), so disabling a parent disables the whole branch.
    bool IsActiveInHierarchy(const Entity& entity) const;

    /// Reparents `child` under `parent` (or detaches when `parent == nullptr`).
    /// When worldPositionStays is true, converts the existing world transform
    /// to the new parent's local space. Refuses cycles. Returns true on success.
    bool SetParent(Entity* child, Entity* parent, bool worldPositionStays = false);
    /// Reparents and inserts before/after `sibling`. sibling == nullptr inserts at root/end.
    bool ReorderEntity(Entity* child, Entity* parent, Entity* sibling, bool insertAfter,
                       bool worldPositionStays = false);

    /// Local→World matrix for `entity`, walking up the parent chain.
    glm::mat4 GetWorldMatrix(const Entity& entity) const;
    /// World matrix of the entity's parent (identity if none).
    glm::mat4 GetParentWorldMatrix(const Entity& entity) const;

    /// Pushes world translation/rotation back to each CameraComponent. Call
    /// once per frame in play mode so cameras parented to FPS rigs render correctly.
    void SyncCamerasToWorldTransforms();

    glm::vec3 GetWorldPosition(const Entity& entity) const;
    void SetWorldPosition(Entity& entity, const glm::vec3& worldPos);

    /// Deep-clones `source` and its child hierarchy (new entity IDs).
    Entity* DuplicateEntity(Entity& source);

private:
    void DetachFromParent(Entity* child);
    bool IsAncestor(uint32_t ancestorId, uint32_t descendantId) const;
    void DestroyEntityRecursive(uint32_t id);

    bool m_AnimateCharacters = false;

    std::vector<std::unique_ptr<Entity>> m_Entities;
    uint32_t m_NextEntityID = 1;
    uint32_t m_ActiveCameraEntityId = 0;
};

} // namespace MipsyncEngine
