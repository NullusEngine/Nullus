#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include "Assets/AssetMeta.h"
#include "Assets/SourceAssetDB.h"
#include "Guid.h"

namespace
{
std::filesystem::path MakeAssetTestRoot()
{
    const auto root =
        std::filesystem::temp_directory_path() /
        ("nullus_asset_foundation_" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root);
    return root;
}

NLS::Core::SourceAssetDBRefreshResult RefreshSources(
    const std::filesystem::path& project,
    const std::vector<std::filesystem::path>& roots,
    bool readOnly = false)
{
    NLS::Core::SourceAssetDB db;
    std::string error;
    if (!db.Open(project / "Library" / "SourceAssetDB", &error))
    {
        ADD_FAILURE() << error;
        return {};
    }
    return db.Refresh(roots, readOnly);
}

void WriteTextFile(const std::filesystem::path& path, const std::string& contents)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << contents;
}
}

TEST(AssetFoundationTests, ScanCreatesStableMetaForModelSceneAssets)
{
    const auto root = MakeAssetTestRoot();
    const auto modelPath = root / "Models" / "Hero.gltf";
    WriteTextFile(modelPath, R"({"asset":{"version":"2.0"}})");

    const auto database = RefreshSources(root, {root});
    ASSERT_TRUE(database.ok);
    ASSERT_EQ(database.records.size(), 1u);

    const auto& record = database.records.front().record;
    EXPECT_EQ(record.relativePath.generic_string(), "Models/Hero.gltf");
    EXPECT_EQ(record.assetType, NLS::Core::AssetType::ModelScene);
    EXPECT_EQ(record.importerId, "scene-model");
    EXPECT_TRUE(record.id.IsValid());

    const auto metaPath = NLS::Core::GetAssetMetaPath(modelPath);
    ASSERT_TRUE(std::filesystem::exists(metaPath));

    const auto loadedMeta = NLS::Core::AssetMeta::Load(metaPath);
    ASSERT_TRUE(loadedMeta.has_value());
    EXPECT_EQ(loadedMeta->id, record.id);
    EXPECT_EQ(loadedMeta->importerId, "scene-model");
    EXPECT_EQ(loadedMeta->assetType, NLS::Core::AssetType::ModelScene);

    const auto originalId = record.id;

    const auto secondScan = RefreshSources(root, {root});
    ASSERT_TRUE(secondScan.ok);
    ASSERT_EQ(secondScan.records.size(), 1u);
    EXPECT_EQ(secondScan.records.front().record.id, originalId);

    std::filesystem::remove_all(root);
}

TEST(AssetFoundationTests, ScanDoesNotRewriteSemanticallyCurrentMeta)
{
    const auto root = MakeAssetTestRoot();
    const auto modelPath = root / "Models" / "StableMetaHero.gltf";
    WriteTextFile(modelPath, R"({"asset":{"version":"2.0"}})");

    const auto firstScan = RefreshSources(root, {root});
    ASSERT_TRUE(firstScan.ok);

    const auto metaPath = NLS::Core::GetAssetMetaPath(modelPath);
    ASSERT_TRUE(std::filesystem::exists(metaPath));

    const auto oldWriteTime = std::filesystem::last_write_time(metaPath);
    std::filesystem::last_write_time(metaPath, oldWriteTime - std::chrono::hours(1));
    const auto preservedWriteTime = std::filesystem::last_write_time(metaPath);

    const auto secondScan = RefreshSources(root, {root});
    ASSERT_TRUE(secondScan.ok);
    EXPECT_EQ(std::filesystem::last_write_time(metaPath), preservedWriteTime);
    const auto preservedMeta = NLS::Core::AssetMeta::Load(metaPath);
    ASSERT_TRUE(preservedMeta.has_value());
    EXPECT_EQ(preservedMeta->id, firstScan.records.front().record.id);
    EXPECT_EQ(preservedMeta->importerId, "scene-model");
    EXPECT_EQ(preservedMeta->assetType, NLS::Core::AssetType::ModelScene);

    std::filesystem::remove_all(root);
}

