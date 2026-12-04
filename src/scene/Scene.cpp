#include "Scene.h"
#include "../animation/AnimationTypes.h"
#include "../animation/AnimatorRuntime.h"
#include "../animation/SkeletalModel.h"
#include "../renderer/Renderer.h"
#include <algorithm>
#include "../mips/Bytecode.h"
#include "../assets/AssetManager.h"
#include "../assets/AssetThumbnail.h"
#include "../assets/Material.h"
#include "../mips/PS1SceneExport.h"
#include "../mips/PS1TextureExport.h"
#include "../renderer/Mesh.h"
#include "../renderer/Texture.h"
#include "../renderer/Renderer.h"
#include "../renderer/Framebuffer.h"
#include "../core/Log.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <functional>
#include <array>
#include <unordered_map>
#include <utility>
#include <cmath>
#include <filesystem>
#include <charconv>
#include "SceneObjectReferences.h"
#include <limits>
#include <chrono>

namespace MipsyncEngine {

namespace {

constexpr uint32_t kPs1PreviewMeshVersion = 21;

void EnsurePs1PreviewMesh(MeshRendererComponent& meshRenderer) {
    if (meshRenderer.meshPrimitive != "File" || !meshRenderer.mesh)
        return;
    if (meshRenderer.ps1PreviewMesh && meshRenderer.ps1PreviewMeshVersion == kPs1PreviewMeshVersion)
        return;
    meshRenderer.ps1PreviewMesh = Mips::BuildPs1PreviewMesh(*meshRenderer.mesh, true);
    meshRenderer.ps1PreviewMeshVersion = kPs1PreviewMeshVersion;
}

const Mesh* ResolveSubdivisionPreview(Entity& entity, const Mesh* source,
                                      const glm::mat4& worldMatrix) {
    auto* subdivider = entity.GetComponent<MeshSubdividerComponent>();
    if (!source || !subdivider || !subdivider->enabled || !subdivider->preview ||
        subdivider->maxLevels <= 0)
        return source;

    const glm::vec3 worldScale(
        glm::length(glm::vec3(worldMatrix[0])),
        glm::length(glm::vec3(worldMatrix[1])),
        glm::length(glm::vec3(worldMatrix[2])));
    const bool scaleChanged =
        glm::any(glm::greaterThan(glm::abs(subdivider->previewWorldScale - worldScale),
                                  glm::vec3(1e-4f)));
    if (!subdivider->previewMesh || subdivider->previewSource != source ||
        subdivider->previewLevels != subdivider->maxLevels ||
        std::abs(subdivider->previewMaxEdgeLength - subdivider->maxEdgeLength) > 1e-5f ||
        scaleChanged) {
        subdivider->previewMesh = std::make_shared<Mesh>(Mesh::CreateSubdivided(
            *source, subdivider->maxLevels, subdivider->maxEdgeLength,
            worldScale, false));
        subdivider->previewSource = source;
        subdivider->previewLevels = subdivider->maxLevels;
        subdivider->previewMaxEdgeLength = subdivider->maxEdgeLength;
        subdivider->previewWorldScale = worldScale;
    }
    return subdivider->previewMesh && subdivider->previewMesh->GetIndexCount() > 0
        ? subdivider->previewMesh.get()
        : source;
}

uint8_t Expand5To8(uint16_t v) {
    v &= 0x1Fu;
    return static_cast<uint8_t>((v << 3) | (v >> 2));
}

std::shared_ptr<Texture> BuildPs1PreviewTexture(const std::string& projectRelPath, int maxSize) {
    if (projectRelPath.empty())
        return nullptr;

    Mips::PsxExportedTexture tex;
    std::string err;
    if (!Mips::LoadPsxTextureFromFile(AssetManager::Get().ToAbsolute(projectRelPath), maxSize, tex, err)) {
        MIPSYNC_WARN("PS1 preview texture skipped '{}': {}", projectRelPath, err);
        return nullptr;
    }
    if (tex.width <= 0 || tex.height <= 0 || tex.pixels565.empty())
        return nullptr;

    std::vector<unsigned char> rgba(static_cast<size_t>(tex.width) *
                                    static_cast<size_t>(tex.height) * 4u);
    for (size_t i = 0; i < tex.pixels565.size(); ++i) {
        const uint16_t px = tex.pixels565[i] & 0x7FFFu;
        const size_t off = i * 4u;
        if (px == 0) {
            rgba[off + 0] = 0;
            rgba[off + 1] = 0;
            rgba[off + 2] = 0;
            rgba[off + 3] = 0;
            continue;
        }
        rgba[off + 0] = Expand5To8(px);
        rgba[off + 1] = Expand5To8(px >> 5);
        rgba[off + 2] = Expand5To8(px >> 10);
        rgba[off + 3] = 255;
    }

    TextureParams params;
    params.nearestFilter = true;
    params.clampToEdge = false;
    params.maxSize = 0;
    return std::make_shared<Texture>(tex.width, tex.height, rgba.data(), 4, params);
}

/// The texture as the PS1 build shows it: downsized to the material's PS1
/// Texture Size, or to an eighth of it per repeat when the export packs eight
/// repeats into one texture (PS1 UVs cannot wrap). Nearest filtered.
const Texture* Ps1ResolutionTexture(const std::string& texturePath, int ps1TextureMaxSize,
                                    bool packedRepeats, const Texture* fallback) {
    if (texturePath.empty())
        return fallback;
    int texels = std::clamp(ps1TextureMaxSize, 64, 256);
    if (packedRepeats)
        texels /= 8;
    struct Entry {
        std::filesystem::file_time_type writeTime{};
        std::chrono::steady_clock::time_point checked{};
        std::shared_ptr<Texture> texture;
        bool built = false;
    };
    static std::unordered_map<std::string, Entry> cache;
    Entry& entry = cache[texturePath + "@" + std::to_string(texels)];
    // Pick up edited images, checking the file at most once a second.
    const auto now = std::chrono::steady_clock::now();
    if (entry.built && now - entry.checked < std::chrono::seconds(1))
        return entry.texture ? entry.texture.get() : fallback;
    entry.checked = now;
    std::error_code ec;
    const auto writeTime = std::filesystem::last_write_time(AssetManager::Get().ToAbsolute(texturePath), ec);
    if (!entry.built || (!ec && writeTime != entry.writeTime)) {
        entry.built = true;
        entry.writeTime = ec ? std::filesystem::file_time_type{} : writeTime;
        entry.texture = BuildPs1PreviewTexture(texturePath, texels);
    }
    return entry.texture ? entry.texture.get() : fallback;
}

/// Whether the PS1 export packs eight repeats of a mesh's texture into one
/// (mirrors IsBakedRepeatMesh): repeating ProModeler and primitive meshes do,
/// Planes only when very dense, imported meshes and terrains do not.
bool Ps1PacksRepeats(const MeshRendererComponent& meshRenderer, const Mesh* mesh, glm::vec2 tiling, glm::vec2 offset) {
    const float most = std::max(std::abs(tiling.x), std::abs(tiling.y));
    if (meshRenderer.meshPrimitive == "Plane")
        return most > 8.0f;
    if (meshRenderer.meshPrimitive == "File" || meshRenderer.meshPrimitive == "Terrain")
        return false;
    if (most > 1.0001f)
        return true;
    if (!mesh)
        return false;
    // UVs crossing a repeat boundary also need packing.
    static std::unordered_map<const Mesh*, std::pair<size_t, glm::vec4>> bounds;
    auto& [count, range] = bounds[mesh];
    const auto& vertices = mesh->GetVertices();
    if (count != vertices.size()) {
        count = vertices.size();
        range = glm::vec4(std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                          std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest());
        for (const Vertex& v : vertices)
            range = glm::vec4(glm::min(glm::vec2(range), v.uv), glm::max(glm::vec2(range.z, range.w), v.uv));
    }
    if (vertices.empty())
        return false;
    const glm::vec2 lo = glm::vec2(range.x, range.y) * tiling + offset;
    const glm::vec2 hi = glm::vec2(range.z, range.w) * tiling + offset;
    return std::floor(lo.x) != std::floor(hi.x - 1e-5f) || std::floor(lo.y) != std::floor(hi.y - 1e-5f);
}

int MaterialPs1Size(const std::string& materialPath);

const Texture* ResolveSceneViewTexture(MeshRendererComponent& meshRenderer, bool packedRepeats) {
    return Ps1ResolutionTexture(meshRenderer.texturePath, MaterialPs1Size(meshRenderer.materialPath),
                                packedRepeats, meshRenderer.texture.get());
}

struct CachedFaceMaterial {
    Material material;
    std::shared_ptr<Texture> texture;
    std::filesystem::file_time_type writeTime{};
    bool initialized = false;
    bool valid = false;
};

const CachedFaceMaterial* ResolveProModelerFaceMaterial(const std::string& projectRelPath) {
    if (projectRelPath.empty())
        return nullptr;
    static std::unordered_map<std::string, CachedFaceMaterial> cache;
    CachedFaceMaterial& entry = cache[projectRelPath];
    const std::string absolute = AssetManager::Get().ToAbsolute(projectRelPath);
    std::error_code ec;
    const auto writeTime = std::filesystem::last_write_time(absolute, ec);
    if (!entry.initialized || (!ec && writeTime != entry.writeTime)) {
        entry.initialized = true;
        entry.writeTime = ec ? std::filesystem::file_time_type{} : writeTime;
        std::string error;
        entry.valid = Material::Load(absolute, entry.material, error);
        entry.texture = entry.valid && !entry.material.texturePath.empty()
            ? AssetManager::Get().GetTexture(entry.material.texturePath)
            : nullptr;
        if (!entry.valid)
            MIPSYNC_WARN("ProModeler face material load failed '{}': {}", projectRelPath, error);
    }
    return entry.valid ? &entry : nullptr;
}

int MaterialPs1Size(const std::string& materialPath) {
    const CachedFaceMaterial* material = ResolveProModelerFaceMaterial(materialPath);
    return material ? material->material.ps1TextureMaxSize : 64; // the exporter's size for bare textures
}

void DrawProModelerWithFaceMaterials(Renderer& renderer, ProModelerComponent& proModeler,
                                     MeshRendererComponent& meshRenderer, const Mesh& mesh,
                                     const glm::mat4& worldMatrix, float projectionDepthClamp) {
    proModeler.EnsureFaceTopology();
    const size_t triangleCount = mesh.GetIndexCount() / 3u;
    if (triangleCount == 0)
        return;

    auto materialPathForTriangle = [&](size_t triangle) -> std::string {
        if (triangle >= proModeler.triangleFaceIds.size())
            return {};
        const auto it = proModeler.faceMaterialPaths.find(proModeler.triangleFaceIds[triangle]);
        return it == proModeler.faceMaterialPaths.end() ? std::string{} : it->second;
    };

    // As exported: face materials pack repeats when they tile or the mesh UVs
    // cross a repeat; the base material when its own transform does.
    const bool meshUvsRepeat = Ps1PacksRepeats(meshRenderer, &mesh, glm::vec2(1.0f), glm::vec2(0.0f));
    for (size_t first = 0; first < triangleCount; ) {
        const std::string materialPath = materialPathForTriangle(first);
        size_t end = first + 1u;
        while (end < triangleCount && materialPathForTriangle(end) == materialPath)
            ++end;

        const Texture* texture = ResolveSceneViewTexture(meshRenderer,
            Ps1PacksRepeats(meshRenderer, &mesh, meshRenderer.textureTiling, meshRenderer.textureOffset));
        glm::vec4 color = meshRenderer.color;
        glm::vec2 tiling = meshRenderer.textureTiling;
        glm::vec2 offset = meshRenderer.textureOffset;
        if (const CachedFaceMaterial* faceMaterial =
                ResolveProModelerFaceMaterial(materialPath)) {
            const glm::vec2 faceTiling = faceMaterial->material.mainTextureTiling;
            const bool packed = meshUvsRepeat || std::max(std::abs(faceTiling.x), std::abs(faceTiling.y)) > 1.0001f;
            texture = Ps1ResolutionTexture(faceMaterial->material.texturePath, faceMaterial->material.ps1TextureMaxSize,
                                           packed, faceMaterial->texture.get());
            color = faceMaterial->material.color;
            tiling = faceMaterial->material.mainTextureTiling;
            offset = faceMaterial->material.mainTextureOffset;
        }

        renderer.DrawMesh(mesh, worldMatrix, texture, color, tiling, offset,
                          static_cast<uint32_t>(first * 3u),
                          static_cast<uint32_t>((end - first) * 3u),
                          projectionDepthClamp, false);
        first = end;
    }
}

AnimatorComponent* FindAnimatorInAncestors(Entity& entity, const Scene& scene) {
    for (Entity* current = &entity; current; ) {
        if (auto* anim = current->GetComponent<AnimatorComponent>())
            return anim;
        const uint32_t parentId = current->GetParentID();
        if (parentId == 0)
            break;
        current = const_cast<Entity*>(scene.FindEntity(parentId));
    }
    return nullptr;
}

uint32_t FindSkeletalCharacterRootId(Entity& entity, const Scene& scene) {
    Entity* current = &entity;
    uint32_t rootId = entity.GetID();
    while (current) {
        if (current->GetComponent<AnimatorComponent>())
            rootId = current->GetID();
        const uint32_t parentId = current->GetParentID();
        if (parentId == 0)
            break;
        current = const_cast<Entity*>(scene.FindEntity(parentId));
    }
    return rootId;
}

int ResolveSkinnedMeshPartIndex(Entity& entity, const SkinnedMeshRendererComponent& skinned,
                                const SkeletalModelAsset& skel) {
    if (skinned.meshPartIndex >= 0 &&
        static_cast<size_t>(skinned.meshPartIndex) < skel.meshParts.size()) {
        return skinned.meshPartIndex;
    }

    std::string label;
    if (auto* tag = entity.GetComponent<TagComponent>())
        label = tag->tag;

    if (!label.empty()) {
        for (size_t i = 0; i < skel.meshParts.size(); ++i) {
            if (skel.meshParts[i].name == label)
                return static_cast<int>(i);
        }
    }

    if (skel.meshParts.size() == 1)
        return 0;

    // meshPartIndex -1 on the component means "draw all submeshes".
    if (skinned.meshPartIndex < 0)
        return -1;

    static bool warned = false;
    if (!warned) {
        MIPSYNC_WARN(
            "SkinnedMeshRenderer on '{}' has invalid meshPartIndex ({}); assign meshPart in "
            "inspector or re-spawn FBX",
            label.empty() ? "entity" : label.c_str(), skinned.meshPartIndex);
        warned = true;
    }
    return -2;
}

void FillSkinnedBoneMatrices(const SkinnedMeshRendererComponent& skinned, AnimatorComponent* animator,
                             bool animateCharacters, glm::mat4 bones[kMaxBones]) {
    for (int i = 0; i < kMaxBones; ++i)
        bones[i] = glm::mat4(1.0f);

    std::string modelPath = skinned.modelPath;
    if (modelPath.empty() && animator && !animator->modelPath.empty())
        modelPath = animator->modelPath;

    auto model = modelPath.empty() ? nullptr : AssetManager::Get().GetSkeletalModel(modelPath);
    if (!model)
        return;

    const bool hasAnimatorPose = animator && animator->enabled &&
                                 !animator->debugBindPoseOnly && animator->controller;
    if (hasAnimatorPose) {
        if (animateCharacters)
            SampleAnimatorBoneMatrices(*animator, bones);
        else
            SampleAnimatorDefaultStateBoneMatrices(*animator, bones);
        return;
    }

    model->EvaluateBoneMatrices({}, 0.0, bones);
}

} // namespace

// ─────────────────────────────────────────────────
// TransformComponent
// ─────────────────────────────────────────────────
void MeshRendererComponent::RebuildMesh() {
    ps1PreviewMesh.reset();
    ps1PreviewMeshVersion = 0;
    ps1PreviewTexture.reset();
    ps1PreviewTexturePath.clear();
    if (meshPrimitive == "File") {
        if (!meshPath.empty()) {
            mesh = AssetManager::Get().GetMesh(meshPath, meshPartIndex);
            if (mesh) {
                ps1PreviewMesh = Mips::BuildPs1PreviewMesh(*mesh, true);
                ps1PreviewMeshVersion = kPs1PreviewMeshVersion;
            }
        }
        return;
    }

    meshPath.clear();
    meshPartIndex = -1;
    if (meshPrimitive == "Sphere")
        mesh = std::make_shared<Mesh>(Mesh::CreateSphere(meshSize * 0.5f, 16, 12));
    else if (meshPrimitive == "Plane")
        mesh = std::make_shared<Mesh>(Mesh::CreatePlane(meshSize, 10));
    else if (meshPrimitive == "Terrain") {
        constexpr int subdivisions = 32;
        const int row = subdivisions + 1;
        mesh = std::make_shared<Mesh>(Mesh::CreateTerrainFromData(
            meshSize, subdivisions,
            std::vector<float>(static_cast<size_t>(row * row), 0.0f),
            std::vector<glm::vec4>(static_cast<size_t>(row * row), glm::vec4(1.0f))));
    }
    else if (meshPrimitive == "ProModeler") {
        if (!mesh)
            mesh = std::make_shared<Mesh>(Mesh::CreateCube(meshSize));
    }
    else
        mesh = std::make_shared<Mesh>(Mesh::CreateCube(meshSize));
}

void MeshRendererComponent::SetPrimitive(const std::string& primitive, float size) {
    meshPrimitive = primitive;
    meshSize = size;
    RebuildMesh();
}

void MeshRendererComponent::SetMeshFile(const std::string& projectRelPath) {
    meshPath = projectRelPath;
    meshPrimitive = "File";
    ps1PreviewMesh.reset();
    ps1PreviewMeshVersion = 0;
    mesh = AssetManager::Get().GetMesh(projectRelPath, meshPartIndex);
    if (!mesh) {
        MIPSYNC_WARN("Failed to load mesh asset: {}", projectRelPath);
        mesh = std::make_shared<Mesh>(Mesh::CreateCube(1.0f));
    }
    ps1PreviewMesh = Mips::BuildPs1PreviewMesh(*mesh, true);
    ps1PreviewMeshVersion = kPs1PreviewMeshVersion;
}

void TerrainComponent::EnsureData() {
    subdivisions = std::clamp(subdivisions, 1, 128);
    size = std::max(size, 0.01f);
    brushRadius = std::max(0.05f, brushRadius);
    brushStrength = std::clamp(brushStrength, 0.0f, 10.0f);

    const int row = subdivisions + 1;
    const size_t expected = static_cast<size_t>(row * row);
    for (TextureLayer& layer : textureLayers)
        if (!layer.weights.empty() && layer.weights.size() != expected)
            layer.weights.assign(expected, 0);
    paintLayer = std::clamp(paintLayer, 0, std::max(0, static_cast<int>(textureLayers.size()) - 1));
    if (heights.size() == expected && paintColors.size() == expected)
        return;

    heights.assign(expected, 0.0f);
    paintColors.assign(expected, glm::vec4(1.0f));
}

const char* TerrainComponent::BrushShapeName(int shape) {
    static const char* kNames[kBrushShapeCount] = {
        "Hard Round", "Soft Round", "Spot", "Noise", "Hexagon", "Star", "Square",
    };
    return kNames[std::clamp(shape, 0, kBrushShapeCount - 1)];
}

namespace {
float BrushHash(int x, int y) {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return static_cast<float>((h ^ (h >> 16)) & 0xFFFF) / 65535.0f;
}

float BrushValueNoise(glm::vec2 p) {
    const glm::vec2 i = glm::floor(p), f = p - i;
    const glm::vec2 u = f * f * (3.0f - 2.0f * f);
    const int x = static_cast<int>(i.x), y = static_cast<int>(i.y);
    return glm::mix(glm::mix(BrushHash(x, y), BrushHash(x + 1, y), u.x),
                    glm::mix(BrushHash(x, y + 1), BrushHash(x + 1, y + 1), u.x), u.y);
}

float EdgeFade(float d, float softness) {
    // 1 inside, falling to 0 over the last `softness` of the radius.
    return 1.0f - glm::smoothstep(1.0f - softness, 1.0f, d);
}
} // namespace

float TerrainComponent::BrushFalloff(int shape, glm::vec2 p) {
    const float d = glm::length(p);
    switch (shape) {
    default:
    case 0: return EdgeFade(d, 0.12f);                                           // Hard Round
    case 1: return d < 1.0f ? (1.0f - d) * (1.0f - d) : 0.0f;                  // Soft Round
    case 2: return d < 1.0f ? std::pow(1.0f - d, 4.0f) : 0.0f;                  // Spot
    case 3: {                                                                     // Noise
        if (d >= 1.0f) return 0.0f;
        const float n = BrushValueNoise(p * 3.2f + 7.0f) * 0.65f + BrushValueNoise(p * 7.0f + 3.0f) * 0.35f;
        return (1.0f - d) * glm::smoothstep(0.35f, 0.75f, n);
    }
    case 4: {                                                                     // Hexagon
        const glm::vec2 a = glm::abs(p);
        return EdgeFade(std::max(a.x * 0.8660254f + a.y * 0.5f, a.y) / 0.9f, 0.08f);
    }
    case 5: {                                                                     // Star
        if (d >= 1.0f) return 0.0f;
        const float angle = std::atan2(p.y, p.x) + 1.5707963f;
        const float edge = 0.45f + 0.55f * std::pow(std::abs(std::cos(angle * 2.5f)), 3.0f);
        return d < edge ? std::pow(1.0f - d / edge, 1.2f) : 0.0f;
    }
    case 6: {                                                                     // Square
        const glm::vec2 a = glm::abs(p);
        return EdgeFade(std::max(a.x, a.y) / 0.82f, 0.1f);
    }
    }
}

void EnsureTerrainCollider(Entity& entity) {
    const bool hasTerrain = entity.GetComponent<TerrainComponent>() != nullptr;
    auto* collider = entity.GetComponent<TerrainColliderComponent>();
    if (hasTerrain && !collider)
        entity.AddComponent<TerrainColliderComponent>();
    else if (!hasTerrain && collider)
        entity.RemoveComponent(collider);
}

bool SampleTerrainColliderHeight(const Scene& scene, const glm::vec3& worldPoint, float& outY,
                                 const Entity* ignore) {
    bool found = false;
    for (const auto& entityPtr : scene.GetEntities()) {
        Entity* entity = entityPtr.get();
        if (!entity || entity == ignore || !entity->IsActive())
            continue;
        const auto* collider = entity->GetComponent<TerrainColliderComponent>();
        const auto* terrain = entity->GetComponent<TerrainComponent>();
        if (!collider || !collider->enabled || !terrain)
            continue;
        const glm::mat4 world = scene.GetWorldMatrix(*entity);
        const glm::vec3 local = glm::vec3(glm::inverse(world) * glm::vec4(worldPoint, 1.0f));
        const float half = terrain->size * 0.5f;
        if (local.x < -half || local.x > half || local.z < -half || local.z > half)
            continue;
        const glm::vec3 surface = glm::vec3(world * glm::vec4(local.x, terrain->SampleHeight(local.x, local.z), local.z, 1.0f));
        if (!found || surface.y > outY)
            outY = surface.y;
        found = true;
    }
    return found;
}

float TerrainComponent::SampleHeight(float localX, float localZ) const {
    const int row = subdivisions + 1;
    if (subdivisions < 1 || heights.size() != static_cast<size_t>(row * row)) return 0.0f;
    const float step = size / static_cast<float>(subdivisions);
    const float fx = std::clamp((localX + size * 0.5f) / step, 0.0f, static_cast<float>(subdivisions));
    const float fz = std::clamp((localZ + size * 0.5f) / step, 0.0f, static_cast<float>(subdivisions));
    const int x0 = std::min(static_cast<int>(fx), subdivisions - 1), z0 = std::min(static_cast<int>(fz), subdivisions - 1);
    const float tx = fx - x0, tz = fz - z0;
    auto h = [&](int x, int z) { return heights[static_cast<size_t>(z * row + x)]; };
    // The surface as drawn: each cell is split along its (x+1, z)-(x, z+1)
    // diagonal (Mesh::CreateTerrainFromData, physics.c heightfields).
    if (tx + tz <= 1.0f)
        return h(x0, z0) + (h(x0 + 1, z0) - h(x0, z0)) * tx + (h(x0, z0 + 1) - h(x0, z0)) * tz;
    return h(x0 + 1, z0 + 1) + (h(x0, z0 + 1) - h(x0 + 1, z0 + 1)) * (1.0f - tx) +
           (h(x0 + 1, z0) - h(x0 + 1, z0 + 1)) * (1.0f - tz);
}

bool TerrainComponent::ApplyBrush(const glm::vec3& localPoint, float amount) {
    EnsureData();

    const float half = size * 0.5f;
    if (localPoint.x < -half - brushRadius || localPoint.x > half + brushRadius ||
        localPoint.z < -half - brushRadius || localPoint.z > half + brushRadius) {
        return false;
    }

    const int row = subdivisions + 1;
    const float step = size / static_cast<float>(subdivisions);
    const float radius = std::max(0.05f, brushRadius);
    const float strength = std::clamp(brushStrength, 0.0f, 10.0f) * std::max(0.0f, amount);
    bool touched = false;

    if (brushMode == BrushMode::Paint) {
        // Layers are composited in order, each over the ones below by its weight.
        // Painting raises the selected layer and uncovers it by fading the layers
        // above; erasing fades every layer back towards the base material.
        if (textureLayers.empty())
            return false;
        const int target = std::clamp(paintLayer, 0, static_cast<int>(textureLayers.size()) - 1);
        const size_t expected = static_cast<size_t>(row * row);
        const float rate = std::clamp(brushStrength / 10.0f, 0.0f, 1.0f) * std::max(0.0f, amount) * 4.0f;
        for (int z = 0; z <= subdivisions; ++z) {
            for (int x = 0; x <= subdivisions; ++x) {
                const float px = -half + static_cast<float>(x) * step;
                const float pz = -half + static_cast<float>(z) * step;
                const float influence = BrushFalloff(brushShape,
                    glm::vec2(px - localPoint.x, pz - localPoint.z) / radius);
                const float d = std::clamp(influence * rate, 0.0f, 1.0f);
                if (d <= 0.0f)
                    continue;
                const size_t idx = static_cast<size_t>(z * row + x);
                for (int layer = brushErase ? 0 : target; layer < static_cast<int>(textureLayers.size()); ++layer) {
                    std::vector<uint8_t>& w = textureLayers[static_cast<size_t>(layer)].weights;
                    const bool raise = !brushErase && layer == target;
                    if (w.empty()) {
                        if (!raise) continue;
                        w.assign(expected, 0);
                    }
                    const float value = w[idx] / 255.0f;
                    const float next = raise ? value + d * (1.0f - value) : value * (1.0f - d);
                    // Round away from the old value so slow strokes still move.
                    int stored = static_cast<int>(std::lround(next * 255.0f));
                    if (stored == w[idx] && d > 0.002f)
                        stored += raise ? 1 : -1;
                    stored = std::clamp(stored, 0, 255);
                    if (stored != w[idx]) {
                        w[idx] = static_cast<uint8_t>(stored);
                        touched = true;
                    }
                }
            }
        }
        return touched;
    }

    if (brushMode == BrushMode::Smooth) {
        std::vector<float> smoothed = heights;
        for (int z = 0; z <= subdivisions; ++z) {
            for (int x = 0; x <= subdivisions; ++x) {
                const size_t idx = static_cast<size_t>(z * row + x);
                const float px = -half + static_cast<float>(x) * step;
                const float pz = -half + static_cast<float>(z) * step;
                const float influence = BrushFalloff(brushShape,
                    glm::vec2(px - localPoint.x, pz - localPoint.z) / radius);
                if (influence <= 0.0f)
                    continue;

                float sum = 0.0f;
                int count = 0;
                for (int dz = -1; dz <= 1; ++dz) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int sx = std::clamp(x + dx, 0, subdivisions);
                        const int sz = std::clamp(z + dz, 0, subdivisions);
                        sum += heights[static_cast<size_t>(sz * row + sx)];
                        ++count;
                    }
                }
                smoothed[idx] = glm::mix(heights[idx], sum / static_cast<float>(count),
                                         std::clamp(influence * strength * 0.12f, 0.0f, 1.0f));
                touched = true;
            }
        }
        if (touched)
            heights.swap(smoothed);
        return touched;
    }

    for (int z = 0; z <= subdivisions; ++z) {
        for (int x = 0; x <= subdivisions; ++x) {
            const size_t idx = static_cast<size_t>(z * row + x);
            const float px = -half + static_cast<float>(x) * step;
            const float pz = -half + static_cast<float>(z) * step;
            const float influence = BrushFalloff(brushShape,
                glm::vec2(px - localPoint.x, pz - localPoint.z) / radius);
            if (influence <= 0.0f)
                continue;

            if (brushMode == BrushMode::Paint) {
                paintColors[idx] = glm::mix(paintColors[idx], brushColor,
                                            std::clamp(influence * strength * 0.18f, 0.0f, 1.0f));
                paintColors[idx].a = 1.0f;
            } else {
                const float direction = brushMode == BrushMode::Lower ? -1.0f : 1.0f;
                heights[idx] += direction * influence * strength * 0.08f;
            }
            touched = true;
        }
    }
    return touched;
}

