#include "core/AssetFiles.h"
#include "core/BootSplash.h"
#include "core/PlayLoadingProcess.h"
#include "core/Engine.h"
#include "core/Log.h"
#include "core/ProcessArguments.h"
#include "project/Project.h"
#include "build/PlayerBuild.h"
#include "ps1/Ps1Build.h"
#include "assets/AssetManager.h"
#include "physics/ColliderUtils.h"
#include "physics/PhysicsWorld.h"
#include "renderer/Mesh.h"
#include "mips/MipsRuntime.h"
#include "mips/MipsTest.h"
#include "scene/Scene.h"
#include "scene/SceneIO.h"
#include <array>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>
#include <Jolt/Core/Memory.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace {

struct CliArgs {
    std::string projectPath;
    std::string playerDataDir;
    bool skipHub = false;
    bool noSplash = false;
    bool playerMode = false;
    bool exportPs1Only = false;
    bool buildPs1Only = false;
    bool buildPcOnly = false;
    bool buildDiscOnly = false;
    std::string validateMipsPath;
    std::string testMipsRuntimePath;
    bool testProModelerBevel = false;
    bool testMeshCollider = false;
};

CliArgs ParseArgs(int argc, char** argv) {
    CliArgs args;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if ((a == "--project" || a == "-p") && i + 1 < argc) {
            args.projectPath = argv[++i];
            args.skipHub = true;
        } else if (a == "--no-splash") {
            args.noSplash = true;
        } else if (a == "--export-ps1") {
            args.exportPs1Only = true;
            args.skipHub = true;
            if (i + 1 < argc && argv[i + 1][0] != '-')
                args.projectPath = argv[++i];
        } else if (a == "--build-ps1") {
            args.buildPs1Only = true;
            args.skipHub = true;
            if (i + 1 < argc && argv[i + 1][0] != '-')
                args.projectPath = argv[++i];
        } else if (a == "--build-pc") {
            args.buildPcOnly = true;
            args.skipHub = true;
            if (i + 1 < argc && argv[i + 1][0] != '-')
                args.projectPath = argv[++i];
        } else if (a == "--build-disc") {
            args.buildDiscOnly = true;
            args.skipHub = true;
            if (i + 1 < argc && argv[i + 1][0] != '-')
                args.projectPath = argv[++i];
        } else if (a == "--validate-mips" && i + 1 < argc) {
            args.validateMipsPath = argv[++i];
            args.skipHub = true;
        } else if (a == "--test-mips-runtime" && i + 1 < argc) {
            args.testMipsRuntimePath = argv[++i];
            args.skipHub = true;
        } else if (a == "--test-promodeler-bevel") {
            args.testProModelerBevel = true;
            args.skipHub = true;
        } else if (a == "--test-mesh-collider") {
            args.testMeshCollider = true;
            args.skipHub = true;
        } else if (a == "--play" || a == "--player" || a == "--data-dir" || a == "--data") {
            args.skipHub = true;
            args.playerMode = true;
            if ((a == "--data-dir" || a == "--data") && i + 1 < argc)
                args.playerDataDir = argv[++i];
            else if (i + 1 < argc && argv[i + 1][0] != '-')
                args.playerDataDir = argv[++i];
        } else if (!args.projectPath.empty()) {
            // ignore extras
        } else if (a.rfind("-", 0) != 0) {
            args.projectPath = a;
            args.skipHub = true;
        }
    }
    return args;
}

std::filesystem::path ModulePathFromArgv0(const char* argv0) {
#ifdef _WIN32
    wchar_t modulePath[32768]{};
    if (GetModuleFileNameW(nullptr, modulePath, 32768) != 0)
        return std::filesystem::path(modulePath);
#endif
    if (argv0 && *argv0)
        return std::filesystem::absolute(MipsyncEngine::PathUtf8::FromString(argv0));
    return {};
}

