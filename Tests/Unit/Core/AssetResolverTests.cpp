#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "Assets/ImportedAssetDB.h"
#include "Assets/ArtifactManifest.h"
#include "Assets/AssetMeta.h"
#include "Assets/AssetResolver.h"
#include "Assets/ImporterRegistry.h"
#include "Assets/EditorAssetResolver.h"
#include "Assets/SourceAssetDB.h"
#include "Guid.h"

namespace
{

std::filesystem::path MakeTestRoot(const char* tag)
{
    const auto root =
        std::filesystem::temp_directory_path() / ("nullus_asset_resolver_" + std::string(tag) + "_" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root / "Assets");
    return root;
}

void WriteTextFile(const std::filesystem::path& path, const std::string& contents)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << contents;
}

void BumpMtime(const std::filesystem::path& path)
{
    const auto now = std::filesystem::last_write_time(path);
    std::filesystem::last_write_time(path, now + std::chrono::seconds(2));
}

std::string MakeContentHash(const std::string& seed)
{
    NLS::Core::Sha256Hasher hasher;
    hasher.Update(reinterpret_cast<const uint8_t*>(seed.data()), seed.size());
    return NLS::Core::ToHexString(hasher.Finalize());
}

struct Fixture
{
    std::filesystem::path root;
    NLS::Core::SourceAssetDB sourceDb;
    NLS::Core::ImportedAssetDB artifactDb;
    NLS::Core::AssetId guidA;
    NLS::Core::AssetId guidB;
    std::string hashA;
    std::string metaHashA;
    std::string hashB;
    std::string metaHashB;

    explicit Fixture(const char* tag)
        : root(MakeTestRoot(tag))
    {
        WriteTextFile(root / "Assets" / "a.txt", "alpha");
        WriteTextFile(root / "Assets" / "b.txt", "beta");
        std::string error;
        const bool opened = sourceDb.Open(root / "Library" / "SourceAssetDB", &error);
        if (!opened)
            return;
        const std::vector<std::filesystem::path> roots { root / "Assets" };
        if (!sourceDb.Refresh(roots).ok)
            return;
        auto txn = sourceDb.Read();
        guidA = *txn.GetGUID(root / "Assets" / "a.txt");
        guidB = *txn.GetGUID(root / "Assets" / "b.txt");
        hashA = *txn.GetAssetHash(root / "Assets" / "a.txt");
        metaHashA = *txn.GetMetaFileHash(root / "Assets" / "a.txt");
        hashB = *txn.GetAssetHash(root / "Assets" / "b.txt");
        metaHashB = *txn.GetMetaFileHash(root / "Assets" / "b.txt");
    }

    ~Fixture()
    {
        sourceDb.Close();
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }

    NLS::Core::ArtifactManifest MakeManifest(
        const NLS::Core::AssetId& guid, const std::string& relative, const std::string& assetHash,
        const std::string& metaHash, const std::string& contentSeed,
        std::vector<NLS::Core::AssetDependencyRecord> extraDeps = {}) const
    {
        const auto hex = MakeContentHash(contentSeed);
        NLS::Core::ArtifactManifest manifest;
        manifest.sourceAssetId = guid;
        manifest.importerId = "test-importer";
        manifest.importerVersion = 3;
        manifest.targetPlatform = "editor";
        manifest.primarySubAssetKey = "main";
        manifest.sourcePath = "Assets/" + relative;
        manifest.dependencies = {
            { NLS::Core::AssetDependencyKind::SourceFileHash, relative, assetHash },
            { NLS::Core::AssetDependencyKind::SourceFileHash, relative + ".meta", metaHash },
            { NLS::Core::AssetDependencyKind::BuildTarget, "editor", "" },
            { NLS::Core::AssetDependencyKind::ImporterVersion, "test-importer", "3" },
            { NLS::Core::AssetDependencyKind::PostprocessorVersion, "nullus-cook", "7" },
        };
        manifest.dependencies.insert(manifest.dependencies.end(), extraDeps.begin(), extraDeps.end());
        NLS::Core::ImportedArtifact artifact;
        artifact.sourceAssetId = guid;
        artifact.subAssetKey = "main";
        artifact.artifactType = NLS::Core::ArtifactType::Texture;
        artifact.loaderId = "texture";
        artifact.targetPlatform = "editor";
        artifact.artifactPath = "Library/Artifacts/" + hex.substr(0, 2) + "/" + hex;
        artifact.contentHash = "sha256:" + hex;
        artifact.codecId = "texture";
        artifact.dependencies = std::vector<NLS::Core::AssetDependencyRecord> {};
        manifest.subAssets.push_back(artifact);
        return manifest;
    }