TEST(AssetFoundationTests, ScanRewritesSemanticallyStaleMeta)
{
    const auto root = MakeAssetTestRoot();
    const auto modelPath = root / "Models" / "StaleMetaHero.gltf";
    WriteTextFile(modelPath, R"({"asset":{"version":"2.0"}})");
    WriteTextFile(
        NLS::Core::GetAssetMetaPath(modelPath),
        "GUID=" + NLS::Guid::New().ToString() + "\nIMPORTER_ID=unknown\nASSET_TYPE=unknown\n");

    const auto database = RefreshSources(root, {root});
    ASSERT_TRUE(database.ok);

    const auto meta = NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(modelPath));
    ASSERT_TRUE(meta.has_value());
    EXPECT_EQ(meta->importerId, "scene-model");
    EXPECT_EQ(meta->assetType, NLS::Core::AssetType::ModelScene);

    std::filesystem::remove_all(root);
}

TEST(AssetFoundationTests, ScanUsesSourceExtensionAsAuthoritativeWhenMetaHasDifferentType)
{
    const auto root = MakeAssetTestRoot();
    const auto shaderPath = root / "Shaders" / "RenamedFromMaterial.shader";
    const auto stableGuid = NLS::Guid::New();
    WriteTextFile(shaderPath, R"(Shader "Tests/Renamed" { SubShader { Pass { HLSLPROGRAM ENDHLSL } } })");
    WriteTextFile(
        NLS::Core::GetAssetMetaPath(shaderPath),
        "GUID=" + stableGuid.ToString() + "\nIMPORTER_ID=material\nASSET_TYPE=material\n");

    const auto database = RefreshSources(root, {root});
    ASSERT_TRUE(database.ok);
    ASSERT_EQ(database.records.size(), 1u);

    const auto& record = database.records.front().record;
    EXPECT_EQ(record.id, NLS::Core::AssetId(stableGuid));
    EXPECT_EQ(record.assetType, NLS::Core::AssetType::Shader);
    EXPECT_EQ(record.importerId, "shader");

    const auto meta = NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(shaderPath));
    ASSERT_TRUE(meta.has_value());
    EXPECT_EQ(meta->id, NLS::Core::AssetId(stableGuid));
    EXPECT_EQ(meta->assetType, NLS::Core::AssetType::Shader);
    EXPECT_EQ(meta->importerId, "shader");

    std::filesystem::remove_all(root);
}

TEST(AssetFoundationTests, ScanPreservesExistingMetaSettingsWhenAddingIdentity)
{
    const auto root = MakeAssetTestRoot();
    const auto texturePath = root / "Textures" / "Albedo.png";
    WriteTextFile(texturePath, "png bytes");
    WriteTextFile(NLS::Core::GetAssetMetaPath(texturePath), "MIN_FILTER=9729\nENABLE_MIPMAPPING=true\n");

    const auto database = RefreshSources(root, {root});
    ASSERT_TRUE(database.ok);
    ASSERT_EQ(database.records.size(), 1u);

    const auto loadedMeta = NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(texturePath));
    ASSERT_TRUE(loadedMeta.has_value());
    EXPECT_TRUE(loadedMeta->id.IsValid());
    EXPECT_EQ(loadedMeta->importerId, "texture");
    EXPECT_EQ(loadedMeta->assetType, NLS::Core::AssetType::Texture);
    EXPECT_EQ(loadedMeta->settings.at("MIN_FILTER"), "9729");
    EXPECT_EQ(loadedMeta->settings.at("ENABLE_MIPMAPPING"), "true");

    std::filesystem::remove_all(root);
}