std::string DetectAdjacentPlayerDataDirectory(const char* argv0) {
    const std::filesystem::path modulePath = ModulePathFromArgv0(argv0);
    if (modulePath.empty())
        return {};

    const std::filesystem::path dir = modulePath.parent_path();
    const std::filesystem::path stemData = dir / (modulePath.stem().wstring() + L"_Data");
    std::error_code ec;
    if ((std::filesystem::is_regular_file(stemData / "boot.json", ec) || std::filesystem::is_regular_file(stemData / "game.mpak", ec)))
        return MipsyncEngine::PathUtf8::ToString(stemData);

    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (ec)
            break;
        if (!entry.is_directory(ec))
            continue;
        const std::filesystem::path candidate = entry.path();
        const std::wstring name = candidate.filename().wstring();
        if (name.size() < 5 || name.substr(name.size() - 5) != L"_Data")
            continue;
        if ((std::filesystem::is_regular_file(candidate / "boot.json", ec) || std::filesystem::is_regular_file(candidate / "game.mpak", ec)))
            return MipsyncEngine::PathUtf8::ToString(candidate);
    }
    return {};
}

bool TryLaunchMipsyncHub() {
#ifdef _WIN32
    wchar_t modulePath[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, modulePath, MAX_PATH) == 0)
        return false;

    const std::filesystem::path hubExe =
        std::filesystem::path(modulePath).parent_path() / "MipsyncHub.exe";

    if (!std::filesystem::exists(hubExe)) {
        const std::filesystem::path legacy =
            std::filesystem::path(modulePath).parent_path() / "mipsync-hub.exe";
        if (!std::filesystem::exists(legacy))
            return false;
        const HINSTANCE legacyResult = ShellExecuteW(
            nullptr, L"open", legacy.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return reinterpret_cast<intptr_t>(legacyResult) > 32;
    }

    const HINSTANCE result = ShellExecuteW(
        nullptr, L"open", hubExe.c_str(), nullptr, nullptr, SW_SHOWNORMAL);

    return reinterpret_cast<intptr_t>(result) > 32;
#else
    (void)0;
    return false;
#endif
}

