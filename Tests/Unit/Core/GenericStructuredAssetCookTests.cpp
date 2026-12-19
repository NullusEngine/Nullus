#include "Tests/Support/ReflectionRuntimeTestFixture.h"
#include "Assets/Asset.h"
#include "Tests/Fixtures/CurveAsset/CurveAsset.h"

#include "Assets/ImportedAssetDB.h"
#include "Assets/ContentSource.h"
#include "Build/BuildDependencyCollector.h"
#include "Engine/Serialize/PathNamePersistentManager.h"
#include "Serialize/BinaryTransfer.h"
#include "Tests/Support/TestServiceLocatorOverrides.h"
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

namespace
{
struct PlayerAssetProject
{
    std::filesystem::path root = MakeCookRoot();
    std::filesystem::path player = root / "Player";
    std::vector<NLS::Editor::EditorAssetRoot> mounts = NLS::Editor::MakeEditorAssetRoots({root});
    std::shared_ptr<NLS::Core::DirectoryContentSource> content;

    ~PlayerAssetProject()
    {
        if (content)
            NLS::Core::ContentSourceTable::Get().Unmount(player, content.get());
        NLS::Editor::AssetDatabase::Close(mounts);
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    }

    void Mount()
    {
        content = std::make_shared<NLS::Core::DirectoryContentSource>(player);
        NLS::Core::ContentSourceTable::Get().Mount(player.generic_string(), content);
    }

    template<typename T>
    void Write(const std::filesystem::path& file, const NLS::Core::AssetMeta& metadata, T& value)
    {
        using namespace NLS;
        const auto* descriptor = Core::AssetTypeRegistry::Get().FindDefinition(meta::GetStaticTypeKey<T>());
        ASSERT_NE(descriptor, nullptr);
        ASSERT_TRUE(descriptor->definition);
        const auto& binding = *descriptor->definition;
        Core::AssetDefinitionWriteOptions options{descriptor->Id(), metadata.id, binding.schemaId, binding.schemaVersion};
        std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
        ASSERT_TRUE(Core::AssetDefinitionSerializer::WriteFile(
            meta::Variant(value, meta::variant_policy::NoCopy{}), file, options, diagnostics));
        ASSERT_TRUE(metadata.Save(Core::GetAssetMetaPath(file)));
    }
};
} // namespace