TEST(AssetFoundationTests, ScanClassifiesPrefabAssets)
{
    const auto root = MakeAssetTestRoot();
    const auto prefabPath = root / "Prefabs" / "Lamp.prefab";
    WriteTextFile(prefabPath, R"({"format":"Nullus.ObjectGraph.Prefab","version":1})");

    const auto database = RefreshSources(root, {root});
    ASSERT_TRUE(database.ok);
    ASSERT_EQ(database.records.size(), 1u);

    const auto& record = database.records.front().record;
    EXPECT_EQ(record.relativePath.generic_string(), "Prefabs/Lamp.prefab");
    EXPECT_EQ(record.assetType, NLS::Core::AssetType::Prefab);
    EXPECT_EQ(record.importerId, "prefab");

    const auto loadedMeta = NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(prefabPath));
    ASSERT_TRUE(loadedMeta.has_value());
    EXPECT_EQ(loadedMeta->assetType, NLS::Core::AssetType::Prefab);
    EXPECT_EQ(loadedMeta->importerId, "prefab");

    std::filesystem::remove_all(root);
}

TEST(AssetFoundationTests, InferAssetTypesMatchAssetBrowserProjectExtensions)
{
    using NLS::Core::AssetType;

    struct Case
    {
        const char* path;
        AssetType expectedType;
        const char* expectedImporter;
    };

    const Case cases[] {
        {"Models/Hero.fbx", AssetType::ModelScene, "scene-model"},
        {"Models/Hero.gltf", AssetType::ModelScene, "scene-model"},
        {"Models/Hero.glb", AssetType::ModelScene, "scene-model"},
        {"Textures/Hero.png", AssetType::Texture, "texture"},
        {"Textures/Hero.bmp", AssetType::Texture, "texture"},
        {"Textures/Hero.dds", AssetType::Texture, "texture"},
        {"Shaders/Hero.shader", AssetType::Shader, "shader"},
        {"Materials/Hero.mat", AssetType::Material, "material"},
        {"Scenes/Hero.scene", AssetType::Scene, "scene"},
        {"Scenes/Hero.objectgraph.json", AssetType::Scene, "scene"},
        {"Scripts/Hero.lua", AssetType::Script, "script"},
        {"Scripts/Hero.cs", AssetType::Script, "script"},
        {"Scripts/Hero.py", AssetType::Script, "script"},
        {"Prefabs/Hero.prefab", AssetType::Prefab, "prefab"}
    };

    for (const auto& testCase : cases)
    {
        const auto assetPath = std::filesystem::path(testCase.path);
        const auto inferredType = NLS::Core::InferAssetType(assetPath);
        EXPECT_EQ(inferredType, testCase.expectedType) << testCase.path;
        EXPECT_EQ(NLS::Core::InferImporterId(inferredType), testCase.expectedImporter) << testCase.path;
        EXPECT_EQ(NLS::Core::AssetTypeFromString(NLS::Core::ToString(inferredType)), inferredType)
            << testCase.path;
    }
}

TEST(AssetFoundationTests, ScanWritesMetaForAssetBrowserProjectExtensions)
{
    using NLS::Core::AssetType;

    const auto root = MakeAssetTestRoot();
    const auto shaderPath = root / "Shaders" / "Hero.shader";
    const auto scenePath = root / "Scenes" / "Hero.scene";
    const auto objectGraphScenePath = root / "Scenes" / "Hero.objectgraph.json";
    const auto bmpPath = root / "Textures" / "Hero.bmp";
    const auto scriptPath = root / "Scripts" / "Hero.cs";
    WriteTextFile(shaderPath, "shader");
    WriteTextFile(scenePath, "{}");
    WriteTextFile(objectGraphScenePath, "{}");
    WriteTextFile(bmpPath, "bmp");
    WriteTextFile(scriptPath, "script");

    const auto database = RefreshSources(root, {root});
    ASSERT_TRUE(database.ok);
    ASSERT_EQ(database.records.size(), 5u);

    const auto assertMeta = [](const std::filesystem::path& path, const AssetType type, const char* importerId)
    {
        const auto meta = NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(path));
        ASSERT_TRUE(meta.has_value()) << path;
        EXPECT_TRUE(meta->id.IsValid()) << path;
        EXPECT_EQ(meta->assetType, type) << path;
        EXPECT_EQ(meta->importerId, importerId) << path;
    };

    assertMeta(shaderPath, AssetType::Shader, "shader");
    assertMeta(scenePath, AssetType::Scene, "scene");
    assertMeta(objectGraphScenePath, AssetType::Scene, "scene");
    assertMeta(bmpPath, AssetType::Texture, "texture");
    assertMeta(scriptPath, AssetType::Script, "script");

    std::filesystem::remove_all(root);
}