bool RunProModelerBevelRegression() {
    using namespace MipsyncEngine;
    Scene hierarchyScene;
    Entity* hierarchyParent = hierarchyScene.CreateEntity("Parent");
    Entity* hierarchyChild = hierarchyScene.CreateEntity("Child");
    auto* parentTransform = hierarchyParent->GetComponent<TransformComponent>();
    auto* childTransform = hierarchyChild->GetComponent<TransformComponent>();
    parentTransform->position = { 7.0f, -2.0f, 3.0f };
    parentTransform->rotation = { 12.0f, 37.0f, -5.0f };
    parentTransform->scale = { 1.5f, 1.5f, 1.5f };
    childTransform->position = { -4.0f, 6.0f, 2.0f };
    childTransform->rotation = { -8.0f, 22.0f, 4.0f };
    childTransform->scale = { 0.8f, 1.1f, 1.3f };
    const glm::mat4 childWorldBeforeParenting = hierarchyScene.GetWorldMatrix(*hierarchyChild);
    if (!hierarchyScene.SetParent(hierarchyChild, hierarchyParent, true)) {
        std::cerr << "World-preserving SetParent returned false." << std::endl;
        return false;
    }
    const glm::mat4 childWorldAfterParenting = hierarchyScene.GetWorldMatrix(*hierarchyChild);
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            if (std::abs(childWorldBeforeParenting[column][row] -
                         childWorldAfterParenting[column][row]) > 1e-3f) {
                std::cerr << "SetParent changed child world transform." << std::endl;
                return false;
            }
        }
    }

    ProModelerComponent deletedFaceModel;
    deletedFaceModel.ResetBox();
    deletedFaceModel.faceMaterialPaths[1u] = "materials/front.nmat";
    if (!deletedFaceModel.DeleteFaces({0u}) ||
        deletedFaceModel.indices.size() / 3u != 10u ||
        deletedFaceModel.triangleFaceIds.size() != 10u ||
        deletedFaceModel.vertices.size() != 20u ||
        deletedFaceModel.faceMaterialPaths.contains(1u) ||
        std::find(deletedFaceModel.triangleFaceIds.begin(),
                  deletedFaceModel.triangleFaceIds.end(), 1u) !=
            deletedFaceModel.triangleFaceIds.end()) {
        std::cerr << "DeleteFaces did not remove one complete box face." << std::endl;
        return false;
    }

    ProModelerComponent model;
    model.ResetBox();
    std::vector<uint32_t> selectedVertices;
    std::vector<std::pair<uint32_t, uint32_t>> selectedEdges;
    if (!model.BevelEdge({1u, 2u}, 0.1f, selectedVertices, selectedEdges)) {
        std::cerr << "BevelEdge returned false." << std::endl;
        return false;
    }
    if (model.indices.size() / 3u != 16u ||
        model.triangleFaceIds.size() != model.indices.size() / 3u ||
        selectedVertices.size() != 2u || selectedEdges.size() != 1u) {
        std::cerr << "Unexpected bevel counts: tris=" << model.indices.size() / 3u
                  << " faceIds=" << model.triangleFaceIds.size()
                  << " selectedVertices=" << selectedVertices.size()
                  << " selectedEdges=" << selectedEdges.size() << std::endl;
        return false;
    }

    using PositionKey = std::array<long long, 3>;
    auto positionKey = [](const glm::vec3& p) -> PositionKey {
        return {
            std::llround(static_cast<double>(p.x) * 100000.0),
            std::llround(static_cast<double>(p.y) * 100000.0),
            std::llround(static_cast<double>(p.z) * 100000.0),
        };
    };
    std::map<std::pair<PositionKey, PositionKey>, int> geometricEdges;
    for (size_t ti = 0; ti + 2u < model.indices.size(); ti += 3u) {
        const uint32_t tri[3] = {
            model.indices[ti], model.indices[ti + 1u], model.indices[ti + 2u]
        };
        if (tri[0] >= model.vertices.size() || tri[1] >= model.vertices.size() ||
            tri[2] >= model.vertices.size()) {
            std::cerr << "Out-of-range bevel triangle at " << ti / 3u << std::endl;
            return false;
        }
        const glm::vec3& a = model.vertices[tri[0]].position;
        const glm::vec3& b = model.vertices[tri[1]].position;
        const glm::vec3& c = model.vertices[tri[2]].position;
        if (glm::length(glm::cross(b - a, c - a)) <= 1e-6f) {
            std::cerr << "Degenerate bevel triangle at " << ti / 3u << std::endl;
            return false;
        }
        for (int side = 0; side < 3; ++side) {
            PositionKey first = positionKey(model.vertices[tri[side]].position);
            PositionKey second = positionKey(model.vertices[tri[(side + 1) % 3]].position);
            if (second < first)
                std::swap(first, second);
            ++geometricEdges[{first, second}];
        }
    }
    for (const auto& [edge, uses] : geometricEdges) {
        (void)edge;
        if (uses != 2) {
            std::cerr << "Non-manifold geometric edge use count: " << uses << std::endl;
            return false;
        }
    }

    const Mesh plane = Mesh::CreatePlane(2.0f, 1, true);
    const Mesh subdivided = Mesh::CreateSubdivided(
        plane, 1, 0.0f, glm::vec3(1.0f), true);
    if (subdivided.GetIndexCount() / 3u != 8u ||
        subdivided.GetVertexCount() != 9u) {
        std::cerr << "Unexpected mesh subdivision counts: verts="
                  << subdivided.GetVertexCount() << " tris="
                  << subdivided.GetIndexCount() / 3u << std::endl;
        return false;
    }
    const Mesh thresholdLimited = Mesh::CreateSubdivided(
        plane, 4, 100.0f, glm::vec3(1.0f), true);
    if (thresholdLimited.GetIndexCount() != plane.GetIndexCount()) {
        std::cerr << "Mesh subdivision ignored max-edge early-out." << std::endl;
        return false;
    }

    ProModelerComponent cylinder;
    cylinder.sides = 12;
    cylinder.size = { 2.0f, 3.0f, 1.0f };
    cylinder.ResetCylinder();
    if (cylinder.shape != ProModelerComponent::Shape::Cylinder ||
        cylinder.vertices.size() != 120u || cylinder.indices.size() / 3u != 48u ||
        cylinder.triangleFaceIds.size() != 48u || cylinder.nextFaceId != 15u) {
        std::cerr << "Unexpected ProModeler cylinder topology: verts="
                  << cylinder.vertices.size() << " tris=" << cylinder.indices.size() / 3u
                  << " faceIds=" << cylinder.triangleFaceIds.size()
                  << " nextFaceId=" << cylinder.nextFaceId << std::endl;
        return false;
    }
    geometricEdges.clear();
    for (size_t ti = 0; ti + 2u < cylinder.indices.size(); ti += 3u) {
        const uint32_t tri[3] = {
            cylinder.indices[ti], cylinder.indices[ti + 1u], cylinder.indices[ti + 2u]
        };
        if (tri[0] >= cylinder.vertices.size() || tri[1] >= cylinder.vertices.size() ||
            tri[2] >= cylinder.vertices.size()) {
            std::cerr << "Out-of-range cylinder triangle at " << ti / 3u << std::endl;
            return false;
        }
        const glm::vec3& a = cylinder.vertices[tri[0]].position;
        const glm::vec3& b = cylinder.vertices[tri[1]].position;
        const glm::vec3& c = cylinder.vertices[tri[2]].position;
        if (glm::length(glm::cross(b - a, c - a)) <= 1e-6f) {
            std::cerr << "Degenerate cylinder triangle at " << ti / 3u << std::endl;
            return false;
        }
        for (int side = 0; side < 3; ++side) {
            PositionKey first = positionKey(cylinder.vertices[tri[side]].position);
            PositionKey second = positionKey(cylinder.vertices[tri[(side + 1) % 3]].position);
            if (second < first)
                std::swap(first, second);
            ++geometricEdges[{first, second}];
        }
    }
    for (const auto& [edge, uses] : geometricEdges) {
        (void)edge;
        if (uses != 2) {
            std::cerr << "Non-manifold cylinder edge use count: " << uses << std::endl;
            return false;
        }
    }

    // Terrain Paint Texture: per-vertex layer weights that blend. Painting a
    // layer uncovers it (fades layers above), Shift fades everything back, and
    // each painted layer becomes a mesh with weight in vertex alpha.
    TerrainComponent paintedTerrain;
    paintedTerrain.size = 8.0f;
    paintedTerrain.subdivisions = 8;
    paintedTerrain.EnsureData();
    paintedTerrain.textureLayers = { { "materials/grass.nmat", 2.0f, {} }, { "materials/rock.nmat", 2.0f, {} } };
    paintedTerrain.brushMode = TerrainComponent::BrushMode::Paint;
    paintedTerrain.brushShape = 1; // Soft Round: a gradient to blend across
    paintedTerrain.brushRadius = 3.0f;
    paintedTerrain.brushStrength = 10.0f;
    constexpr size_t kCenter = 4u * 9u + 4u;
    const auto& grass = paintedTerrain.textureLayers[0].weights;
    const auto& rock = paintedTerrain.textureLayers[1].weights;
    if (!paintedTerrain.ApplyBrush(glm::vec3(0.0f)) || grass.size() != 81u || grass[kCenter] != 255u ||
        grass[0] != 0u || !(grass[kCenter + 2] > 0u && grass[kCenter + 2] < 255u) || !rock.empty()) {
        std::cerr << "Terrain paint did not blend the layer under the brush." << std::endl;
        return false;
    }
    paintedTerrain.paintLayer = 1;
    paintedTerrain.ApplyBrush(glm::vec3(0.0f));
    if (rock.size() != 81u || rock[kCenter] != 255u || grass[kCenter] != 255u) {
        std::cerr << "Terrain paint changed the layer below the painted one." << std::endl;
        return false;
    }
    paintedTerrain.paintLayer = 0;
    paintedTerrain.ApplyBrush(glm::vec3(0.0f));
    if (rock[kCenter] != 0u || grass[kCenter] != 255u) {
        std::cerr << "Terrain paint did not uncover the painted layer." << std::endl;
        return false;
    }
    const Mesh grassMesh = Mesh::CreateTerrainFromData(paintedTerrain.size, paintedTerrain.subdivisions,
        paintedTerrain.heights, paintedTerrain.paintColors, true, grass);
    if (grassMesh.GetIndices().empty() || grassMesh.GetIndices().size() >= 64u * 6u ||
        grassMesh.GetVertices()[kCenter].color.a < 0.99f || grassMesh.GetVertices()[0].color.a > 0.01f) {
        std::cerr << "Terrain layer mesh does not carry the layer weights." << std::endl;
        return false;
    }
    paintedTerrain.brushErase = true;
    paintedTerrain.ApplyBrush(glm::vec3(0.0f));
    if (grass[kCenter] != 0u) {
        std::cerr << "Terrain paint erase left paint under the brush." << std::endl;
        return false;
    }
    // Scenes saved with one layer per cell load as weights.
    std::vector<uint8_t> cells(64u, 0u);
    cells[3u * 8u + 3u] = 2u;
    paintedTerrain.ImportCellLayers(cells);
    if (rock[3u * 9u + 3u] != 63u || rock[4u * 9u + 4u] != 63u || rock[0] != 0u) {
        std::cerr << "Terrain cell layers did not import as weights." << std::endl;
        return false;
    }

    // Every terrain gets a Terrain Collider, including scenes saved before it.
    {
        Scene scene;
        std::string error;
        const char* legacy = R"({"entities":[{"id":7,"name":"Terrain",
            "transform":{"position":[0,1,0],"rotation":[0,0,0],"scale":[1,2,1]},
            "terrain":{"size":10,"subdivisions":2,"heights":[0,0,0, 0,1.5,0, 0,0,0]}}]})";
        if (!SceneIO::LoadFromJsonString(scene, legacy, error)) {
            std::cerr << "Terrain scene load failed: " << error << std::endl;
            return false;
        }
        Entity* terrainEntity = scene.FindEntity(7);
        if (!terrainEntity || !terrainEntity->GetComponent<TerrainColliderComponent>()) {
            std::cerr << "Loaded terrain has no Terrain Collider." << std::endl;
            return false;
        }
        float y = 0.0f;
        // Peak 1.5 at the centre, scaled by 2 and raised by 1.
        if (!SampleTerrainColliderHeight(scene, glm::vec3(0.0f, 50.0f, 0.0f), y) || std::abs(y - 4.0f) > 1e-3f ||
            SampleTerrainColliderHeight(scene, glm::vec3(6.0f, 0.0f, 0.0f), y)) {
            std::cerr << "Terrain collider height is wrong: " << y << std::endl;
            return false;
        }
        terrainEntity->GetComponent<TerrainColliderComponent>()->enabled = false;
        if (SampleTerrainColliderHeight(scene, glm::vec3(0.0f), y)) {
            std::cerr << "Disabled Terrain Collider still collides." << std::endl;
            return false;
        }
        terrainEntity->RemoveComponent(terrainEntity->GetComponent<TerrainComponent>());
        EnsureTerrainCollider(*terrainEntity);
        if (terrainEntity->GetComponent<TerrainColliderComponent>()) {
            std::cerr << "Terrain Collider outlived its Terrain." << std::endl;
            return false;
        }
    }
    return true;
}