TEST_F(ReflectionRuntimeTestFixture, DeclaredCodecSurvivesPlayerTransferAndRewritesItsDependency)
{
    using namespace NLS;
    PlayerAssetProject project;
    const auto curvePath = project.root / "Assets/Curve.curveasset";
    const auto bindingPath = project.root / "Assets/Binding.curvebinding";
    const auto curveMeta = Core::AssetMeta::CreateForAsset(curvePath);
    const auto bindingMeta = Core::AssetMeta::CreateForAsset(bindingPath);
    Tests::CurveAsset curve;
    curve.channels = 3u;
    Tests::CurveBindingAsset binding;
    binding.SetName("Player binding");
    binding.curve = {curveMeta.id.ToString(), "structured:main", "Assets/Curve.curveasset"};
    binding.editorNote = "Inspector draft";
    ASSERT_NO_FATAL_FAILURE(project.Write(curvePath, curveMeta, curve));
    ASSERT_NO_FATAL_FAILURE(project.Write(bindingPath, bindingMeta, binding));
    ASSERT_TRUE(Editor::AssetDatabase::Refresh(project.mounts));
    ASSERT_TRUE(Editor::AssetDatabase::ImportAsset("Assets/Curve.curveasset", project.mounts));
    ASSERT_TRUE(Editor::AssetDatabase::ImportAsset("Assets/Binding.curvebinding", project.mounts));
    const auto imported = Editor::AssetDatabase::GetArtifactManifestForAssetPath("Assets/Binding.curvebinding", project.mounts);
    ASSERT_TRUE(imported);
    ASSERT_TRUE(imported->FindPrimaryArtifact());
    EXPECT_EQ(imported->FindPrimaryArtifact()->loaderId, "test.curve-loader");
    EXPECT_EQ(imported->FindPrimaryArtifact()->codecId, "test.curve-binary");

    Cook::CookOptions options;
    options.projectRoot = project.root;
    options.assetsRoot = project.root / "Assets";
    options.artifactDatabasePath = project.root / "Library/ArtifactDB";
    options.target.artifactPlatform = "win64";
    const auto cooked = Cook::AssetCompiler::CookAssets(options, {curvePath, bindingPath});
    ASSERT_TRUE(cooked.Succeeded()) << cooked.FormatSummary();
    Core::ImportedAssetDB catalog;
    ASSERT_TRUE(catalog.Load(options.artifactDatabasePath));
    Engine::RuntimeManifestBuilder builder;
    for (const auto id : {curveMeta.id, bindingMeta.id})
    {
        auto manifest = catalog.BuildManifestForSource(id, options.target.artifactPlatform);
        ASSERT_TRUE(manifest);
        builder.AddArtifactManifest(std::move(*manifest));
    }
    const Engine::RuntimeAssetRef root{bindingMeta.id, "structured:main"};
    auto built = builder.Build({root}, options.target.artifactPlatform);
    ASSERT_FALSE(built.diagnostics.HasErrors());
    ASSERT_EQ(built.manifest.entries.size(), 2u);
    Core::ResourceLifetimeRegistry lifetime;
    Engine::AssetLoadError error;
    {
        Engine::RuntimeAssetDatabase database(built.manifest);
        Engine::AssetLoadService service(database, project.root, &lifetime);
        const auto source = service.Load<Tests::CurveBindingAsset>(root, "development", error);
        ASSERT_TRUE(source) << error.message;
        EXPECT_EQ(source.Get()->curve.guid, curveMeta.id.ToString());
        EXPECT_TRUE(source.Get()->editorNote.empty());
    }

    Build::DependencyCollectionResult collection;
    collection.manifest = std::move(built.manifest);
    for (const auto& entry : collection.manifest.entries)
    {
        Build::CollectedArtifact item;
        item.artifactPath = entry.artifactPath;
        item.hostPath = Build::BuildDependencyCollector::ResolveArtifactHostPath(project.root, entry.artifactPath);
        collection.artifacts.push_back(std::move(item));
    }
    std::string failure;
    ASSERT_TRUE(Build::BuildDependencyCollector::SerializeForPlayer(collection, project.player, failure)) << failure;
    auto installed = Engine::DeserializeRuntimeAssetManifest(Engine::SerializeRuntimeAssetManifest(collection.manifest));
    ASSERT_TRUE(installed);
    ASSERT_EQ(installed->roots.size(), 1u);
    const auto packagedRoot = installed->roots.front();
    ASSERT_TRUE(Editor::AssetDatabase::Close(project.mounts));
    std::filesystem::remove_all(project.root / "Assets");
    std::filesystem::remove_all(project.root / "Library");
    project.Mount();
    Engine::RuntimeAssetDatabase database(std::move(*installed));
    Tests::ScopedServiceOverride<Engine::RuntimeAssetDatabase> active(database);
    Tests::ScopedServiceOverride<Core::ResourceLifetimeRegistry> leases(lifetime);
    const auto* files = database.PlayerFiles();
    ASSERT_NE(files, nullptr);
    const auto file = files->Read(packagedRoot, Core::ArtifactType::Structured, failure);
    ASSERT_TRUE(file) << failure;
    ASSERT_FALSE(file->metadata.types.empty());
    EXPECT_EQ(file->metadata.types.front().codecId, Core::kBinaryTransferCodec);
    EXPECT_EQ(file->metadata.codecId, "test.curve-binary");
    EXPECT_FALSE(files->Load<Tests::CurveAsset>(packagedRoot, "wrong-type", error));
    EXPECT_EQ(error.code, Engine::AssetLoadErrorCode::TypeMismatch);
    const auto resource = files->Load<Tests::CurveBindingAsset>(packagedRoot, "binding", error);
    ASSERT_TRUE(resource) << error.message;
    EXPECT_EQ(resource.Get()->GetName(), "Player binding");
    EXPECT_TRUE(resource.Get()->editorNote.empty());
    EXPECT_TRUE(resource.Get()->curve.guid.empty());
    const auto* owner = database.Resolve(packagedRoot);
    ASSERT_NE(owner, nullptr);
    ASSERT_EQ(owner->dependencies.size(), 1u);
    EXPECT_EQ(resource.Get()->curve.path, owner->dependencies.front().filePath);
    const auto dependent = files->Load<Tests::CurveAsset>(owner->dependencies.front(), "curve", error);
    ASSERT_TRUE(dependent) << error.message;
    EXPECT_EQ(dependent.Get()->channels, 3u);
}