TEST(AssetFoundationTests, ScanRootsPathOverloadDoesNotRepairSameAssetThroughDuplicateRoots)
{
    const auto root = MakeAssetTestRoot();
    const auto modelPath = root / "Models" / "Hero.fbx";
    WriteTextFile(modelPath, "hero");

    const auto stableGuid = NLS::Guid::New();
    WriteTextFile(
        NLS::Core::GetAssetMetaPath(modelPath),
        "GUID=" + stableGuid.ToString() + "\nIMPORTER_ID=scene-model\nASSET_TYPE=model-scene\n");

    std::vector<std::filesystem::path> roots{ root, root };
    const auto database = RefreshSources(root, roots);
    ASSERT_TRUE(database.ok);

    EXPECT_EQ(database.records.size(), 1u);
    EXPECT_TRUE(database.diagnostics.empty());

    const auto meta = NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(modelPath));
    ASSERT_TRUE(meta.has_value());
    EXPECT_EQ(meta->id, NLS::Core::AssetId(stableGuid));

    std::filesystem::remove_all(root);
}

TEST(AssetFoundationTests, ScanRootsPathOverloadUsesMountedRootContextForOverlappingRoots)
{
    const auto root = MakeAssetTestRoot();
    const auto modelRoot = root / "Models";
    const auto modelPath = modelRoot / "Hero.fbx";
    WriteTextFile(modelPath, "hero");

    const auto stableGuid = NLS::Guid::New();
    WriteTextFile(
        NLS::Core::GetAssetMetaPath(modelPath),
        "GUID=" + stableGuid.ToString() + "\nIMPORTER_ID=scene-model\nASSET_TYPE=model-scene\n");

    std::vector<std::filesystem::path> roots{ root, modelRoot };
    const auto database = RefreshSources(root, roots);
    ASSERT_TRUE(database.ok);

    EXPECT_EQ(database.records.size(), 1u);
    EXPECT_TRUE(database.diagnostics.empty());
    ASSERT_FALSE(database.records.empty());
    EXPECT_EQ(database.records.front().record.relativePath.generic_string(), "Hero.fbx");

    const auto meta = NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(modelPath));
    ASSERT_TRUE(meta.has_value());
    EXPECT_EQ(meta->id, NLS::Core::AssetId(stableGuid));

    std::filesystem::remove_all(root);
}

TEST(AssetFoundationTests, ScanResolvesRenamedAssetsByGuidWhenMetaMovesWithAsset)
{
    const auto root = MakeAssetTestRoot();
    const auto originalPath = root / "Models" / "Hero.obj";
    WriteTextFile(originalPath, "o Hero\n");

    const auto firstScan = RefreshSources(root, {root});
    ASSERT_TRUE(firstScan.ok);
    ASSERT_EQ(firstScan.records.size(), 1u);
    const auto id = firstScan.records.front().record.id;

    const auto renamedPath = root / "Models" / "RenamedHero.obj";
    std::filesystem::rename(originalPath, renamedPath);
    std::filesystem::rename(
        NLS::Core::GetAssetMetaPath(originalPath),
        NLS::Core::GetAssetMetaPath(renamedPath));

    const auto secondScan = RefreshSources(root, {root});
    ASSERT_TRUE(secondScan.ok);

    const auto* record = secondScan.FindById(id);
    ASSERT_NE(record, nullptr);
    EXPECT_EQ(record->absolutePath.lexically_normal(), renamedPath.lexically_normal());
    EXPECT_EQ(record->relativePath.generic_string(), "Models/RenamedHero.obj");

    std::filesystem::remove_all(root);
}