bool RunMeshColliderRegression() {
    using namespace MipsyncEngine;
    JPH::RegisterDefaultAllocator();

    const glm::vec3 positions[] = {
        {-1.0f, -1.0f, -1.0f}, { 1.0f, -1.0f, -1.0f},
        { 1.0f,  1.0f, -1.0f}, {-1.0f,  1.0f, -1.0f},
        {-1.0f, -1.0f,  1.0f}, { 1.0f, -1.0f,  1.0f},
        { 1.0f,  1.0f,  1.0f}, {-1.0f,  1.0f,  1.0f},
    };
    std::vector<Vertex> vertices;
    vertices.reserve(std::size(positions));
    for (const glm::vec3& position : positions) {
        Vertex vertex{};
        vertex.position = position;
        vertices.push_back(vertex);
    }
    const std::vector<uint32_t> indices = {
        0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7,
        0, 1, 5, 0, 5, 4, 3, 7, 6, 3, 6, 2,
        0, 4, 7, 0, 7, 3, 1, 2, 6, 1, 6, 5,
        0, 0, 0, 999, 1, 2,
    };
    Mesh mesh(vertices, indices, false, true);
    ColliderComponent collider;
    collider.shape = ColliderShape::Mesh;
    collider.center = {0.25f, 0.0f, 0.0f};

    collider.convex = false;
    const auto triangleMesh = ColliderUtils::CreateShape(collider, &mesh, glm::vec3(1.0f));
    if (!triangleMesh || triangleMesh->GetSubType() != JPH::EShapeSubType::Mesh) {
        std::cerr << "Non-convex collider did not create a triangle mesh shape." << std::endl;
        return false;
    }

    collider.convex = true;
    const auto convexHull = ColliderUtils::CreateShape(collider, &mesh, glm::vec3(1.0f));
    if (!convexHull || convexHull->GetSubType() != JPH::EShapeSubType::ConvexHull) {
        std::cerr << "Convex collider did not create a convex hull shape." << std::endl;
        return false;
    }

    // A falling character lands on a terrain's Terrain Collider (PS1 physics).
    {
        Scene scene;
        Entity* terrainEntity = scene.CreateEntity("Terrain");
        auto& renderer = terrainEntity->AddComponent<MeshRendererComponent>();
        auto& terrain = terrainEntity->AddComponent<TerrainComponent>();
        terrain.size = 20.0f;
        terrain.subdivisions = 4;
        terrain.heights.assign(25u, 1.0f);
        terrain.paintColors.assign(25u, glm::vec4(1.0f));
        renderer.meshPrimitive = "Terrain";
        renderer.mesh = std::make_shared<Mesh>(Mesh::CreateTerrainFromData(
            terrain.size, terrain.subdivisions, terrain.heights, terrain.paintColors, true));
        EnsureTerrainCollider(*terrainEntity);

        Entity* player = scene.CreateEntity("Player");
        player->GetComponent<TransformComponent>()->position = glm::vec3(2.0f, 3.0f, 1.0f);
        auto& capsule = player->AddComponent<ColliderComponent>();
        capsule.shape = ColliderShape::Capsule;
        capsule.radius = 0.35f;
        capsule.capsuleHeight = 1.0f;
        capsule.center = glm::vec3(0.0f, 0.85f, 0.0f);
        auto& body = player->AddComponent<RigidbodyComponent>();
        body.bodyType = RigidbodyType::Kinematic;
        body.characterController = true;
        body.useGravity = false;

        PhysicsWorld physics;
        physics.BeginPlay(scene);
        for (int frame = 0; frame < 120; ++frame) {
            physics.BeginFrame(scene);
            physics.Move(scene, *player, glm::vec3(0.0f, -10.0f, 0.0f), 1.0f / 60.0f);
            physics.Simulate(scene, 1.0f / 60.0f);
        }
        const float feet = player->GetComponent<TransformComponent>()->position.y;
        physics.EndPlay();
        if (std::abs(feet - 1.0f) > 0.1f) {
            std::cerr << "Character did not land on the terrain: feet at " << feet << std::endl;
            return false;
        }
    }
    return true;
}