    NLS::Core::AssetStateContext MakeContext() const
    {
        NLS::Core::AssetStateContext context;
        context.sourceDatabase = &sourceDb;
        context.artifactDatabase = &artifactDb;
        context.buildTarget = "editor";
        context.dependsOnBuildTarget = true;
        context.expectedImporterVersion = 3;
        context.expectedPostprocessorVersions = { { "nullus-cook", "7" } };
        return context;
    }

    void StoreA(std::vector<NLS::Core::AssetDependencyRecord> extraDeps = {})
    {
        artifactDb.UpsertManifest(
            MakeManifest(guidA, "a.txt", hashA, metaHashA, "content-a1", std::move(extraDeps)),
            "Assets/a.txt", NLS::Core::ArtifactRecordStatus::UpToDate);
    }

    void StoreB(const std::string& contentSeed, std::vector<NLS::Core::AssetDependencyRecord> extraDeps = {})
    {
        artifactDb.UpsertManifest(
            MakeManifest(guidB, "b.txt", hashB, metaHashB, contentSeed, std::move(extraDeps)),
            "Assets/b.txt", NLS::Core::ArtifactRecordStatus::UpToDate);
    }
};

}

TEST(AssetResolverTests, ImporterHintsFallBackToSourcesThenMergeWithDirectArtifactDeclarations)
{
    using namespace NLS::Core;
    Fixture fixture("hints");
    ASSERT_TRUE(fixture.guidB.IsValid());
    CookOptions options;
    options.projectRoot = fixture.root;
    options.artifactDatabasePath = fixture.root / "Library" / "ArtifactDB";
    options.target.artifactPlatform = "editor";
    AssetMeta owner;
    owner.id = fixture.guidA;
    AssetReference target;
    target.guid = fixture.guidB.ToString();
    target.path = "Assets/b.txt";
    target.subAssetKey = "main";
    RegisteredImporter importer;
    importer.getHashOfImportedAssetDependencyHints = [&](const auto&, const auto&)
    { return std::vector<AssetReference>{target, target}; };
    std::string error;
    std::vector<AssetDependencyRecord> dependencies;
    const auto merge = [&]
    { return importer.MergeDependencyHints(options, fixture.artifactDb, fixture.root / "Assets/a.txt", owner, dependencies, error); };
    ASSERT_TRUE(merge()) << error;
    const auto count = [&](AssetDependencyKind kind)
    { return std::count_if(dependencies.begin(), dependencies.end(), [kind](const auto& item)
                           { return item.kind == kind; }); };
    EXPECT_EQ(count(AssetDependencyKind::SourceFileHash), 1);
    EXPECT_EQ(count(AssetDependencyKind::PathToGuidMapping), 1);
    EXPECT_EQ(count(AssetDependencyKind::ImportedArtifact), 0);
    const auto sourceInputs = dependencies;
    WriteTextFile(fixture.root / "Assets/b.txt", "updated");
    dependencies.clear();
    ASSERT_TRUE(merge()) << error;
    EXPECT_NE(dependencies, sourceInputs);
    const auto sourceKey = dependencies.back().hashOrVersion;

    fixture.StoreB("b");
    dependencies.clear();
    AddAssetReferenceDependency(dependencies, fixture.guidB, "main");
    ASSERT_TRUE(merge()) << error;
    EXPECT_EQ(count(AssetDependencyKind::SourceFileHash), 0);
    EXPECT_EQ(count(AssetDependencyKind::ImportedArtifact), 1);
    EXPECT_EQ(count(AssetDependencyKind::ArtifactBuildInput), 1);
    EXPECT_EQ(count(AssetDependencyKind::PostprocessorVersion), 1);
    EXPECT_NE(dependencies.back().hashOrVersion, sourceKey);
    const auto previous = dependencies;
    target.guid = "bad-id";
    EXPECT_FALSE(merge());
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(dependencies, previous);
}