void TerrainComponent::ResetProcedural() {
    heights.clear();
    paintColors.clear();
    for (TextureLayer& layer : textureLayers)
        layer.weights.clear();
    EnsureData();
}

void TerrainComponent::ClearPaint() {
    EnsureData();
    std::fill(paintColors.begin(), paintColors.end(), glm::vec4(1.0f));
    for (TextureLayer& layer : textureLayers)
        layer.weights.clear();
}

void TerrainComponent::FillLayer(int layer) {
    EnsureData();
    if (layer < 0 || layer >= static_cast<int>(textureLayers.size()))
        return;
    const size_t expected = static_cast<size_t>((subdivisions + 1) * (subdivisions + 1));
    textureLayers[static_cast<size_t>(layer)].weights.assign(expected, 255);
    for (size_t above = static_cast<size_t>(layer) + 1; above < textureLayers.size(); ++above)
        textureLayers[above].weights.clear();
}

void TerrainComponent::RemoveLayer(int layer) {
    if (layer < 0 || layer >= static_cast<int>(textureLayers.size()))
        return;
    textureLayers.erase(textureLayers.begin() + layer);
    paintLayer = std::clamp(paintLayer, 0, std::max(0, static_cast<int>(textureLayers.size()) - 1));
}

void TerrainComponent::ImportCellLayers(const std::vector<uint8_t>& cells) {
    const int sub = std::clamp(subdivisions, 1, 128);
    if (cells.size() != static_cast<size_t>(sub * sub))
        return;
    const int row = sub + 1;
    for (size_t layer = 0; layer < textureLayers.size(); ++layer) {
        const uint8_t id = static_cast<uint8_t>(layer + 1);
        if (std::find(cells.begin(), cells.end(), id) == cells.end())
            continue;
        std::vector<uint8_t>& w = textureLayers[layer].weights;
        w.assign(static_cast<size_t>(row * row), 0);
        // A vertex takes the share of its neighbouring cells that used the layer.
        for (int z = 0; z <= sub; ++z) {
            for (int x = 0; x <= sub; ++x) {
                int hits = 0, total = 0;
                for (int cz = z - 1; cz <= z; ++cz) {
                    for (int cx = x - 1; cx <= x; ++cx) {
                        if (cx < 0 || cz < 0 || cx >= sub || cz >= sub) continue;
                        ++total;
                        hits += cells[static_cast<size_t>(cz * sub + cx)] == id ? 1 : 0;
                    }
                }
                w[static_cast<size_t>(z * row + x)] = static_cast<uint8_t>(total ? hits * 255 / total : 0);
            }
        }
    }
}

void TerrainComponent::RebuildMesh(MeshRendererComponent& renderer) {
    EnsureData();
    renderer.meshPrimitive = "Terrain";
    renderer.meshSize = size;
    renderer.meshPath.clear();
    renderer.ps1PreviewMesh.reset();
    renderer.ps1PreviewMeshVersion = 0;
    renderer.ps1PreviewTexture.reset();
    renderer.ps1PreviewTexturePath.clear();
    renderer.mesh = std::make_shared<Mesh>(Mesh::CreateTerrainFromData(
        size, subdivisions, heights, paintColors, false));
    layerMeshes.clear();
    layerMeshes.resize(textureLayers.size());
    for (size_t layer = 0; layer < textureLayers.size(); ++layer) {
        const auto& weights = textureLayers[layer].weights;
        if (std::any_of(weights.begin(), weights.end(), [](uint8_t w) { return w != 0; }))
            layerMeshes[layer] = std::make_shared<Mesh>(Mesh::CreateTerrainFromData(
                size, subdivisions, heights, paintColors, false, weights));
    }
}

namespace {

void PMPushTri(std::vector<ProModelerVertex>& vertices, std::vector<uint32_t>& indices,
               const glm::vec3& a, const glm::vec3& b, const glm::vec3& c,
               const glm::vec2& uva = { 0.0f, 0.0f },
               const glm::vec2& uvb = { 1.0f, 0.0f },
               const glm::vec2& uvc = { 1.0f, 1.0f }) {
    glm::vec3 normal = glm::normalize(glm::cross(b - a, c - a));
    if (!std::isfinite(normal.x) || !std::isfinite(normal.y) || !std::isfinite(normal.z))
        normal = { 0.0f, 1.0f, 0.0f };
    const uint32_t base = static_cast<uint32_t>(vertices.size());
    vertices.push_back({ a, normal, uva, glm::vec4(1.0f) });
    vertices.push_back({ b, normal, uvb, glm::vec4(1.0f) });
    vertices.push_back({ c, normal, uvc, glm::vec4(1.0f) });
    indices.insert(indices.end(), { base + 0u, base + 1u, base + 2u });
}

void PMPushQuad(std::vector<ProModelerVertex>& vertices, std::vector<uint32_t>& indices,
                const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, const glm::vec3& d) {
    glm::vec3 normal = glm::normalize(glm::cross(b - a, c - a));
    if (!std::isfinite(normal.x) || !std::isfinite(normal.y) || !std::isfinite(normal.z))
        normal = { 0.0f, 1.0f, 0.0f };
    const uint32_t base = static_cast<uint32_t>(vertices.size());
    vertices.push_back({ a, normal, { 0.0f, 0.0f }, glm::vec4(1.0f) });
    vertices.push_back({ b, normal, { 1.0f, 0.0f }, glm::vec4(1.0f) });
    vertices.push_back({ c, normal, { 1.0f, 1.0f }, glm::vec4(1.0f) });
    vertices.push_back({ d, normal, { 0.0f, 1.0f }, glm::vec4(1.0f) });
    indices.insert(indices.end(), { base + 0u, base + 1u, base + 2u, base + 0u, base + 2u, base + 3u });
}

void PMAppendBox(std::vector<ProModelerVertex>& vertices, std::vector<uint32_t>& indices,
                 const glm::vec3& center, const glm::vec3& size) {
    const glm::vec3 h = glm::max(size * 0.5f, glm::vec3(0.001f));
    const glm::vec3 p000 = center + glm::vec3(-h.x, -h.y, -h.z);
    const glm::vec3 p001 = center + glm::vec3(-h.x, -h.y,  h.z);
    const glm::vec3 p010 = center + glm::vec3(-h.x,  h.y, -h.z);
    const glm::vec3 p011 = center + glm::vec3(-h.x,  h.y,  h.z);
    const glm::vec3 p100 = center + glm::vec3( h.x, -h.y, -h.z);
    const glm::vec3 p101 = center + glm::vec3( h.x, -h.y,  h.z);
    const glm::vec3 p110 = center + glm::vec3( h.x,  h.y, -h.z);
    const glm::vec3 p111 = center + glm::vec3( h.x,  h.y,  h.z);

    PMPushQuad(vertices, indices, p001, p101, p111, p011); // front
    PMPushQuad(vertices, indices, p100, p000, p010, p110); // back
    PMPushQuad(vertices, indices, p011, p111, p110, p010); // top
    PMPushQuad(vertices, indices, p000, p100, p101, p001); // bottom
    PMPushQuad(vertices, indices, p101, p100, p110, p111); // right
    PMPushQuad(vertices, indices, p000, p001, p011, p010); // left
}

} // namespace

