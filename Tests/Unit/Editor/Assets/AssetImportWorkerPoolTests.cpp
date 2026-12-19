#include <gtest/gtest.h>

#include "Assets/AssetImportWorkerPool.h"
#include "Assets/ImportedAssetDB.h"
#include "Assets/ArtifactDatabasePatch.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetMeta.h"
#include "Assets/SourceAssetDB.h"
#include "Guid.h"
#include "Tests/Support/ModelTestFixtures.h"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>

namespace
{
using namespace NLS::Editor;
using WorkerStatus = AssetImportWorkerResult::Status;

TEST(AssetImportWorkerPoolTests, RejectsInvalidProtocolHandles)
{
    EXPECT_NE(RunAssetImportWorkerLoop(""), 0);
    EXPECT_NE(RunAssetImportWorkerLoop("invalid"), 0);
    EXPECT_NE(RunAssetImportWorkerLoop("0"), 0);
    EXPECT_NE(RunAssetImportWorkerLoop("42suffix"), 0);
}

TEST(AssetImportWorkerPoolTests, ShutdownRejectsNewRequests)
{
    AssetImportWorkerPool pool;
    pool.Shutdown();
    pool.Shutdown();
    EXPECT_FALSE(pool.Available());
    EXPECT_EQ(pool.Submit({}, {}, nullptr).status, WorkerStatus::Unavailable);
}

TEST(AssetImportWorkerPoolTests, ManifestRowsRetainObjectIdentitiesAndRejectMixedOrTruncatedSources)
{
    using namespace NLS::Core;
    ArtifactManifest source;
    source.sourceAssetId = AssetId::New();
    source.sourcePath = "Assets/Example.gltf";
    source.importerId = "scene-model";
    source.importerVersion = 26;
    source.targetPlatform = "editor";
    source.primarySubAssetKey = "prefab:Example";
    source.dependencies.push_back({AssetDependencyKind::ImporterVersion, "scene-model", "26"});
    source.removedSubAssets.push_back("mesh:removed");
    source.objectIdentities.push_back({"node", "arm", "source", "nodes/1", "Arm\tName", "identity", true});
    ImportedArtifact prefab;
    prefab.sourceAssetId = source.sourceAssetId;
    prefab.subAssetKey = source.primarySubAssetKey;
    prefab.artifactType = ArtifactType::Prefab;
    prefab.targetPlatform = "editor";
    prefab.artifactPath = "Library/Artifacts/aa/" + std::string(64, 'a');
    prefab.loaderId = "prefab";
    prefab.codecId = "prefab";
    prefab.dependencies->push_back({AssetDependencyKind::NestedPrefab, AssetId::New().ToString(), "prefab:child"});
    source.subAssets.push_back(prefab);
    auto rows = EncodeArtifactManifestRows(source);
    ASSERT_FALSE(rows.empty());
    const auto copy = DecodeArtifactManifestRows(rows);
    ASSERT_TRUE(copy);
    EXPECT_EQ(copy->sourcePath, source.sourcePath);
    EXPECT_EQ(copy->dependencies, source.dependencies);
    EXPECT_EQ(copy->removedSubAssets, source.removedSubAssets);
    EXPECT_EQ(copy->objectIdentities, source.objectIdentities);
    ASSERT_EQ(copy->subAssets.size(), 1u);
    EXPECT_EQ(copy->subAssets.front().dependencies, prefab.dependencies);
    auto other = source;
    other.sourceAssetId = AssetId::New();
    const auto otherRows = EncodeArtifactManifestRows(other);
    ASSERT_FALSE(otherRows.empty());
    rows.back() = otherRows.back();
    EXPECT_FALSE(DecodeArtifactManifestRows(rows));
    rows.pop_back();
    EXPECT_FALSE(DecodeArtifactManifestRows(rows));
}

TEST(AssetImportWorkerPoolTests, ModelDiscoveryPublishesNothingAndRejectsAnObsoleteContinuation)
{
    using namespace NLS::Core;
    AssetImportWorkerPool pool;
    if (!pool.Available())
        GTEST_SKIP() << "Requires the Windows Editor import worker";
    struct Project
    {
        std::filesystem::path root = std::filesystem::temp_directory_path() / ("model-worker-" + NLS::Guid::New().ToString());
        ~Project()
        {
            std::error_code error;
            std::filesystem::remove_all(root, error);
        }
    } project;
    const auto assets = project.root / "Assets";
    const auto library = project.root / "Library";
    std::filesystem::create_directories(assets);
    std::filesystem::create_directories(library);
    const auto model = assets / "shared.gltf";
    const auto texture = assets / "base.png";
    std::ofstream(texture) << "unbuilt";
    const auto textureMeta = AssetMeta::CreateForAsset(texture);
    ASSERT_TRUE(textureMeta.Save(GetAssetMetaPath(texture)));
    std::ofstream(model) << NLS::Tests::NormalizeModelGltfFixture(
        R"({"asset":{"version":"2.0"},"images":[{"uri":"base.png"},{"uri":"base.png"}],"textures":[{"source":0},{"source":1}],"materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}],"nodes":[{"name":"Root"}],"scenes":[{"nodes":[0]}]})");
    const auto meta = AssetMeta::CreateForAsset(model);
    ASSERT_TRUE(meta.Save(GetAssetMetaPath(model)));
    AssetImportWorkerRequest request;
    request.projectRoot = project.root.generic_string();
    request.assetsRoot = assets.generic_string();
    request.artifactRoot = (library / "Artifacts").generic_string();
    request.stagingRoot = (library / "Staging").generic_string();
    request.databasePath = (library / "ArtifactDB").generic_string();
    request.sourcePath = model.generic_string();
    request.metaPath = GetAssetMetaPath(model).generic_string();
    request.targetArtifactPlatform = "editor";
    const auto discovery = pool.Submit(request, {}, nullptr);
    ASSERT_EQ(discovery.status, WorkerStatus::Dependencies) << discovery.error;
    EXPECT_EQ(discovery.requiredSources, (std::vector<AssetId>{textureMeta.id}));
    EXPECT_TRUE(discovery.manifests.empty());
    EXPECT_FALSE(std::filesystem::exists(request.databasePath));
    request.modelContinuation = discovery.revision;
    std::ofstream(model, std::ios::app) << " ";
    const auto stale = pool.Submit(request, {}, nullptr);
    EXPECT_EQ(stale.status, WorkerStatus::Failed);
    EXPECT_TRUE(stale.manifests.empty());
    EXPECT_TRUE(std::any_of(stale.diagnostics.begin(), stale.diagnostics.end(), [](const auto& item)
                            { return item.message.find("changed while resolving dependencies") != std::string::npos; }));
    request.modelContinuation.clear();
    const auto next = pool.Submit(request, {}, nullptr);
    EXPECT_EQ(next.status, WorkerStatus::Dependencies);
    EXPECT_NE(next.revision, discovery.revision);
}

