#include <gtest/gtest.h>

#include "Assets/AssetId.h"
#include "Assets/AssetMeta.h"
#include "Assets/ImportedAssetDB.h"
#include "Assets/SourceAssetDB.h"
#include "Assets/ArtifactDatabasePatch.h"
#include "Assets/ArtifactManifest.h"
#include "Assets/ArtifactWriter.h"
#include "Assets/AssetReference.h"
#include "Engine/Assets/PrefabAsset.h"
#include "Engine/Assets/RuntimeAssetDatabase.h"
#include "Engine/Assets/RuntimeManifestSerialization.h"
#include "Guid.h"
#include "Rendering/SceneRendererMaterialBinding.h"
#include "Rendering/Assets/SceneImportPipeline.h"
#include "Serialize/ObjectGraphDocument.h"

#include <lmdb.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <memory>
#include <vector>

namespace
{
constexpr const char* kTestArtifactDatabaseSchema = "Nullus.ArtifactDB.LMDB";
constexpr const char* kTestArtifactDatabaseVersion = "3";

NLS::Core::AssetId MakeAssetId(const char* guid)
{
    return NLS::Core::AssetId(NLS::Guid::Parse(guid));
}

NLS::Core::ImportedArtifact MakeArtifact(
    NLS::Core::AssetId owner,
    std::string subAssetKey,
    NLS::Core::ArtifactType type,
    std::string loaderId,
    std::string artifactPath)
{
    return {
        owner,
        std::move(subAssetKey),
        type,
        std::move(loaderId),
        "win64",
        std::move(artifactPath),
        "sha256:" + owner.ToString()
    };
}

std::string RuntimeArtifactPathForHash(const std::string& hash)
{
    return (std::filesystem::path("Artifacts") /
        NLS::Core::BuildArtifactStorageRelativePath(hash)).generic_string();
}

std::string EditorArtifactPathForHash(const std::string& hash)
{
    return (std::filesystem::path("Library") /
        "Artifacts" /
        NLS::Core::BuildArtifactStorageRelativePath(hash)).generic_string();
}

NLS::Core::ArtifactManifest MakeManifest(
    NLS::Core::AssetId owner,
    std::string primarySubAssetKey,
    std::initializer_list<NLS::Core::ImportedArtifact> artifacts)
{
    NLS::Core::ArtifactManifest manifest;
    manifest.sourceAssetId = owner;
    manifest.targetPlatform = "win64";
    manifest.primarySubAssetKey = std::move(primarySubAssetKey);
    manifest.subAssets.assign(artifacts.begin(), artifacts.end());
    return manifest;
}

std::string EncodeTestRecord(
    const NLS::Core::AssetId sourceAssetId,
    const std::string& sourcePath,
    const std::string& subAssetKey,
    const NLS::Core::ArtifactType artifactType,
    const std::string& loaderId,
    const std::string& targetPlatform,
    const std::string& artifactPath,
    const std::string& contentHash,
    const std::string& displayName,
    const std::string& importerId,
    const uint32_t importerVersion,
    const std::string& primarySubAssetKey,
    const size_t dependencyCount,
    const NLS::Core::ArtifactRecordStatus status)
{
    return sourceAssetId.ToString() + "\t" +
        sourcePath + "\t" +
        subAssetKey + "\t" +
        std::to_string(static_cast<int>(artifactType)) + "\t" +
        loaderId + "\t" +
        targetPlatform + "\t" +
        artifactPath + "\t" +
        contentHash + "\t" +
        displayName + "\t" +
        importerId + "\t" +
        std::to_string(importerVersion) + "\t" +
        primarySubAssetKey + "\t" +
        std::to_string(dependencyCount) + "\t" +
        std::to_string(static_cast<int>(status));
}

bool PutLmdbString(MDB_txn* transaction, const MDB_dbi database, const std::string& key, const std::string& value)
{
    MDB_val keyValue {
        key.size(),
        const_cast<char*>(key.data())
    };
    MDB_val valueData {
        value.size(),
        const_cast<char*>(value.data())
    };
    return mdb_put(transaction, database, &keyValue, &valueData, 0u) == MDB_SUCCESS;
}

bool WriteCorruptArtifactDatabaseWithOneValidRecord(
    const std::filesystem::path& databasePath,
    const NLS::Core::AssetId validSourceId,
    const std::string& validArtifactPath)
{
    std::filesystem::create_directories(databasePath);

    MDB_env* environment = nullptr;
    if (mdb_env_create(&environment) != MDB_SUCCESS)
        return false;
    if (mdb_env_set_maxdbs(environment, 8u) != MDB_SUCCESS ||
        mdb_env_set_mapsize(environment, 64ull * 1024ull * 1024ull) != MDB_SUCCESS ||
        mdb_env_open(environment, databasePath.string().c_str(), 0u, 0664) != MDB_SUCCESS)
    {
        mdb_env_close(environment);
        return false;
    }

    MDB_txn* transaction = nullptr;
    bool ok = mdb_txn_begin(environment, nullptr, 0u, &transaction) == MDB_SUCCESS;
    MDB_dbi metaDatabase = 0u;
    MDB_dbi recordsDatabase = 0u;
    MDB_dbi dependenciesDatabase = 0u;
    ok = ok &&
        mdb_dbi_open(transaction, "meta", MDB_CREATE, &metaDatabase) == MDB_SUCCESS &&
        mdb_dbi_open(transaction, "records", MDB_CREATE, &recordsDatabase) == MDB_SUCCESS &&
        mdb_dbi_open(transaction, "dependencies", MDB_CREATE, &dependenciesDatabase) == MDB_SUCCESS;
    ok = ok &&
        PutLmdbString(transaction, metaDatabase, "schema", kTestArtifactDatabaseSchema) &&
        PutLmdbString(transaction, metaDatabase, "version", kTestArtifactDatabaseVersion);

    const auto validRecord = EncodeTestRecord(
        validSourceId,
        "Assets/Models/Hero.gltf",
        "mesh:Body",
        NLS::Core::ArtifactType::Mesh,
        "mesh",
        "win64",
        validArtifactPath,
        "sha256:1111111111111111111111111111111111111111111111111111111111111111",
        "Body",
        "scene-model",
        1u,
        "mesh:Body",
        0u,
        NLS::Core::ArtifactRecordStatus::UpToDate);
    ok = ok &&
        PutLmdbString(transaction, recordsDatabase, validSourceId.ToString() + "\nmesh:Body\nwin64", validRecord) &&
        PutLmdbString(transaction, recordsDatabase, "ffffffff-ffff-4fff-8fff-ffffffffffff\nmesh:Broken\nwin64", "not\ta\tvalid\trecord");

    if (ok && mdb_txn_commit(transaction) == MDB_SUCCESS)
        transaction = nullptr;
    else
        ok = false;

    if (transaction != nullptr)
        mdb_txn_abort(transaction);
    mdb_env_close(environment);
    return ok;
}

bool WriteLmdbArtifactDatabase(
    const std::filesystem::path& databasePath,
    const std::function<bool(MDB_txn*, MDB_dbi, MDB_dbi)>& writePayload)
{
    std::filesystem::create_directories(databasePath);

    MDB_env* environment = nullptr;
    if (mdb_env_create(&environment) != MDB_SUCCESS)
        return false;
    if (mdb_env_set_maxdbs(environment, 8u) != MDB_SUCCESS ||
        mdb_env_set_mapsize(environment, 64ull * 1024ull * 1024ull) != MDB_SUCCESS ||
        mdb_env_open(environment, databasePath.string().c_str(), 0u, 0664) != MDB_SUCCESS)
    {
        mdb_env_close(environment);
        return false;
    }

    MDB_txn* transaction = nullptr;
    bool ok = mdb_txn_begin(environment, nullptr, 0u, &transaction) == MDB_SUCCESS;
    MDB_dbi metaDatabase = 0u;
    MDB_dbi recordsDatabase = 0u;
    MDB_dbi dependenciesDatabase = 0u;
    ok = ok &&
        mdb_dbi_open(transaction, "meta", MDB_CREATE, &metaDatabase) == MDB_SUCCESS &&
        mdb_dbi_open(transaction, "records", MDB_CREATE, &recordsDatabase) == MDB_SUCCESS &&
        mdb_dbi_open(transaction, "dependencies", MDB_CREATE, &dependenciesDatabase) == MDB_SUCCESS;
    ok = ok &&
        PutLmdbString(transaction, metaDatabase, "schema", kTestArtifactDatabaseSchema) &&
        PutLmdbString(transaction, metaDatabase, "version", kTestArtifactDatabaseVersion);
    ok = ok && writePayload(transaction, recordsDatabase, dependenciesDatabase);

    if (ok && mdb_txn_commit(transaction) == MDB_SUCCESS)
        transaction = nullptr;
    else
        ok = false;

    if (transaction != nullptr)
        mdb_txn_abort(transaction);
    mdb_env_close(environment);
    return ok;
}
}

TEST(AssetManifestTests, ArtifactStorageFileNamesAreExtensionlessHexContentNames)
{
    const auto name = NLS::Core::BuildArtifactStorageFileName("Prefab:Assets/Hero.prefab");
    const auto relative = NLS::Core::BuildArtifactStorageRelativePath(name).generic_string();

    EXPECT_EQ(name.size(), 64u);
    EXPECT_TRUE(NLS::Core::IsArtifactStorageFileName(name));
    EXPECT_EQ(relative, name.substr(0u, 2u) + "/" + name);
    EXPECT_TRUE(NLS::Core::IsContentStorageArtifactPath("Library/Artifacts/" + relative));
    EXPECT_TRUE(NLS::Core::IsContentStorageArtifactPath("Artifacts/" + relative));
    EXPECT_FALSE(NLS::Core::IsContentStorageArtifactPath("Library/Artifacts/" + name));
    EXPECT_FALSE(NLS::Core::IsContentStorageArtifactPath("Library/Artifacts/Hero/" + name));
    EXPECT_FALSE(NLS::Core::IsContentStorageArtifactPath("Artifacts/Hero/" + name));
    EXPECT_FALSE(NLS::Core::IsContentStorageArtifactPath("Library/Artifacts/App/Assets/Materials/Hero.mat/" + name));
    EXPECT_FALSE(NLS::Core::IsContentStorageArtifactPath("Artifacts/Assets/Shaders/Hero.shader/" + name));
    EXPECT_FALSE(NLS::Core::IsContentStorageArtifactPath("Artifacts/Packages/Hero/" + name));
    EXPECT_FALSE(NLS::Core::IsContentStorageArtifactPath("Artifacts/Hero.prefab/" + name));
    EXPECT_FALSE(NLS::Core::IsContentStorageArtifactPath("Library/Artifacts/" + name + ".prefab"));
    EXPECT_FALSE(NLS::Core::IsContentStorageArtifactPath("Library/Artifacts/prefab-" + name));
    EXPECT_FALSE(NLS::Core::IsContentStorageArtifactPath(name));
    EXPECT_FALSE(NLS::Core::IsContentStorageArtifactPath("Materials/" + name));
    EXPECT_FALSE(NLS::Core::IsContentStorageArtifactPath("Library/Other/" + name));
    EXPECT_FALSE(NLS::Core::IsArtifactStorageFileName("materials/" + name));
}