void ProModelerComponent::ResetBox() {
    shape = Shape::Box;
    vertices.clear();
    indices.clear();
    faceMaterialPaths.clear();
    PMAppendBox(vertices, indices, { 0.0f, 0.0f, 0.0f }, size);
    triangleFaceIds = { 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6 };
    nextFaceId = 7;
}

void ProModelerComponent::ResetPlane() {
    shape = Shape::Plane;
    vertices.clear();
    indices.clear();
    faceMaterialPaths.clear();
    const glm::vec3 h = glm::max(size * 0.5f, glm::vec3(0.001f));
    PMPushQuad(vertices, indices,
               { -h.x, 0.0f, -h.z },
               {  h.x, 0.0f, -h.z },
               {  h.x, 0.0f,  h.z },
               { -h.x, 0.0f,  h.z });
    triangleFaceIds = { 1, 1 };
    nextFaceId = 2;
}

void ProModelerComponent::ResetRamp() {
    shape = Shape::Ramp;
    vertices.clear();
    indices.clear();
    faceMaterialPaths.clear();
    const glm::vec3 h = glm::max(size * 0.5f, glm::vec3(0.001f));
    const glm::vec3 a{ -h.x, -h.y, -h.z };
    const glm::vec3 b{  h.x, -h.y, -h.z };
    const glm::vec3 c{ -h.x, -h.y,  h.z };
    const glm::vec3 d{  h.x, -h.y,  h.z };
    const glm::vec3 e{ -h.x,  h.y,  h.z };
    const glm::vec3 f{  h.x,  h.y,  h.z };
    // Winding is outward-facing on every surface.
    PMPushQuad(vertices, indices, a, b, d, c); // bottom (-Y)
    PMPushQuad(vertices, indices, f, e, c, d); // back high (+Z)
    PMPushQuad(vertices, indices, e, f, b, a); // slope (+Y/-Z)
    PMPushTri(vertices, indices, e, a, c);     // left (-X)
    PMPushTri(vertices, indices, f, d, b);     // right (+X)
    triangleFaceIds = { 1, 1, 2, 2, 3, 3, 4, 5 };
    nextFaceId = 6;
}

void ProModelerComponent::ResetStairs() {
    shape = Shape::Stairs;
    vertices.clear();
    indices.clear();
    faceMaterialPaths.clear();
    triangleFaceIds.clear();
    nextFaceId = 1;
    const int count = std::clamp(steps, 1, 32);
    const glm::vec3 clampedSize = glm::max(size, glm::vec3(0.001f));
    const float run = clampedSize.z / static_cast<float>(count);
    const float rise = clampedSize.y / static_cast<float>(count);
    for (int i = 0; i < count; ++i) {
        const float boxHeight = rise * static_cast<float>(i + 1);
        const float zCenter = -clampedSize.z * 0.5f + run * (static_cast<float>(i) + 0.5f);
        const float yCenter = -clampedSize.y * 0.5f + boxHeight * 0.5f;
        PMAppendBox(vertices, indices, { 0.0f, yCenter, zCenter }, { clampedSize.x, boxHeight, run });
        for (int face = 0; face < 6; ++face) {
            triangleFaceIds.push_back(nextFaceId);
            triangleFaceIds.push_back(nextFaceId++);
        }
    }
}

void ProModelerComponent::ResetCylinder() {
    shape = Shape::Cylinder;
    vertices.clear();
    indices.clear();
    faceMaterialPaths.clear();
    triangleFaceIds.clear();
    nextFaceId = 1;

    const int segmentCount = std::clamp(sides, 3, 64);
    sides = segmentCount;
    const glm::vec3 clampedSize = glm::max(size, glm::vec3(0.001f));
    const float radiusX = clampedSize.x * 0.5f;
    const float radiusZ = clampedSize.z * 0.5f;
    const float halfHeight = clampedSize.y * 0.5f;
    constexpr float twoPi = 6.28318530717958647692f;

    auto pointAt = [&](int segment, float y) {
        const float angle = twoPi * static_cast<float>(segment) /
                            static_cast<float>(segmentCount);
        return glm::vec3(std::cos(angle) * radiusX, y,
                         std::sin(angle) * radiusZ);
    };
    auto pushFaceTri = [&](const glm::vec3& a, const glm::vec3& b,
                           const glm::vec3& c, const glm::vec2& uva,
                           const glm::vec2& uvb, const glm::vec2& uvc,
                           uint32_t faceId) {
        PMPushTri(vertices, indices, a, b, c, uva, uvb, uvc);
        triangleFaceIds.push_back(faceId);
    };

    // One editable quad per side with a continuous cylindrical UV seam.
    for (int segment = 0; segment < segmentCount; ++segment) {
        const int next = (segment + 1) % segmentCount;
        const glm::vec3 bottomA = pointAt(segment, -halfHeight);
        const glm::vec3 topA = pointAt(segment, halfHeight);
        const glm::vec3 topB = pointAt(next, halfHeight);
        const glm::vec3 bottomB = pointAt(next, -halfHeight);
        const float u0 = static_cast<float>(segment) / static_cast<float>(segmentCount);
        const float u1 = static_cast<float>(segment + 1) / static_cast<float>(segmentCount);
        const uint32_t base = static_cast<uint32_t>(vertices.size());
        glm::vec3 normal = glm::normalize(glm::cross(topA - bottomA, topB - bottomA));
        if (!std::isfinite(normal.x) || !std::isfinite(normal.y) || !std::isfinite(normal.z))
            normal = { 1.0f, 0.0f, 0.0f };
        vertices.push_back({ bottomA, normal, { u0, 0.0f }, glm::vec4(1.0f) });
        vertices.push_back({ topA, normal, { u0, 1.0f }, glm::vec4(1.0f) });
        vertices.push_back({ topB, normal, { u1, 1.0f }, glm::vec4(1.0f) });
        vertices.push_back({ bottomB, normal, { u1, 0.0f }, glm::vec4(1.0f) });
        indices.insert(indices.end(), {
            base + 0u, base + 1u, base + 2u,
            base + 0u, base + 2u, base + 3u,
        });
        triangleFaceIds.push_back(nextFaceId);
        triangleFaceIds.push_back(nextFaceId++);
    }

    const uint32_t topFaceId = nextFaceId++;
    const uint32_t bottomFaceId = nextFaceId++;
    const glm::vec3 topCenter{ 0.0f, halfHeight, 0.0f };
    const glm::vec3 bottomCenter{ 0.0f, -halfHeight, 0.0f };
    auto capUv = [&](const glm::vec3& point) {
        return glm::vec2(point.x / clampedSize.x + 0.5f,
                         point.z / clampedSize.z + 0.5f);
    };
    for (int segment = 0; segment < segmentCount; ++segment) {
        const int next = (segment + 1) % segmentCount;
        const glm::vec3 topA = pointAt(segment, halfHeight);
        const glm::vec3 topB = pointAt(next, halfHeight);
        const glm::vec3 bottomA = pointAt(segment, -halfHeight);
        const glm::vec3 bottomB = pointAt(next, -halfHeight);
        pushFaceTri(topCenter, topB, topA,
                    { 0.5f, 0.5f }, capUv(topB), capUv(topA), topFaceId);
        pushFaceTri(bottomCenter, bottomA, bottomB,
                    { 0.5f, 0.5f }, capUv(bottomA), capUv(bottomB), bottomFaceId);
    }
}

void ProModelerComponent::ResetCone(bool pyramid) {
    shape = pyramid ? Shape::Pyramid : Shape::Cone;
    vertices.clear(); indices.clear(); triangleFaceIds.clear(); faceMaterialPaths.clear(); nextFaceId=1;
    const int count=pyramid?4:std::clamp(sides,3,64);
    const auto half=glm::max(size,glm::vec3(0.001f))*0.5f;
    const glm::vec3 apex{0,half.y,0}, center{0,-half.y,0};
    auto point=[&](int i) {
        if(pyramid) { const glm::vec2 corners[]={{-1,-1},{1,-1},{1,1},{-1,1}};return glm::vec3(corners[i%4].x*half.x,-half.y,corners[i%4].y*half.z); }
        const float a=6.28318530718f*i/count;return glm::vec3(std::cos(a)*half.x,-half.y,std::sin(a)*half.z);
    };
    const uint32_t bottom=nextFaceId++;
    for(int i=0;i<count;++i) {
        const auto a=point(i),b=point(i+1);
        PMPushTri(vertices,indices,a,apex,b,{0,0},{0.5f,1},{1,0});triangleFaceIds.push_back(nextFaceId++);
        PMPushTri(vertices,indices,center,a,b,{0.5f,0.5f},{0,0},{1,0});triangleFaceIds.push_back(bottom);
    }
}

void ProModelerComponent::EnsureFaceTopology() {
    const size_t triangleCount = indices.size() / 3u;
    if (triangleFaceIds.size() == triangleCount) {
        for (uint32_t id : triangleFaceIds)
            nextFaceId = std::max(nextFaceId, id + 1u);
        return;
    }

    triangleFaceIds.assign(triangleCount, 0u);
    nextFaceId = 1;
    auto triangleNormal = [&](size_t tri) {
        const uint32_t i0 = indices[tri * 3u + 0u];
        const uint32_t i1 = indices[tri * 3u + 1u];
        const uint32_t i2 = indices[tri * 3u + 2u];
        return glm::normalize(glm::cross(vertices[i1].position - vertices[i0].position,
                                         vertices[i2].position - vertices[i0].position));
    };
    for (size_t seed = 0; seed < triangleCount; ++seed) {
        if (triangleFaceIds[seed] != 0u)
            continue;
        const uint32_t faceId = nextFaceId++;
        const glm::vec3 seedNormal = triangleNormal(seed);
        triangleFaceIds[seed] = faceId;
        // Legacy files had no polygon metadata. Reconstruct quads by pairing
        // one coplanar adjacent triangle instead of flood-filling an entire
        // plane; this preserves loop cuts made by older editor versions.
        for (size_t candidate = seed + 1u; candidate < triangleCount; ++candidate) {
            if (triangleFaceIds[candidate] != 0u)
                continue;
            int shared = 0;
            for (int a = 0; a < 3; ++a)
                for (int b = 0; b < 3; ++b)
                    shared += indices[seed * 3u + static_cast<size_t>(a)] ==
                              indices[candidate * 3u + static_cast<size_t>(b)];
            if (shared < 2 || glm::dot(seedNormal, triangleNormal(candidate)) < 0.995f)
                continue;
            triangleFaceIds[candidate] = faceId;
            break;
        }
    }
}

void ProModelerComponent::MoveFaceVertices(const glm::vec3& direction, float amount) {
    if (vertices.empty() || amount == 0.0f)
        return;
    const glm::vec3 dir = glm::normalize(direction);
    if (!std::isfinite(dir.x) || !std::isfinite(dir.y) || !std::isfinite(dir.z))
        return;

    float best = glm::dot(vertices[0].position, dir);
    for (const auto& v : vertices)
        best = std::max(best, glm::dot(v.position, dir));
    const float epsilon = std::max(0.0005f, glm::length(size) * 0.001f);
    for (auto& v : vertices) {
        if (std::abs(glm::dot(v.position, dir) - best) <= epsilon)
            v.position += dir * amount;
    }
    shape = Shape::Custom;
    RecalculateNormals();
}

void ProModelerComponent::ExtrudeFaces(const std::vector<size_t>& faceTriangles,
                                       std::vector<uint32_t>& outSelectedVertices,
                                       std::vector<size_t>& outSelectedFaceTriangles) {
    if (faceTriangles.empty() || indices.empty() || vertices.empty())
        return;
    EnsureFaceTopology();
    std::string inheritedMaterial;
    if (!faceTriangles.empty()) {
        const size_t faceIndex = faceTriangles.front() / 3u;
        if (faceIndex < triangleFaceIds.size()) {
            const auto materialIt = faceMaterialPaths.find(triangleFaceIds[faceIndex]);
            if (materialIt != faceMaterialPaths.end())
                inheritedMaterial = materialIt->second;
        }
    }

    // 1. Gather all unique vertex indices involved in the extrusion
    std::vector<uint32_t> selectedVIs;
    for (size_t triStart : faceTriangles) {
        for (int i = 0; i < 3; ++i) {
            uint32_t vi = indices[triStart + i];
            if (std::find(selectedVIs.begin(), selectedVIs.end(), vi) == selectedVIs.end()) {
                selectedVIs.push_back(vi);
            }
        }
    }

    // 2. Identify boundary edges (edges in the selection shared by only 1 selected triangle)
    // Key: ordered pair (min, max), Value: pair of original vertex IDs in edge order (u, v) and count
    struct EdgeInfo {
        uint32_t u, v;
        int count;
    };
    std::vector<EdgeInfo> edgeInfos;
    auto addEdge = [&](uint32_t u, uint32_t v) {
        uint32_t minVal = std::min(u, v);
        uint32_t maxVal = std::max(u, v);
        for (auto& info : edgeInfos) {
            if (std::min(info.u, info.v) == minVal && std::max(info.u, info.v) == maxVal) {
                info.count++;
                return;
            }
        }
        edgeInfos.push_back({ u, v, 1 });
    };

    for (size_t triStart : faceTriangles) {
        addEdge(indices[triStart + 0], indices[triStart + 1]);
        addEdge(indices[triStart + 1], indices[triStart + 2]);
        addEdge(indices[triStart + 2], indices[triStart + 0]);
    }

    // 3. Duplicate vertices and map old to new
    std::unordered_map<uint32_t, uint32_t> oldToNew;
    for (uint32_t vi : selectedVIs) {
        uint32_t newVi = static_cast<uint32_t>(vertices.size());
        vertices.push_back(vertices[vi]); // Copy vertex attributes
        oldToNew[vi] = newVi;
    }

    // 4. Rewrite the selected face to use the duplicated vertices. The old
    // boundary ring remains connected to neighboring faces and becomes the
    // base loop of the extrusion. Do not add an internal bottom cap: that
    // produced overlapping faces and the striped/diagonal side artifacts.
    for (size_t triStart : faceTriangles) {
        indices[triStart + 0] = oldToNew[indices[triStart + 0]];
        indices[triStart + 1] = oldToNew[indices[triStart + 1]];
        indices[triStart + 2] = oldToNew[indices[triStart + 2]];
    }

    // 5. Create one hard-edged quad per boundary edge. Side vertices are
    // intentionally separate for stable planar UVs/normals; editor movement
    // welds coincident positions so the shape still deforms as one surface.
    std::vector<uint32_t> sideTopVertices;
    for (const auto& edge : edgeInfos) {
        if (edge.count == 1) { // It is a boundary edge
            uint32_t u = edge.u;
            uint32_t v = edge.v;
            const uint32_t uNew = oldToNew[u];
            const uint32_t vNew = oldToNew[v];
            const uint32_t sideBase = static_cast<uint32_t>(vertices.size());
            vertices.push_back(vertices[u]);
            vertices.push_back(vertices[v]);
            vertices.push_back(vertices[vNew]);
            vertices.push_back(vertices[uNew]);
            indices.insert(indices.end(), {
                sideBase + 0u, sideBase + 1u, sideBase + 2u,
                sideBase + 0u, sideBase + 2u, sideBase + 3u,
            });
            triangleFaceIds.push_back(nextFaceId);
            triangleFaceIds.push_back(nextFaceId);
            if (!inheritedMaterial.empty())
                faceMaterialPaths[nextFaceId] = inheritedMaterial;
            ++nextFaceId;
            sideTopVertices.push_back(sideBase + 2u);
            sideTopVertices.push_back(sideBase + 3u);
        }
    }

    // 7. Update selection states for the editor app
    outSelectedVertices.clear();
    for (uint32_t vi : selectedVIs) {
        outSelectedVertices.push_back(oldToNew[vi]);
    }
    for (uint32_t vi : sideTopVertices)
        if (std::find(outSelectedVertices.begin(), outSelectedVertices.end(), vi) ==
            outSelectedVertices.end())
            outSelectedVertices.push_back(vi);
    // faceTriangles starts remain the same in m_indices, but they now index the new top vertices
    outSelectedFaceTriangles = faceTriangles;

    shape = Shape::Custom;
    RecalculatePlanarUVs();
    RecalculateNormals();
}