TEST(AssetImportWorkerPoolTests, RealWorkerRecoversFromBadInputAndCancellation)
{
    using namespace NLS::Core;
    AssetImportWorkerPool pool;
    if (!pool.Available())
        GTEST_SKIP() << "Requires a Windows Editor worker in the test directory or NLS_IMPORT_WORKER_EXE.";

    struct Project
    {
        std::filesystem::path root = std::filesystem::temp_directory_path() / ("nullus-worker-" + NLS::Guid::New().ToString());
        ~Project()
        {
            std::error_code error;
            std::filesystem::remove_all(root, error);
        }
    } project;

    const auto assets = project.root / "Assets";
    const auto library = project.root / "Library";
    const auto model = assets / "Example.gltf";
    const auto catalog = library / "ArtifactDB";
    std::filesystem::create_directories(assets);
    std::filesystem::create_directories(library);
    std::ofstream(model, std::ios::binary) << NLS::Tests::NormalizeModelGltfFixture(
        R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"name":"Root"}]})");
    const auto meta = AssetMeta::CreateForAsset(model);
    ASSERT_TRUE(meta.Save(GetAssetMetaPath(model)));
    AssetImportWorkerRequest request;
    request.projectRoot = project.root.generic_string();
    request.assetsRoot = assets.generic_string();
    request.artifactRoot = (library / "Artifacts").generic_string();
    request.stagingRoot = (library / "Staging").generic_string();
    request.databasePath = catalog.generic_string();
    request.sourcePath = model.generic_string();
    request.targetArtifactPlatform = "editor";
    request.force = true;
    const auto invalid = pool.Submit(request, {}, nullptr);
    ASSERT_EQ(invalid.status, WorkerStatus::Failed);
    EXPECT_FALSE(invalid.error.empty());

    request.metaPath = GetAssetMetaPath(model).generic_string();
    std::atomic_bool cancelled{true};
    EXPECT_EQ(pool.Submit(request, {}, &cancelled).status, WorkerStatus::Cancelled);
    cancelled = false;
    const auto cancel = [&](const std::string&, const std::string&)
    {
        cancelled = true;
    };
    const auto interrupted = pool.Submit(request, cancel, &cancelled);
    ASSERT_TRUE(cancelled.load()) << interrupted.error;
    ASSERT_EQ(interrupted.status, WorkerStatus::Cancelled);

    cancelled = false;
    size_t progressCount = 0;
    const auto progress = [&](const std::string&, const std::string&)
    {
        ++progressCount;
    };
    const auto result = pool.Submit(request, progress, &cancelled);
    ASSERT_EQ(result.status, WorkerStatus::Succeeded) << result.error;
    EXPECT_GT(progressCount, 0u);
    EXPECT_EQ(result.cooked, 1u);
    EXPECT_EQ(result.sourceContentHash, BuildArtifactStorageFileNameFromFile(model));
    EXPECT_EQ(result.metaContentHash, BuildArtifactStorageFileNameFromFile(GetAssetMetaPath(model)));
    ASSERT_FALSE(result.manifests.empty());
    const auto& manifest = result.manifests.front();
    EXPECT_EQ(manifest.sourceAssetId, meta.id);
    EXPECT_EQ(manifest.targetPlatform, request.targetArtifactPlatform);
    ASSERT_NE(manifest.FindPrimaryArtifact(), nullptr);
    EXPECT_FALSE(std::any_of(manifest.dependencies.begin(), manifest.dependencies.end(), [](const auto& dependency)
                             { return dependency.kind == AssetDependencyKind::ImportedArtifact && dependency.hashOrVersion == "shader:StandardPBR"; }));
    EXPECT_FALSE(std::filesystem::exists(catalog));
    request.pendingManifests = result.manifests;
    request.force = false;
    const auto sourceCatalog = library / "SourceAssetDB";
    request.sourceDatabasePath = sourceCatalog.generic_string();
    const auto missing = pool.Submit(request, progress, &cancelled);
    EXPECT_EQ(missing.status, WorkerStatus::Failed);
    EXPECT_FALSE(std::filesystem::exists(sourceCatalog));

    SourceAssetDB sources;
    ASSERT_TRUE(sources.Open(sourceCatalog));
    const std::vector<std::filesystem::path> paths{assets};
    const auto scan = sources.Refresh(paths);
    ASSERT_TRUE(scan.ok);
    auto changed = request;
    changed.sourcePath = (assets / "Wrong.gltf").generic_string();
    const auto stale = pool.Submit(changed, progress, &cancelled);
    EXPECT_EQ(stale.status, WorkerStatus::Failed);
    EXPECT_NE(stale.error.find("source identity"), std::string::npos);
    const auto warm = pool.Submit(request, progress, &cancelled);
    EXPECT_EQ(sources.RefreshVersion(), scan.refreshVersion);
    sources.Close();
    ASSERT_EQ(warm.status, WorkerStatus::Succeeded) << warm.error;
    EXPECT_EQ(warm.skipped, 1u);
    EXPECT_FALSE(std::filesystem::exists(catalog));
