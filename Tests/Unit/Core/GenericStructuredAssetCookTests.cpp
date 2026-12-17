#include "Tests/Support/ReflectionRuntimeTestFixture.h"
#include "Assets/Asset.h"
#include "Tests/Fixtures/CurveAsset/CurveAsset.h"

#include "Assets/ImportedAssetDB.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetMeta.h"
#include "Assets/AssetTypeRegistry.h"
#include "Assets/SourceAssetDB.h"
#include "CookTypes.h"
#include "Engine/Assets/AssetLoadService.h"
#include "Engine/Assets/RuntimeAssetDatabase.h"
#include "Engine/Assets/RuntimeManifestSerialization.h"
#include "Guid.h"
#include "Serialize/AssetDefinitionSerializer.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string_view>
#include <vector>

namespace
{
std::filesystem::path MakeCookRoot()
{
    const auto root =
        std::filesystem::temp_directory_path() /
        ("NullusGenericStructuredCook-" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root / "Assets");
    return root;
}

void WriteBytes(const std::filesystem::path& path, const std::vector<uint8_t>& bytes)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(
        reinterpret_cast<const char*>(bytes.data()),
        static_cast<std::streamsize>(bytes.size()));
}
}

TEST_F(ReflectionRuntimeTestFixture, CustomReflectedAssetCooksAndLoadsWithoutCoreEnum)
{
    const auto root = MakeCookRoot();
    const auto cleanup = [&]()
    {
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    };

    constexpr std::string_view assetTypeText = "test.cook:curve";
    const auto assetTypeId = NLS::Core::MakeAssetTypeId(assetTypeText);

    ASSERT_TRUE(NLS::Cook::AssetCompiler::IsSupportedAssetType(
        NLS::Core::AssetTypeIdFor(NLS::Core::AssetType::Scene)));
    EXPECT_TRUE(NLS::Cook::AssetCompiler::IsSupportedAssetType(assetTypeId));

    const auto sourcePath = root / "Assets" / "Curve.curveasset";
    const auto metaPath = NLS::Core::GetAssetMetaPath(sourcePath);
    const auto meta = NLS::Core::AssetMeta::CreateForAsset(sourcePath);
    const auto assetId = meta.id;

    NLS::Tests::CurveAsset source;
    source.channels = 4u;
    source.SetName("Cooked Curve");
    NLS::Core::AssetDefinitionWriteOptions definitionOptions {
        assetTypeId,
        assetId,
        std::string(assetTypeText),
        1u,
        false};
    std::string definitionText;
    std::vector<NLS::Core::AssetDefinitionDiagnostic> definitionDiagnostics;
    ASSERT_TRUE(NLS::Core::AssetDefinitionSerializer::Serialize(
        NLS::meta::Variant(source, NLS::meta::variant_policy::NoCopy {}),
        definitionOptions,
        definitionText,
        definitionDiagnostics));
    WriteBytes(
        sourcePath,
        std::vector<uint8_t>(definitionText.begin(), definitionText.end()));

    ASSERT_TRUE(meta.Save(metaPath));

    NLS::Core::SourceAssetDB sourceDatabase;
    ASSERT_TRUE(sourceDatabase.Open(root / "Library" / "SourceAssetDB"));
    const std::vector<std::filesystem::path> roots{root / "Assets"};
    const auto sources = sourceDatabase.Refresh(roots);
    ASSERT_TRUE(sources.ok);
    ASSERT_EQ(sources.records.size(), 1u);
    EXPECT_EQ(sources.records.front().record.assetTypeId, assetTypeId);
    EXPECT_EQ(sources.records.front().record.assetType, NLS::Core::AssetType::Unknown);

    NLS::Cook::CookOptions options;
    options.projectRoot = root;
    options.assetsRoot = root / "Assets";
    options.artifactDatabasePath = root / "Cook" / "Library" / "ArtifactDB";
    options.artifactRoot = root / "Cook" / "Library" / "Artifacts";
    options.stagingRoot = root / "Library" / "Staging";
    options.target.platform = "windows";
    options.target.architecture = "x64";
    options.target.graphicsBackend = "editor";
    options.target.shaderTarget = "editor";
    options.target.artifactPlatform = "editor";

    const auto editorRoots = NLS::Editor::MakeEditorAssetRoots({root});
    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(editorRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Curve.curveasset", editorRoots));
    const auto editorManifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Curve.curveasset", editorRoots);
    ASSERT_TRUE(editorManifest);
    ASSERT_NE(editorManifest->FindPrimaryArtifact(), nullptr);
    EXPECT_TRUE(NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath("Assets/Curve.curveasset", false, editorRoots));

    const auto summary = NLS::Cook::AssetCompiler::CookAssets(options, {sourcePath});
    ASSERT_TRUE(summary.Succeeded()) << summary.FormatSummary();
    ASSERT_EQ(summary.cooked, 1u);

    NLS::Core::ImportedAssetDB database;
    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    auto manifest = database.BuildManifestForSource(assetId, options.target.artifactPlatform);
    ASSERT_TRUE(manifest.has_value());
    ASSERT_EQ(manifest->subAssets.size(), 1u);
    EXPECT_EQ(manifest->subAssets.front().artifactType, NLS::Core::ArtifactType::Structured);
    EXPECT_EQ(manifest->subAssets.front().loaderId, "structured");
    EXPECT_EQ(manifest->subAssets.front().codecId, "structured");
    EXPECT_EQ(manifest->subAssets.front().contentHash, editorManifest->FindPrimaryArtifact()->contentHash);

    const auto cached = NLS::Cook::AssetCompiler::CookAssets(options, {sourcePath});
    ASSERT_TRUE(cached.Succeeded()) << cached.FormatSummary();
    EXPECT_EQ(cached.skipped, 1u);

    const auto initialHash = manifest->subAssets.front().contentHash;
    source.SetName("Renamed Curve");
    definitionText.clear();
    definitionDiagnostics.clear();
    ASSERT_TRUE(NLS::Core::AssetDefinitionSerializer::Serialize(
        NLS::meta::Variant(source, NLS::meta::variant_policy::NoCopy {}),
        definitionOptions,
        definitionText,
        definitionDiagnostics));
    WriteBytes(
        sourcePath,
        std::vector<uint8_t>(definitionText.begin(), definitionText.end()));

    ASSERT_TRUE(NLS::Editor::AssetDatabase::Refresh(editorRoots));
    ASSERT_TRUE(NLS::Editor::AssetDatabase::ImportAsset("Assets/Curve.curveasset", editorRoots));
    const auto renamedEditorManifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Curve.curveasset", editorRoots);
    ASSERT_TRUE(renamedEditorManifest);
    ASSERT_NE(renamedEditorManifest->FindPrimaryArtifact(), nullptr);

    const auto renamedCook = NLS::Cook::AssetCompiler::CookAssets(options, {sourcePath});
    ASSERT_TRUE(renamedCook.Succeeded()) << renamedCook.FormatSummary();
    EXPECT_EQ(renamedCook.cooked, 1u);

    ASSERT_TRUE(database.Load(options.artifactDatabasePath));
    manifest = database.BuildManifestForSource(assetId, options.target.artifactPlatform);
    ASSERT_TRUE(manifest.has_value());
    ASSERT_EQ(manifest->subAssets.size(), 1u);
    EXPECT_NE(manifest->subAssets.front().contentHash, initialHash);

    NLS::Engine::RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(*manifest);
    const NLS::Engine::RuntimeAssetRef reference {assetId, manifest->primarySubAssetKey};
    const auto runtimeManifest = builder.Build({reference}, options.target.artifactPlatform);
    ASSERT_FALSE(runtimeManifest.diagnostics.HasErrors());
    auto installedManifest = NLS::Engine::DeserializeRuntimeAssetManifest(
        NLS::Engine::SerializeRuntimeAssetManifest(runtimeManifest.manifest));
    ASSERT_TRUE(installedManifest.has_value());
    NLS::Engine::RuntimeAssetDatabase runtimeDatabase(std::move(*installedManifest));
    NLS::Core::ResourceLifetimeRegistry lifetime;
    NLS::Engine::AssetLoadService loadService(runtimeDatabase, root / "Cook", &lifetime);
    NLS::Engine::AssetLoadError loadError;
    const auto handle = loadService.Load<NLS::Tests::CurveAsset>(
        reference,
        "generic-structured-cook-test",
        loadError);
    ASSERT_TRUE(handle) << loadError.message;
    ASSERT_NE(handle.Get(), nullptr);
    EXPECT_EQ(handle.Get()->channels, source.channels);
    EXPECT_EQ(handle.Get()->GetName(), source.GetName());
    EXPECT_EQ(handle.Get()->name, "Renamed Curve");

    cleanup();
}