bool ProModelerComponent::ConnectOppositeEdges(
    const std::pair<uint32_t, uint32_t>& first,
    const std::pair<uint32_t, uint32_t>& second,
    std::vector<uint32_t>& outSelectedVertices) {
    if (first.first >= vertices.size() || first.second >= vertices.size() ||
        second.first >= vertices.size() || second.second >= vertices.size())
        return false;
    EnsureFaceTopology();

    uint32_t ia = first.first, ib = first.second;
    uint32_t ic = second.first, id = second.second;
    const glm::vec3 a = vertices[ia].position;
    const glm::vec3 b = vertices[ib].position;
    glm::vec3 c = vertices[ic].position;
    glm::vec3 d = vertices[id].position;
    const float epsilon = std::max(0.0005f, glm::length(size) * 0.001f);
    auto same = [&](const glm::vec3& p, const glm::vec3& q) {
        return glm::length(p - q) <= epsilon;
    };
    if (same(a, b) || same(c, d) || same(a, c) || same(a, d) ||
        same(b, c) || same(b, d))
        return false;

    // Pair the second edge so a-c and b-d are the short boundary sides.
    if (glm::length(a - c) + glm::length(b - d) >
        glm::length(a - d) + glm::length(b - c)) {
        std::swap(ic, id);
        std::swap(c, d);
    }

    // Edge overlays may return the duplicate indices of an adjacent hard
    // face. Resolve both geometric edges back to one semantic quad first.
    auto faceHasEdge = [&](uint32_t faceId, const glm::vec3& p, const glm::vec3& q) {
        for (size_t ti = 0; ti + 2 < indices.size(); ti += 3) {
            if (ti / 3u >= triangleFaceIds.size() || triangleFaceIds[ti / 3u] != faceId)
                continue;
            const uint32_t tri[3] = {indices[ti], indices[ti + 1], indices[ti + 2]};
            for (int edge = 0; edge < 3; ++edge) {
                const glm::vec3& x = vertices[tri[edge]].position;
                const glm::vec3& y = vertices[tri[(edge + 1) % 3]].position;
                if ((same(x, p) && same(y, q)) || (same(x, q) && same(y, p)))
                    return true;
            }
        }
        return false;
    };

    uint32_t replacedFaceId = 0;
    for (uint32_t faceId : triangleFaceIds) {
        if (faceId != 0u && faceHasEdge(faceId, a, b) && faceHasEdge(faceId, c, d)) {
            replacedFaceId = faceId;
            break;
        }
    }
    if (replacedFaceId == 0u)
        return false;

    std::vector<size_t> replaceTriangles;
    for (size_t ti = 0; ti + 2 < indices.size(); ti += 3) {
        if (ti / 3u < triangleFaceIds.size() && triangleFaceIds[ti / 3u] == replacedFaceId)
            replaceTriangles.push_back(ti);
    }
    if (replaceTriangles.size() < 2)
        return false;

    auto indexOnFaceAt = [&](const glm::vec3& position) -> uint32_t {
        for (size_t ti : replaceTriangles) {
            for (int corner = 0; corner < 3; ++corner) {
                const uint32_t vi = indices[ti + static_cast<size_t>(corner)];
                if (same(vertices[vi].position, position))
                    return vi;
            }
        }
        return UINT32_MAX;
    };
    ia = indexOnFaceAt(a);
    ib = indexOnFaceAt(b);
    ic = indexOnFaceAt(c);
    id = indexOnFaceAt(d);
    if (ia == UINT32_MAX || ib == UINT32_MAX || ic == UINT32_MAX || id == UINT32_MAX)
        return false;

    const glm::vec3 p0 = vertices[indices[replaceTriangles.front() + 0]].position;
    const glm::vec3 p1 = vertices[indices[replaceTriangles.front() + 1]].position;
    const glm::vec3 p2 = vertices[indices[replaceTriangles.front() + 2]].position;
    const glm::vec3 faceNormal = glm::normalize(glm::cross(p1 - p0, p2 - p0));
    if (!std::isfinite(faceNormal.x) || glm::length(faceNormal) < 0.5f)
        return false;

    std::string inheritedMaterial;
    const auto materialIt = faceMaterialPaths.find(replacedFaceId);
    if (materialIt != faceMaterialPaths.end())
        inheritedMaterial = materialIt->second;

    for (auto it = replaceTriangles.rbegin(); it != replaceTriangles.rend(); ++it) {
        const size_t faceIndex = *it / 3u;
        indices.erase(indices.begin() + static_cast<ptrdiff_t>(*it),
                      indices.begin() + static_cast<ptrdiff_t>(*it + 3));
        if (faceIndex < triangleFaceIds.size())
            triangleFaceIds.erase(triangleFaceIds.begin() + static_cast<ptrdiff_t>(faceIndex));
    }

    auto midpointVertex = [](const ProModelerVertex& x, const ProModelerVertex& y) {
        ProModelerVertex out = x;
        out.position = (x.position + y.position) * 0.5f;
        out.uv = (x.uv + y.uv) * 0.5f;
        out.color = (x.color + y.color) * 0.5f;
        return out;
    };
    const uint32_t base = static_cast<uint32_t>(vertices.size());
    // Reuse the original corners and create only the two vertices belonging
    // to the new edge. Both resulting faces reference these exact same
    // midpoint indices, so lifting the edge cannot tear the surface apart.
    vertices.push_back(midpointVertex(vertices[ia], vertices[ib]));
    vertices.push_back(midpointVertex(vertices[ic], vertices[id]));
    const uint32_t firstMidpoint = base + 0u;
    const uint32_t secondMidpoint = base + 1u;

    auto addTriFacing = [&](uint32_t x, uint32_t y, uint32_t z) {
        const glm::vec3 n = glm::cross(vertices[y].position - vertices[x].position,
                                       vertices[z].position - vertices[x].position);
        if (glm::dot(n, faceNormal) < 0.0f) std::swap(y, z);
        indices.insert(indices.end(), {x, y, z});
    };
    addTriFacing(ia, firstMidpoint, secondMidpoint);
    addTriFacing(ia, secondMidpoint, ic);
    addTriFacing(firstMidpoint, ib, id);
    addTriFacing(firstMidpoint, id, secondMidpoint);
    const uint32_t firstNewFace = nextFaceId++;
    const uint32_t secondNewFace = nextFaceId++;
    triangleFaceIds.insert(triangleFaceIds.end(), {
        firstNewFace, firstNewFace, secondNewFace, secondNewFace
    });
    if (!inheritedMaterial.empty()) {
        faceMaterialPaths[firstNewFace] = inheritedMaterial;
        faceMaterialPaths[secondNewFace] = inheritedMaterial;
    }
    if (replacedFaceId != 0u)
        faceMaterialPaths.erase(replacedFaceId);

    outSelectedVertices = {firstMidpoint, secondMidpoint};
    shape = Shape::Custom;
    RecalculatePlanarUVs();
    RecalculateNormals();
    return true;
}

bool ProModelerComponent::BevelEdge(
    const std::pair<uint32_t, uint32_t>& edge, float amount,
    std::vector<uint32_t>& outSelectedVertices,
    std::vector<std::pair<uint32_t, uint32_t>>& outSelectedEdges) {
    if (edge.first >= vertices.size() || edge.second >= vertices.size() ||
        indices.size() < 3u || amount <= 0.0f)
        return false;
    EnsureFaceTopology();

    const glm::vec3 edgeA = vertices[edge.first].position;
    const glm::vec3 edgeB = vertices[edge.second].position;
    const glm::vec3 edgeVector = edgeB - edgeA;
    const float edgeLength = glm::length(edgeVector);
    const float epsilon = std::max(0.0005f, glm::length(size) * 0.001f);
    if (!std::isfinite(edgeLength) || edgeLength <= epsilon)
        return false;
    const glm::vec3 edgeDirection = edgeVector / edgeLength;
    auto same = [&](const glm::vec3& a, const glm::vec3& b) {
        return glm::length(a - b) <= epsilon;
    };

    struct AdjacentFace {
        uint32_t id = 0;
        glm::vec3 normal{0.0f};
        glm::vec3 centroid{0.0f};
        glm::vec3 inward{0.0f};
        float available = 0.0f;
        glm::vec3 otherAtA{0.0f};
        glm::vec3 otherAtB{0.0f};
        bool hasOtherAtA = false;
        bool hasOtherAtB = false;
        uint32_t insetA = UINT32_MAX;
        uint32_t insetB = UINT32_MAX;
    };
    std::vector<AdjacentFace> adjacent;

    auto faceContainsGeometricEdge = [&](uint32_t faceId,
                                         const glm::vec3& edgeStart,
                                         const glm::vec3& edgeEnd) {
        for (size_t ti = 0; ti + 2u < indices.size(); ti += 3u) {
            if (ti / 3u >= triangleFaceIds.size() ||
                triangleFaceIds[ti / 3u] != faceId)
                continue;
            const uint32_t tri[3] = {indices[ti], indices[ti + 1u], indices[ti + 2u]};
            for (int side = 0; side < 3; ++side) {
                const glm::vec3& p = vertices[tri[side]].position;
                const glm::vec3& q = vertices[tri[(side + 1) % 3]].position;
                if ((same(p, edgeStart) && same(q, edgeEnd)) ||
                    (same(p, edgeEnd) && same(q, edgeStart)))
                    return true;
            }
        }
        return false;
    };

    std::vector<uint32_t> uniqueFaceIds;
    for (uint32_t faceId : triangleFaceIds) {
        if (faceId == 0u ||
            std::find(uniqueFaceIds.begin(), uniqueFaceIds.end(), faceId) != uniqueFaceIds.end())
            continue;
        uniqueFaceIds.push_back(faceId);
        if (!faceContainsGeometricEdge(faceId, edgeA, edgeB))
            continue;

        AdjacentFace face;
        face.id = faceId;
        std::vector<glm::vec3> facePositions;
        struct GeometricEdge {
            glm::vec3 a{0.0f};
            glm::vec3 b{0.0f};
            int count = 0;
        };
        std::vector<GeometricEdge> faceEdges;
        auto addFaceEdge = [&](const glm::vec3& a, const glm::vec3& b) {
            for (GeometricEdge& existing : faceEdges) {
                if ((same(existing.a, a) && same(existing.b, b)) ||
                    (same(existing.a, b) && same(existing.b, a))) {
                    ++existing.count;
                    return;
                }
            }
            faceEdges.push_back({a, b, 1});
        };
        for (size_t ti = 0; ti + 2u < indices.size(); ti += 3u) {
            if (ti / 3u >= triangleFaceIds.size() ||
                triangleFaceIds[ti / 3u] != faceId)
                continue;
            const uint32_t i0 = indices[ti];
            const uint32_t i1 = indices[ti + 1u];
            const uint32_t i2 = indices[ti + 2u];
            addFaceEdge(vertices[i0].position, vertices[i1].position);
            addFaceEdge(vertices[i1].position, vertices[i2].position);
            addFaceEdge(vertices[i2].position, vertices[i0].position);
            const glm::vec3 triNormal = glm::cross(
                vertices[i1].position - vertices[i0].position,
                vertices[i2].position - vertices[i0].position);
            if (glm::length(triNormal) > epsilon)
                face.normal += glm::normalize(triNormal);
            for (uint32_t vi : {i0, i1, i2}) {
                const glm::vec3& p = vertices[vi].position;
                bool found = false;
                for (const glm::vec3& existing : facePositions)
                    found |= same(existing, p);
                if (!found)
                    facePositions.push_back(p);
            }
        }
        if (facePositions.size() < 3u || glm::length(face.normal) <= epsilon)
            return false;
        face.normal = glm::normalize(face.normal);
        for (const glm::vec3& p : facePositions)
            face.centroid += p;
        face.centroid /= static_cast<float>(facePositions.size());
        for (const GeometricEdge& boundary : faceEdges) {
            if (boundary.count != 1)
                continue;
            if (same(boundary.a, edgeA) && !same(boundary.b, edgeB)) {
                face.otherAtA = boundary.b;
                face.hasOtherAtA = true;
            } else if (same(boundary.b, edgeA) && !same(boundary.a, edgeB)) {
                face.otherAtA = boundary.a;
                face.hasOtherAtA = true;
            }
            if (same(boundary.a, edgeB) && !same(boundary.b, edgeA)) {
                face.otherAtB = boundary.b;
                face.hasOtherAtB = true;
            } else if (same(boundary.b, edgeB) && !same(boundary.a, edgeA)) {
                face.otherAtB = boundary.a;
                face.hasOtherAtB = true;
            }
        }
        if (!face.hasOtherAtA || !face.hasOtherAtB)
            return false;
        const glm::vec3 edgeMidpoint = (edgeA + edgeB) * 0.5f;
        glm::vec3 toInterior = face.centroid - edgeMidpoint;
        toInterior -= edgeDirection * glm::dot(toInterior, edgeDirection);
        if (glm::length(toInterior) <= epsilon)
            return false;
        face.inward = glm::normalize(toInterior);
        for (const glm::vec3& p : facePositions)
            face.available = std::max(face.available, glm::dot(p - edgeA, face.inward));
        if (face.available <= epsilon)
            return false;
        adjacent.push_back(face);
    }

    // A one-face chamfer needs the two surfaces meeting at a manifold edge.
    // Boundary and non-manifold edges are intentionally left unchanged.
    if (adjacent.size() != 2u ||
        std::abs(glm::dot(adjacent[0].normal, adjacent[1].normal)) > 0.999f)
        return false;

    const float inset = std::min({
        amount,
        edgeLength * 0.49f,
        adjacent[0].available * 0.49f,
        adjacent[1].available * 0.49f,
    });
    if (!std::isfinite(inset) || inset <= epsilon)
        return false;

    // Split the endpoint copies owned by each semantic face, then move them
    // into that face. This preserves hard normals/UV seams and does not drag
    // the third faces at either end of the selected edge.
    for (AdjacentFace& face : adjacent) {
        std::unordered_map<uint32_t, uint32_t> replacements;
        for (size_t ti = 0; ti + 2u < indices.size(); ti += 3u) {
            if (ti / 3u >= triangleFaceIds.size() ||
                triangleFaceIds[ti / 3u] != face.id)
                continue;
            for (size_t corner = 0; corner < 3u; ++corner) {
                uint32_t& vi = indices[ti + corner];
                const bool atA = same(vertices[vi].position, edgeA);
                const bool atB = same(vertices[vi].position, edgeB);
                if (!atA && !atB)
                    continue;
                auto replacement = replacements.find(vi);
                if (replacement == replacements.end()) {
                    ProModelerVertex insetVertex = vertices[vi];
                    insetVertex.position = (atA ? edgeA : edgeB) + face.inward * inset;
                    const uint32_t newIndex = static_cast<uint32_t>(vertices.size());
                    vertices.push_back(insetVertex);
                    replacement = replacements.emplace(vi, newIndex).first;
                }
                vi = replacement->second;
                if (atA && face.insetA == UINT32_MAX) face.insetA = vi;
                if (atB && face.insetB == UINT32_MAX) face.insetB = vi;
            }
        }
        if (face.insetA == UINT32_MAX || face.insetB == UINT32_MAX)
            return false;
    }

    auto appendVertexAt = [&](const glm::vec3& position) {
        ProModelerVertex vertex = vertices[edge.first];
        vertex.position = position;
        const uint32_t index = static_cast<uint32_t>(vertices.size());
        vertices.push_back(vertex);
        return index;
    };

    // The face at each end of the selected edge still owns the original
    // corner. Replace that corner with the two inset points and retriangulate
    // the polygon (a box quad becomes a pentagon). This cuts the corner out
    // instead of layering extra coplanar triangles over the untouched face.
    auto replaceEndFace = [&](const glm::vec3& corner,
                              const glm::vec3& firstNeighbour,
                              const glm::vec3& firstInset,
                              const glm::vec3& secondNeighbour,
                              const glm::vec3& secondInset) {
        uint32_t endFaceId = 0u;
        for (uint32_t faceId : uniqueFaceIds) {
            if (faceId == adjacent[0].id || faceId == adjacent[1].id)
                continue;
            if (faceContainsGeometricEdge(faceId, corner, firstNeighbour) &&
                faceContainsGeometricEdge(faceId, corner, secondNeighbour)) {
                endFaceId = faceId;
                break;
            }
        }
        if (endFaceId == 0u)
            return false;

        std::vector<size_t> faceTriangles;
        glm::vec3 faceNormal(0.0f);
        struct BoundaryEdge {
            glm::vec3 a{0.0f};
            glm::vec3 b{0.0f};
            int count = 0;
        };
        std::vector<BoundaryEdge> boundaryEdges;
        auto addBoundaryEdge = [&](const glm::vec3& a, const glm::vec3& b) {
            for (BoundaryEdge& existing : boundaryEdges) {
                if ((same(existing.a, a) && same(existing.b, b)) ||
                    (same(existing.a, b) && same(existing.b, a))) {
                    ++existing.count;
                    return;
                }
            }
            boundaryEdges.push_back({a, b, 1});
        };
        for (size_t ti = 0; ti + 2u < indices.size(); ti += 3u) {
            if (ti / 3u >= triangleFaceIds.size() ||
                triangleFaceIds[ti / 3u] != endFaceId)
                continue;
            faceTriangles.push_back(ti);
            const glm::vec3& a = vertices[indices[ti]].position;
            const glm::vec3& b = vertices[indices[ti + 1u]].position;
            const glm::vec3& c = vertices[indices[ti + 2u]].position;
            addBoundaryEdge(a, b);
            addBoundaryEdge(b, c);
            addBoundaryEdge(c, a);
            const glm::vec3 normal = glm::cross(b - a, c - a);
            if (glm::length(normal) > epsilon)
                faceNormal += glm::normalize(normal);
        }
        boundaryEdges.erase(
            std::remove_if(boundaryEdges.begin(), boundaryEdges.end(),
                           [](const BoundaryEdge& boundary) { return boundary.count != 1; }),
            boundaryEdges.end());
        if (faceTriangles.empty() || boundaryEdges.size() < 3u ||
            glm::length(faceNormal) <= epsilon)
            return false;
        faceNormal = glm::normalize(faceNormal);

        std::vector<glm::vec3> polygon = {boundaryEdges.front().a,
                                          boundaryEdges.front().b};
        std::vector<uint8_t> edgeUsed(boundaryEdges.size(), 0u);
        edgeUsed[0] = 1u;
        while (polygon.size() <= boundaryEdges.size()) {
            const glm::vec3 current = polygon.back();
            const glm::vec3 previous = polygon[polygon.size() - 2u];
            bool advanced = false;
            for (size_t i = 0; i < boundaryEdges.size(); ++i) {
                if (edgeUsed[i])
                    continue;
                glm::vec3 next;
                if (same(boundaryEdges[i].a, current))
                    next = boundaryEdges[i].b;
                else if (same(boundaryEdges[i].b, current))
                    next = boundaryEdges[i].a;
                else
                    continue;
                if (same(next, previous) && polygon.size() < boundaryEdges.size())
                    continue;
                edgeUsed[i] = 1u;
                advanced = true;
                if (!same(next, polygon.front()))
                    polygon.push_back(next);
                break;
            }
            if (!advanced || std::all_of(edgeUsed.begin(), edgeUsed.end(),
                                         [](uint8_t used) { return used != 0u; }))
                break;
        }
        if (polygon.size() != boundaryEdges.size())
            return false;

        glm::vec3 polygonNormal(0.0f);
        for (size_t i = 0; i < polygon.size(); ++i)
            polygonNormal += glm::cross(polygon[i], polygon[(i + 1u) % polygon.size()]);
        if (glm::dot(polygonNormal, faceNormal) < 0.0f)
            std::reverse(polygon.begin(), polygon.end());

        size_t cornerIndex = SIZE_MAX;
        for (size_t i = 0; i < polygon.size(); ++i) {
            if (same(polygon[i], corner)) {
                cornerIndex = i;
                break;
            }
        }
        if (cornerIndex == SIZE_MAX)
            return false;
        const glm::vec3& previous = polygon[(cornerIndex + polygon.size() - 1u) % polygon.size()];
        const glm::vec3& next = polygon[(cornerIndex + 1u) % polygon.size()];
        glm::vec3 insetAfterPrevious;
        glm::vec3 insetBeforeNext;
        if (same(previous, firstNeighbour) && same(next, secondNeighbour)) {
            insetAfterPrevious = firstInset;
            insetBeforeNext = secondInset;
        } else if (same(previous, secondNeighbour) && same(next, firstNeighbour)) {
            insetAfterPrevious = secondInset;
            insetBeforeNext = firstInset;
        } else {
            return false;
        }

        std::vector<glm::vec3> beveledPolygon;
        beveledPolygon.reserve(polygon.size() + 1u);
        for (size_t i = 0; i < polygon.size(); ++i) {
            if (i == cornerIndex) {
                beveledPolygon.push_back(insetAfterPrevious);
                beveledPolygon.push_back(insetBeforeNext);
            } else {
                beveledPolygon.push_back(polygon[i]);
            }
        }

        for (auto it = faceTriangles.rbegin(); it != faceTriangles.rend(); ++it) {
            const size_t faceIndex = *it / 3u;
            indices.erase(indices.begin() + static_cast<ptrdiff_t>(*it),
                          indices.begin() + static_cast<ptrdiff_t>(*it + 3u));
            triangleFaceIds.erase(
                triangleFaceIds.begin() + static_cast<ptrdiff_t>(faceIndex));
        }

        const uint32_t polygonBase = static_cast<uint32_t>(vertices.size());
        for (const glm::vec3& position : beveledPolygon)
            appendVertexAt(position);
        for (uint32_t i = 1u; i + 1u < beveledPolygon.size(); ++i) {
            uint32_t a = polygonBase;
            uint32_t b = polygonBase + i;
            uint32_t c = polygonBase + i + 1u;
            if (glm::dot(glm::cross(vertices[b].position - vertices[a].position,
                                    vertices[c].position - vertices[a].position),
                         faceNormal) < 0.0f)
                std::swap(b, c);
            indices.insert(indices.end(), {a, b, c});
            triangleFaceIds.push_back(endFaceId);
        }
        return true;
    };

    if (!replaceEndFace(edgeA,
                        adjacent[0].otherAtA, vertices[adjacent[0].insetA].position,
                        adjacent[1].otherAtA, vertices[adjacent[1].insetA].position) ||
        !replaceEndFace(edgeB,
                        adjacent[0].otherAtB, vertices[adjacent[0].insetB].position,
                        adjacent[1].otherAtB, vertices[adjacent[1].insetB].position))
        return false;

    glm::vec3 quad[4] = {
        vertices[adjacent[0].insetA].position,
        vertices[adjacent[0].insetB].position,
        vertices[adjacent[1].insetB].position,
        vertices[adjacent[1].insetA].position,
    };
    const glm::vec3 shellNormal = adjacent[0].normal + adjacent[1].normal;
    if (glm::dot(glm::cross(quad[1] - quad[0], quad[2] - quad[0]), shellNormal) < 0.0f) {
        std::swap(quad[1], quad[3]);
    }
    const uint32_t bevelBase = static_cast<uint32_t>(vertices.size());
    appendVertexAt(quad[0]);
    appendVertexAt(quad[1]);
    appendVertexAt(quad[2]);
    appendVertexAt(quad[3]);
    indices.insert(indices.end(), {
        bevelBase + 0u, bevelBase + 1u, bevelBase + 2u,
        bevelBase + 0u, bevelBase + 2u, bevelBase + 3u,
    });
    const uint32_t bevelFaceId = nextFaceId++;
    triangleFaceIds.push_back(bevelFaceId);
    triangleFaceIds.push_back(bevelFaceId);

    const auto firstMaterial = faceMaterialPaths.find(adjacent[0].id);
    const auto secondMaterial = faceMaterialPaths.find(adjacent[1].id);
    const std::string inheritedMaterial = firstMaterial != faceMaterialPaths.end()
        ? firstMaterial->second
        : (secondMaterial != faceMaterialPaths.end() ? secondMaterial->second : std::string{});
    if (!inheritedMaterial.empty()) {
        faceMaterialPaths[bevelFaceId] = inheritedMaterial;
    }

    outSelectedVertices = {bevelBase, bevelBase + 1u};
    outSelectedEdges = {{bevelBase, bevelBase + 1u}};
    shape = Shape::Custom;
    RecalculatePlanarUVs();
    RecalculateNormals();
    return true;
}