TEST(AssetResolverTests, UpToDateWhenAllInputsMatch)
{
    Fixture fixture("uptodate");
    ASSERT_TRUE(fixture.guidA.IsValid());
    fixture.StoreA();

    const NLS::Core::ImporterAssetResolver resolver;
    const auto state = resolver.CalculateAssetState(fixture.guidA, fixture.MakeContext());
    EXPECT_EQ(state.kind, NLS::Core::AssetStateKind::UpToDate);
    EXPECT_FALSE(state.targetHash.empty());
    EXPECT_EQ(state.matchedPlatform, "editor");

    const auto again = resolver.CalculateAssetState(fixture.guidA, fixture.MakeContext());
    EXPECT_EQ(again.targetHash, state.targetHash);
}

TEST(AssetResolverTests, NoMatchAfterContentChange)
{
    Fixture fixture("change");
    fixture.StoreA();
    const NLS::Core::ImporterAssetResolver resolver;
    ASSERT_EQ(resolver.CalculateAssetState(fixture.guidA, fixture.MakeContext()).kind,
        NLS::Core::AssetStateKind::UpToDate);

    WriteTextFile(fixture.root / "Assets" / "a.txt", "alpha-changed");
    BumpMtime(fixture.root / "Assets" / "a.txt");
    const std::vector<std::filesystem::path> roots { fixture.root / "Assets" };
    ASSERT_TRUE(fixture.sourceDb.Refresh(roots).ok);

    EXPECT_EQ(resolver.CalculateAssetState(fixture.guidA, fixture.MakeContext()).kind,
        NLS::Core::AssetStateKind::NoMatch);
}

TEST(AssetResolverTests, NoMatchAfterImporterVersionBump)
{
    Fixture fixture("impver");
    fixture.StoreA();

    auto context = fixture.MakeContext();
    context.expectedImporterVersion = 4;
    const NLS::Core::ImporterAssetResolver resolver;
    EXPECT_EQ(resolver.CalculateAssetState(fixture.guidA, context).kind, NLS::Core::AssetStateKind::NoMatch);
}

TEST(AssetResolverTests, PlatformIgnoredWhenNotDependent)
{
    Fixture fixture("platform");
    fixture.StoreA();
    const NLS::Core::ImporterAssetResolver resolver;

    auto dependent = fixture.MakeContext();
    dependent.buildTarget = "win64";
    dependent.dependsOnBuildTarget = true;
    EXPECT_EQ(resolver.CalculateAssetState(fixture.guidA, dependent).kind, NLS::Core::AssetStateKind::NoMatch);

    auto independent = fixture.MakeContext();
    independent.buildTarget = "win64";
    independent.dependsOnBuildTarget = false;
    EXPECT_EQ(resolver.CalculateAssetState(fixture.guidA, independent).kind, NLS::Core::AssetStateKind::UpToDate);
}

TEST(AssetResolverTests, CircularImportedDependencyIsDetected)
{
    Fixture fixture("circular");
    fixture.StoreA({ { NLS::Core::AssetDependencyKind::ImportedArtifact, fixture.guidB.ToString(), "main" } });
    fixture.StoreB("content-b1", { { NLS::Core::AssetDependencyKind::ImportedArtifact, fixture.guidA.ToString(), "main" } });

    const NLS::Core::ImporterAssetResolver resolver;
    EXPECT_EQ(resolver.CalculateAssetState(fixture.guidA, fixture.MakeContext()).kind,
        NLS::Core::AssetStateKind::Circular);
}