TEST(AssetManifestTests, ShaderImporterVersionInvalidatesDefaultVariantOnlyReflectionArtifacts)
{
    EXPECT_GE(
        NLS::Core::GetCurrentImporterVersion(NLS::Core::AssetType::Shader),
        2u);
}

TEST(AssetManifestTests, ArtifactStorageFileNamesMatchSha256TestVectors)
{
    const std::array<uint8_t, 3u> abc { 'a', 'b', 'c' };

    EXPECT_EQ(
        NLS::Core::BuildArtifactStorageFileName(""),
        "e3b0c44298fc1c149afbf4c8996fb924"
        "27ae41e4649b934ca495991b7852b855");
    EXPECT_EQ(
        NLS::Core::BuildArtifactStorageFileName(abc.data(), abc.size()),
        "ba7816bf8f01cfea414140de5dae2223"
        "b00361a396177a9cb410ff61f20015ad");
}

TEST(AssetManifestTests, ArtifactStorageFileNameFromFileMatchesInMemoryHashAcrossChunkBoundaries)
{
    std::vector<uint8_t> bytes(768u * 1024u + 37u);
    for (size_t index = 0u; index < bytes.size(); ++index)
        bytes[index] = static_cast<uint8_t>((index * 17u + 29u) & 0xffu);

    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_artifact_manifest_" + NLS::Guid::New().ToString());
    const auto payloadPath = root / "payload.bin";
    std::filesystem::create_directories(root);
    {
        std::ofstream stream(payloadPath, std::ios::binary);
        ASSERT_TRUE(stream);
        stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(stream);
    }

    EXPECT_EQ(
        NLS::Core::BuildArtifactStorageFileNameFromFile(payloadPath),
        NLS::Core::BuildArtifactStorageFileName(bytes.data(), bytes.size()));
    EXPECT_TRUE(NLS::Core::BuildArtifactStorageFileNameFromFile(root / "missing.bin").empty());

    std::filesystem::remove_all(root);
}

TEST(AssetManifestTests, PortableContentArtifactPathCanBeDerivedFromPhysicalLibraryPath)
{
    const auto name = NLS::Core::BuildArtifactStorageFileName("Shader:Assets/Hero.shader");
    const auto relative = NLS::Core::BuildArtifactStorageRelativePath(name);

    EXPECT_EQ(
        NLS::Core::TryMakePortableContentArtifactPath((std::filesystem::path("Library") / "Artifacts" / relative).generic_string()),
        (std::filesystem::path("Library") / "Artifacts" / relative).generic_string());
    EXPECT_EQ(
        NLS::Core::TryMakePortableContentArtifactPath(
            (std::filesystem::path("D:/Project") / "Library" / "Artifacts" / relative).generic_string()),
        (std::filesystem::path("Library") / "Artifacts" / relative).generic_string());
    EXPECT_EQ(
        NLS::Core::TryMakePortableContentArtifactPath(
            (std::filesystem::path("D:/Package") / "Artifacts" / relative).generic_string()),
        (std::filesystem::path("Artifacts") / relative).generic_string());
    EXPECT_TRUE(NLS::Core::TryMakePortableContentArtifactPath(
        (std::filesystem::path("D:/Project") / "Library" / "Artifacts" / "Assets" / "Hero.shader" / name)
            .generic_string()).empty());
}

TEST(AssetManifestTests, SourceCatalogRecomputesInvalidHashesAndAbortsInvalidGenerations)
{
    using namespace NLS::Core;
    const auto root = std::filesystem::temp_directory_path() / ("nullus-source-rows-" + NLS::Guid::New().ToString());
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup()
        {
            std::error_code ignored;
            std::filesystem::remove_all(root, ignored);
        }
    } cleanup{root};
    const auto path = root / "Library" / "SourceAssetDB";
    const auto source = root / "Assets" / "Item.gltf";
    std::filesystem::create_directories(source.parent_path());
    std::ofstream(source) << "{}";
    const std::vector<std::filesystem::path> mounts{source.parent_path()};
    SourceAssetDB db;
    ASSERT_TRUE(db.Open(path));
    ASSERT_TRUE(db.Refresh(mounts).ok);
    const auto original = db.Read().GetRecord(source);
    ASSERT_TRUE(original);
    db.Close();

    const auto replace = [&](const char* table, const std::string& name, const std::string& value)
    {
        MDB_env* raw = nullptr;
        ASSERT_EQ(mdb_env_create(&raw), MDB_SUCCESS);
        std::unique_ptr<MDB_env, decltype(&mdb_env_close)> environment(raw, mdb_env_close);
        ASSERT_EQ(mdb_env_set_maxdbs(raw, 16u), MDB_SUCCESS);
        ASSERT_EQ(mdb_env_open(raw, path.string().c_str(), 0u, 0664), MDB_SUCCESS);
        MDB_txn* pending = nullptr;
        ASSERT_EQ(mdb_txn_begin(raw, nullptr, 0u, &pending), MDB_SUCCESS);
        std::unique_ptr<MDB_txn, decltype(&mdb_txn_abort)> transaction(pending, mdb_txn_abort);
        MDB_dbi id = 0;
        ASSERT_EQ(mdb_dbi_open(pending, table, 0u, &id), MDB_SUCCESS);
        ASSERT_TRUE(PutLmdbString(pending, id, name, value));
        ASSERT_EQ(mdb_txn_commit(transaction.release()), MDB_SUCCESS);
    };
    replace("hash", NormalizeAssetPath(source).generic_string(), original->assetHash + "\tbroken");
    ASSERT_TRUE(db.Open(path));
    ASSERT_TRUE(db.Refresh(mounts).ok);
    EXPECT_EQ(db.HashCalculationsForTesting(), 1u);
    EXPECT_EQ(db.Read().GetGUID(source), original->record.id);
    EXPECT_EQ(db.Read().GetAssetHash(source), original->assetHash);
    db.Close();

    const auto added = source.parent_path() / "Added.gltf";
    std::ofstream(added) << "{}";
    for (const auto* invalid : {"2x", "-1", "18446744073709551615"})
    {
        replace("Misc", "refreshVersion", invalid);
        ASSERT_TRUE(db.Open(path));
        const auto refresh = db.Refresh(mounts);
        ASSERT_FALSE(refresh.ok);
        ASSERT_FALSE(refresh.diagnostics.empty());
        EXPECT_EQ(refresh.diagnostics.back().code, "source-db-version-invalid");
        EXPECT_FALSE(std::filesystem::exists(GetAssetMetaPath(added)));
        EXPECT_FALSE(db.Read().GetGUID(added));
        EXPECT_EQ(db.Read().GetGUID(source), original->record.id);
        db.Close();
    }
}