void ProModelerComponent::FlipFaces(const std::vector<size_t>& faceTriangles) {
    for (size_t triStart : faceTriangles) {
        if (triStart + 2 < indices.size())
            std::swap(indices[triStart + 1], indices[triStart + 2]);
    }
    shape = Shape::Custom;
    RecalculateNormals();
}

bool ProModelerComponent::DeleteFaces(const std::vector<size_t>& faceTriangles) {
    if (faceTriangles.empty() || indices.empty())
        return false;

    EnsureFaceTopology();
    std::unordered_set<uint32_t> deletedFaceIds;
    for (size_t triangleStart : faceTriangles) {
        const size_t triangleIndex = triangleStart / 3u;
        if (triangleStart % 3u == 0u && triangleIndex < triangleFaceIds.size())
            deletedFaceIds.insert(triangleFaceIds[triangleIndex]);
    }
    if (deletedFaceIds.empty())
        return false;

    std::vector<uint32_t> keptIndices;
    std::vector<uint32_t> keptFaceIds;
    keptIndices.reserve(indices.size());
    keptFaceIds.reserve(triangleFaceIds.size());
    for (size_t triangleIndex = 0; triangleIndex < triangleFaceIds.size(); ++triangleIndex) {
        const size_t triangleStart = triangleIndex * 3u;
        if (triangleStart + 2u >= indices.size())
            break;
        if (deletedFaceIds.contains(triangleFaceIds[triangleIndex]))
            continue;
        keptIndices.insert(keptIndices.end(), {
            indices[triangleStart + 0u],
            indices[triangleStart + 1u],
            indices[triangleStart + 2u],
        });
        keptFaceIds.push_back(triangleFaceIds[triangleIndex]);
    }

    // Remove vertices no longer referenced by any surviving face. Leaving
    // these behind makes Ctrl+A and the vertex gizmo select invisible points.
    std::vector<uint32_t> remap(vertices.size(), UINT32_MAX);
    std::vector<ProModelerVertex> keptVertices;
    keptVertices.reserve(vertices.size());
    for (uint32_t& index : keptIndices) {
        if (index >= vertices.size())
            continue;
        if (remap[index] == UINT32_MAX) {
            remap[index] = static_cast<uint32_t>(keptVertices.size());
            keptVertices.push_back(vertices[index]);
        }
        index = remap[index];
    }

    indices = std::move(keptIndices);
    triangleFaceIds = std::move(keptFaceIds);
    vertices = std::move(keptVertices);
    for (uint32_t faceId : deletedFaceIds)
        faceMaterialPaths.erase(faceId);

    shape = Shape::Custom;
    if (!indices.empty()) {
        RecalculatePlanarUVs();
        RecalculateNormals();
    }
    return true;
}

void ProModelerComponent::RecalculatePlanarUVs() {
    for (size_t i = 0; i + 2 < indices.size(); i += 3) {
        const uint32_t i0 = indices[i + 0];
        const uint32_t i1 = indices[i + 1];
        const uint32_t i2 = indices[i + 2];
        if (i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size())
            continue;

        glm::vec3 normal = glm::normalize(glm::cross(
            vertices[i1].position - vertices[i0].position,
            vertices[i2].position - vertices[i0].position));
        if (!std::isfinite(normal.x) || !std::isfinite(normal.y) || !std::isfinite(normal.z))
            normal = { 0.0f, 1.0f, 0.0f };

        const glm::vec3 absNormal = glm::abs(normal);
        auto project = [&](const glm::vec3& p) -> glm::vec2 {
            if (absNormal.x >= absNormal.y && absNormal.x >= absNormal.z)
                return { p.z, p.y };
            if (absNormal.y >= absNormal.x && absNormal.y >= absNormal.z)
                return { p.x, p.z };
            return { p.x, p.y };
        };

        vertices[i0].uv = project(vertices[i0].position);
        vertices[i1].uv = project(vertices[i1].position);
        vertices[i2].uv = project(vertices[i2].position);
    }
}

void ProModelerComponent::RecalculateNormals() {
    for (auto& v : vertices)
        v.normal = { 0.0f, 0.0f, 0.0f };
    for (size_t i = 0; i + 2 < indices.size(); i += 3) {
        const uint32_t i0 = indices[i + 0];
        const uint32_t i1 = indices[i + 1];
        const uint32_t i2 = indices[i + 2];
        if (i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size())
            continue;
        glm::vec3 normal = glm::normalize(glm::cross(
            vertices[i1].position - vertices[i0].position,
            vertices[i2].position - vertices[i0].position));
        if (!std::isfinite(normal.x) || !std::isfinite(normal.y) || !std::isfinite(normal.z))
            normal = { 0.0f, 1.0f, 0.0f };
        vertices[i0].normal += normal;
        vertices[i1].normal += normal;
        vertices[i2].normal += normal;
    }
    for (auto& v : vertices) {
        const float len = glm::length(v.normal);
        v.normal = len > 1e-6f ? (v.normal / len) : glm::vec3(0.0f, 1.0f, 0.0f);
    }
}

void ProModelerComponent::RebuildMesh(MeshRendererComponent& renderer, bool preserveVertexData) {
    // A Custom mesh is allowed to be empty after all of its faces are deleted.
    // Preset components with missing data still recover to the default box.
    if ((vertices.empty() || indices.empty()) && shape != Shape::Custom)
        ResetBox();
    EnsureFaceTopology();
    if (!preserveVertexData) {
        RecalculatePlanarUVs();
        RecalculateNormals();
    }

    std::vector<Vertex> meshVertices;
    meshVertices.reserve(vertices.size());
    for (const auto& v : vertices)
        meshVertices.push_back({ v.position, v.normal, v.uv, v.color });

    renderer.meshPrimitive = "ProModeler";
    renderer.meshPath.clear();
    renderer.ps1PreviewMesh.reset();
    renderer.ps1PreviewMeshVersion = 0;
    renderer.ps1PreviewTexture.reset();
    renderer.ps1PreviewTexturePath.clear();
    renderer.mesh = std::make_shared<Mesh>(meshVertices, indices);
}

void SkinnedMeshRendererComponent::SetModelFile(const std::string& projectRelPath) {
    modelPath = projectRelPath;
    ps1RigidPreviewMesh.reset();
    ps1RigidPreviewVersion = 0;
    ps1VertexPreview.reset();
    AssetManager::Get().DropSkeletalModel(projectRelPath);
    AssetThumbnail::Get().DropMeshThumbnail(projectRelPath);
    auto model = AssetManager::Get().GetSkeletalModel(projectRelPath);
    mesh = model ? model->mesh : nullptr;
    if (!mesh)
        MIPSYNC_WARN("Failed to load skeletal model: {}", projectRelPath);
}

// ─────────────────────────────────────────────────
// Scene
// ─────────────────────────────────────────────────

Entity* Scene::CreateEntity(const std::string& name) {
    return CreateEntityWithId(m_NextEntityID++, name);
}

Entity* Scene::CreateEntityWithId(uint32_t id, const std::string& name) {
    if (id >= m_NextEntityID)
        m_NextEntityID = id + 1;
    auto entity = std::make_unique<Entity>(id, name);
    Entity* rawPtr = entity.get();
    m_Entities.push_back(std::move(entity));
    return rawPtr;
}

void Scene::Clear() {
    m_Entities.clear();
    m_NextEntityID = 1;
    Entity::NotifyStructureChanged();
}

void Scene::DetachFromParent(Entity* child) {
    if (!child) return;
    if (Entity* oldParent = FindEntity(child->GetParentID())) {
        auto& siblings = oldParent->GetChildIDs();
        siblings.erase(std::remove(siblings.begin(), siblings.end(), child->GetID()),
                       siblings.end());
    }
    child->SetParentID(0);
}

void Scene::DestroyEntityRecursive(uint32_t id) {
    Entity* entity = FindEntity(id);
    if (!entity) return;

    // Copy ids first; recursive calls mutate the parent's child list.
    std::vector<uint32_t> children = entity->GetChildIDs();
    for (uint32_t childId : children)
        DestroyEntityRecursive(childId);

    DetachFromParent(entity);

    auto it = std::remove_if(m_Entities.begin(), m_Entities.end(),
        [id](const std::unique_ptr<Entity>& e) { return e->GetID() == id; });
    m_Entities.erase(it, m_Entities.end());
    Entity::NotifyStructureChanged();
}

void Scene::DestroyEntity(Entity* entity) {
    if (!entity) return;
    DestroyEntityRecursive(entity->GetID());
}

Entity* Scene::FindEntity(uint32_t id) {
    if (id == 0) return nullptr;
    for (auto& e : m_Entities)
        if (e->GetID() == id) return e.get();
    return nullptr;
}

const Entity* Scene::FindEntity(uint32_t id) const {
    if (id == 0) return nullptr;
    for (const auto& e : m_Entities)
        if (e->GetID() == id) return e.get();
    return nullptr;
}

bool Scene::IsActiveInHierarchy(const Entity& entity) const {
    const Entity* cursor = &entity;
    uint32_t visited[64];
    size_t visitCount = 0;

    while (cursor) {
        if (!cursor->IsActive())
            return false;

        const uint32_t id = cursor->GetID();
        for (size_t i = 0; i < visitCount; ++i) {
            if (visited[i] == id) {
                MIPSYNC_WARN("Active hierarchy parent cycle detected on entity {}", id);
                return false;
            }
        }
        if (visitCount >= sizeof(visited) / sizeof(visited[0]))
            return false;
        visited[visitCount++] = id;

        cursor = FindEntity(cursor->GetParentID());
    }
    return true;
}

bool Scene::IsAncestor(uint32_t ancestorId, uint32_t descendantId) const {
    if (ancestorId == 0 || descendantId == 0) return false;
    uint32_t cursor = descendantId;
    while (cursor != 0) {
        if (cursor == ancestorId) return true;
        const Entity* node = FindEntity(cursor);
        if (!node) return false;
        cursor = node->GetParentID();
    }
    return false;
}

namespace {

float NearestSceneEulerDegrees(float value, float reference) {
    while (value - reference > 180.0f) value -= 360.0f;
    while (value - reference < -180.0f) value += 360.0f;
    return value;
}

glm::vec3 ExtractSceneYXZEulerDegrees(const glm::mat4& transform,
                                      const glm::vec3& referenceDegrees) {
    glm::mat4 rotation(1.0f);
    for (int column = 0; column < 3; ++column) {
        glm::vec3 axis(transform[column]);
        const float length = glm::length(axis);
        if (length > 1e-6f) axis /= length;
        rotation[column] = glm::vec4(axis, 0.0f);
    }
    const float yaw = std::atan2(rotation[2][0], rotation[2][2]);
    const float pitchCos = std::sqrt(rotation[0][1] * rotation[0][1] +
                                     rotation[1][1] * rotation[1][1]);
    const float pitch = std::atan2(-rotation[2][1], pitchCos);
    const float sinYaw = std::sin(yaw);
    const float cosYaw = std::cos(yaw);
    const float roll = std::atan2(
        sinYaw * rotation[1][2] - cosYaw * rotation[1][0],
        cosYaw * rotation[0][0] - sinYaw * rotation[0][2]);
    glm::vec3 result = glm::degrees(glm::vec3(pitch, yaw, roll));
    result.x = NearestSceneEulerDegrees(result.x, referenceDegrees.x);
    result.y = NearestSceneEulerDegrees(result.y, referenceDegrees.y);
    result.z = NearestSceneEulerDegrees(result.z, referenceDegrees.z);
    return result;
}

void ApplyLocalTransformMatrix(Entity& entity, const glm::mat4& localMatrix) {
    auto* transform = entity.GetComponent<TransformComponent>();
    if (!transform) return;
    glm::vec3 scale;
    for (int column = 0; column < 3; ++column)
        scale[column] = glm::length(glm::vec3(localMatrix[column]));
    glm::mat4 rotationMatrix = localMatrix;
    if (glm::determinant(glm::mat3(localMatrix)) < 0.0f) {
        scale.x = -scale.x;
        rotationMatrix[0] *= -1.0f;
    }
    transform->position = glm::vec3(localMatrix[3]);
    transform->rotation = ExtractSceneYXZEulerDegrees(rotationMatrix, transform->rotation);
    transform->scale = scale;
}

} // namespace

bool Scene::SetParent(Entity* child, Entity* parent, bool worldPositionStays) {
    if (!child) return false;
    if (parent == child) return false;
    if (parent && IsAncestor(child->GetID(), parent->GetID()))
        return false;

    const glm::mat4 oldWorld = worldPositionStays
        ? GetWorldMatrix(*child) : glm::mat4(1.0f);

    DetachFromParent(child);

    if (parent) {
        parent->GetChildIDs().push_back(child->GetID());
        child->SetParentID(parent->GetID());
    }
    if (worldPositionStays) {
        const glm::mat4 parentWorld = parent ? GetWorldMatrix(*parent) : glm::mat4(1.0f);
        ApplyLocalTransformMatrix(*child, glm::inverse(parentWorld) * oldWorld);
    }
    return true;
}