TEST(AssetResolverTests, UnknownGuidIsInvalid)
{
    Fixture fixture("invalid");
    const NLS::Core::ImporterAssetResolver resolver;
    const auto unknown = NLS::Core::AssetId(NLS::Guid::NewDeterministic("no-such-asset"));
    EXPECT_EQ(resolver.CalculateAssetState(unknown, fixture.MakeContext()).kind, NLS::Core::AssetStateKind::Invalid);
}

TEST(AssetResolverTests, ImportedBuildInputContentChangeInvalidatesDependent)
{
    Fixture fixture("buildinput");
    const auto contentB1 = "sha256:" + MakeContentHash("content-b1");
    fixture.StoreB("content-b1");
    fixture.StoreA({ { NLS::Core::AssetDependencyKind::ArtifactBuildInput,
                         fixture.guidB.ToString() + "#main", contentB1 } });

    const NLS::Core::ImporterAssetResolver resolver;
    ASSERT_EQ(resolver.CalculateAssetState(fixture.guidA, fixture.MakeContext()).kind,
        NLS::Core::AssetStateKind::UpToDate);

    fixture.StoreB("content-b2");
    EXPECT_EQ(resolver.CalculateAssetState(fixture.guidB, fixture.MakeContext()).kind,
        NLS::Core::AssetStateKind::UpToDate);
    EXPECT_EQ(resolver.CalculateAssetState(fixture.guidA, fixture.MakeContext()).kind,
        NLS::Core::AssetStateKind::NoMatch);
}

TEST(AssetResolverTests, ImporterDoesNotImportAndComputesKeysForCurrentInputs)
{
    using namespace NLS::Core;
    Fixture fixture("importer");
    fixture.StoreA();
    ImporterAssetResolver resolver;
    auto context = fixture.MakeContext();
    context.assetName = "Assets/a.txt";
    context.expectedImporterId = "test-importer";
    size_t calls = 0;
    context.importIfNeeded = [&](const AssetId&)
    {
        ++calls;
        return true;
    };
    const auto original = resolver.ResolveAsset(fixture.guidA, context);
    ASSERT_EQ(original.kind, AssetStateKind::UpToDate);
    const auto check = [&](const AssetStateContext& changed)
    {
        const auto state = resolver.ResolveAsset(fixture.guidA, changed);
        EXPECT_EQ(state.kind, AssetStateKind::NoMatch);
        EXPECT_NE(state.targetHash, original.targetHash);
    };
    auto changed = context;
    changed.assetName = "Assets/renamed.txt";
    check(changed);
    changed = context;
    changed.expectedImporterId = "another-importer";
    check(changed);
    changed = context;
    changed.expectedImporterVersion = 4u;
    check(changed);
    changed = context;
    changed.expectedPostprocessorVersions["nullus-cook"] = "8";
    check(changed);
    changed = context;
    changed.buildTarget = "win64";
    check(changed);
    EXPECT_EQ(calls, 0u);
}

TEST(AssetResolverTests, RootImporterAndPathDoNotLeakIntoImportedDependencies)
{
    using namespace NLS::Core;
    Fixture fixture("nested");
    fixture.StoreA({{AssetDependencyKind::ImportedArtifact, fixture.guidB.ToString(), "main"}});
    auto child = fixture.MakeManifest(fixture.guidB, "b.txt", fixture.hashB, fixture.metaHashB, "child", {});
    child.importerId = "other";
    child.importerVersion = 5;
    for (auto& dependency : child.dependencies)
    {
        if (dependency.kind == AssetDependencyKind::ImporterVersion)
            dependency.hashOrVersion = "5";
        if (dependency.kind == AssetDependencyKind::PostprocessorVersion)
            dependency.hashOrVersion = "12";
    }
    fixture.artifactDb.UpsertManifest(child, child.sourcePath, ArtifactRecordStatus::UpToDate);
    auto context = fixture.MakeContext();
    context.assetName = "Assets/a.txt";
    context.expectedImporterId = "test-importer";
    const ImporterAssetResolver resolver;
    EXPECT_EQ(resolver.ResolveAsset(fixture.guidA, context).kind, AssetStateKind::UpToDate);
}