TEST(AssetFoundationTests, ScanDeletesOrphanedMetaForMissingEditableAsset)
{
    const auto root = MakeAssetTestRoot();
    const auto modelPath = root / "Models" / "DeletedHero.gltf";
    WriteTextFile(modelPath, R"({"asset":{"version":"2.0"}})");

    const auto firstScan = RefreshSources(root, {root});
    ASSERT_TRUE(firstScan.ok);

    const auto metaPath = NLS::Core::GetAssetMetaPath(modelPath);
    ASSERT_TRUE(std::filesystem::exists(metaPath));

    ASSERT_TRUE(std::filesystem::remove(modelPath));
    ASSERT_FALSE(std::filesystem::exists(modelPath));

    const auto secondScan = RefreshSources(root, {root});
    ASSERT_TRUE(secondScan.ok);
    EXPECT_TRUE(secondScan.records.empty());
    EXPECT_FALSE(std::filesystem::exists(metaPath));

    std::filesystem::remove_all(root);
}

TEST(AssetFoundationTests, ScanPreservesOrphanedMetaForMissingReadOnlyAsset)
{
    const auto root = MakeAssetTestRoot();
    const auto modelPath = root / "Models" / "PackageHero.gltf";
    WriteTextFile(modelPath, R"({"asset":{"version":"2.0"}})");

    const auto firstScan = RefreshSources(root, {root});
    ASSERT_TRUE(firstScan.ok);

    const auto metaPath = NLS::Core::GetAssetMetaPath(modelPath);
    ASSERT_TRUE(std::filesystem::exists(metaPath));

    std::filesystem::remove(modelPath);

    const auto secondScan = RefreshSources(root, {root}, true);
    ASSERT_TRUE(secondScan.ok);
    EXPECT_TRUE(secondScan.records.empty());
    EXPECT_TRUE(std::filesystem::exists(metaPath));

    std::filesystem::remove_all(root);
}

TEST(AssetFoundationTests, ScanRepairsDuplicateGuidAliasesForEditableAssets)
{
    const auto root = MakeAssetTestRoot();
    const auto firstPath = root / "Models" / "First.fbx";
    const auto secondPath = root / "Models" / "Second.fbx";
    WriteTextFile(firstPath, "first");
    WriteTextFile(secondPath, "second");

    const auto duplicatedGuid = NLS::Guid::New();
    WriteTextFile(
        NLS::Core::GetAssetMetaPath(firstPath),
        "GUID=" + duplicatedGuid.ToString() + "\nIMPORTER_ID=scene-model\nASSET_TYPE=model-scene\n");
    WriteTextFile(
        NLS::Core::GetAssetMetaPath(secondPath),
        "GUID=" + duplicatedGuid.ToString() + "\nIMPORTER_ID=scene-model\nASSET_TYPE=model-scene\n");

    const auto database = RefreshSources(root, {root});
    ASSERT_TRUE(database.ok);

    EXPECT_EQ(database.records.size(), 2u);
    ASSERT_EQ(database.diagnostics.size(), 1u);
    EXPECT_EQ(database.diagnostics.front().severity, NLS::Core::AssetDiagnosticSeverity::Warning);
    EXPECT_EQ(database.diagnostics.front().code, "duplicate-asset-guid-repaired");
    EXPECT_NE(database.FindById(NLS::Core::AssetId(duplicatedGuid)), nullptr);

    const auto firstMeta = NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(firstPath));
    const auto secondMeta = NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(secondPath));
    ASSERT_TRUE(firstMeta.has_value());
    ASSERT_TRUE(secondMeta.has_value());
    EXPECT_TRUE(firstMeta->id.IsValid());
    EXPECT_TRUE(secondMeta->id.IsValid());
    EXPECT_NE(firstMeta->id, secondMeta->id);
    EXPECT_TRUE(
        firstMeta->id == NLS::Core::AssetId(duplicatedGuid) ||
        secondMeta->id == NLS::Core::AssetId(duplicatedGuid));
    EXPECT_NE(database.FindById(firstMeta->id), nullptr);
    EXPECT_NE(database.FindById(secondMeta->id), nullptr);

    std::filesystem::remove_all(root);
}