bool Scene::ReorderEntity(Entity* child, Entity* parent, Entity* sibling, bool insertAfter,
                          bool worldPositionStays) {
    if (!child)
        return false;
    if (parent == child)
        return false;
    if (sibling == child)
        return false;
    if (parent && IsAncestor(child->GetID(), parent->GetID()))
        return false;
    if (sibling && sibling->GetParentID() != (parent ? parent->GetID() : 0))
        return false;

    const uint32_t oldParentId = child->GetParentID();
    const uint32_t newParentId = parent ? parent->GetID() : 0;
    std::vector<uint32_t> oldRootOrder;
    if (!parent) {
        for (const auto& entity : m_Entities)
            if (entity->GetParentID() == 0) oldRootOrder.push_back(entity->GetID());
        if (oldParentId == 0) {
            auto requestedOrder = oldRootOrder;
            requestedOrder.erase(std::remove(requestedOrder.begin(), requestedOrder.end(), child->GetID()), requestedOrder.end());
            auto position = sibling
                ? std::find(requestedOrder.begin(), requestedOrder.end(), sibling->GetID())
                : requestedOrder.end();
            if (sibling && insertAfter && position != requestedOrder.end()) ++position;
            requestedOrder.insert(position, child->GetID());
            if (requestedOrder == oldRootOrder) return false;
        }
    }
    const glm::mat4 oldWorld = worldPositionStays
        ? GetWorldMatrix(*child) : glm::mat4(1.0f);

    auto removeFrom = [&](std::vector<uint32_t>& list) {
        list.erase(std::remove(list.begin(), list.end(), child->GetID()), list.end());
    };

    if (Entity* oldParent = FindEntity(oldParentId)) {
        removeFrom(oldParent->GetChildIDs());
    }

    child->SetParentID(newParentId);

    std::vector<uint32_t>* targetList = nullptr;
    if (parent) {
        targetList = &parent->GetChildIDs();
    } else {
        // Root entities are ordered by m_Entities. Move the owned entity itself.
        auto it = std::find_if(m_Entities.begin(), m_Entities.end(),
            [&](const std::unique_ptr<Entity>& e) { return e.get() == child; });
        if (it == m_Entities.end())
            return false;
        std::unique_ptr<Entity> moved = std::move(*it);
        m_Entities.erase(it);

        auto insertIt = m_Entities.end();
        if (sibling) {
            insertIt = std::find_if(m_Entities.begin(), m_Entities.end(),
                [&](const std::unique_ptr<Entity>& e) { return e.get() == sibling; });
            if (insertIt == m_Entities.end())
                insertIt = m_Entities.end();
            else if (insertAfter)
                ++insertIt;
        }
        m_Entities.insert(insertIt, std::move(moved));
        if (worldPositionStays)
            ApplyLocalTransformMatrix(*child, oldWorld);
        std::vector<uint32_t> newRootOrder;
        for (const auto& entity : m_Entities)
            if (entity->GetParentID() == 0) newRootOrder.push_back(entity->GetID());
        return oldParentId != newParentId || oldRootOrder != newRootOrder;
    }

    auto& siblings = *targetList;
    removeFrom(siblings);
    auto insertIt = siblings.end();
    if (sibling) {
        insertIt = std::find(siblings.begin(), siblings.end(), sibling->GetID());
        if (insertIt == siblings.end())
            insertIt = siblings.end();
        else if (insertAfter)
            ++insertIt;
    }
    siblings.insert(insertIt, child->GetID());
    if (worldPositionStays) {
        const glm::mat4 parentWorld = GetWorldMatrix(*parent);
        ApplyLocalTransformMatrix(*child, glm::inverse(parentWorld) * oldWorld);
    }
    return true;
}

glm::mat4 Scene::GetWorldMatrix(const Entity& entity) const {
    glm::mat4 world(1.0f);
    const Entity* cursor = &entity;
    uint32_t visited[64];
    size_t visitCount = 0;

    while (cursor) {
        const uint32_t id = cursor->GetID();
        for (size_t i = 0; i < visitCount; ++i) {
            if (visited[i] == id) {
                MIPSYNC_WARN("Transform parent cycle detected on entity {}", id);
                return world;
            }
        }
        if (visitCount < sizeof(visited) / sizeof(visited[0]))
            visited[visitCount++] = id;

        const auto* tr = const_cast<Entity*>(cursor)->GetComponent<TransformComponent>();
        if (!tr)
            break;
        world = tr->GetTransform() * world;
        cursor = FindEntity(cursor->GetParentID());
    }
    return world;
}

glm::mat4 Scene::GetParentWorldMatrix(const Entity& entity) const {
    const Entity* parent = FindEntity(entity.GetParentID());
    return parent ? GetWorldMatrix(*parent) : glm::mat4(1.0f);
}

glm::vec3 Scene::GetWorldPosition(const Entity& entity) const {
    const glm::mat4 world = GetWorldMatrix(entity);
    return glm::vec3(world[3]);
}

void Scene::SetWorldPosition(Entity& entity, const glm::vec3& worldPos) {
    auto* tr = entity.GetComponent<TransformComponent>();
    if (!tr)
        return;
    const glm::mat4 parentWorld = GetParentWorldMatrix(entity);
    const glm::vec4 local = glm::inverse(parentWorld) * glm::vec4(worldPos, 1.0f);
    tr->position = glm::vec3(local);
}

Entity* Scene::DuplicateEntity(Entity& source) {
  const auto* sourceTag = source.GetComponent<TagComponent>();
  std::string baseName = sourceTag ? sourceTag->tag : "Entity";
  uint64_t number = 1;
  // Continue the existing suffix instead of producing "Object (1) (1)".
  const auto suffix = baseName.rfind(" (");
  if (suffix != std::string::npos && suffix > 0 && baseName.back() == ')') {
    const char* begin = baseName.data() + suffix + 2;
    const char* end = baseName.data() + baseName.size() - 1;
    uint64_t previous = 0;
    const auto parsed = std::from_chars(begin, end, previous);
    if (parsed.ec == std::errc{} && parsed.ptr == end) {
      baseName.resize(suffix);
      number = previous == std::numeric_limits<uint64_t>::max() ? 1 : previous + 1;
    }
  }
  std::unordered_set<std::string> siblingNames;
  for (const auto& entity : m_Entities) {
    if (entity->GetParentID() != source.GetParentID()) continue;
    if (const auto* tag = entity->GetComponent<TagComponent>()) siblingNames.insert(tag->tag);
  }
  std::string duplicateName;
  do {
    duplicateName = baseName + " (" + std::to_string(number) + ")";
    number = number == std::numeric_limits<uint64_t>::max() ? 1 : number + 1;
  } while (siblingNames.count(duplicateName));
  std::unordered_map<uint32_t, uint32_t> copiedIds;
  std::function<Entity*(Entity*, Entity*)> cloneRecursive =
      [&](Entity* src, Entity* newParent) -> Entity* {
    const auto* srcTag = src->GetComponent<TagComponent>();
    const std::string name = src == &source ? duplicateName : srcTag ? srcTag->tag : "Entity";
    Entity* copy = CreateEntity(name);
    copiedIds[src->GetID()] = copy->GetID();
    copy->SetActive(src->IsActive());
    copy->SetStatic(src->IsStatic());
    copy->SetEditorTag(src->GetEditorTag());
    copy->SetEditorLayer(src->GetEditorLayer());

    if (newParent)
      SetParent(copy, newParent);

    if (auto* srcTr = src->GetComponent<TransformComponent>()) {
      if (auto* dstTr = copy->GetComponent<TransformComponent>()) {
        dstTr->position = srcTr->position;
        dstTr->rotation = srcTr->rotation;
        dstTr->scale = srcTr->scale;
      }
    }

    if (auto* srcSk = src->GetComponent<SkinnedMeshRendererComponent>()) {
      auto& dstSk = copy->AddComponent<SkinnedMeshRendererComponent>();
      dstSk.enabled = srcSk->enabled;
      dstSk.modelPath = srcSk->modelPath;
      dstSk.meshPartIndex = srcSk->meshPartIndex;
      dstSk.texturePath = srcSk->texturePath;
      dstSk.materialPath = srcSk->materialPath;
      dstSk.textureTiling = srcSk->textureTiling;
      dstSk.textureOffset = srcSk->textureOffset;
      dstSk.typePreset = srcSk->typePreset;
      dstSk.legacyRenderUnlit = srcSk->legacyRenderUnlit;
      dstSk.materialRenderUnlit = srcSk->materialRenderUnlit;
      dstSk.color = srcSk->color;
      dstSk.ps1SeamFill = srcSk->ps1SeamFill;
      dstSk.SetModelFile(dstSk.modelPath);
      if (!dstSk.texturePath.empty())
        dstSk.texture = AssetManager::Get().GetTexture(dstSk.texturePath);
    }

    if (auto* srcAnim = src->GetComponent<AnimatorComponent>()) {
      auto& dstAnim = copy->AddComponent<AnimatorComponent>();
      dstAnim.enabled = srcAnim->enabled;
      dstAnim.modelPath = srcAnim->modelPath;
      dstAnim.controllerPath = srcAnim->controllerPath;
      dstAnim.speed = srcAnim->speed;
      dstAnim.animationFps = srcAnim->animationFps;
      dstAnim.parameters = srcAnim->parameters;
      dstAnim.ReloadAssets();
    }

    if (auto* srcMr = src->GetComponent<MeshRendererComponent>()) {
      auto& dstMr = copy->AddComponent<MeshRendererComponent>();
      dstMr.enabled = srcMr->enabled;
      dstMr.meshPrimitive = srcMr->meshPrimitive;
      dstMr.meshSize = srcMr->meshSize;
      dstMr.meshPath = srcMr->meshPath;
      dstMr.meshPartIndex = srcMr->meshPartIndex;
      dstMr.texturePath = srcMr->texturePath;
      dstMr.materialPath = srcMr->materialPath;
      dstMr.textureTiling = srcMr->textureTiling;
      dstMr.textureOffset = srcMr->textureOffset;
      dstMr.color = srcMr->color;
      dstMr.typePreset = srcMr->typePreset;
      dstMr.legacyRenderUnlit = srcMr->legacyRenderUnlit;
      dstMr.materialRenderUnlit = srcMr->materialRenderUnlit;
      dstMr.ps1SeamFill = srcMr->ps1SeamFill;
      dstMr.ps1DepthBias = srcMr->ps1DepthBias;
      dstMr.texture = srcMr->texture;
      dstMr.RebuildMesh();
        if (!dstMr.texturePath.empty())
        dstMr.texture = AssetManager::Get().GetTexture(dstMr.texturePath);
    }

    if (auto* srcSubdivider = src->GetComponent<MeshSubdividerComponent>()) {
      auto& dstSubdivider = copy->AddComponent<MeshSubdividerComponent>();
      dstSubdivider.enabled = srcSubdivider->enabled;
      dstSubdivider.maxLevels = srcSubdivider->maxLevels;
      dstSubdivider.maxEdgeLength = srcSubdivider->maxEdgeLength;
      dstSubdivider.preview = srcSubdivider->preview;
    }

    if (auto* srcPb = src->GetComponent<ProModelerComponent>()) {
      auto& dstPb = copy->AddComponent<ProModelerComponent>();
      dstPb.enabled = srcPb->enabled;
      dstPb.shape = srcPb->shape;
      dstPb.size = srcPb->size;
      dstPb.steps = srcPb->steps;
      dstPb.sides = srcPb->sides;
      dstPb.extrudeAmount = srcPb->extrudeAmount;
      dstPb.bevelAmount = srcPb->bevelAmount;
      dstPb.vertices = srcPb->vertices;
      dstPb.indices = srcPb->indices;
      dstPb.triangleFaceIds = srcPb->triangleFaceIds;
      dstPb.nextFaceId = srcPb->nextFaceId;
      dstPb.faceMaterialPaths = srcPb->faceMaterialPaths;
      if (auto* dstMr = copy->GetComponent<MeshRendererComponent>())
        dstPb.RebuildMesh(*dstMr);
    }

    if (auto* srcLight = src->GetComponent<LightComponent>()) {
      auto& dstLight = copy->AddComponent<LightComponent>();
      dstLight.enabled = srcLight->enabled;
      dstLight.type = srcLight->type;
      dstLight.color = srcLight->color;
      dstLight.intensity = srcLight->intensity;
      dstLight.range = srcLight->range;
      dstLight.spotAngle = srcLight->spotAngle;
      dstLight.spotInnerAngle = srcLight->spotInnerAngle;
    }

    if (auto* srcPost = src->GetComponent<PostProcessVolumeComponent>()) {
      auto& dstPost = copy->AddComponent<PostProcessVolumeComponent>();
      dstPost.enabled = srcPost->enabled;
      dstPost.isGlobal = srcPost->isGlobal;
      dstPost.priority = srcPost->priority;
      dstPost.fogEnabled = srcPost->fogEnabled;
      dstPost.fogColor = srcPost->fogColor;
      dstPost.fogStart = srcPost->fogStart;
      dstPost.fogEnd = srcPost->fogEnd;
      dstPost.colorGradingEnabled = srcPost->colorGradingEnabled;
      dstPost.exposure = srcPost->exposure;
      dstPost.contrast = srcPost->contrast;
      dstPost.saturation = srcPost->saturation;
      dstPost.colorFilter = srcPost->colorFilter;
      dstPost.vignetteEnabled = srcPost->vignetteEnabled;
      dstPost.vignetteColor = srcPost->vignetteColor;
      dstPost.vignetteIntensity = srcPost->vignetteIntensity;
      dstPost.vignetteSmoothness = srcPost->vignetteSmoothness;
      dstPost.skyboxEnabled = srcPost->skyboxEnabled;
      dstPost.skyTopColor = srcPost->skyTopColor;
      dstPost.skyHorizonColor = srcPost->skyHorizonColor;
      dstPost.skyGroundColor = srcPost->skyGroundColor;
    }

    if (auto* srcAudio = src->GetComponent<AudioSourceComponent>()) {
      auto& dstAudio = copy->AddComponent<AudioSourceComponent>();
      dstAudio.enabled = srcAudio->enabled;
      dstAudio.clipPath = srcAudio->clipPath;
      dstAudio.type = srcAudio->type;
      dstAudio.playOnAwake = srcAudio->playOnAwake;
      dstAudio.loop = srcAudio->loop;
      dstAudio.mute = srcAudio->mute;
      dstAudio.volume = srcAudio->volume;
    }

    if (auto* srcCam = src->GetComponent<CameraComponent>()) {
      auto& dstCam = copy->AddComponent<CameraComponent>();
      dstCam.enabled = srcCam->enabled;
      dstCam.primary = false;
      dstCam.camera = srcCam->camera;
      dstCam.prerenderedBackgroundPath = srcCam->prerenderedBackgroundPath;
    }

    if (auto* srcCull = src->GetComponent<DistanceCullComponent>()) {
      auto& dstCull = copy->AddComponent<DistanceCullComponent>();
      dstCull.enabled = srcCull->enabled;
      dstCull.cullDistance = srcCull->cullDistance;
      dstCull.targetEntityId = srcCull->targetEntityId;
      dstCull.cullMeshRenderers = srcCull->cullMeshRenderers;
      dstCull.cullSkinnedMeshes = srcCull->cullSkinnedMeshes;
      dstCull.cullLights = srcCull->cullLights;
      dstCull.previewInEditor = srcCull->previewInEditor;
    }

    if (auto* srcFCull = src->GetComponent<FrustumCullComponent>()) {
      auto& dstFCull = copy->AddComponent<FrustumCullComponent>();
      dstFCull.enabled = srcFCull->enabled;
      dstFCull.margin = srcFCull->margin;
      dstFCull.cullMeshRenderers = srcFCull->cullMeshRenderers;
      dstFCull.cullSkinnedMeshes = srcFCull->cullSkinnedMeshes;
      dstFCull.cullLights = srcFCull->cullLights;
      dstFCull.previewInEditor = srcFCull->previewInEditor;
    }

    for (auto* srcScript : src->GetComponents<MipsScriptComponent>()) {
      auto& dstScript = copy->AddComponent<MipsScriptComponent>();
      dstScript.enabled = srcScript->enabled;
      dstScript.scriptPath = srcScript->scriptPath;
      dstScript.module = srcScript->module;
      dstScript.fieldValues = srcScript->fieldValues;
      dstScript.fieldAssetPaths = srcScript->fieldAssetPaths;
    }

    if (auto* srcCol = src->GetComponent<ColliderComponent>()) {
      auto& dstCol = copy->AddComponent<ColliderComponent>();
      dstCol.enabled = srcCol->enabled;
      dstCol.shape = srcCol->shape;
      dstCol.center = srcCol->center;
      dstCol.halfExtents = srcCol->halfExtents;
      dstCol.radius = srcCol->radius;
      dstCol.capsuleHeight = srcCol->capsuleHeight;
      dstCol.convex = srcCol->convex;
      dstCol.isTrigger = srcCol->isTrigger;
    }

    if (auto* srcRb = src->GetComponent<RigidbodyComponent>()) {
      auto& dstRb = copy->AddComponent<RigidbodyComponent>();
      dstRb.enabled = srcRb->enabled;
      dstRb.bodyType = srcRb->bodyType;
      dstRb.mass = srcRb->mass;
      dstRb.useGravity = srcRb->useGravity;
      dstRb.linearDrag = srcRb->linearDrag;
      dstRb.bounciness = srcRb->bounciness;
      dstRb.freezeRotation = srcRb->freezeRotation;
    }

    if (auto* srcCanvas = src->GetComponent<CanvasComponent>()) {
      auto& dstCanvas = copy->AddComponent<CanvasComponent>();
      dstCanvas.enabled = srcCanvas->enabled;
      dstCanvas.renderMode = srcCanvas->renderMode;
      dstCanvas.scaleMode = srcCanvas->scaleMode;
      dstCanvas.sortOrder = srcCanvas->sortOrder;
      dstCanvas.eventCameraEntityId = srcCanvas->eventCameraEntityId;
      dstCanvas.referenceResolution = srcCanvas->referenceResolution;
      dstCanvas.matchWidthOrHeight = srcCanvas->matchWidthOrHeight;
      dstCanvas.planeDistance = srcCanvas->planeDistance;
    }

    if (auto* srcRect = src->GetComponent<RectTransformComponent>()) {
      auto& dstRect = copy->AddComponent<RectTransformComponent>();
      dstRect.enabled = srcRect->enabled;
      dstRect.anchorMin = srcRect->anchorMin;
      dstRect.anchorMax = srcRect->anchorMax;
      dstRect.pivot = srcRect->pivot;
      dstRect.anchoredPosition = srcRect->anchoredPosition;
      dstRect.sizeDelta = srcRect->sizeDelta;
    }

    if (auto* srcImage = src->GetComponent<UIImageComponent>()) {
      auto& dstImage = copy->AddComponent<UIImageComponent>();
      dstImage.enabled = srcImage->enabled;
      dstImage.color = srcImage->color;
      dstImage.texturePath = srcImage->texturePath;
      dstImage.texture = srcImage->texture;
      dstImage.preserveAspect = srcImage->preserveAspect;
    }

    if (auto* srcText = src->GetComponent<UITextComponent>()) {
      auto& dstText = copy->AddComponent<UITextComponent>();
      dstText.enabled = srcText->enabled;
      dstText.text = srcText->text;
      dstText.color = srcText->color;
      dstText.fontSize = srcText->fontSize;
      dstText.alignment = srcText->alignment;
      dstText.fontPath = srcText->fontPath;
    }

    if (auto* srcGroup = src->GetComponent<UIButtonGroupComponent>()) {
      auto& dstGroup = copy->AddComponent<UIButtonGroupComponent>();
      dstGroup.enabled = srcGroup->enabled;
      dstGroup.selectedIndex = srcGroup->selectedIndex;
      dstGroup.navigationAudioSourceId = srcGroup->navigationAudioSourceId;
      dstGroup.confirmAudioSourceId = srcGroup->confirmAudioSourceId;
      dstGroup.wrapNavigation = srcGroup->wrapNavigation;
      dstGroup.keyboardNavigation = srcGroup->keyboardNavigation;
      dstGroup.gamepadNavigation = srcGroup->gamepadNavigation;
      dstGroup.keyboardConfirm = srcGroup->keyboardConfirm;
      dstGroup.gamepadConfirm = srcGroup->gamepadConfirm;
      dstGroup.confirmKey = srcGroup->confirmKey;
      dstGroup.confirmButton = srcGroup->confirmButton;
      dstGroup.cursorTexturePath = srcGroup->cursorTexturePath;
      dstGroup.cursorTexture = srcGroup->cursorTexture;
      dstGroup.cursorOffset = srcGroup->cursorOffset;
      dstGroup.cursorSize = srcGroup->cursorSize;
    }

    if (auto* srcButton = src->GetComponent<UIButtonComponent>()) {
      auto& dstButton = copy->AddComponent<UIButtonComponent>();
      dstButton.enabled = srcButton->enabled;
      dstButton.interactable = srcButton->interactable;
      dstButton.label = srcButton->label;
      dstButton.backgroundTexturePath = srcButton->backgroundTexturePath;
      dstButton.backgroundTexture = srcButton->backgroundTexture;
      dstButton.preserveAspect = srcButton->preserveAspect;
      dstButton.normalColor = srcButton->normalColor;
      dstButton.selectedColor = srcButton->selectedColor;
      dstButton.pressedColor = srcButton->pressedColor;
      dstButton.textColor = srcButton->textColor;
      dstButton.fontSize = srcButton->fontSize;
      dstButton.onClick = srcButton->onClick;
    }

    if (auto* srcSpectrum = src->GetComponent<UIAudioSpectrumComponent>()) {
      auto& dstSpectrum = copy->AddComponent<UIAudioSpectrumComponent>();
      dstSpectrum.enabled = srcSpectrum->enabled;
      dstSpectrum.sourceEntityId = srcSpectrum->sourceEntityId;
      dstSpectrum.color = srcSpectrum->color;
      dstSpectrum.backgroundColor = srcSpectrum->backgroundColor;
      dstSpectrum.barCount = srcSpectrum->barCount;
      dstSpectrum.barGap = srcSpectrum->barGap;
      dstSpectrum.sensitivity = srcSpectrum->sensitivity;
      dstSpectrum.smoothing = srcSpectrum->smoothing;
    }

    copy->MatchComponentOrder(*src);

    for (uint32_t childId : src->GetChildIDs()) {
      if (Entity* child = FindEntity(childId))
        cloneRecursive(child, copy);
    }
    return copy;
  };

  Entity* root = cloneRecursive(&source, FindEntity(source.GetParentID()));
  for (const auto& [oldId, newId] : copiedIds) {
    (void)oldId;
    RemapScriptObjectReferences(*FindEntity(newId), copiedIds);
    auto* group = FindEntity(newId)->GetComponent<UIButtonGroupComponent>();
    if (!group) continue;
    auto remap = [&](uint32_t& id) { auto found = copiedIds.find(id); if (found != copiedIds.end()) id = found->second; };
    remap(group->navigationAudioSourceId); remap(group->confirmAudioSourceId);
  }
  ReorderEntity(root, FindEntity(source.GetParentID()), &source, true);
  return root;
}