void EmitBuildProgress(float fraction, const std::string& stage) {
    const int percent = std::clamp(static_cast<int>(fraction * 100.0f), 0, 100);
    std::cout << "MIPSYNC_PROGRESS\t" << percent << "\t" << stage << std::endl;
}

std::string EscapeBuildField(const std::string& value) {
    std::string escaped;
    escaped.reserve(value.size());
    for (char ch : value) {
        if (ch == '\\') escaped += "\\\\";
        else if (ch == '\n') escaped += "\\n";
        else if (ch == '\r') continue;
        else escaped += ch;
    }
    return escaped;
}

void EmitPs1BuildResult(const MipsyncEngine::Ps1::Ps1BuildResult& result) {
    std::cout << result.message << std::endl;
    std::cout << "MIPSYNC_RESULT_MESSAGE\t" << EscapeBuildField(result.message) << std::endl;
    std::cout << "MIPSYNC_RESULT_OUTPUT\t" << result.outputDirectory << std::endl;
    std::cout << "MIPSYNC_RESULT_PSX\t" << result.psxExePath << std::endl;
    std::cout << "MIPSYNC_RESULT_CUE\t" << result.discCuePath << std::endl;
    std::cout << "MIPSYNC_RESULT_DISC\t" << result.discFolderPath << std::endl;
}