TEST(AssetFoundationTests, ScanReportsDuplicateGuidAliasesInReadOnlyRootsWithoutRepairing)
{
    const auto root = MakeAssetTestRoot();
    const auto firstPath = root / "Models" / "First.fbx";
    const auto secondPath = root / "Models" / "Second.fbx";
    WriteTextFile(firstPath, "first");
    WriteTextFile(secondPath, "second");

    const auto duplicatedGuid = NLS::Guid::New();
    WriteTextFile(
        NLS::Core::GetAssetMetaPath(firstPath),
        "GUID=" + duplicatedGuid.ToString() + "\nIMPORTER_ID=scene-model\nASSET_TYPE=model-scene\n");
    WriteTextFile(
        NLS::Core::GetAssetMetaPath(secondPath),
        "GUID=" + duplicatedGuid.ToString() + "\nIMPORTER_ID=scene-model\nASSET_TYPE=model-scene\n");

    const auto database = RefreshSources(root, {root}, true);
    ASSERT_TRUE(database.ok);

    EXPECT_EQ(database.records.size(), 1u);
    ASSERT_EQ(database.diagnostics.size(), 1u);
    EXPECT_EQ(database.diagnostics.front().severity, NLS::Core::AssetDiagnosticSeverity::Error);
    EXPECT_EQ(database.diagnostics.front().code, "duplicate-asset-guid");

    const auto secondMeta = NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(secondPath));
    ASSERT_TRUE(secondMeta.has_value());
    EXPECT_EQ(secondMeta->id, NLS::Core::AssetId(duplicatedGuid));

    std::filesystem::remove_all(root);
}

TEST(AssetFoundationTests, ScanSkipsFileSymlinkEscapesWhenSupported)
{
    const auto root = MakeAssetTestRoot();
    const auto outside =
        std::filesystem::temp_directory_path() /
        ("nullus_asset_foundation_outside_" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root / "Assets");
    std::filesystem::create_directories(outside);
    WriteTextFile(outside / "Outside.mat", "outside");

    std::error_code error;
    std::filesystem::create_symlink(outside / "Outside.mat", root / "Assets" / "OutsideLink.mat", error);
    if (error)
    {
        std::filesystem::remove_all(root);
        std::filesystem::remove_all(outside);
        GTEST_SKIP() << "File symlink creation is not available in this environment.";
    }

    const auto database = RefreshSources(root, {root});
    EXPECT_TRUE(database.ok);
    EXPECT_TRUE(database.records.empty());
    ASSERT_FALSE(database.diagnostics.empty());
    EXPECT_EQ(database.diagnostics.front().code, "asset-scan-entry-outside-root");
    EXPECT_FALSE(std::filesystem::exists(root / "Assets" / "OutsideLink.mat.meta"));

    std::filesystem::remove_all(root);
    std::filesystem::remove_all(outside);
}

TEST(AssetFoundationTests, ScanRejectsFilesystemRoot)
{
    const auto root = MakeAssetTestRoot();

    const auto database = RefreshSources(root, {root.root_path()});
    EXPECT_FALSE(database.ok);
    EXPECT_TRUE(database.records.empty());
    ASSERT_FALSE(database.diagnostics.empty());
    EXPECT_EQ(database.diagnostics.front().code, "asset-root-invalid");

    std::filesystem::remove_all(root);
}