void Scene::SyncCamerasToWorldTransforms() {
    for (auto& entityPtr : m_Entities) {
        if (!entityPtr || !IsActiveInHierarchy(*entityPtr))
            continue;
        auto* cam = entityPtr->GetComponent<CameraComponent>();
        auto* tr  = entityPtr->GetComponent<TransformComponent>();
        if (!cam || !cam->enabled || !tr) continue;

        const glm::mat4 world = GetWorldMatrix(*entityPtr);
        const glm::vec3 worldPos(world[3]);
        cam->camera.SyncFromWorldMatrix(worldPos, world);
    }
}

void Scene::Update(float deltaTime) {
    if (m_AnimateCharacters)
        AnimationSystem::Update(*this, deltaTime);
}

void Scene::SetPrimaryCamera(Entity& entity) {
    for (auto& entityPtr : m_Entities) {
        auto* cameraComp = entityPtr->GetComponent<CameraComponent>();
        if (!cameraComp)
            continue;
        cameraComp->primary = (entityPtr.get() == &entity);
    }
}

void Scene::NormalizePrimaryCameras() {
    std::vector<Entity*> primaries;
    primaries.reserve(m_Entities.size());

    for (auto& entityPtr : m_Entities) {
        auto* cameraComp = entityPtr->GetComponent<CameraComponent>();
        if (cameraComp && cameraComp->enabled && cameraComp->primary)
            primaries.push_back(entityPtr.get());
    }

    auto tagName = [](Entity* entity) -> const char* {
        if (auto* tag = entity->GetComponent<TagComponent>())
            return tag->tag.c_str();
        return "Camera";
    };

    Entity* chosen = nullptr;
    if (primaries.size() > 1) {
        chosen = primaries.front();

        MIPSYNC_WARN("Multiple primary cameras; using '{}'", tagName(chosen));
        for (auto& entityPtr : m_Entities) {
            if (auto* cameraComp = entityPtr->GetComponent<CameraComponent>())
                cameraComp->primary = (entityPtr.get() == chosen);
        }
        return;
    }

    if (!primaries.empty())
        return;

    // Do not silently promote a non-primary shot camera. The renderer can still
    // use the first enabled camera as a fallback without mutating scene data.
}

Entity* Scene::GetPrimaryCameraEntity() {
    Entity* bestPrimary = nullptr;
    for (auto& entity : m_Entities) {
        if (!entity || !IsActiveInHierarchy(*entity))
            continue;
        auto* cameraComp = entity->GetComponent<CameraComponent>();
        if (!cameraComp || !cameraComp->enabled || !cameraComp->primary)
            continue;
        if (!bestPrimary ||
            bestPrimary->GetID() > entity->GetID())
            bestPrimary = entity.get();
    }
    if (bestPrimary)
        return bestPrimary;
    for (auto& entity : m_Entities) {
        if (!entity || !IsActiveInHierarchy(*entity))
            continue;
        auto* cameraComp = entity->GetComponent<CameraComponent>();
        if (cameraComp && cameraComp->enabled)
            return entity.get();
    }
    return nullptr;
}

Camera* Scene::GetPrimaryCamera() {
    Entity* entity = GetPrimaryCameraEntity();
    if (!entity)
        return nullptr;
    auto* cameraComp = entity->GetComponent<CameraComponent>();
    return cameraComp ? &cameraComp->camera : nullptr;
}

namespace {

glm::vec3 LightForwardFromWorldMatrix(const glm::mat4& world) {
    return glm::normalize(glm::vec3(world * glm::vec4(0.0f, 0.0f, -1.0f, 0.0f)));
}

struct ActiveDistanceCull {
    glm::vec3 center{ 0.0f };
    float distanceSq = 0.0f;
    bool cullMeshRenderers = true;
    bool cullSkinnedMeshes = true;
    bool cullLights = true;
};

std::vector<ActiveDistanceCull> CollectActiveDistanceCullers(const Scene& scene, bool editorSceneView = false) {
    std::vector<ActiveDistanceCull> cullers;
    for (const auto& entity : scene.GetEntities()) {
        if (!entity || !scene.IsActiveInHierarchy(*entity)) continue;
        auto* cullComp = entity->GetComponent<DistanceCullComponent>();
        if (!cullComp || !cullComp->enabled || cullComp->cullDistance <= 0.0f)
            continue;
        // In editor scene view, only apply if previewInEditor is checked.
        if (editorSceneView && !cullComp->previewInEditor)
            continue;

        glm::vec3 center(0.0f);
        if (cullComp->targetEntityId != 0) {
            if (const Entity* target = scene.FindEntity(cullComp->targetEntityId)) {
                glm::mat4 wm = scene.GetWorldMatrix(*target);
                center = glm::vec3(wm[3]);
            } else {
                glm::mat4 wm = scene.GetWorldMatrix(*entity);
                center = glm::vec3(wm[3]);
            }
        } else {
            glm::mat4 wm = scene.GetWorldMatrix(*entity);
            center = glm::vec3(wm[3]);
        }

        ActiveDistanceCull c;
        c.center = center;
        c.distanceSq = cullComp->cullDistance * cullComp->cullDistance;
        c.cullMeshRenderers = cullComp->cullMeshRenderers;
        c.cullSkinnedMeshes = cullComp->cullSkinnedMeshes;
        c.cullLights = cullComp->cullLights;
        cullers.push_back(c);
    }
    return cullers;
}

inline float DistanceSq(const glm::vec3& a, const glm::vec3& b) {
    const glm::vec3 diff = a - b;
    return glm::dot(diff, diff);
}

struct WorldAabb {
    glm::vec3 min{ 0.0f };
    glm::vec3 max{ 0.0f };
};

WorldAabb TransformAabb(const glm::vec3& localMin, const glm::vec3& localMax,
                        const glm::mat4& world) {
    const glm::vec3 localCenter = (localMin + localMax) * 0.5f;
    const glm::vec3 localHalf = glm::max((localMax - localMin) * 0.5f,
                                         glm::vec3(0.0f));
    const glm::vec3 worldCenter = glm::vec3(world * glm::vec4(localCenter, 1.0f));
    const glm::mat3 linear(world);
    // GLM matrices are column-major. Each world-space half extent is the
    // corresponding row of |M| dotted with the local half extent.
    const glm::vec3 half{
        std::abs(linear[0][0]) * localHalf.x + std::abs(linear[1][0]) * localHalf.y +
            std::abs(linear[2][0]) * localHalf.z,
        std::abs(linear[0][1]) * localHalf.x + std::abs(linear[1][1]) * localHalf.y +
            std::abs(linear[2][1]) * localHalf.z,
        std::abs(linear[0][2]) * localHalf.x + std::abs(linear[1][2]) * localHalf.y +
            std::abs(linear[2][2]) * localHalf.z,
    };
    return { worldCenter - half, worldCenter + half };
}

float DistanceSqToAabb(const glm::vec3& point, const WorldAabb& bounds) {
    const glm::vec3 delta = glm::max(glm::max(bounds.min - point,
                                               point - bounds.max),
                                     glm::vec3(0.0f));
    return glm::dot(delta, delta);
}

struct ActiveFrustumCull {
    Camera camera;
    float aspect = 4.0f / 3.0f;
    float margin = 1.5f;
    bool hasSpecificCamera = false;
    bool cullMeshRenderers = true;
    bool cullSkinnedMeshes = true;
    bool cullLights = true;
};

std::vector<ActiveFrustumCull> CollectActiveFrustumCullers(const Scene& scene, bool editorSceneView = false) {
    std::vector<ActiveFrustumCull> cullers;
    for (const auto& entity : scene.GetEntities()) {
        if (!entity || !scene.IsActiveInHierarchy(*entity)) continue;
        auto* fcull = entity->GetComponent<FrustumCullComponent>();
        if (!fcull || !fcull->enabled)
            continue;
        // In editor scene view, only apply if previewInEditor is checked.
        if (editorSceneView && !fcull->previewInEditor)
            continue;

        ActiveFrustumCull c;
        c.margin = std::max(0.0f, fcull->margin);
        c.cullMeshRenderers = fcull->cullMeshRenderers;
        c.cullSkinnedMeshes = fcull->cullSkinnedMeshes;
        c.cullLights = fcull->cullLights;

        // In editor scene view, determine which scene camera to cull against.
        // If attached directly to a Camera entity, use that entity's camera and transform.
        // Otherwise, find the active scene camera entity.
        Entity* camEntity = nullptr;
        if (entity->GetComponent<CameraComponent>()) {
            camEntity = entity.get();
        } else {
            for (const auto& other : scene.GetEntities()) {
                if (other && scene.IsActiveInHierarchy(*other) &&
                    other->GetComponent<CameraComponent>()) {
                    camEntity = other.get();
                    break;
                }
            }
        }

        if (camEntity) {
            auto* camComp = camEntity->GetComponent<CameraComponent>();
            auto* transformComp = camEntity->GetComponent<TransformComponent>();
            if (camComp && transformComp) {
                c.camera = camComp->camera;
                c.camera.SyncFromTransform(transformComp->position, transformComp->rotation);
                c.aspect = 4.0f / 3.0f;
                c.hasSpecificCamera = true;
            }
        }

        cullers.push_back(c);
    }
    return cullers;
}

bool AabbIntersectsFrustum(const WorldAabb& sourceBounds, const Camera& camera,
                           float aspect, float margin) {
    const glm::vec3 expansion(std::max(0.0f, margin));
    const glm::vec3 boundsMin = sourceBounds.min - expansion;
    const glm::vec3 boundsMax = sourceBounds.max + expansion;
    const glm::mat4 projection = glm::perspective(
        glm::radians(camera.fov), std::max(aspect, 0.01f),
        std::max(camera.nearClip, 0.001f),
        std::max(camera.farClip, camera.nearClip + 0.001f));
    const glm::mat4 viewProjection = projection * camera.GetViewMatrix();

    bool outsideLeft = true;
    bool outsideRight = true;
    bool outsideBottom = true;
    bool outsideTop = true;
    bool outsideNear = true;
    bool outsideFar = true;
    for (int corner = 0; corner < 8; ++corner) {
        const glm::vec3 point{
            (corner & 1) ? boundsMax.x : boundsMin.x,
            (corner & 2) ? boundsMax.y : boundsMin.y,
            (corner & 4) ? boundsMax.z : boundsMin.z,
        };
        const glm::vec4 clip = viewProjection * glm::vec4(point, 1.0f);
        outsideLeft   &= clip.x < -clip.w;
        outsideRight  &= clip.x >  clip.w;
        outsideBottom &= clip.y < -clip.w;
        outsideTop    &= clip.y >  clip.w;
        outsideNear   &= clip.z < -clip.w;
        outsideFar    &= clip.z >  clip.w;
    }
    return !(outsideLeft || outsideRight || outsideBottom || outsideTop ||
             outsideNear || outsideFar);
}

} // namespace

void Scene::UploadLightsToRenderer(Renderer& renderer, bool editorSceneView) const {
    SceneLightGpu lights[kMaxSceneLights];
    int count = 0;
    const auto distanceCullers = CollectActiveDistanceCullers(*this, editorSceneView);

    for (const auto& entityPtr : m_Entities) {
        if (!entityPtr || count >= kMaxSceneLights)
            break;
        if (!IsActiveInHierarchy(*entityPtr))
            continue;
        auto* light = entityPtr->GetComponent<LightComponent>();
        auto* transform = entityPtr->GetComponent<TransformComponent>();
        if (!light || !light->enabled || !transform)
            continue;

        const glm::mat4 world = GetWorldMatrix(*entityPtr);
        const glm::vec3 worldPos = glm::vec3(world[3]);
        const glm::vec3 forward = LightForwardFromWorldMatrix(world);

        if (!distanceCullers.empty() && light->type != LightType::Directional) {
            bool culled = false;
            for (const auto& culler : distanceCullers) {
                if (culler.cullLights && DistanceSq(worldPos, culler.center) > culler.distanceSq) {
                    culled = true;
                    break;
                }
            }
            if (culled)
                continue;
        }

        SceneLightGpu gpu{};
        gpu.colorIntensity = glm::vec4(light->color, light->intensity);
        gpu.dirRange.w = light->range;

        const float outerRad = glm::radians(std::clamp(light->spotAngle, 1.0f, 89.0f));
        const float innerRad = glm::radians(std::clamp(light->spotInnerAngle, 0.5f, light->spotAngle));
        gpu.spotParams.x = std::cos(outerRad);
        gpu.spotParams.y = std::cos(innerRad);

        switch (light->type) {
        case LightType::Directional:
            gpu.posType = glm::vec4(worldPos, 0.0f);
            gpu.dirRange = glm::vec4(forward, 0.0f);
            break;
        case LightType::Point:
            gpu.posType = glm::vec4(worldPos, 1.0f);
            gpu.dirRange = glm::vec4(0.0f, 0.0f, 0.0f, light->range);
            break;
        case LightType::Spot:
            gpu.posType = glm::vec4(worldPos, 2.0f);
            gpu.dirRange = glm::vec4(forward, light->range);
            break;
        }
        lights[count++] = gpu;
    }

    renderer.SetSceneLights(lights, count);
}