#if defined(NLS_ENABLE_TEST_HOOKS)
    ASSERT_TRUE(pool.DisconnectIdleWorkerForTesting());
    const auto recovered = pool.Submit(request, progress, &cancelled);
    ASSERT_EQ(recovered.status, WorkerStatus::Succeeded) << recovered.error;
    EXPECT_EQ(recovered.sourceContentHash, result.sourceContentHash);
    EXPECT_EQ(recovered.metaContentHash, result.metaContentHash);
    EXPECT_FALSE(recovered.manifests.empty());

    const auto mounts = MakeProjectEditorAssetRoots(project.root);
    const std::string path = "Assets/Example.gltf";
    ASSERT_TRUE(AssetDatabase::Refresh(mounts));
    auto& shared = GetAssetImportWorkerPool();
    ASSERT_TRUE(shared.Available());
    shared.DisconnectNextAttemptsForTesting(2);
    EXPECT_FALSE(AssetDatabase::ImportAsset(path, mounts));
    const auto fallback = AssetDatabase::GetArtifactManifestForAssetPath(path, mounts);
    ASSERT_TRUE(fallback);
    EXPECT_EQ(fallback->importerId, "default");
    EXPECT_EQ(fallback->sourceAssetId, meta.id);
    EXPECT_EQ(fallback->FindPrimaryArtifact(), nullptr);
    EXPECT_FALSE(AssetDatabase::IsArtifactManifestCurrentForAssetPath(path, false, mounts));
    const auto diagnostics = AssetDatabase::GetDiagnostics(mounts);
    EXPECT_TRUE(std::any_of(diagnostics.begin(), diagnostics.end(), [](const auto& item)
                            { return item.code == "assetdatabase-import-worker-crashed"; }));
    ASSERT_TRUE(AssetDatabase::ReimportAsset(path, mounts));
    const auto successful = AssetDatabase::GetArtifactManifestForAssetPath(path, mounts);
    ASSERT_TRUE(successful && successful->FindPrimaryArtifact());
    EXPECT_NE(successful->importerId, "default");
    shared.DisconnectNextAttemptsForTesting(2);
    EXPECT_FALSE(AssetDatabase::ReimportAsset(path, mounts));
    const auto retained = AssetDatabase::GetArtifactManifestForAssetPath(path, mounts);
    ASSERT_TRUE(retained && retained->FindPrimaryArtifact());
    EXPECT_EQ(retained->FindPrimaryArtifact()->contentHash, successful->FindPrimaryArtifact()->contentHash);
    EXPECT_FALSE(std::filesystem::exists(library / "ArtifactStaging" / "worker-db"));
    EXPECT_TRUE(AssetDatabase::Close(mounts));
#endif
    pool.Shutdown();
}
} // namespace