TEST(AssetManifestTests, ExistingDatabaseWithoutIdentityUpgradesOnConditionalSave)
{
    using namespace NLS::Core;
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_legacy_artifactdb_" + NLS::Guid::New().ToString());
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup{root};
    const auto path = root / "ArtifactDB";
    ImportedAssetDB original;
    ArtifactManifest manifest;
    manifest.sourceAssetId = AssetId::New();
    manifest.targetPlatform = "editor";
    original.UpsertManifest(manifest, "Assets/Legacy.asset", ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(original.Save(path)) << original.GetLastError();

    struct Environment
    {
        MDB_env* value = nullptr;
        ~Environment() { if (value) mdb_env_close(value); }
    } environment;
    ASSERT_EQ(mdb_env_create(&environment.value), MDB_SUCCESS);
    ASSERT_EQ(mdb_env_set_maxdbs(environment.value, 8u), MDB_SUCCESS);
    ASSERT_EQ(mdb_env_open(environment.value, path.string().c_str(), 0u, 0664), MDB_SUCCESS);
    struct Transaction
    {
        MDB_txn* value = nullptr;
        ~Transaction() { if (value) mdb_txn_abort(value); }
    } transaction;
    ASSERT_EQ(mdb_txn_begin(environment.value, nullptr, 0u, &transaction.value), MDB_SUCCESS);
    MDB_dbi meta = 0u;
    ASSERT_EQ(mdb_dbi_open(transaction.value, "meta", 0u, &meta), MDB_SUCCESS);
    std::string keyText = "database-id";
    MDB_val key{keyText.size(), keyText.data()};
    ASSERT_EQ(mdb_del(transaction.value, meta, &key, nullptr), MDB_SUCCESS);
    auto* committed = transaction.value;
    transaction.value = nullptr;
    ASSERT_EQ(mdb_txn_commit(committed), MDB_SUCCESS);
    mdb_env_close(environment.value);
    environment.value = nullptr;

    ImportedAssetDB legacy;
    ASSERT_TRUE(legacy.Load(path)) << legacy.GetLastError();
    ASSERT_TRUE(legacy.BuildManifestForSource(manifest.sourceAssetId, "editor"));
    ASSERT_TRUE(legacy.IsSnapshotCurrent(path));
    ASSERT_TRUE(legacy.SaveIfUnchanged(path)) << legacy.GetLastError();
    EXPECT_TRUE(legacy.IsSnapshotCurrent(path));
    ImportedAssetDB reopened;
    ASSERT_TRUE(reopened.Load(path)) << reopened.GetLastError();
    EXPECT_TRUE(reopened.BuildManifestForSource(manifest.sourceAssetId, "editor"));
}

TEST(AssetManifestTests, ArtifactDatabaseLoadFailureClearsPreviouslyLoadedAndPartiallyReadRecords)
{
    using namespace NLS::Core;

    const auto root =
        std::filesystem::temp_directory_path() /
        ("nullus_corrupt_artifactdb_partial_load_" + NLS::Guid::New().ToString());
    const auto validSourceId = MakeAssetId("11111111-1111-4111-8111-111111111111");
    const auto staleSourceId = MakeAssetId("22222222-2222-4222-8222-222222222222");

    ImportedAssetDB database;
    auto staleManifest = MakeManifest(
        staleSourceId,
        "mesh:Stale",
        {MakeArtifact(
            staleSourceId,
            "mesh:Stale",
            ArtifactType::Mesh,
            "mesh",
            EditorArtifactPathForHash("2222222222222222222222222222222222222222222222222222222222222222"))});
    database.UpsertManifest(staleManifest, "Assets/Models/Stale.gltf", ArtifactRecordStatus::UpToDate);
    ASSERT_NE(database.Find(staleSourceId, "mesh:Stale", "win64"), nullptr);

    const auto validArtifactPath =
        EditorArtifactPathForHash("1111111111111111111111111111111111111111111111111111111111111111");
    ASSERT_TRUE(WriteCorruptArtifactDatabaseWithOneValidRecord(root / "ArtifactDB", validSourceId, validArtifactPath));

    EXPECT_FALSE(database.Load(root / "ArtifactDB"));
    EXPECT_EQ(database.GetStats().totalRecords, 0u);
    EXPECT_EQ(database.Find(staleSourceId, "mesh:Stale", "win64"), nullptr);
    EXPECT_EQ(database.Find(validSourceId, "mesh:Body", "win64"), nullptr)
        << "A failed LMDB load must not expose records read before the decode error.";

    std::filesystem::remove_all(root);
}

TEST(AssetManifestTests, ArtifactDatabaseLoadRejectsRecordStorageKeyMismatch)
{
    using namespace NLS::Core;

    const auto root =
        std::filesystem::temp_directory_path() /
        ("nullus_artifactdb_key_mismatch_" + NLS::Guid::New().ToString());
    const auto payloadSourceId = MakeAssetId("11111111-1111-4111-8111-111111111111");
    const auto keySourceId = MakeAssetId("22222222-2222-4222-8222-222222222222");
    const auto artifactPath =
        EditorArtifactPathForHash("1111111111111111111111111111111111111111111111111111111111111111");

    ASSERT_TRUE(WriteLmdbArtifactDatabase(
        root / "ArtifactDB",
        [&](MDB_txn* transaction, const MDB_dbi recordsDatabase, const MDB_dbi) {
            const auto record = EncodeTestRecord(
                payloadSourceId,
                "Assets/Models/Hero.gltf",
                "mesh:Body",
                ArtifactType::Mesh,
                "mesh",
                "win64",
                artifactPath,
                "sha256:1111111111111111111111111111111111111111111111111111111111111111",
                "Body",
                "scene-model",
                1u,
                "mesh:Body",
                0u,
                ArtifactRecordStatus::UpToDate);
            return PutLmdbString(transaction, recordsDatabase, keySourceId.ToString() + "\nmesh:Body\nwin64", record);
        }));

    ImportedAssetDB database;
    EXPECT_FALSE(database.Load(root / "ArtifactDB"));
    EXPECT_EQ(database.GetStats().totalRecords, 0u);
    EXPECT_EQ(database.Find(payloadSourceId, "mesh:Body", "win64"), nullptr);
    EXPECT_EQ(database.Find(keySourceId, "mesh:Body", "win64"), nullptr);

    std::filesystem::remove_all(root);
}

TEST(AssetManifestTests, ArtifactDatabaseLoadRejectsNonContiguousDependencyIndices)
{
    using namespace NLS::Core;

    const auto root =
        std::filesystem::temp_directory_path() /
        ("nullus_artifactdb_dependency_gap_" + NLS::Guid::New().ToString());
    const auto sourceId = MakeAssetId("11111111-1111-4111-8111-111111111111");
    const auto artifactPath =
        EditorArtifactPathForHash("1111111111111111111111111111111111111111111111111111111111111111");
    const auto sourceTargetKey = sourceId.ToString() + "\n\nwin64";

    ASSERT_TRUE(WriteLmdbArtifactDatabase(
        root / "ArtifactDB",
        [&](MDB_txn* transaction, const MDB_dbi recordsDatabase, const MDB_dbi dependenciesDatabase) {
            const auto record = EncodeTestRecord(
                sourceId,
                "Assets/Models/Hero.gltf",
                "mesh:Body",
                ArtifactType::Mesh,
                "mesh",
                "win64",
                artifactPath,
                "sha256:1111111111111111111111111111111111111111111111111111111111111111",
                "Body",
                "scene-model",
                1u,
                "mesh:Body",
                2u,
                ArtifactRecordStatus::UpToDate);
            return PutLmdbString(transaction, recordsDatabase, sourceId.ToString() + "\nmesh:Body\nwin64", record) &&
                PutLmdbString(transaction, dependenciesDatabase, sourceTargetKey + "\ncount", "2") &&
                PutLmdbString(
                    transaction,
                    dependenciesDatabase,
                    sourceTargetKey + "\n1",
                    "0\tAssets/Models/Hero.gltf\tsha256:source");
        }));

    ImportedAssetDB database;
    EXPECT_FALSE(database.Load(root / "ArtifactDB"));
    EXPECT_EQ(database.GetStats().totalRecords, 0u);
    EXPECT_EQ(database.Find(sourceId, "mesh:Body", "win64"), nullptr);

    std::filesystem::remove_all(root);
}

TEST(AssetManifestTests, ArtifactDatabaseLoadRejectsMissingZeroDependencyCountEntry)
{
    using namespace NLS::Core;

    const auto root =
        std::filesystem::temp_directory_path() /
        ("nullus_artifactdb_missing_zero_dependency_count_" + NLS::Guid::New().ToString());
    const auto sourceId = MakeAssetId("11111111-1111-4111-8111-111111111111");
    const auto artifactPath =
        EditorArtifactPathForHash("1111111111111111111111111111111111111111111111111111111111111111");

    ASSERT_TRUE(WriteLmdbArtifactDatabase(
        root / "ArtifactDB",
        [&](MDB_txn* transaction, const MDB_dbi recordsDatabase, const MDB_dbi) {
            const auto record = EncodeTestRecord(
                sourceId,
                "Assets/Models/Hero.gltf",
                "mesh:Body",
                ArtifactType::Mesh,
                "mesh",
                "win64",
                artifactPath,
                "sha256:1111111111111111111111111111111111111111111111111111111111111111",
                "Body",
                "scene-model",
                1u,
                "mesh:Body",
                0u,
                ArtifactRecordStatus::UpToDate);
            return PutLmdbString(transaction, recordsDatabase, sourceId.ToString() + "\nmesh:Body\nwin64", record);
        }));

    ImportedAssetDB database;
    EXPECT_FALSE(database.Load(root / "ArtifactDB"));
    EXPECT_EQ(database.GetStats().totalRecords, 0u);
    EXPECT_EQ(database.Find(sourceId, "mesh:Body", "win64"), nullptr);

    std::filesystem::remove_all(root);
}

TEST(AssetManifestTests, ArtifactDatabaseLoadRejectsMalformedRecordDependencyCount)
{
    using namespace NLS::Core;

    const auto root =
        std::filesystem::temp_directory_path() /
        ("nullus_artifactdb_malformed_record_dependency_count_" + NLS::Guid::New().ToString());
    const auto sourceId = MakeAssetId("11111111-1111-4111-8111-111111111111");
    const auto artifactPath =
        EditorArtifactPathForHash("1111111111111111111111111111111111111111111111111111111111111111");
    const auto sourceTargetKey = sourceId.ToString() + "\n\nwin64";

    ASSERT_TRUE(WriteLmdbArtifactDatabase(
        root / "ArtifactDB",
        [&](MDB_txn* transaction, const MDB_dbi recordsDatabase, const MDB_dbi dependenciesDatabase) {
            auto record = EncodeTestRecord(
                sourceId,
                "Assets/Models/Hero.gltf",
                "mesh:Body",
                ArtifactType::Mesh,
                "mesh",
                "win64",
                artifactPath,
                "sha256:1111111111111111111111111111111111111111111111111111111111111111",
                "Body",
                "scene-model",
                1u,
                "mesh:Body",
                0u,
                ArtifactRecordStatus::UpToDate);
            const auto statusField = record.rfind('\t');
            if (statusField == std::string::npos)
                return false;
            const auto dependencyCountField = record.rfind('\t', statusField - 1u);
            if (dependencyCountField == std::string::npos)
                return false;
            record.replace(dependencyCountField + 1u, statusField - dependencyCountField - 1u, "0junk");
            return PutLmdbString(transaction, recordsDatabase, sourceId.ToString() + "\nmesh:Body\nwin64", record) &&
                PutLmdbString(transaction, dependenciesDatabase, sourceTargetKey + "\ncount", "0");
        }));

    ImportedAssetDB database;
    EXPECT_FALSE(database.Load(root / "ArtifactDB"));
    EXPECT_EQ(database.GetStats().totalRecords, 0u);
    EXPECT_EQ(database.Find(sourceId, "mesh:Body", "win64"), nullptr);

    std::filesystem::remove_all(root);
}

TEST(AssetManifestTests, ArtifactDatabaseLoadReportsLmdbFailureDetails)
{
    using namespace NLS::Core;

    const auto root =
        std::filesystem::temp_directory_path() /
        ("nullus_artifactdb_lmdb_error_" + NLS::Guid::New().ToString());
    const auto databasePath = root / "ArtifactDB";
    std::filesystem::create_directories(databasePath);

    ImportedAssetDB database;
    EXPECT_FALSE(database.Load(databasePath));
    EXPECT_NE(database.GetLastError().find("mdb_env_open"), std::string::npos);
    EXPECT_NE(database.GetLastError().find("(" + std::to_string(ENOENT) + ")"), std::string::npos);

    std::filesystem::remove_all(root);
}

TEST(AssetManifestTests, RuntimeManifestIndexesEntriesByGuidAndSubAsset)
{
    using namespace NLS::Core;
    using namespace NLS::Engine;

    const auto model = MakeAssetId("11111111-1111-4111-8111-111111111111");
    RuntimeAssetManifest manifest;
    manifest.schemaVersion = 1u;
    manifest.targetPlatform = "win64";
    manifest.entries.push_back({
        model,
        "mesh:body",
        ArtifactType::Mesh,
        "mesh",
        RuntimeArtifactPathForHash("1111111111111111111111111111111111111111111111111111111111111111"),
        "sha256:mesh",
        {}
    });

    RuntimeAssetDatabase database(manifest);

    const auto* entry = database.Resolve(model, "mesh:body");
    ASSERT_NE(entry, nullptr);
    EXPECT_EQ(entry->artifactPath, RuntimeArtifactPathForHash("1111111111111111111111111111111111111111111111111111111111111111"));
    EXPECT_EQ(entry->loaderId, "mesh");
    EXPECT_EQ(database.Resolve(model, "mesh:missing"), nullptr);
}

TEST(AssetManifestTests, RuntimeAssetDatabaseMaintainsIndexedLookupForRuntimeRefs)
{
    using namespace NLS::Core;
    using namespace NLS::Engine;

    const auto model = MakeAssetId("12111111-1111-4111-8111-111111111111");
    RuntimeAssetManifest manifest;
    manifest.schemaVersion = 1u;
    manifest.targetPlatform = "win64";

    for (uint32_t index = 0u; index < 1024u; ++index)
    {
        const auto artifactPath =
            RuntimeArtifactPathForHash(BuildArtifactStorageFileName("RuntimeMaterial:" + std::to_string(index)));
        manifest.entries.push_back({
            model,
            "material:" + std::to_string(index),
            ArtifactType::Material,
            "material",
            artifactPath,
            "sha256:material" + std::to_string(index),
            {}
        });
    }

    RuntimeAssetDatabase database(manifest);

    EXPECT_EQ(database.GetIndexedEntryCount(), manifest.entries.size());
    const auto* entry = database.Resolve({model, "material:1023"});
    ASSERT_NE(entry, nullptr);
    EXPECT_EQ(entry->artifactPath, RuntimeArtifactPathForHash(BuildArtifactStorageFileName("RuntimeMaterial:1023")));

    const auto* localEntry = database.ResolveByLocalIdentifierInFile(
        model,
        NLS::Engine::MakeLocalIdentifierInFile(model.GetGuid(), "material:1023"));
    ASSERT_NE(localEntry, nullptr);
    EXPECT_EQ(localEntry->artifactPath, RuntimeArtifactPathForHash(BuildArtifactStorageFileName("RuntimeMaterial:1023")));
    EXPECT_EQ(database.ResolveByLocalIdentifierInFile(model, 123456789), nullptr);
}

TEST(AssetManifestTests, ArtifactDatabaseMaintainsSourceIndexForSourceLookups)
{
    using namespace NLS::Core;

    const auto shader = MakeAssetId("11111111-1111-4111-8111-111111111111");
    const auto mesh = MakeAssetId("22222222-2222-4222-8222-222222222222");

    ArtifactManifest shaderManifest = MakeManifest(
        shader,
        "shader:Hero",
        {
            MakeArtifact(shader, "shader:Hero/Forward#0", ArtifactType::Shader, "ShaderLoader", EditorArtifactPathForHash("1111111111111111111111111111111111111111111111111111111111111111")),
            MakeArtifact(shader, "shader:Hero/DepthOnly#1", ArtifactType::Shader, "ShaderLoader", EditorArtifactPathForHash("2222222222222222222222222222222222222222222222222222222222222222"))
        });
    ArtifactManifest meshManifest = MakeManifest(
        mesh,
        "mesh:Body",
        {
            MakeArtifact(mesh, "mesh:Body", ArtifactType::Mesh, "MeshLoader", EditorArtifactPathForHash("3333333333333333333333333333333333333333333333333333333333333333"))
        });

    ImportedAssetDB database;
    database.UpsertManifest(shaderManifest, "Assets/Shaders/Hero.shader", ArtifactRecordStatus::UpToDate);
    database.UpsertManifest(meshManifest, "Assets/Models/Hero.fbx", ArtifactRecordStatus::UpToDate);

    EXPECT_EQ(database.GetIndexedSourceRecordCountForTesting(shader), 2u);
    EXPECT_EQ(database.FindBySource(shader).size(), 2u);
    EXPECT_EQ(database.GetIndexedSourceRecordCountForTesting(mesh), 1u);

    database.RemoveSource(shader);

    EXPECT_EQ(database.GetIndexedSourceRecordCountForTesting(shader), 0u);
    EXPECT_TRUE(database.FindBySource(shader).empty());
    EXPECT_EQ(database.GetIndexedSourceRecordCountForTesting(mesh), 1u);
}

TEST(AssetManifestTests, ArtifactDatabaseUpsertReplacesOnlyMatchingSourceTarget)
{
    using namespace NLS::Core;

    const auto shader = MakeAssetId("31313131-3131-4131-8131-313131313131");
    auto editorManifest = MakeManifest(
        shader,
        "shader:Hero/Forward#0",
        {
            MakeArtifact(shader, "shader:Hero/Forward#0", ArtifactType::Shader, "ShaderLoader", EditorArtifactPathForHash("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"))
        });
    editorManifest.targetPlatform = "editor-windows";
    editorManifest.subAssets[0].targetPlatform = "editor-windows";
    editorManifest.dependencies.push_back({AssetDependencyKind::SourceFileHash, "Assets/Shaders/Hero.shader", "editor-source"});

    auto runtimeManifest = MakeManifest(
        shader,
        "shader:Hero/Forward#0",
        {
            MakeArtifact(shader, "shader:Hero/Forward#0", ArtifactType::Shader, "ShaderLoader", EditorArtifactPathForHash("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"))
        });
    runtimeManifest.targetPlatform = "win64";
    runtimeManifest.subAssets[0].targetPlatform = "win64";
    runtimeManifest.dependencies.push_back({AssetDependencyKind::SourceFileHash, "Assets/Shaders/Hero.shader", "runtime-source"});

    ImportedAssetDB database;
    database.UpsertManifest(editorManifest, "Assets/Shaders/Hero.shader", ArtifactRecordStatus::UpToDate);
    database.UpsertManifest(runtimeManifest, "Assets/Shaders/Hero.shader", ArtifactRecordStatus::UpToDate);

    EXPECT_EQ(database.GetIndexedSourceRecordCountForTesting(shader), 2u);
    ASSERT_NE(database.Find(shader, "shader:Hero/Forward#0", "editor-windows"), nullptr);
    ASSERT_NE(database.Find(shader, "shader:Hero/Forward#0", "win64"), nullptr);

    auto refreshedEditorManifest = editorManifest;
    refreshedEditorManifest.subAssets[0].artifactPath =
        EditorArtifactPathForHash("cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc");
    refreshedEditorManifest.dependencies[0].hashOrVersion = "editor-source-updated";
    database.UpsertManifest(refreshedEditorManifest, "Assets/Shaders/Hero.shader", ArtifactRecordStatus::UpToDate);

    EXPECT_EQ(database.GetIndexedSourceRecordCountForTesting(shader), 2u);
    const auto* editorRecord = database.Find(shader, "shader:Hero/Forward#0", "editor-windows");
    const auto* runtimeRecord = database.Find(shader, "shader:Hero/Forward#0", "win64");
    ASSERT_NE(editorRecord, nullptr);
    ASSERT_NE(runtimeRecord, nullptr);
    EXPECT_EQ(editorRecord->artifactPath, refreshedEditorManifest.subAssets[0].artifactPath);
    EXPECT_EQ(runtimeRecord->artifactPath, runtimeManifest.subAssets[0].artifactPath);

    const auto editorBuilt = database.BuildManifestForSource(shader, "editor-windows");
    ASSERT_TRUE(editorBuilt.has_value());
    ASSERT_EQ(editorBuilt->dependencies.size(), 1u);
    EXPECT_EQ(editorBuilt->dependencies[0].hashOrVersion, "editor-source-updated");

    const auto runtimeBuilt = database.BuildManifestForSource(shader, "win64");
    ASSERT_TRUE(runtimeBuilt.has_value());
    ASSERT_EQ(runtimeBuilt->dependencies.size(), 1u);
    EXPECT_EQ(runtimeBuilt->dependencies[0].hashOrVersion, "runtime-source");
}

TEST(AssetManifestTests, ArtifactDatabaseRepeatedLoadsReleaseLmdbReaders)
{
    using namespace NLS::Core;

    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_artifactdb_reader_release_" + NLS::Guid::New().ToString());
    const auto databasePath = root / "Library" / "ArtifactDB";
    const auto shader = MakeAssetId("32323232-3232-4232-8232-323232323232");
    const auto manifest = MakeManifest(
        shader,
        "shader:Hero/Forward#0",
        {
            MakeArtifact(shader, "shader:Hero/Forward#0", ArtifactType::Shader, "ShaderLoader", EditorArtifactPathForHash("dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd"))
        });

    ImportedAssetDB writer;
    writer.UpsertManifest(manifest, "Assets/Shaders/Hero.shader", ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(writer.Save(databasePath));

    for (size_t index = 0u; index < 256u; ++index)
    {
        ImportedAssetDB reader;
        ASSERT_TRUE(reader.Load(databasePath)) << "load iteration " << index;
        EXPECT_EQ(reader.FindBySource(shader).size(), 1u);
    }

    std::filesystem::remove_all(root);
}

TEST(AssetManifestTests, ArtifactDatabasePersistsRemovedSubAssetTombstones)
{
    using namespace NLS::Core;
    const auto source = MakeAssetId("11111111-1111-4111-8111-111111111111");
    auto manifest = MakeManifest(
        source,
        "mesh:Body",
        {MakeArtifact(
            source,
            "mesh:Body",
            ArtifactType::Mesh,
            "mesh",
            RuntimeArtifactPathForHash("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"))});
    manifest.removedSubAssets = {"mesh:Old"};
    manifest.objectIdentities = {{"node", "body", "node-7", "/Root/Body", "Body", "shape", false},
        {"mesh", "Old", {}, {}, "Old", "payload", true}};

    ImportedAssetDB database;
    database.UpsertManifest(manifest, "Assets/Models/Hero.gltf", ArtifactRecordStatus::UpToDate);
    const auto inMemory = database.BuildManifestForSource(source, "win64");
    ASSERT_TRUE(inMemory.has_value());
    ASSERT_TRUE(inMemory->IsRemovedSubAsset("mesh:Old"));

    const auto root = std::filesystem::temp_directory_path() /
        ("NullusArtifactTombstone-" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root);
    const auto path = root / "ArtifactDB";
    ASSERT_TRUE(database.Save(path));

    ImportedAssetDB restored;
    ASSERT_TRUE(restored.Load(path));
    const auto persisted = restored.BuildManifestForSource(source, "win64");
    ASSERT_TRUE(persisted.has_value());
    EXPECT_TRUE(persisted->IsRemovedSubAsset("mesh:Old"));
    EXPECT_EQ(persisted->objectIdentities, manifest.objectIdentities);
    NLS::Engine::RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(*persisted);
    const auto consumerId = MakeAssetId("22222222-2222-4222-8222-222222222222");
    auto consumer = MakeManifest(consumerId, "scene:main",
        {MakeArtifact(consumerId, "scene:main", ArtifactType::Scene, "scene", RuntimeArtifactPathForHash(std::string(64, 'b')))});
    AddAssetReferenceDependency(consumer.dependencies, source, {}, {},
        NLS::Engine::MakeLocalIdentifierInFile(source.GetGuid(), "mesh:Old"));
    builder.AddArtifactManifest(std::move(consumer));
    const auto rejected = builder.Build({{consumerId, "scene:main"}}, "win64");
    ASSERT_TRUE(rejected.diagnostics.HasErrors());
    const auto& items = rejected.diagnostics.GetItems();
    EXPECT_TRUE(std::any_of(items.begin(), items.end(), [](const auto& diagnostic)
    {
        return diagnostic.code == "runtime-manifest-removed-subasset" && diagnostic.subAssetKey == "mesh:Old";
    }));

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

TEST(AssetManifestTests, ModelIdentitySurvivesRenameReorderAndNeverReusesDeletedKeys)
{
    using namespace NLS::Render;
    const auto id = NLS::Core::AssetId::New();
    const auto imported = [&](bool reverse)
    {
        ImportedScene scene;
        scene.sourceAssetId = id;
        ImportedSceneNamedRecord body, door;
        body.sourceKey = reverse ? "mesh/1" : "mesh/0";
        body.name = reverse ? "Renamed body" : "Body";
        body.fingerprint = "body geometry";
        door.sourceKey = reverse ? "mesh/0" : "mesh/1";
        door.name = "Door"; door.sourceIdentity = "source-door";
        scene.meshes = reverse ? std::vector{door, body} : std::vector{body, door};
        ImportedSceneNode root, child;
        root.sourceKey = reverse ? "node/1" : "node/0"; root.name = reverse ? "Hero" : "Character";
        root.fingerprint = "root transform";
        child.sourceKey = reverse ? "node/0" : "node/1"; child.name = "Child";
        child.meshKey = body.sourceKey; child.parentKey = root.sourceKey;
        scene.nodes = {root, child};
        return scene;
    };
    std::string error;
    auto first = imported(false);
    ASSERT_TRUE(StabilizeModelSubAssetIdentities(first, nullptr, error)) << error;
    NLS::Core::ArtifactManifest previous;
    previous.objectIdentities = first.objectIdentities;
    auto reordered = imported(true);
    std::unordered_map<std::string, std::string> parserKeys;
    ASSERT_TRUE(StabilizeModelSubAssetIdentities(reordered, &previous, error, &parserKeys)) << error;
    EXPECT_EQ(reordered.meshes[1].sourceKey, first.meshes[0].sourceKey);
    EXPECT_EQ(parserKeys.at("mesh/1"), first.meshes[0].sourceKey);
    EXPECT_EQ(reordered.nodes[0].sourceKey, first.nodes[0].sourceKey);
    EXPECT_EQ(reordered.nodes[1].parentKey, first.nodes[0].sourceKey);
    EXPECT_EQ(reordered.nodes[1].meshKey, first.meshes[0].sourceKey);

    previous.objectIdentities = reordered.objectIdentities;
    auto removed = imported(true);
    removed.meshes.erase(removed.meshes.begin());
    ASSERT_TRUE(StabilizeModelSubAssetIdentities(removed, &previous, error)) << error;
    previous.objectIdentities = removed.objectIdentities;
    auto restored = imported(true);
    ASSERT_TRUE(StabilizeModelSubAssetIdentities(restored, &previous, error)) << error;
    EXPECT_NE(restored.meshes.front().sourceKey, first.meshes[1].sourceKey);
    EXPECT_EQ(restored.meshes[1].sourceKey, first.meshes[0].sourceKey);
}

TEST(AssetManifestTests, SpriteDependencySurvivesArtifactDatabaseAndPackClosure)
{
    using namespace NLS::Core;
    using namespace NLS::Engine;
    const auto root = std::filesystem::temp_directory_path() /
        ("NullusSubAssetDependency-" + NLS::Guid::New().ToString());
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup {root};

    const auto assetId = NLS::Core::AssetId::New();
    ArtifactWriteRequest request;
    request.sourceAssetId = assetId;
    request.importerId = "texture";
    request.targetPlatform = "win64";
    request.primarySubAssetKey = "texture:main";
    request.artifacts.emplace_back("texture:main", ArtifactType::Texture, "texture", "texture", std::vector<uint8_t> {1u});
    request.artifacts.emplace_back("sprite:hero", ArtifactType::Sprite, "sprite", "sprite", std::vector<uint8_t> {2u});
    request.artifacts.back().dependencies.push_back({AssetDependencyKind::ImportedArtifact, assetId.ToString(), "texture:main"});
    request.artifacts.emplace_back("mesh:hero", ArtifactType::Mesh, "mesh", "mesh", std::vector<uint8_t> {3u});
    request.artifacts.back().dependencies.push_back({AssetDependencyKind::ImportedArtifact, assetId.ToString(), "texture:main"});
    request.artifacts.back().dependencies.push_back({AssetDependencyKind::SourceFileHash, "source\tpart", "hash\nvalue"});

    ArtifactWriter writer(root / "Library/Staging", root / "Library/Artifacts");
    const auto published = writer.WriteAndCommit(request, nullptr);
    ASSERT_TRUE(published.committed);
    ImportedAssetDB database;
    database.UpsertManifest(published.manifest, "Assets/Hero.png", ArtifactRecordStatus::UpToDate);
    const auto databasePath = root / "Library/ArtifactDB";
    ASSERT_TRUE(database.Save(databasePath)) << database.GetLastError();
    ImportedAssetDB restored;
    ASSERT_TRUE(restored.Load(databasePath)) << restored.GetLastError();
    const auto manifest = restored.BuildManifestForSource(assetId, "win64");
    ASSERT_TRUE(manifest);
    const auto* restoredMesh = manifest->FindSubAsset("mesh:hero");
    ASSERT_NE(restoredMesh, nullptr);
    ASSERT_TRUE(restoredMesh->dependencies);
    EXPECT_EQ(*restoredMesh->dependencies, request.artifacts.back().dependencies);

    const RuntimeAssetRef sprite {assetId, "sprite:hero"};
    const RuntimeAssetRef texture {assetId, "texture:main"};
    RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(*manifest);
    const auto result = builder.Build({sprite}, "win64");
    ASSERT_FALSE(result.diagnostics.HasErrors());
    const RuntimeAssetDatabase runtime(result.manifest);
    const auto* spriteEntry = runtime.Resolve(sprite);
    ASSERT_NE(spriteEntry, nullptr);
    EXPECT_NE(runtime.Resolve(texture), nullptr);
    EXPECT_EQ(spriteEntry->dependencies, std::vector<RuntimeAssetRef> {texture});

    const RuntimeAssetRef mesh {assetId, "mesh:hero"};
    EXPECT_EQ(runtime.Resolve(mesh), nullptr);
    const auto meshResult = builder.Build({mesh}, "win64");
    ASSERT_FALSE(meshResult.diagnostics.HasErrors());
    const RuntimeAssetDatabase meshRuntime(meshResult.manifest);
    const auto* meshEntry = meshRuntime.Resolve(mesh);
    ASSERT_NE(meshEntry, nullptr);
    EXPECT_NE(meshRuntime.Resolve(texture), nullptr);
    EXPECT_EQ(meshEntry->dependencies, std::vector<RuntimeAssetRef> {texture});
    EXPECT_EQ(meshRuntime.Resolve(sprite), nullptr);

    const auto packed = builder.BuildAssetPacks({{"sprites", "", sprite}}, "win64");
    ASSERT_FALSE(packed.diagnostics.HasErrors());
    ASSERT_EQ(packed.manifest.assetPacks.size(), 1u);
    const auto& entries = packed.manifest.assetPacks.front().entries;
    const auto packedSprite = std::find_if(entries.begin(), entries.end(),
        [&](const auto& entry) { return entry.reference == sprite; });
    ASSERT_NE(packedSprite, entries.end());
    EXPECT_EQ(packedSprite->dependencies, std::vector<RuntimeAssetRef> {texture});
    EXPECT_NE(std::find_if(entries.begin(), entries.end(),
        [&](const auto& entry) { return entry.reference == texture; }), entries.end());
}

TEST(AssetManifestTests, LegacyArtifactRecordRequiresDependencyReimport)
{
    using namespace NLS::Core;
    using namespace NLS::Engine;
    const auto root = std::filesystem::temp_directory_path() /
        ("NullusLegacyArtifactDependencies-" + NLS::Guid::New().ToString());
    struct Cleanup
    {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }
    } cleanup {root};
    const auto id = NLS::Core::AssetId::New();
    auto manifest = MakeManifest(id, "mesh:main", {MakeArtifact(id, "mesh:main", ArtifactType::Mesh,
        "mesh", RuntimeArtifactPathForHash(std::string(64u, 'a')))});
    ImportedAssetDB database;
    database.UpsertManifest(manifest, "Assets/Hero.fbx", ArtifactRecordStatus::UpToDate);
    const auto path = root / "ArtifactDB";
    ASSERT_TRUE(database.Save(path)) << database.GetLastError();

    MDB_env* environment = nullptr;
    ASSERT_EQ(mdb_env_create(&environment), MDB_SUCCESS);
    std::unique_ptr<MDB_env, decltype(&mdb_env_close)> environmentOwner(environment, &mdb_env_close);
    ASSERT_EQ(mdb_env_set_maxdbs(environment, 8u), MDB_SUCCESS);
    ASSERT_EQ(mdb_env_open(environment, path.string().c_str(), 0u, 0664), MDB_SUCCESS);
    MDB_txn* transaction = nullptr;
    ASSERT_EQ(mdb_txn_begin(environment, nullptr, 0u, &transaction), MDB_SUCCESS);
    std::unique_ptr<MDB_txn, decltype(&mdb_txn_abort)> transactionOwner(transaction, &mdb_txn_abort);
    MDB_dbi records = 0u;
    ASSERT_EQ(mdb_dbi_open(transaction, "records", 0u, &records), MDB_SUCCESS);
    MDB_dbi meta = 0u;
    ASSERT_EQ(mdb_dbi_open(transaction, "meta", 0u, &meta), MDB_SUCCESS);
    ASSERT_TRUE(PutLmdbString(transaction, meta, "version", "5"));
    const auto key = id.ToString() + "\nmesh:main\nwin64";
    MDB_val keyValue {key.size(), const_cast<char*>(key.data())};
    MDB_val value {};
    ASSERT_EQ(mdb_get(transaction, records, &keyValue, &value), MDB_SUCCESS);
    const std::string encoded(static_cast<const char*>(value.mv_data), value.mv_size);
    size_t separator = 0u;
    for (size_t field = 0u; field < 16u; ++field)
    {
        separator = encoded.find('\t', separator);
        ASSERT_NE(separator, std::string::npos);
        ++separator;
    }
    ASSERT_TRUE(PutLmdbString(transaction, records, key, encoded.substr(0u, separator - 1u)));
    ASSERT_EQ(mdb_txn_commit(transactionOwner.release()), MDB_SUCCESS);
    environmentOwner.reset();

    ImportedAssetDB restored;
    ASSERT_TRUE(restored.Load(path)) << restored.GetLastError();
    const auto legacy = restored.BuildManifestForSource(id, "win64");
    ASSERT_TRUE(legacy);
    EXPECT_FALSE(legacy->HasCompleteArtifactDependencies());
    RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(*legacy);
    EXPECT_TRUE(builder.Build({{id, "mesh:main"}}, "win64").diagnostics.HasErrors());

    std::string error;
    const auto direct = ReadArtifactDatabaseManifest(path, id, "win64", &error);
    ASSERT_TRUE(direct) << error;
    EXPECT_FALSE(direct->HasCompleteArtifactDependencies());
    auto reimported = *legacy;
    reimported.subAssets.front().dependencies.emplace();
    ASSERT_TRUE(WriteArtifactDatabaseManifest(path, reimported, "Assets/Hero.fbx",
        ArtifactRecordStatus::UpToDate, &*legacy, &error)) << error;
    ASSERT_TRUE(restored.Load(path)) << restored.GetLastError();
    const auto migrated = restored.BuildManifestForSource(id, "win64");
    ASSERT_TRUE(migrated);
    EXPECT_TRUE(migrated->HasCompleteArtifactDependencies());
}

TEST(AssetManifestTests, PackagedReferencesRoundTripWithoutGuidsAndRejectInvalidPreloadData)
{
    using namespace NLS::Engine;
    using namespace NLS::Core;
    RuntimeAssetManifest manifest;
    manifest.schemaVersion = kPathNameManifestVersion;
    manifest.targetPlatform = "win64";
    const auto entry = [](std::string file, ArtifactType type)
    {
        RuntimeAssetManifestEntry item;
        item.filePath = std::move(file);
        item.localIdentifierInFile = 1;
        item.primary = true;
        item.artifactType = type;
        const auto hash = BuildArtifactStorageFileName(item.filePath);
        item.artifactPath = RuntimeArtifactPathForHash(hash);
        item.contentHash = "sha256:" + hash;
        return item;
    };
    auto scene = entry("level0", ArtifactType::Scene);
    auto prefab = entry("sharedassets/0", ArtifactType::Prefab);
    scene.dependencies = {prefab.Reference()};
    manifest.roots = {scene.Reference()};
    manifest.entries = {scene, prefab};
    manifest.preloadData.push_back({scene.Reference(), {prefab.Reference(), scene.Reference()}});
    manifest.assetPacks.push_back({"addons", "hd", {{prefab.Reference()}}});
    const auto text = SerializeRuntimeAssetManifest(manifest);
    EXPECT_EQ(text.find("assetId"), std::string::npos);
    EXPECT_EQ(text.find("loaderId"), std::string::npos);
    std::string error;
    const auto parsed = DeserializeRuntimeAssetManifest(text, &error);
    ASSERT_TRUE(parsed) << error;
    ASSERT_EQ(parsed->assetPacks.size(), 1u);
    ASSERT_EQ(parsed->assetPacks[0].entries.size(), 1u);
    EXPECT_EQ(parsed->assetPacks[0].entries[0].artifactPath, prefab.artifactPath);
    ASSERT_EQ(parsed->prefabEntries.size(), 1u);
    ASSERT_EQ(parsed->preloadData.size(), 1u);
    EXPECT_EQ(parsed->preloadData.front().objects, manifest.preloadData.front().objects);
    const RuntimeAssetDatabase database(*parsed);
    ASSERT_TRUE(database.Resolve(scene.Reference()));
    EXPECT_EQ(database.Resolve(scene.Reference())->dependencies, scene.dependencies);
    EXPECT_EQ(SerializeRuntimeAssetManifest(*parsed), text);

    auto invalid = manifest;
    invalid.preloadData.front().objects = {scene.Reference()};
    EXPECT_FALSE(DeserializeRuntimeAssetManifest(SerializeRuntimeAssetManifest(invalid), &error));
    EXPECT_NE(error.find("Preload"), std::string::npos);
    invalid = manifest;
    invalid.entries.pop_back();
    EXPECT_FALSE(DeserializeRuntimeAssetManifest(SerializeRuntimeAssetManifest(invalid), &error));
    invalid = manifest;
    invalid.entries.push_back(scene);
    EXPECT_FALSE(DeserializeRuntimeAssetManifest(SerializeRuntimeAssetManifest(invalid), &error));
    invalid = manifest;
    invalid.entries.front().contentHash = prefab.contentHash;
    EXPECT_FALSE(DeserializeRuntimeAssetManifest(SerializeRuntimeAssetManifest(invalid), &error));
    EXPECT_FALSE(DeserializeRuntimeAssetManifest(R"({"schemaVersion":900})", &error));
}

TEST(AssetManifestTests, GuidOnlyLookupUsesPublishedPrimaryAfterManifestRoundTrip)
{
    using namespace NLS::Engine;
    const auto id = NLS::Core::AssetId::New();
    RuntimeAssetManifest manifest;
    manifest.targetPlatform = "win64";
    RuntimeAssetManifestEntry mesh;
    mesh.assetId = id; mesh.subAssetKey = "mesh:child"; mesh.artifactType = NLS::Core::ArtifactType::Mesh;
    mesh.loaderId = "mesh";
    RuntimeAssetManifestEntry prefab = mesh;
    prefab.subAssetKey = "prefab:root"; prefab.artifactType = NLS::Core::ArtifactType::Prefab;
    prefab.loaderId = "prefab"; prefab.primary = true;
    manifest.entries = {mesh, prefab};
    auto restored = DeserializeRuntimeAssetManifest(SerializeRuntimeAssetManifest(manifest), nullptr);
    ASSERT_TRUE(restored);
    const RuntimeAssetDatabase database(std::move(*restored));
    ASSERT_NE(database.ResolvePrimary(id), nullptr);
    EXPECT_EQ(database.ResolvePrimary(id)->subAssetKey, prefab.subAssetKey);
}

TEST(AssetManifestTests, BuildManifestIncludesDependencyClosureForModelPrefab)
{
    using namespace NLS::Core;
    using namespace NLS::Engine;

    const auto model = MakeAssetId("22222222-2222-4222-8222-222222222222");
    const auto material = MakeAssetId("33333333-3333-4333-8333-333333333333");
    const auto texture = MakeAssetId("44444444-4444-4444-8444-444444444444");

    auto modelManifest = MakeManifest(model, "prefab:HeroScene", {
        MakeArtifact(model, "prefab:HeroScene", ArtifactType::Prefab, "prefab", RuntimeArtifactPathForHash("1111111111111111111111111111111111111111111111111111111111111111")),
        MakeArtifact(model, "mesh:body", ArtifactType::Mesh, "mesh", RuntimeArtifactPathForHash("2222222222222222222222222222222222222222222222222222222222222222")),
        MakeArtifact(model, "skeleton:hero", ArtifactType::Skeleton, "skeleton", RuntimeArtifactPathForHash("3333333333333333333333333333333333333333333333333333333333333333")),
        MakeArtifact(model, "skin:body", ArtifactType::Skin, "skin", RuntimeArtifactPathForHash("4444444444444444444444444444444444444444444444444444444444444444")),
        MakeArtifact(model, "animation:idle", ArtifactType::AnimationClip, "animation", RuntimeArtifactPathForHash("5555555555555555555555555555555555555555555555555555555555555555")),
        MakeArtifact(model, "morph-target:smile", ArtifactType::MorphTarget, "morph-target", RuntimeArtifactPathForHash("6666666666666666666666666666666666666666666666666666666666666666"))
    });
    modelManifest.dependencies.push_back({AssetDependencyKind::ImportedArtifact, material.ToString(), "material:body"});

    auto materialManifest = MakeManifest(material, "material:body", {
        MakeArtifact(material, "material:body", ArtifactType::Material, "material", RuntimeArtifactPathForHash("7777777777777777777777777777777777777777777777777777777777777777"))
    });
    materialManifest.dependencies.push_back({AssetDependencyKind::ImportedArtifact, texture.ToString(), "texture:basecolor"});

    auto textureManifest = MakeManifest(texture, "texture:basecolor", {
        MakeArtifact(texture, "texture:basecolor", ArtifactType::Texture, "texture", RuntimeArtifactPathForHash("8888888888888888888888888888888888888888888888888888888888888888"))
    });

    RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(modelManifest);
    builder.AddArtifactManifest(materialManifest);
    builder.AddArtifactManifest(textureManifest);

    const auto result = builder.Build({{model, "prefab:HeroScene"}}, "win64");

    ASSERT_FALSE(result.diagnostics.HasErrors());
    EXPECT_EQ(result.manifest.entries.size(), 8u);
    EXPECT_NE(RuntimeAssetDatabase(result.manifest).Resolve(model, "prefab:HeroScene"), nullptr);
    EXPECT_NE(RuntimeAssetDatabase(result.manifest).Resolve(model, "mesh:body"), nullptr);
    EXPECT_NE(RuntimeAssetDatabase(result.manifest).Resolve(model, "skeleton:hero"), nullptr);
    EXPECT_NE(RuntimeAssetDatabase(result.manifest).Resolve(model, "skin:body"), nullptr);
    EXPECT_NE(RuntimeAssetDatabase(result.manifest).Resolve(model, "animation:idle"), nullptr);
    EXPECT_NE(RuntimeAssetDatabase(result.manifest).Resolve(model, "morph-target:smile"), nullptr);
    EXPECT_NE(RuntimeAssetDatabase(result.manifest).Resolve(material, "material:body"), nullptr);
    EXPECT_NE(RuntimeAssetDatabase(result.manifest).Resolve(texture, "texture:basecolor"), nullptr);
}

TEST(AssetManifestTests, BuildManifestIncludesNestedPrefabDependencyClosure)
{
    using namespace NLS::Core;
    using namespace NLS::Engine;

    const auto parent = MakeAssetId("66666666-6666-4666-8666-666666666666");
    const auto child = MakeAssetId("77777777-7777-4777-8777-777777777777");

    auto parentManifest = MakeManifest(parent, "prefab:Parent", {
        MakeArtifact(parent, "prefab:Parent", ArtifactType::Prefab, "prefab", RuntimeArtifactPathForHash("1111111111111111111111111111111111111111111111111111111111111111"))
    });
    parentManifest.dependencies.push_back({AssetDependencyKind::NestedPrefab, child.ToString(), "prefab:Child"});

    auto childManifest = MakeManifest(child, "prefab:Child", {
        MakeArtifact(child, "prefab:Child", ArtifactType::Prefab, "prefab", RuntimeArtifactPathForHash("2222222222222222222222222222222222222222222222222222222222222222"))
    });

    RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(parentManifest);
    builder.AddArtifactManifest(childManifest);

    const auto result = builder.Build({{parent, "prefab:Parent"}}, "win64");

    ASSERT_FALSE(result.diagnostics.HasErrors());
    EXPECT_NE(RuntimeAssetDatabase(result.manifest).Resolve(parent, "prefab:Parent"), nullptr);
    EXPECT_NE(RuntimeAssetDatabase(result.manifest).Resolve(child, "prefab:Child"), nullptr);
}

TEST(AssetManifestTests, BuildManifestIncludesUiArtifactDependencyClosure)
{
    using namespace NLS::Core;
    using namespace NLS::Engine;

    const auto document = MakeAssetId("7a7a7a7a-7a7a-4a7a-8a7a-7a7a7a7a7a7a");
    const auto style = MakeAssetId("7b7b7b7b-7b7b-4b7b-8b7b-7b7b7b7b7b7b");
    const auto localization = MakeAssetId("7c7c7c7c-7c7c-4c7c-8c7c-7c7c7c7c7c7c");

    auto documentManifest = MakeManifest(document, "ui-document:HUD", {
        MakeArtifact(
            document,
            "ui-document:HUD",
            ArtifactType::VisualTreeAsset,
            "visual-tree-asset",
            RuntimeArtifactPathForHash("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"))
    });
    documentManifest.dependencies.push_back({
        AssetDependencyKind::ImportedArtifact,
        style.ToString(),
        "ui-style-sheet:HUD"
    });
    documentManifest.dependencies.push_back({
        AssetDependencyKind::ImportedArtifact,
        localization.ToString(),
        "localization:HUD"
    });

    const auto styleManifest = MakeManifest(style, "ui-style-sheet:HUD", {
        MakeArtifact(
            style,
            "ui-style-sheet:HUD",
            ArtifactType::UIStyleSheet,
            "ui-style-sheet",
            RuntimeArtifactPathForHash("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"))
    });
    const auto localizationManifest = MakeManifest(localization, "localization:HUD", {
        MakeArtifact(
            localization,
            "localization:HUD",
            ArtifactType::LocalizationTable,
            "localization",
            RuntimeArtifactPathForHash("cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc"))
    });

    RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(documentManifest);
    builder.AddArtifactManifest(styleManifest);
    builder.AddArtifactManifest(localizationManifest);

    const auto result = builder.Build({{document, "ui-document:HUD"}}, "win64");

    ASSERT_FALSE(result.diagnostics.HasErrors());
    ASSERT_EQ(result.manifest.entries.size(), 3u);

    const RuntimeAssetDatabase database(result.manifest);
    const auto* documentEntry = database.Resolve(document, "ui-document:HUD");
    const auto* styleEntry = database.Resolve(style, "ui-style-sheet:HUD");
    const auto* localizationEntry = database.Resolve(localization, "localization:HUD");
    ASSERT_NE(documentEntry, nullptr);
    ASSERT_NE(styleEntry, nullptr);
    ASSERT_NE(localizationEntry, nullptr);
    EXPECT_EQ(documentEntry->artifactType, ArtifactType::VisualTreeAsset);
    EXPECT_EQ(styleEntry->artifactType, ArtifactType::UIStyleSheet);
    EXPECT_EQ(localizationEntry->artifactType, ArtifactType::LocalizationTable);
    EXPECT_EQ(documentEntry->loaderId, "visual-tree-asset");
    EXPECT_EQ(styleEntry->loaderId, "ui-style-sheet");
    EXPECT_EQ(localizationEntry->loaderId, "localization");
    EXPECT_EQ(documentEntry->dependencies.size(), 2u);
    EXPECT_NE(
        std::find(
            documentEntry->dependencies.begin(),
            documentEntry->dependencies.end(),
            RuntimeAssetRef {style, "ui-style-sheet:HUD"}),
        documentEntry->dependencies.end());
    EXPECT_NE(
        std::find(
            documentEntry->dependencies.begin(),
            documentEntry->dependencies.end(),
            RuntimeAssetRef {localization, "localization:HUD"}),
        documentEntry->dependencies.end());

    const auto localIdentifier = NLS::Engine::MakeLocalIdentifierInFile(
        document.GetGuid(),
        "ui-document:HUD");
    EXPECT_EQ(database.ResolveByLocalIdentifierInFile(document, localIdentifier), documentEntry);
}

TEST(AssetManifestTests, BuildAssetPacksIncludeUiArtifactsAndVariants)
{
    using namespace NLS::Core;
    using namespace NLS::Engine;

    const auto document = MakeAssetId("7d7d7d7d-7d7d-4d7d-8d7d-7d7d7d7d7d7d");
    const auto style = MakeAssetId("7e7e7e7e-7e7e-4e7e-8e7e-7e7e7e7e7e7e");

    auto documentManifest = MakeManifest(document, "ui-document:Menu", {
        MakeArtifact(
            document,
            "ui-document:Menu",
            ArtifactType::VisualTreeAsset,
            "visual-tree-asset",
            RuntimeArtifactPathForHash("dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd"))
    });
    documentManifest.dependencies.push_back({
        AssetDependencyKind::LocalArtifactReference,
        style.ToString(),
        std::to_string(NLS::Engine::MakeLocalIdentifierInFile(style.GetGuid(), "ui-style-sheet:Menu"))
    });
    const auto styleManifest = MakeManifest(style, "ui-style-sheet:Menu", {
        MakeArtifact(
            style,
            "ui-style-sheet:Menu",
            ArtifactType::UIStyleSheet,
            "ui-style-sheet",
            RuntimeArtifactPathForHash("eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee"))
    });

    RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(documentManifest);
    builder.AddArtifactManifest(styleManifest);

    const auto result = builder.BuildAssetPacks(
        {
            {"ui", "desktop", {document, "ui-document:Menu"}},
            {"ui", "desktop", {style, "ui-style-sheet:Menu"}},
            {"ui", "mobile", {document, "ui-document:Menu"}}
        },
        "win64");

    ASSERT_FALSE(result.diagnostics.HasErrors());
    ASSERT_EQ(result.manifest.assetPacks.size(), 2u);
    ASSERT_EQ(result.manifest.assetPacks[0].packName, "ui");
    ASSERT_EQ(result.manifest.assetPacks[0].packVariant, "desktop");
    ASSERT_EQ(result.manifest.assetPacks[1].packName, "ui");
    ASSERT_EQ(result.manifest.assetPacks[1].packVariant, "mobile");

    for (const auto& pack : result.manifest.assetPacks)
    {
        ASSERT_EQ(pack.entries.size(), 2u);
        const auto documentEntry = std::find_if(
            pack.entries.begin(),
            pack.entries.end(),
            [](const RuntimeAssetPackEntry& entry)
            {
                return entry.artifactType == ArtifactType::VisualTreeAsset;
            });
        const auto styleEntry = std::find_if(
            pack.entries.begin(),
            pack.entries.end(),
            [](const RuntimeAssetPackEntry& entry)
            {
                return entry.artifactType == ArtifactType::UIStyleSheet;
            });
        ASSERT_NE(documentEntry, pack.entries.end());
        ASSERT_NE(styleEntry, pack.entries.end());
        EXPECT_EQ(documentEntry->loaderId, "visual-tree-asset");
        EXPECT_EQ(styleEntry->loaderId, "ui-style-sheet");
        EXPECT_TRUE(IsRuntimePackagedAssetPath(documentEntry->artifactPath));
        EXPECT_TRUE(IsRuntimePackagedAssetPath(styleEntry->artifactPath));
        EXPECT_EQ(documentEntry->contentHash, "sha256:" + document.ToString());
        EXPECT_EQ(styleEntry->contentHash, "sha256:" + style.ToString());
    }
}

TEST(AssetManifestTests, RuntimeManifestBuildSelectsArtifactManifestByTargetPlatform)
{
    using namespace NLS::Core;
    using namespace NLS::Engine;

    const auto model = MakeAssetId("68686868-6868-4868-8868-686868686868");

    auto winManifest = MakeManifest(model, "prefab:Hero", {
        MakeArtifact(model, "prefab:Hero", ArtifactType::Prefab, "prefab", RuntimeArtifactPathForHash("1111111111111111111111111111111111111111111111111111111111111111"))
    });
    winManifest.targetPlatform = "win64";
    winManifest.subAssets.front().targetPlatform = "win64";

    auto editorManifest = MakeManifest(model, "prefab:Hero", {
        MakeArtifact(model, "prefab:Hero", ArtifactType::Prefab, "prefab", RuntimeArtifactPathForHash("2222222222222222222222222222222222222222222222222222222222222222"))
    });
    editorManifest.targetPlatform = "editor-windows";
    editorManifest.subAssets.front().targetPlatform = "editor-windows";

    RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(winManifest);
    builder.AddArtifactManifest(editorManifest);

    const auto result = builder.Build({{model, "prefab:Hero"}}, "editor-windows");

    ASSERT_FALSE(result.diagnostics.HasErrors());
    const RuntimeAssetDatabase database(result.manifest);
    const auto* entry = database.Resolve(model, "prefab:Hero");
    ASSERT_NE(entry, nullptr);
    EXPECT_EQ(entry->artifactPath, RuntimeArtifactPathForHash("2222222222222222222222222222222222222222222222222222222222222222"));
}

TEST(AssetManifestTests, RuntimeManifestBuildRejectsMissingRootSubAsset)
{
    using namespace NLS::Core;
    using namespace NLS::Engine;

    const auto model = MakeAssetId("69696969-6969-4969-8969-696969696969");
    auto manifest = MakeManifest(model, "prefab:Hero", {
        MakeArtifact(model, "prefab:Hero", ArtifactType::Prefab, "prefab", RuntimeArtifactPathForHash("1111111111111111111111111111111111111111111111111111111111111111")),
        MakeArtifact(model, "mesh:body", ArtifactType::Mesh, "mesh", RuntimeArtifactPathForHash("2222222222222222222222222222222222222222222222222222222222222222"))
    });

    RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(manifest);

    const auto result = builder.Build({{model, "prefab:Missing"}}, "win64");

    ASSERT_TRUE(result.diagnostics.HasErrors());
    ASSERT_FALSE(result.diagnostics.GetItems().empty());
    EXPECT_EQ(result.diagnostics.GetItems().front().code, "runtime-manifest-missing-root-subasset");
    EXPECT_TRUE(result.manifest.entries.empty());
    EXPECT_TRUE(result.manifest.prefabEntries.empty());
}

TEST(AssetManifestTests, RuntimeManifestBuildRejectsSourceOnlyArtifactPathsAndIncompleteMetadata)
{
    using namespace NLS::Core;
    using namespace NLS::Engine;

    const auto model = MakeAssetId("70707070-7070-4070-8070-707070707070");
    auto manifest = MakeManifest(model, "prefab:Hero", {
        MakeArtifact(model, "prefab:Hero", ArtifactType::Prefab, "prefab", "Assets/Models/Hero.gltf")
    });

    RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(manifest);

    const auto result = builder.Build({{model, "prefab:Hero"}}, "win64");

    ASSERT_TRUE(result.diagnostics.HasErrors());
    ASSERT_FALSE(result.diagnostics.GetItems().empty());
    EXPECT_EQ(result.diagnostics.GetItems().front().code, "runtime-manifest-source-artifact-path");
    EXPECT_TRUE(result.manifest.entries.empty());
}

TEST(AssetManifestTests, RuntimeManifestBuildRejectsAuthoringPathsAndEmptyArtifactMetadata)
{
    using namespace NLS::Core;
    using namespace NLS::Engine;

    const auto sourceAsset = MakeAssetId("72727272-7272-4272-8272-727272727272");
    auto authoringPathManifest = MakeManifest(sourceAsset, "material:Hero", {
        MakeArtifact(sourceAsset, "material:Hero", ArtifactType::Material, "material", "Assets/Materials/Hero.mat")
    });

    RuntimeManifestBuilder authoringPathBuilder;
    authoringPathBuilder.AddArtifactManifest(authoringPathManifest);

    const auto authoringPathResult = authoringPathBuilder.Build({{sourceAsset, "material:Hero"}}, "win64");
    ASSERT_TRUE(authoringPathResult.diagnostics.HasErrors());
    ASSERT_FALSE(authoringPathResult.diagnostics.GetItems().empty());
    EXPECT_EQ(authoringPathResult.diagnostics.GetItems().front().code, "runtime-manifest-source-artifact-path");
    EXPECT_TRUE(authoringPathResult.manifest.entries.empty());

    const auto incomplete = MakeAssetId("73737373-7373-4373-8373-737373737373");
    auto incompleteManifest = MakeManifest(incomplete, "material:Hero", {
        MakeArtifact(incomplete, "material:Hero", ArtifactType::Material, "", RuntimeArtifactPathForHash("9999999999999999999999999999999999999999999999999999999999999999"))
    });
    incompleteManifest.subAssets.front().contentHash.clear();

    RuntimeManifestBuilder incompleteBuilder;
    incompleteBuilder.AddArtifactManifest(incompleteManifest);

    const auto incompleteResult = incompleteBuilder.Build({{incomplete, "material:Hero"}}, "win64");
    ASSERT_TRUE(incompleteResult.diagnostics.HasErrors());
    ASSERT_FALSE(incompleteResult.diagnostics.GetItems().empty());
    EXPECT_EQ(incompleteResult.diagnostics.GetItems().front().code, "runtime-manifest-incomplete-artifact-metadata");
    EXPECT_TRUE(incompleteResult.manifest.entries.empty());
}

TEST(AssetManifestTests, RuntimeManifestBuildRejectsAbsoluteAndTraversalArtifactPaths)
{
    using namespace NLS::Core;
    using namespace NLS::Engine;

    const auto absoluteAsset = MakeAssetId("75757575-7575-4575-8575-757575757575");
    auto absoluteManifest = MakeManifest(absoluteAsset, "material:Hero", {
        MakeArtifact(
            absoluteAsset,
            "material:Hero",
            ArtifactType::Material,
            "material",
            (std::filesystem::temp_directory_path() / "Hero.mat").generic_string())
    });

    RuntimeManifestBuilder absoluteBuilder;
    absoluteBuilder.AddArtifactManifest(absoluteManifest);
    const auto absoluteResult = absoluteBuilder.Build({{absoluteAsset, "material:Hero"}}, "win64");
    ASSERT_TRUE(absoluteResult.diagnostics.HasErrors());
    ASSERT_FALSE(absoluteResult.diagnostics.GetItems().empty());
    EXPECT_EQ(absoluteResult.diagnostics.GetItems().front().code, "runtime-manifest-source-artifact-path");

    const auto traversalAsset = MakeAssetId("76767676-7676-4676-8676-767676767676");
    auto traversalManifest = MakeManifest(traversalAsset, "material:Hero", {
        MakeArtifact(
            traversalAsset,
            "material:Hero",
            ArtifactType::Material,
            "material",
            "../Assets/Materials/Hero.mat")
    });

    RuntimeManifestBuilder traversalBuilder;
    traversalBuilder.AddArtifactManifest(traversalManifest);
    const auto traversalResult = traversalBuilder.Build({{traversalAsset, "material:Hero"}}, "win64");
    ASSERT_TRUE(traversalResult.diagnostics.HasErrors());
    ASSERT_FALSE(traversalResult.diagnostics.GetItems().empty());
    EXPECT_EQ(traversalResult.diagnostics.GetItems().front().code, "runtime-manifest-source-artifact-path");

    const auto driveRelativeAsset = MakeAssetId("77777777-7777-4777-8777-777777777777");
    auto driveRelativeManifest = MakeManifest(driveRelativeAsset, "material:Hero", {
        MakeArtifact(
            driveRelativeAsset,
            "material:Hero",
            ArtifactType::Material,
            "material",
            "C:Artifacts/Hero.mat")
    });

    RuntimeManifestBuilder driveRelativeBuilder;
    driveRelativeBuilder.AddArtifactManifest(driveRelativeManifest);
    const auto driveRelativeResult = driveRelativeBuilder.Build({{driveRelativeAsset, "material:Hero"}}, "win64");
    ASSERT_TRUE(driveRelativeResult.diagnostics.HasErrors());
    ASSERT_FALSE(driveRelativeResult.diagnostics.GetItems().empty());
    EXPECT_EQ(driveRelativeResult.diagnostics.GetItems().front().code, "runtime-manifest-source-artifact-path");
}

TEST(AssetManifestTests, RuntimeManifestBuildIncludesGeneratedPrefabSiblingArtifacts)
{
    using namespace NLS::Core;
    using namespace NLS::Engine;

    const auto model = MakeAssetId("74747474-7474-4474-8474-747474747474");
    auto manifest = MakeManifest(model, "prefab:Hero", {
        MakeArtifact(model, "prefab:Hero", ArtifactType::Prefab, "prefab", RuntimeArtifactPathForHash("1111111111111111111111111111111111111111111111111111111111111111")),
        MakeArtifact(model, "mesh:Body", ArtifactType::Mesh, "mesh", RuntimeArtifactPathForHash("2222222222222222222222222222222222222222222222222222222222222222")),
        MakeArtifact(model, "material:Body", ArtifactType::Material, "material", RuntimeArtifactPathForHash("3333333333333333333333333333333333333333333333333333333333333333"))
    });

    RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(manifest);

    const auto result = builder.Build({{model, "prefab:Hero"}}, "win64");

    ASSERT_FALSE(result.diagnostics.HasErrors());
    const RuntimeAssetDatabase database(result.manifest);
    EXPECT_NE(database.Resolve(model, "prefab:Hero"), nullptr);
    EXPECT_NE(database.Resolve(model, "mesh:Body"), nullptr);
    EXPECT_NE(database.Resolve(model, "material:Body"), nullptr);
}

TEST(AssetManifestTests, RuntimeManifestBuildIndexesGeneratedSiblingArtifactsByArtifactSourceAssetId)
{
    using namespace NLS::Core;
    using namespace NLS::Engine;

    const auto model = MakeAssetId("4a4a4a4a-4a4a-4a4a-8a4a-4a4a4a4a4a4a");
    const auto material = MakeAssetId("4b4b4b4b-4b4b-4b4b-8b4b-4b4b4b4b4b4b");

    auto materialArtifact = MakeArtifact(
        material,
        "material:Body",
        ArtifactType::Material,
        "material",
        RuntimeArtifactPathForHash("3333333333333333333333333333333333333333333333333333333333333333"));

    auto manifest = MakeManifest(model, "prefab:Hero", {
        MakeArtifact(model, "prefab:Hero", ArtifactType::Prefab, "prefab", RuntimeArtifactPathForHash("1111111111111111111111111111111111111111111111111111111111111111")),
        MakeArtifact(model, "mesh:Body", ArtifactType::Mesh, "mesh", RuntimeArtifactPathForHash("2222222222222222222222222222222222222222222222222222222222222222")),
        materialArtifact
    });

    RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(manifest);

    const auto result = builder.Build({{model, "prefab:Hero"}}, "win64");

    ASSERT_FALSE(result.diagnostics.HasErrors());
    const RuntimeAssetDatabase database(result.manifest);
    EXPECT_NE(database.Resolve(model, "prefab:Hero"), nullptr);
    EXPECT_NE(database.Resolve(model, "mesh:Body"), nullptr);
    EXPECT_NE(database.Resolve(material, "material:Body"), nullptr);
    EXPECT_EQ(database.Resolve(model, "material:Body"), nullptr);
}

TEST(AssetManifestTests, RuntimeManifestBuildRejectsArtifactTargetPlatformMismatch)
{
    using namespace NLS::Core;
    using namespace NLS::Engine;

    const auto model = MakeAssetId("71717171-7171-4171-8171-717171717171");
    auto manifest = MakeManifest(model, "prefab:Hero", {
        MakeArtifact(model, "prefab:Hero", ArtifactType::Prefab, "prefab", RuntimeArtifactPathForHash("1111111111111111111111111111111111111111111111111111111111111111"))
    });
    manifest.subAssets.front().targetPlatform = "editor-windows";

    RuntimeManifestBuilder builder;
    builder.AddArtifactManifest(manifest);

    const auto result = builder.Build({{model, "prefab:Hero"}}, "win64");

    ASSERT_TRUE(result.diagnostics.HasErrors());
    ASSERT_FALSE(result.diagnostics.GetItems().empty());
    EXPECT_EQ(result.diagnostics.GetItems().front().code, "runtime-manifest-artifact-platform-mismatch");
    EXPECT_TRUE(result.manifest.entries.empty());
}

TEST(AssetManifestTests, RuntimeResolverRejectsSourceOnlyPaths)
{
    using namespace NLS::Engine;

    EXPECT_FALSE(IsRuntimePackagedAssetPath("Assets/Models/Hero.gltf"));
    EXPECT_FALSE(IsRuntimePackagedAssetPath("Assets/Models/Hero.glb"));
    EXPECT_FALSE(IsRuntimePackagedAssetPath("Assets/Models/Hero.fbx"));
    EXPECT_FALSE(IsRuntimePackagedAssetPath("Assets/Models/Hero.obj"));
    EXPECT_FALSE(IsRuntimePackagedAssetPath("Assets/UI/HUD.ui"));
    EXPECT_FALSE(IsRuntimePackagedAssetPath("Assets/UI/Theme.style"));
    EXPECT_FALSE(IsRuntimePackagedAssetPath("Assets/Localization/Strings.loc"));
    EXPECT_FALSE(IsRuntimePackagedAssetPath("Assets/Models/Hero.gltf.meta"));
    EXPECT_FALSE(IsRuntimePackagedAssetPath("Library/SourceAssetDatabase.json"));
    EXPECT_FALSE(IsRuntimePackagedAssetPath("Artifacts/material1023"));
    EXPECT_FALSE(IsRuntimePackagedAssetPath("../Artifacts/Hero/1111111111111111111111111111111111111111111111111111111111111111"));
    EXPECT_FALSE(IsRuntimePackagedAssetPath("/Artifacts/Hero/1111111111111111111111111111111111111111111111111111111111111111"));
    EXPECT_FALSE(IsRuntimePackagedAssetPath("../" + RuntimeArtifactPathForHash("1111111111111111111111111111111111111111111111111111111111111111")));
    EXPECT_FALSE(IsRuntimePackagedAssetPath("/" + RuntimeArtifactPathForHash("1111111111111111111111111111111111111111111111111111111111111111")));
    EXPECT_TRUE(IsRuntimePackagedAssetPath(RuntimeArtifactPathForHash("1111111111111111111111111111111111111111111111111111111111111111")));
}

TEST(AssetManifestTests, SceneMaterialBindingsRequireObjectReferenceIdentity)
{
    using namespace NLS::Core;
    using namespace NLS::Engine;
    using namespace NLS::Engine;
    using namespace NLS::Engine;

    const auto material = MakeAssetId("56565656-5656-4656-8656-565656565656");

    RuntimeAssetManifest manifest;
    manifest.entries.push_back({
        material,
        "material:logo",
        ArtifactType::Material,
        "material",
        RuntimeArtifactPathForHash("c60d974c2b7848cc361ca9d7562fc367637856a8de4f7a0bc5136b6015046f55"),
        "sha256:logo",
        {}
    });

    RuntimeAssetDatabase database(manifest);

    PrefabArtifact prefab;
    ObjectRecord meshRenderer;
    meshRenderer.id = ObjectId(NLS::Guid::Parse("57575757-5757-4757-8757-575757575757"));
    meshRenderer.localIdentifierInFile = MakeLocalIdentifierInFile(meshRenderer.id);
    meshRenderer.typeName = "NLS::Engine::MeshRenderer";
    meshRenderer.debugName = "String MeshRenderer";
    meshRenderer.properties.push_back({"materials", PropertyValue::Array({
        PropertyValue::String("Materials/Logo.mat")
    })});
    prefab.graph.objects.push_back(std::move(meshRenderer));

    const auto bindings = ResolveSceneRendererMaterialBindings(prefab, database);
    ASSERT_EQ(bindings.size(), 1u);
    EXPECT_FALSE(bindings.front().reference.assetId.IsValid());
    EXPECT_TRUE(bindings.front().reference.subAssetKey.empty());
    EXPECT_FALSE(bindings.front().resolved);
    EXPECT_TRUE(bindings.front().artifactPath.empty());
}