void Scene::Render(Renderer& renderer, const Camera& camera, Framebuffer* targetFBO,
                   uint32_t highlightEntityId, bool usePs1PreviewMeshes,
                   bool includeEditorOnlyMeshes, const Texture* backgroundTexture) {
    UploadLightsToRenderer(renderer, includeEditorOnlyMeshes);
    const auto distanceCullers = CollectActiveDistanceCullers(*this, includeEditorOnlyMeshes);
    const auto frustumCullers = CollectActiveFrustumCullers(*this, includeEditorOnlyMeshes);
    const float renderAspect = (targetFBO && targetFBO->GetHeight() > 0)
        ? ((float)targetFBO->GetWidth() / (float)targetFBO->GetHeight())
        : (4.0f / 3.0f);
    // Pass 1: render all meshes normally (selected mesh included).
    renderer.BeginScene(camera, targetFBO, backgroundTexture);

    Entity* highlightEntity = nullptr;
    TransformComponent* highlightTransform = nullptr;
    MeshRendererComponent* highlightMesh = nullptr;

    glm::mat4 highlightWorld(1.0f);

    // Pre-rendered backgrounds have no depth of their own. Seed the depth
    // buffer with marked Unity geometry before drawing dynamic objects.
    if (backgroundTexture && !includeEditorOnlyMeshes) {
        for (auto& entity : m_Entities) {
            if (!entity || !IsActiveInHierarchy(*entity)) continue;
            auto* transform = entity->GetComponent<TransformComponent>();
            auto* meshRenderer = entity->GetComponent<MeshRendererComponent>();
            if (!transform || !meshRenderer || !meshRenderer->enabled ||
                !meshRenderer->mesh || !meshRenderer->prerenderOccluder)
                continue;

            glm::mat4 worldMatrix = GetWorldMatrix(*entity);
            if (meshRenderer->meshPrimitive == "File" && meshRenderer->meshSize != 1.0f) {
                worldMatrix = worldMatrix * glm::scale(
                    glm::mat4(1.0f), glm::vec3(meshRenderer->meshSize));
            }
            renderer.DrawMeshDepthOnly(*meshRenderer->mesh, worldMatrix);
        }
    }

    for (auto& entity : m_Entities) {
        if (!entity || !IsActiveInHierarchy(*entity)) continue;
        auto* transform = entity->GetComponent<TransformComponent>();
        auto* meshRenderer = entity->GetComponent<MeshRendererComponent>();
        if (!transform || !meshRenderer || !meshRenderer->enabled || !meshRenderer->mesh)
            continue;
        if (meshRenderer->prerenderOccluder && backgroundTexture && !includeEditorOnlyMeshes)
            continue;
        if (meshRenderer->editorOnly && !includeEditorOnlyMeshes)
            continue;

        glm::mat4 worldMatrix = GetWorldMatrix(*entity);
        // File meshes apply meshSize at draw time. Include it before deriving
        // bounds so culling and rendering use the same final geometry.
        if (meshRenderer->meshPrimitive == "File" && meshRenderer->meshSize != 1.0f) {
            worldMatrix = worldMatrix * glm::scale(glm::mat4(1.0f),
                                                   glm::vec3(meshRenderer->meshSize));
        }
        const WorldAabb worldBounds = TransformAabb(
            meshRenderer->mesh->GetBoundsMin(), meshRenderer->mesh->GetBoundsMax(),
            worldMatrix);

        if (!distanceCullers.empty()) {
            bool culled = false;
            for (const auto& culler : distanceCullers) {
                if (culler.cullMeshRenderers &&
                    DistanceSqToAabb(culler.center, worldBounds) > culler.distanceSq) {
                    culled = true;
                    break;
                }
            }
            if (culled)
                continue;
        }

        if (!frustumCullers.empty()) {
            bool culled = false;
            for (const auto& fculler : frustumCullers) {
                if (fculler.cullMeshRenderers) {
                    const Camera& testCam = (includeEditorOnlyMeshes && fculler.hasSpecificCamera)
                        ? fculler.camera
                        : camera;
                    const float testAspect = (includeEditorOnlyMeshes && fculler.hasSpecificCamera)
                        ? fculler.aspect
                        : renderAspect;
                    if (!AabbIntersectsFrustum(worldBounds, testCam, testAspect,
                                               fculler.margin)) {
                        culled = true;
                        break;
                    }
                }
            }
            if (culled)
                continue;
        }

        // The material reference is the only serialized appearance; resolve
        // it here so every creation and load path draws the same surface.
        AssetManager::Get().EnsureMeshRendererMaterial(*meshRenderer);
        const Mesh* drawMesh = meshRenderer->mesh.get();
        renderer.SetObjectUnlit(meshRenderer->IsUnlit());
        float projectionDepthClamp = 0.0f;
        if (usePs1PreviewMeshes && meshRenderer->meshPrimitive == "File") {
            EnsurePs1PreviewMesh(*meshRenderer);
            if (meshRenderer->ps1PreviewMesh) {
                drawMesh = meshRenderer->ps1PreviewMesh.get();
            }
        }
        const Mesh* preSubdivisionMesh = drawMesh;
        drawMesh = ResolveSubdivisionPreview(*entity, drawMesh, worldMatrix);
        const bool usesSubdivisionPreview = drawMesh != preSubdivisionMesh;

        auto* terrainLayers = entity->GetComponent<TerrainComponent>();
        if (auto* proModeler = entity->GetComponent<ProModelerComponent>();
            proModeler && !usesSubdivisionPreview) {
            DrawProModelerWithFaceMaterials(renderer, *proModeler, *meshRenderer, *drawMesh,
                                            worldMatrix, projectionDepthClamp);
        } else if (terrainLayers && !usesSubdivisionPreview && drawMesh == meshRenderer->mesh.get() &&
                   std::any_of(terrainLayers->layerMeshes.begin(), terrainLayers->layerMeshes.end(),
                               [](const std::shared_ptr<Mesh>& m) { return m != nullptr; })) {
            // Painted terrain: the base material, then each layer blended over it
            // by its per-vertex weight. Textures at their PS1 resolution: whole
            // per cell when the cells align with every repeat, else eight-packed.
            std::vector<std::array<float, 4>> repeats;
            repeats.push_back({ meshRenderer->textureTiling.x, meshRenderer->textureTiling.y,
                                meshRenderer->textureOffset.x, meshRenderer->textureOffset.y });
            for (size_t layer = 0; layer < terrainLayers->textureLayers.size(); ++layer) {
                const auto& source = terrainLayers->textureLayers[layer];
                if (layer >= terrainLayers->layerMeshes.size() || !terrainLayers->layerMeshes[layer])
                    continue; // unpainted layers are not exported
                if (const CachedFaceMaterial* material = ResolveProModelerFaceMaterial(source.material))
                    repeats.push_back({ terrainLayers->size / source.tileSize * material->material.mainTextureTiling.x,
                                        terrainLayers->size / source.tileSize * material->material.mainTextureTiling.y,
                                        material->material.mainTextureOffset.x, material->material.mainTextureOffset.y });
            }
            const bool packedRepeats = Mips::Ps1TerrainTileAlignedGrid(repeats) == 0;
            renderer.DrawMesh(*drawMesh, worldMatrix,
                              ResolveSceneViewTexture(*meshRenderer, packedRepeats), meshRenderer->color,
                              meshRenderer->textureTiling, meshRenderer->textureOffset,
                              0, 0, projectionDepthClamp, false);
            renderer.SetBlendOverlay(true);
            const size_t layerCount = std::min(terrainLayers->layerMeshes.size(), terrainLayers->textureLayers.size());
            for (size_t layer = 0; layer < layerCount; ++layer) {
                const Mesh* layerMesh = terrainLayers->layerMeshes[layer].get();
                if (!layerMesh)
                    continue;
                const auto& source = terrainLayers->textureLayers[layer];
                const CachedFaceMaterial* material = ResolveProModelerFaceMaterial(source.material);
                if (!material)
                    continue;
                // Terrain UVs span 0..1; repeat once per tileSize world units.
                const glm::vec2 tiling = material->material.mainTextureTiling *
                                         (terrainLayers->size / std::max(0.01f, source.tileSize));
                const Texture* texture = Ps1ResolutionTexture(material->material.texturePath,
                    material->material.ps1TextureMaxSize, packedRepeats, material->texture.get());
                renderer.DrawMesh(*layerMesh, worldMatrix, texture, material->material.color,
                                  tiling, material->material.mainTextureOffset,
                                  0, 0, projectionDepthClamp, false);
            }
            renderer.SetBlendOverlay(false);
        } else {
            const auto* subdivider = entity->GetComponent<MeshSubdividerComponent>();
            renderer.DrawMesh(*drawMesh, worldMatrix,
                              ResolveSceneViewTexture(*meshRenderer,
                                  Ps1PacksRepeats(*meshRenderer, drawMesh, meshRenderer->textureTiling,
                                                  meshRenderer->textureOffset)),
                              meshRenderer->color,
                              meshRenderer->textureTiling, meshRenderer->textureOffset,
                              0, 0, projectionDepthClamp, false);
        }

        if (entity->GetID() == highlightEntityId) {
            highlightEntity = entity.get();
            highlightTransform = transform;
            highlightMesh = meshRenderer;
            highlightWorld = worldMatrix;
        }
    }

    struct CharacterBoneKey {
        const SkeletalModelAsset* model = nullptr;
        uint32_t rootId = 0;
        const AnimatorComponent* animator = nullptr;

        bool operator==(const CharacterBoneKey& other) const noexcept {
            return model == other.model && rootId == other.rootId && animator == other.animator;
        }
    };
    struct CharacterBoneKeyHash {
        size_t operator()(const CharacterBoneKey& k) const noexcept {
            size_t h = std::hash<const void*>{}(k.model);
            h ^= std::hash<uint32_t>{}(k.rootId) << 1;
            h ^= std::hash<const void*>{}(k.animator) << 2;
            return h;
        }
    };
    std::unordered_map<CharacterBoneKey, std::array<glm::mat4, kMaxBones>, CharacterBoneKeyHash>
        characterBones;
    characterBones.reserve(8);

    for (auto& entity : m_Entities) {
        if (!entity || !IsActiveInHierarchy(*entity))
            continue;
        auto* skinned = entity->GetComponent<SkinnedMeshRendererComponent>();
        if (!skinned || !skinned->enabled || !skinned->mesh)
            continue;

        std::shared_ptr<SkeletalModelAsset> skel;
        if (!skinned->modelPath.empty())
            skel = AssetManager::Get().GetSkeletalModel(skinned->modelPath);
        if (!skel || !skel->mesh || skel->mesh->GetIndexCount() == 0)
            continue;

        const uint32_t rootId = FindSkeletalCharacterRootId(*entity, *this);
        AnimatorComponent* animator = entity->GetComponent<AnimatorComponent>();
        if (!animator)
            animator = FindAnimatorInAncestors(*entity, *this);
        const CharacterBoneKey key{ skel.get(), rootId, animator };
        if (!characterBones.count(key)) {
            if (animator && !skinned->modelPath.empty()) {
                if (animator->modelPath != skinned->modelPath)
                    animator->modelPath = skinned->modelPath;
                if (!animator->model || animator->model.get() != skel.get())
                    animator->model = skel;
            }
            FillSkinnedBoneMatrices(*skinned, animator, m_AnimateCharacters, characterBones[key].data());
        }
    }

    for (auto& entity : m_Entities) {
        if (!entity || !IsActiveInHierarchy(*entity))
            continue;
        auto* transform = entity->GetComponent<TransformComponent>();
        auto* skinned = entity->GetComponent<SkinnedMeshRendererComponent>();
        if (!transform || !skinned || !skinned->enabled || !skinned->mesh)
            continue;

        std::shared_ptr<SkeletalModelAsset> skel;
        if (!skinned->modelPath.empty())
            skel = AssetManager::Get().GetSkeletalModel(skinned->modelPath);
        if (!skel || !skel->mesh || skel->mesh->GetIndexCount() == 0)
            continue;

        const int partIndex = ResolveSkinnedMeshPartIndex(*entity, *skinned, *skel);
        renderer.SetObjectUnlit(skinned->IsUnlit());
        if (partIndex == -2)
            continue;

        const bool useComponentMaterial =
            !skinned->materialPath.empty() || !skinned->texturePath.empty();

        const glm::mat4 worldMatrix = GetWorldMatrix(*entity);
        const glm::mat4 partGeo = partIndex >= 0
            ? skel->meshParts[static_cast<size_t>(partIndex)].geometryToWorld
            : skel->meshGeometryToWorld;
        const WorldAabb worldBounds = TransformAabb(
            skinned->mesh->GetBoundsMin(), skinned->mesh->GetBoundsMax(),
            worldMatrix * partGeo);

        if (!distanceCullers.empty()) {
            bool culled = false;
            for (const auto& culler : distanceCullers) {
                if (culler.cullSkinnedMeshes &&
                    DistanceSqToAabb(culler.center, worldBounds) > culler.distanceSq) {
                    culled = true;
                    break;
                }
            }
            if (culled)
                continue;
        }

        if (!frustumCullers.empty()) {
            bool culled = false;
            for (const auto& fculler : frustumCullers) {
                if (fculler.cullSkinnedMeshes) {
                    const Camera& testCam = (includeEditorOnlyMeshes && fculler.hasSpecificCamera)
                        ? fculler.camera
                        : camera;
                    const float testAspect = (includeEditorOnlyMeshes && fculler.hasSpecificCamera)
                        ? fculler.aspect
                        : renderAspect;
                    if (!AabbIntersectsFrustum(worldBounds, testCam, testAspect,
                                               fculler.margin)) {
                        culled = true;
                        break;
                    }
                }
            }
            if (culled)
                continue;
        }

        const uint32_t rootId = FindSkeletalCharacterRootId(*entity, *this);
        AnimatorComponent* drawAnimator = entity->GetComponent<AnimatorComponent>();
        if (!drawAnimator)
            drawAnimator = FindAnimatorInAncestors(*entity, *this);
        const CharacterBoneKey key{ skel.get(), rootId, drawAnimator };
        const auto boneIt = characterBones.find(key);
        if (boneIt == characterBones.end())
            continue;

        const int boneCount = static_cast<int>(skel->bones.size());
        const int drawPartFilter = partIndex >= 0 ? partIndex : -1;
        // Rigid partitioning is not the vertex-animation path exported by
        // mode 2. It assigns connected weighted faces to different bones and
        // tears an ordinary character apart. Keep characters smoothly skinned;
        // Viewmodels use the actual shared PS1 clustered topology below.
        const bool reducedViewmodel = usePs1PreviewMeshes &&
            skinned->typePreset == MeshTypePreset::Viewmodel &&
            skinned->ps1ExportMode == SkinnedMeshRendererComponent::Ps1ExportMode::RigidBones;
        if (reducedViewmodel) {
            const std::string controller = drawAnimator ? drawAnimator->controllerPath : std::string{};
            const std::string state = drawAnimator ? drawAnimator->currentState : std::string{};
            auto& preview = skinned->ps1VertexPreview;
            if (!preview || preview->sourceModel.get() != skel.get() || preview->meshPart != partIndex ||
                preview->targetTris != skinned->ps1VertexAnimTargetTris ||
                preview->targetVerts != skinned->ps1VertexAnimTargetVerts ||
                preview->controllerPath != controller) {
                preview = Mips::BuildPs1SkinnedPreview(skel, partIndex,
                    skinned->ps1VertexAnimTargetTris, skinned->ps1VertexAnimTargetVerts, controller, state);
            }
            if (preview && preview->mesh) {
                Mips::UpdatePs1SkinnedPreview(*preview, *skel, boneIt->second.data());
                DrawSkeletalModelGpu(renderer, *skel, *preview->mesh, worldMatrix, glm::mat4(1.0f), nullptr,
                                      0, useComponentMaterial, skinned->texture.get(), skinned->color,
                                      skinned->textureTiling, skinned->textureOffset, drawPartFilter, false);
            } else {
                DrawSkeletalModelGpu(renderer, *skel, *skel->mesh, worldMatrix, partGeo, boneIt->second.data(),
                                      boneCount, useComponentMaterial, skinned->texture.get(), skinned->color,
                                      skinned->textureTiling, skinned->textureOffset, drawPartFilter);
            }
        } else {
            DrawSkeletalModelGpu(renderer, *skel, *skel->mesh, worldMatrix, partGeo, boneIt->second.data(),
                                  boneCount, useComponentMaterial, skinned->texture.get(), skinned->color,
                                  skinned->textureTiling, skinned->textureOffset, drawPartFilter);
        }
    }

    renderer.EndScene(targetFBO);

    // Pass 2: post-process outline around the selected mesh (Unity-style).
    if (targetFBO && highlightEntity && highlightTransform && highlightMesh && highlightMesh->mesh) {
        static const glm::vec3 kSelectionOutlineColor{ 1.0f, 0.78f, 0.18f };
        const Mesh* outlineMesh = highlightMesh->mesh.get();
        if (usePs1PreviewMeshes && highlightMesh->meshPrimitive == "File") {
            EnsurePs1PreviewMesh(*highlightMesh);
            if (highlightMesh->ps1PreviewMesh)
                outlineMesh = highlightMesh->ps1PreviewMesh.get();
        }
        renderer.RenderSelectionOutline(*targetFBO, *outlineMesh,
                                        highlightWorld,
                                        kSelectionOutlineColor, 3.0f);
    }
}

} // namespace MipsyncEngine