void EmitPcBuildResult(const MipsyncEngine::PlayerBuildResult& result) {
    std::cout << result.message << std::endl;
    std::cout << "MIPSYNC_RESULT_MESSAGE\t" << EscapeBuildField(result.message) << std::endl;
    std::cout << "MIPSYNC_RESULT_OUTPUT\t" << result.outputDirectory << std::endl;
    std::cout << "MIPSYNC_RESULT_EXE\t" << result.executablePath << std::endl;
}

} // namespace

int main(int argc, char** argv) {
    try {
        auto utf8Arguments=MipsyncEngine::ReadProcessArguments(argc,argv);
        std::vector<char*> utf8Argv;
        for(auto& argument:utf8Arguments)utf8Argv.push_back(argument.data());
        argc=static_cast<int>(utf8Argv.size());
        argv=utf8Argv.data();
        if (argc == 3 && std::string(argv[1]) == "--editor-play-loading")
            return MipsyncEngine::RunPlayLoadingProcess(argv[2]);
        CliArgs args = ParseArgs(argc, argv);

        MipsyncEngine::Log::Init();
        if (!args.playerMode && args.projectPath.empty()) {
            args.playerDataDir = DetectAdjacentPlayerDataDirectory(argc > 0 ? argv[0] : nullptr);
            if (!args.playerDataDir.empty()) {
                args.playerMode = true;
                args.skipHub = true;
                args.noSplash = true;
            }
        }

        if (!args.skipHub) {
            if (TryLaunchMipsyncHub())
                return 0;
            std::cerr << "MipsyncHub.exe not found next to the editor." << std::endl;
            return 1;
        }

        if (!args.validateMipsPath.empty()) {
            std::vector<std::string> errors;
            const std::string validationPath = MipsyncEngine::PathUtf8::ToString(
                std::filesystem::absolute(
                    MipsyncEngine::PathUtf8::FromString(args.validateMipsPath)));
            const auto module = MipsyncEngine::Mips::MipsRuntime::CompileScriptFile(
                validationPath, errors);
            for (const auto& error : errors)
                std::cerr << error << std::endl;
            if (!module || !errors.empty())
                return 1;
            std::cout << "Mips# validation OK: " << args.validateMipsPath << std::endl;
            return 0;
        }

        if (!args.testMipsRuntimePath.empty()) {
            std::vector<std::string> errors;
            const bool ok = MipsyncEngine::Mips::RunMipsRuntimeRegressionTests(
                args.testMipsRuntimePath.c_str(), errors);
            for (const auto& error : errors)
                std::cerr << error << std::endl;
            if (!ok)
                return 1;
            std::cout << "Mips# runtime tests OK: " << args.testMipsRuntimePath << std::endl;
            return 0;
        }

        if (args.testProModelerBevel) {
            if (!RunProModelerBevelRegression()) {
                std::cerr << "ProModeler bevel regression failed." << std::endl;
                return 1;
            }
            std::cout << "ProModeler bevel regression OK." << std::endl;
            return 0;
        }

        if (args.testMeshCollider) {
            if (!RunMeshColliderRegression()) {
                std::cerr << "Mesh collider regression failed." << std::endl;
                return 1;
            }
            std::cout << "Mesh collider regression OK." << std::endl;
            return 0;
        }

        if (args.exportPs1Only) {
            if (args.projectPath.empty()) {
                std::cerr << "Usage: MipsyncEngine --export-ps1 <projectDir>" << std::endl;
                return 1;
            }
            MipsyncEngine::ProjectInfo info;
            std::string err;
            if (!MipsyncEngine::Project::LoadFromDir(args.projectPath, info, err)) {
                std::cerr << "Project load failed: " << err << std::endl;
                return 1;
            }
            const std::string engineRoot = MipsyncEngine::PlayerBuild::GetRunningEngineDirectory();
            MipsyncEngine::Ps1::Ps1BuildRequest req;
            req.projectPath = args.projectPath;
            req.settings = info.player;
            req.engineRoot = engineRoot;
            const auto result = MipsyncEngine::Ps1::ExportOnly(req);
            std::cout << result.message << std::endl;
            return result.success ? 0 : 1;
        }

        if (args.buildPs1Only) {
            if (args.projectPath.empty()) {
                std::cerr << "Usage: MipsyncEngine --build-ps1 <projectDir>" << std::endl;
                return 1;
            }
            MipsyncEngine::ProjectInfo info;
            std::string err;
            if (!MipsyncEngine::Project::LoadFromDir(args.projectPath, info, err)) {
                std::cerr << "Project load failed: " << err << std::endl;
                return 1;
            }
            const std::string engineRoot =
                MipsyncEngine::PlayerBuild::GetRunningEngineDirectory();
            MipsyncEngine::Ps1::Ps1BuildRequest req;
            req.projectPath = args.projectPath;
            req.settings = info.player;
            req.engineRoot = engineRoot;
            req.progress = EmitBuildProgress;
            const auto result = MipsyncEngine::Ps1::Build(req);
            EmitPs1BuildResult(result);
            return result.success ? 0 : 1;
        }

        if (args.buildPcOnly) {
            if (args.projectPath.empty()) {
                std::cerr << "Usage: MipsyncEngine --build-pc <projectDir>" << std::endl;
                return 1;
            }
            MipsyncEngine::ProjectInfo info;
            std::string err;
            if (!MipsyncEngine::Project::LoadFromDir(args.projectPath, info, err)) {
                std::cerr << "Project load failed: " << err << std::endl;
                return 1;
            }
            MipsyncEngine::PlayerBuildRequest req;
            req.projectPath = args.projectPath;
            req.settings = info.player;
            req.engineDirectory = MipsyncEngine::PlayerBuild::GetRunningEngineDirectory();
            req.outputParent = MipsyncEngine::PlayerBuild::DefaultOutputParent(args.projectPath);
            req.progress = EmitBuildProgress;
            const auto result = MipsyncEngine::PlayerBuild::BuildWindows(req);
            EmitPcBuildResult(result);
            return result.success ? 0 : 1;
        }

        if (args.buildDiscOnly) {
            if (args.projectPath.empty()) {
                std::cerr << "Usage: MipsyncEngine --build-disc <projectDir>" << std::endl;
                return 1;
            }
            MipsyncEngine::ProjectInfo info;
            std::string err;
            if (!MipsyncEngine::Project::LoadFromDir(args.projectPath, info, err)) {
                std::cerr << "Project load failed: " << err << std::endl;
                return 1;
            }
            const std::string engineRoot = MipsyncEngine::PlayerBuild::GetRunningEngineDirectory();
            MipsyncEngine::Ps1::Ps1BuildRequest req;
            req.projectPath = args.projectPath;
            req.settings = info.player;
            req.engineRoot = engineRoot;
            req.progress = EmitBuildProgress;
            const auto result = MipsyncEngine::Ps1::BuildDiscFolder(req);
            EmitPs1BuildResult(result);
            return result.success ? 0 : 1;
        }

        if (!args.noSplash)
            MipsyncEngine::BootSplash::Play();

        const auto launchMode = args.playerMode
            ? MipsyncEngine::EngineLaunchMode::Player
            : MipsyncEngine::EngineLaunchMode::Editor;
        if (args.playerMode && !args.playerDataDir.empty() &&
            std::filesystem::is_regular_file(MipsyncEngine::PathUtf8::FromString(args.playerDataDir) / "game.mpak")) {
            std::string packageError;
            if (!MipsyncEngine::AssetFiles::MountPlayer(MipsyncEngine::PathUtf8::FromString(args.playerDataDir), packageError))
                throw std::runtime_error(packageError);
        }
        MipsyncEngine::Engine engine(args.projectPath, launchMode, args.playerDataDir);
        engine.Run();
    } catch (const std::exception& e) {
        std::cerr << "Fatal Exception: " << e.what() << std::endl;
        return 1;
    }
    return 0;
}