TEST(AssetResolverTests, ChecksNestedImporterInputsAndRejectsStaleRows)
{
    using namespace NLS::Core;
    Fixture fixture("recursive-inputs");
    fixture.StoreA({{AssetDependencyKind::ImportedArtifact, fixture.guidB.ToString(), "main"}});
    fixture.StoreB("child");
    auto context = fixture.MakeContext();
    context.configureSource = [&](const SourceAssetRecord& source, AssetStateContext& inputs)
    {
        EXPECT_EQ(source.id, fixture.guidB);
        inputs.expectedImporterVersion = 4u;
        inputs.assetName = "Assets/b.txt";
    };
    const ImporterAssetResolver resolver;
    EXPECT_EQ(resolver.ResolveAsset(fixture.guidA, context).kind, AssetStateKind::NoMatch);
    context.configureSource = {};
    EXPECT_EQ(resolver.ResolveAsset(fixture.guidA, context).kind, AssetStateKind::UpToDate);
    fixture.artifactDb.MarkStatus(fixture.guidB, ArtifactRecordStatus::Unknown);
    EXPECT_EQ(resolver.ResolveAsset(fixture.guidA, context).kind, AssetStateKind::NoMatch);
}

TEST(AssetResolverTests, MapsMountedSourceAndMetadataPathsToTheSameCatalogRow)
{
    using namespace NLS::Core;
    Fixture fixture("mounted");
    auto manifest = fixture.MakeManifest(fixture.guidA, "a.txt", fixture.hashA, fixture.metaHashA, "mounted");
    manifest.dependencies.front().value = "Packages/Data/a.txt";
    manifest.dependencies[1].value = "Packages/Data/a.txt.meta";
    manifest.dependencies.push_back({AssetDependencyKind::PathToGuidMapping, "Packages/Data/b.txt", fixture.guidB.ToString()});
    fixture.artifactDb.UpsertManifest(manifest, "Packages/Data/a.txt", ArtifactRecordStatus::UpToDate);
    const auto rows = fixture.sourceDb.Read().GetAllRecords();
    auto context = fixture.MakeContext();
    context.assetName = "Packages/Data/a.txt";
    context.resolvePath = [&](std::string_view path) -> const SourceAssetRecord*
    {
        for (const auto& entry : rows)
        {
            if ("Packages/Data/" + entry.record.relativePath.generic_string() == path)
                return &entry.record;
        }
        return nullptr;
    };
    const ImporterAssetResolver resolver;
    EXPECT_EQ(resolver.ResolveAsset(fixture.guidA, context).kind, AssetStateKind::UpToDate);
    context.resolvePath = {};
    EXPECT_EQ(resolver.ResolveAsset(fixture.guidA, context).kind, AssetStateKind::NoMatch);
}

TEST(AssetResolverTests, EditorResolverImportsOnDemandUntilUpToDate)
{
    Fixture fixture("editorresolve");
    const NLS::Editor::EditorAssetResolver resolver;

    auto context = fixture.MakeContext();
    EXPECT_EQ(resolver.ResolveAsset(fixture.guidA, context).kind, NLS::Core::AssetStateKind::NoMatch);

    int importCalls = 0;
    context.importIfNeeded = [&](const NLS::Core::AssetId& guid) {
        ++importCalls;
        if (guid == fixture.guidA)
            fixture.StoreA();
        return true;
    };
    EXPECT_EQ(resolver.ResolveAsset(fixture.guidA, context).kind, NLS::Core::AssetStateKind::UpToDate);
    EXPECT_EQ(importCalls, 1);

    // Already current: no further import attempt.
    EXPECT_EQ(resolver.ResolveAsset(fixture.guidA, context).kind, NLS::Core::AssetStateKind::UpToDate);
    EXPECT_EQ(importCalls, 1);
}
