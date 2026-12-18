#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <stdexcept>
#include <string>
#include <vector>

#include "Assets/AssetMeta.h"
#include "Assets/ContentHash.h"
#include "Assets/SourceAssetDB.h"
#include "Assets/SourceAssetScanner.h"
#include "Guid.h"

namespace
{

std::filesystem::path MakeTestRoot(const char* tag)
{
    const auto root =
        std::filesystem::temp_directory_path() / ("nullus_source_db_" + std::string(tag) + "_" + NLS::Guid::New().ToString());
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

std::filesystem::path DbDir(const std::filesystem::path& root)
{
    return root / "Library" / "SourceAssetDB";
}

std::vector<std::filesystem::path> AssetRoots(const std::filesystem::path& root)
{
    return { root / "Assets" };
}

}

TEST(SourceAssetDBTests, WorkerReadsAnExistingCatalogWithoutScanningOrCreatingOne)
{
    const auto root = MakeTestRoot("observer");
    const auto directory = DbDir(root);
    const auto path = root / "Assets" / "Item.gltf";
    WriteTextFile(path, R"({"asset":{"version":"2.0"}})");
    NLS::Core::SourceAssetDB database;
    std::string error;
    EXPECT_FALSE(database.Open(directory, &error, true));
    EXPECT_FALSE(std::filesystem::exists(directory));
    ASSERT_TRUE(database.Open(directory, &error)) << error;
    const auto result = database.Refresh(AssetRoots(root));
    ASSERT_TRUE(result.ok);
    const auto id = database.Read().GetGUID(path);
    ASSERT_TRUE(id);
    database.Close();

    ASSERT_TRUE(database.Open(directory, &error, true)) << error;
    EXPECT_EQ(database.Read().GetGUID(path), id);
    database.CloseEnvironment();
    EXPECT_EQ(database.RefreshVersion(), result.refreshVersion);
    const auto added = root / "Assets" / "New.gltf";
    WriteTextFile(added, "{}");
    EXPECT_FALSE(database.Refresh(AssetRoots(root)).ok);
    EXPECT_FALSE(std::filesystem::exists(NLS::Core::GetAssetMetaPath(added)));
    EXPECT_FALSE(database.Read().GetGUID(added));
    EXPECT_EQ(database.RefreshVersion(), result.refreshVersion);
    database.Close();
    std::filesystem::remove_all(root);
}

TEST(SourceAssetDBTests, RefreshCreatesMetaAndStableGuids)
{
    const auto root = MakeTestRoot("create");
    const auto assetPath = root / "Assets" / "Models" / "Hero.gltf";
    WriteTextFile(assetPath, R"({"asset":{"version":"2.0"}})");

    NLS::Core::SourceAssetDB db;
    std::string error;
    ASSERT_TRUE(db.Open(DbDir(root), &error)) << error;

    const auto first = db.Refresh(AssetRoots(root));
    ASSERT_TRUE(first.ok) << first.diagnostics.size();
    ASSERT_EQ(first.changes.added.size(), 1u);

    const auto metaPath = NLS::Core::GetAssetMetaPath(assetPath);
    ASSERT_TRUE(std::filesystem::exists(metaPath));
    const auto meta = NLS::Core::AssetMeta::Load(metaPath);
    ASSERT_TRUE(meta.has_value());
    EXPECT_TRUE(meta->id.IsValid());

    NLS::Core::AssetId guid;
    {
        auto txn = db.Read();
        const auto found = txn.GetGUID(assetPath);
        ASSERT_TRUE(found.has_value());
        guid = *found;
        EXPECT_EQ(guid, meta->id);
        const auto roundtrip = txn.GetPath(guid);
        ASSERT_TRUE(roundtrip.has_value());
        EXPECT_EQ(NLS::Core::NormalizeAssetPath(*roundtrip), NLS::Core::NormalizeAssetPath(assetPath));
        EXPECT_FALSE(txn.GetAssetHash(assetPath).value_or("").empty());
    }

    const auto second = db.Refresh(AssetRoots(root));
    ASSERT_TRUE(second.ok);
    EXPECT_TRUE(second.changes.added.empty());
    EXPECT_TRUE(second.changes.changed.empty());
    EXPECT_GT(second.refreshVersion, first.refreshVersion);
    {
        auto txn2 = db.Read();
        ASSERT_TRUE(txn2.GetGUID(assetPath).has_value());
        EXPECT_EQ(*txn2.GetGUID(assetPath), guid);
    }

    db.Close();
    std::filesystem::remove_all(root);
}

TEST(SourceAssetDBTests, MovePreservesReverseIndexAndExistingReaders)
{
    using namespace NLS::Core;
    const auto root = MakeTestRoot("move");
    const auto original = root / "Assets" / "Original.txt";
    const auto moved = root / "Assets" / "Renamed.txt";
    WriteTextFile(original, "data");
    SourceAssetDB db;
    ASSERT_TRUE(db.Open(DbDir(root)));
    const auto first = db.Refresh(AssetRoots(root));
    ASSERT_TRUE(first.ok);
    EXPECT_EQ(db.RefreshVersion(), first.refreshVersion);
    {
        auto before = db.Read();
        const auto guid = before.GetGUID(original);
        ASSERT_TRUE(guid);
        std::filesystem::rename(original, moved);
        std::filesystem::rename(GetAssetMetaPath(original), GetAssetMetaPath(moved));
        ASSERT_TRUE(db.Refresh(AssetRoots(root)).ok);
        auto after = db.Read();
        EXPECT_EQ(before.GetPath(*guid), original);
        EXPECT_EQ(after.GetPath(*guid), moved);
        EXPECT_EQ(after.GetGUID(moved), guid);
        EXPECT_FALSE(after.GetGUID(original));
        EXPECT_FALSE(after.GetPathForDeleted(*guid));
        EXPECT_FALSE(after.GetGUIDForDeleted(original));
    }
    db.Close();
    std::filesystem::remove_all(root);
}

TEST(SourceAssetDBTests, EarlierCopyDoesNotReplaceKnownOwnerAndDeletedPathsRecover)
{
    using namespace NLS::Core;
    const auto root = MakeTestRoot("recovery");
    const auto owner = root / "Assets" / "Z.txt";
    const auto copy = root / "Assets" / "A.txt";
    WriteTextFile(owner, "owner");
    SourceAssetDB db;
    ASSERT_TRUE(db.Open(DbDir(root)));
    ASSERT_TRUE(db.Refresh(AssetRoots(root)).ok);
    const auto guid = db.Read().GetGUID(owner);
    ASSERT_TRUE(guid);
    WriteTextFile(copy, "copy");
    std::filesystem::copy_file(GetAssetMetaPath(owner), GetAssetMetaPath(copy));
    ASSERT_TRUE(db.Refresh(AssetRoots(root)).ok);
    EXPECT_EQ(db.Read().GetGUID(owner), guid);
    EXPECT_NE(db.Read().GetGUID(copy), guid);
    std::filesystem::remove(owner);
    ASSERT_TRUE(db.Refresh(AssetRoots(root)).ok);
    EXPECT_EQ(db.Read().GetGUIDForDeleted(owner), guid);
    WriteTextFile(owner, "owner");
    ASSERT_TRUE(db.Refresh(AssetRoots(root)).ok);
    EXPECT_EQ(db.Read().GetPath(*guid), owner);
    EXPECT_EQ(db.Read().GetGUID(owner), guid);
    EXPECT_FALSE(db.Read().GetGUIDForDeleted(owner));
    EXPECT_FALSE(db.Read().GetPathForDeleted(*guid));
    ASSERT_TRUE(AssetMeta::Load(GetAssetMetaPath(owner)));
    EXPECT_EQ(AssetMeta::Load(GetAssetMetaPath(owner))->id, *guid);
    db.Close();
    std::filesystem::remove_all(root);
}

TEST(SourceAssetDBTests, FailedScanPreservesGenerationAndDoesNotCreateMetadata)
{
    using namespace NLS::Core;
    const auto root = MakeTestRoot("abort");
    SourceAssetDB db;
    ASSERT_TRUE(db.Open(DbDir(root)));
    const auto first = db.Refresh(AssetRoots(root));
    ASSERT_TRUE(first.ok);
    const auto path = root / "Assets" / "new.txt";
    WriteTextFile(path, "data");
    auto roots = AssetRoots(root);
    roots.push_back(root / "missing");
    EXPECT_FALSE(db.Refresh(roots).ok);
    EXPECT_EQ(db.RefreshVersion(), first.refreshVersion);
    EXPECT_FALSE(db.Read().GetGUID(path));
    EXPECT_FALSE(std::filesystem::exists(GetAssetMetaPath(path)));
    db.Close();
    std::filesystem::remove_all(root);
}

TEST(SourceAssetDBTests, TargetedRefreshDoesNotTouchUnrequestedSources)
{
    using namespace NLS::Core;
    const auto root = MakeTestRoot("targeted");
    const auto first = root / "Assets" / "first.txt";
    const auto second = root / "Assets" / "second.txt";
    const auto unrelated = root / "Assets" / "unrelated.txt";
    WriteTextFile(first, "first");
    WriteTextFile(second, "second");
    SourceAssetDB db;
    ASSERT_TRUE(db.Open(DbDir(root)));
    const std::vector<SourceAssetRoot> mounts{{root / "Assets", false, {}}};
    const auto initial = db.Refresh(mounts);
    ASSERT_TRUE(initial.ok);
    ASSERT_NE(initial.FindByPath(second), nullptr);
    const auto secondId = initial.FindByPath(second)->id;
    std::filesystem::remove(second);
    WriteTextFile(unrelated, "untouched");
    WriteTextFile(first, "modified");
    BumpMtime(first);
    const auto before = db.HashCalculationsForTesting();
    const std::vector<std::filesystem::path> paths{first, first};
    const auto update = db.Refresh(mounts, paths);
    ASSERT_TRUE(update.ok);
    EXPECT_EQ(update.changes.changed.size(), 1u);
    EXPECT_TRUE(update.changes.removed.empty());
    EXPECT_NE(update.FindById(secondId), nullptr);
    EXPECT_EQ(update.FindByPath(unrelated), nullptr);
    EXPECT_EQ(db.HashCalculationsForTesting(), before + 1);
    EXPECT_FALSE(std::filesystem::exists(GetAssetMetaPath(unrelated)));
    EXPECT_TRUE(std::filesystem::exists(GetAssetMetaPath(second)));
    const auto full = db.Refresh(mounts);
    ASSERT_TRUE(full.ok);
    EXPECT_EQ(full.FindById(secondId), nullptr);
    EXPECT_NE(full.FindByPath(unrelated), nullptr);
    db.Close();
    std::filesystem::remove_all(root);
}

#if defined(NLS_ENABLE_TEST_HOOKS)
TEST(SourceAssetDBTests, ConcurrentRewriteIsRehashedAndFailedReadKeepsTheCommittedHash)
{
    using namespace NLS::Core;
    const auto root = MakeTestRoot("race");
    const auto path = root / "Assets" / "changed.txt";
    WriteTextFile(path, "before");
    SourceAssetDB db;
    ASSERT_TRUE(db.Open(DbDir(root)));
    ASSERT_TRUE(db.Refresh(AssetRoots(root)).ok);
    const auto first = db.Read().GetAssetHash(path);
    ASSERT_TRUE(first);
    WriteTextFile(path, "new");
    BumpMtime(path);
    bool changed = false;
    db.SetAfterHashForTesting([&](const auto& current)
                              {
        if (current != path || changed)
            return;
        changed = true;
        const auto stamp = std::filesystem::last_write_time(path);
        WriteTextFile(path, "newer");
        std::filesystem::last_write_time(path, stamp + std::chrono::seconds(2)); });
    const auto updated = db.Refresh(AssetRoots(root));
    ASSERT_TRUE(updated.ok);
    ASSERT_TRUE(changed);
    const auto stable = db.Read().GetAssetHash(path);
    EXPECT_NE(stable, first);
    EXPECT_EQ(stable, HashContentFile(path));

    WriteTextFile(path, "unreadable");
    BumpMtime(path);
    db.SetAfterHashForTesting([](const auto&)
                              { throw std::runtime_error("read failed"); });
    const auto failed = db.Refresh(AssetRoots(root));
    EXPECT_FALSE(failed.ok);
    EXPECT_EQ(db.RefreshVersion(), updated.refreshVersion);
    EXPECT_EQ(db.Read().GetAssetHash(path), stable);
    db.SetAfterHashForTesting({});
    ASSERT_TRUE(db.Refresh(AssetRoots(root)).ok);
    EXPECT_EQ(db.Read().GetAssetHash(path), HashContentFile(path));
    db.Close();
    std::filesystem::remove_all(root);
}
#endif

TEST(SourceAssetDBTests, ParallelRefreshHashesEachChangedSourceOnce)
{
    using namespace NLS::Core;
    const auto root = MakeTestRoot("parallel");
    constexpr size_t count = 48;
    for (size_t i = 0; i < count; ++i)
        WriteTextFile(root / "Assets" / (std::to_string(i) + ".txt"), std::to_string(i));

    SourceAssetDB db;
    ASSERT_TRUE(db.Open(DbDir(root)));
    const auto first = db.Refresh(AssetRoots(root));
    ASSERT_TRUE(first.ok);
    ASSERT_EQ(first.records.size(), count);
    for (const auto& row : first.records)
    {
        EXPECT_EQ(row.assetHash, HashContentFile(row.record.absolutePath));
        EXPECT_EQ(row.metaFileHash, HashContentFile(row.record.metaPath));
    }
    const auto initial = db.HashCalculationsForTesting();
    EXPECT_EQ(initial, 2u * count);
    ASSERT_TRUE(db.Refresh(AssetRoots(root)).ok);
    EXPECT_EQ(db.HashCalculationsForTesting(), initial);
    const auto path = root / "Assets" / "23.txt";
    WriteTextFile(path, "changed");
    BumpMtime(path);
    const auto refreshed = db.Refresh(AssetRoots(root));
    ASSERT_TRUE(refreshed.ok);
    ASSERT_EQ(refreshed.changes.changed.size(), 1u);
    EXPECT_EQ(refreshed.changes.changed.front(), path);
    EXPECT_EQ(db.HashCalculationsForTesting(), initial + 1);
    db.Close();
    std::filesystem::remove_all(root);
}

TEST(SourceAssetDBTests, ValidationReusesOnlyUnchangedInputsFromTheSameScan)
{
    using namespace NLS::Core;
    const auto root = MakeTestRoot("validation");
    const auto source = root / "Assets" / "scene.gltf";
    const auto buffer = root / "Assets" / "scene.bin";
    const auto missing = root / "Assets" / "untracked.bin";
    WriteTextFile(source, "source");
    WriteTextFile(buffer, "buffer");
    const std::vector<SourceAssetRoot> mounts{{root / "Assets", false, {}}};
    const std::vector<std::filesystem::path> files{source, buffer, source, missing};
    SourceAssetScanner scanner;
    EXPECT_TRUE(scanner.ReadCurrentHashes(DbDir(root), files).empty());
    EXPECT_FALSE(std::filesystem::exists(DbDir(root)));
    const auto scan = scanner.RefreshAndWait(DbDir(root), mounts);
    ASSERT_TRUE(scan.ok);
    WriteTextFile(missing, "untracked");
    const auto hashes = scanner.ReadCurrentHashes(DbDir(root), files);
    ASSERT_EQ(hashes.size(), 2u);
    EXPECT_EQ(hashes.at(source), HashContentFile(source));
    EXPECT_EQ(hashes.at(buffer), HashContentFile(buffer));

    WriteTextFile(buffer, "edited");
    BumpMtime(buffer);
    const auto changed = scanner.ReadCurrentHashes(DbDir(root), files);
    ASSERT_EQ(changed.size(), 1u);
    EXPECT_EQ(changed.at(source), hashes.at(source));
    std::filesystem::remove(source);
    EXPECT_TRUE(scanner.ReadCurrentHashes(DbDir(root), files).empty());
    EXPECT_TRUE(scanner.IsCurrent(DbDir(root), scan.refreshVersion));
    std::filesystem::remove_all(root);
}

TEST(SourceAssetDBTests, ScannerKeepsConcurrentRequestsAndProjectsIsolated)
{
    using namespace NLS::Core;
    const auto root = MakeTestRoot("scanner");
    const auto other = MakeTestRoot("other");
    const std::vector<SourceAssetRoot> mounts{{root / "Assets", false, {}}};
    const std::vector<SourceAssetRoot> otherMounts{{other / "Assets", true, "pkg"}};
    const auto isolated = other / "Assets" / "0.txt";
    WriteTextFile(isolated, "read only");
    SourceAssetScanner scanner;
    std::vector<std::future<SourceAssetDBRefreshResult>> pending;
    constexpr size_t count = 8;
    for (size_t i = 0; i < count; ++i)
    {
        const auto path = root / "Assets" / (std::to_string(i) + ".txt");
        WriteTextFile(path, "project");
        const auto request = [&, path]
        {
            return scanner.RefreshAndWait(DbDir(root), mounts, std::span(&path, 1));
        };
        pending.push_back(std::async(std::launch::async, request));
    }
    const auto second = scanner.RefreshAndWait(DbDir(other), otherMounts);
    ASSERT_TRUE(second.ok);
    ASSERT_EQ(second.records.size(), 1u);
    EXPECT_TRUE(second.records.front().record.readOnly);
    EXPECT_FALSE(std::filesystem::exists(GetAssetMetaPath(isolated)));
    uint64_t newest = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const auto result = pending[i].get();
        ASSERT_TRUE(result.ok);
        newest = std::max(newest, result.refreshVersion);
        EXPECT_NE(result.FindByPath(root / "Assets" / (std::to_string(i) + ".txt")), nullptr);
        EXPECT_EQ(result.FindByPath(isolated), nullptr);
    }
    const auto complete = scanner.RefreshAndWait(DbDir(root), mounts);
    ASSERT_TRUE(complete.ok);
    EXPECT_GT(complete.refreshVersion, newest);
    EXPECT_EQ(complete.records.size(), count);
    EXPECT_TRUE(complete.changes.added.empty());
    std::filesystem::remove_all(root);
    std::filesystem::remove_all(other);
}

TEST(SourceAssetDBTests, SourceOnlyMoveRestoresOrphanGuidAndSettings)
{
    using namespace NLS::Core;
    const auto root = MakeTestRoot("orphan");
    const auto original = root / "Assets" / "Original.png";
    const auto renamed = root / "Assets" / "Moved" / "Renamed.png";
    WriteTextFile(original, "texture");
    auto metadata = AssetMeta::CreateForAsset(original);
    metadata.settings["MIN_FILTER"] = "9729";
    ASSERT_TRUE(metadata.Save(GetAssetMetaPath(original)));
    SourceAssetDB db;
    ASSERT_TRUE(db.Open(DbDir(root)));
    ASSERT_TRUE(db.Refresh(AssetRoots(root)).ok);
    const auto owner = db.Read().GetGUID(original);
    ASSERT_TRUE(owner);
    std::filesystem::create_directories(renamed.parent_path());
    std::filesystem::rename(original, renamed);
    const auto result = db.Refresh(AssetRoots(root));
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(db.Read().GetPath(*owner), renamed);
    EXPECT_FALSE(db.Read().GetGUIDForDeleted(original));
    const auto restored = AssetMeta::Load(GetAssetMetaPath(renamed));
    ASSERT_TRUE(restored);
    EXPECT_EQ(restored->id, *owner);
    EXPECT_EQ(restored->settings.at("MIN_FILTER"), "9729");
    EXPECT_FALSE(std::filesystem::exists(GetAssetMetaPath(original)));
    const auto again = db.Refresh(AssetRoots(root));
    ASSERT_TRUE(again.ok);
    EXPECT_TRUE(again.changes.changed.empty());
    db.Close();
    std::filesystem::remove_all(root);
}

TEST(SourceAssetDBTests, MatchingCopiesCannotClaimAnAmbiguousOrphan)
{
    using namespace NLS::Core;
    const auto root = MakeTestRoot("ambiguous");
    const auto original = root / "Assets" / "Original.txt";
    const auto first = root / "Assets" / "First.txt";
    const auto second = root / "Assets" / "Second.txt";
    WriteTextFile(original, "shared");
    SourceAssetDB db;
    ASSERT_TRUE(db.Open(DbDir(root)));
    ASSERT_TRUE(db.Refresh(AssetRoots(root)).ok);
    const auto owner = db.Read().GetGUID(original);
    ASSERT_TRUE(owner);
    std::filesystem::rename(original, first);
    std::filesystem::copy_file(first, second);
    ASSERT_TRUE(db.Refresh(AssetRoots(root)).ok);
    EXPECT_NE(db.Read().GetGUID(first), owner);
    EXPECT_NE(db.Read().GetGUID(second), owner);
    EXPECT_NE(db.Read().GetGUID(first), db.Read().GetGUID(second));
    EXPECT_EQ(db.Read().GetGUIDForDeleted(original), owner);
    db.Close();
    std::filesystem::remove_all(root);
}

TEST(SourceAssetDBTests, CaseOnlyRenameRetainsOneLiveIdentity)
{
    using namespace NLS::Core;
    const auto root = MakeTestRoot("lettercase");
    const auto original = root / "Assets" / "Icon.txt";
    const auto renamed = root / "Assets" / "icon.txt";
    const auto temporary = root / "Assets" / "moving.txt";
    WriteTextFile(original, "icon");
    SourceAssetDB db;
    ASSERT_TRUE(db.Open(DbDir(root)));
    ASSERT_TRUE(db.Refresh(AssetRoots(root)).ok);
    const auto owner = db.Read().GetGUID(original);
    ASSERT_TRUE(owner);
    std::filesystem::rename(original, temporary);
    std::filesystem::rename(GetAssetMetaPath(original), GetAssetMetaPath(temporary));
    std::filesystem::rename(temporary, renamed);
    std::filesystem::rename(GetAssetMetaPath(temporary), GetAssetMetaPath(renamed));
    const auto result = db.Refresh(AssetRoots(root));
    ASSERT_TRUE(result.ok);
    ASSERT_EQ(result.records.size(), 1u);
    EXPECT_EQ(db.Read().GetGUID(renamed), owner);
    EXPECT_EQ(db.Read().GetPath(*owner), renamed);
    EXPECT_FALSE(db.Read().GetPathForDeleted(*owner));
    db.Close();
    std::filesystem::remove_all(root);
}

TEST(SourceAssetDBTests, SecondRefreshReusesHashes)
{
    const auto root = MakeTestRoot("reuse");
    WriteTextFile(root / "Assets" / "a.txt", "alpha");
    WriteTextFile(root / "Assets" / "sub" / "b.txt", "beta");

    NLS::Core::SourceAssetDB db;
    std::string error;
    ASSERT_TRUE(db.Open(DbDir(root), &error)) << error;

    const auto first = db.Refresh(AssetRoots(root));
    ASSERT_TRUE(first.ok) << first.diagnostics.size();
    const auto hashesAfterFirst = db.HashCalculationsForTesting();
    EXPECT_GT(hashesAfterFirst, 0u);

    const auto second = db.Refresh(AssetRoots(root));
    ASSERT_TRUE(second.ok);
    EXPECT_EQ(db.HashCalculationsForTesting(), hashesAfterFirst);

    db.Close();
    std::filesystem::remove_all(root);
}

TEST(SourceAssetDBTests, ContentChangeIsDetected)
{
    const auto root = MakeTestRoot("change");
    const auto assetPath = root / "Assets" / "a.txt";
    WriteTextFile(assetPath, "one");

    NLS::Core::SourceAssetDB db;
    std::string error;
    ASSERT_TRUE(db.Open(DbDir(root), &error)) << error;
    ASSERT_TRUE(db.Refresh(AssetRoots(root)).ok);

    std::string hashBefore;
    {
        auto before = db.Read();
        hashBefore = *before.GetAssetHash(assetPath);
    }

    WriteTextFile(assetPath, "two");
    BumpMtime(assetPath);
    const auto second = db.Refresh(AssetRoots(root));
    ASSERT_TRUE(second.ok);
    ASSERT_EQ(second.changes.changed.size(), 1u);

    {
        auto after = db.Read();
        EXPECT_NE(*after.GetAssetHash(assetPath), hashBefore);
    }

    db.Close();
    std::filesystem::remove_all(root);
}

TEST(SourceAssetDBTests, DeleteMovesMappingToDeletedTablesAndRemovesOrphanMeta)
{
    const auto root = MakeTestRoot("delete");
    const auto assetPath = root / "Assets" / "gone.txt";
    WriteTextFile(assetPath, "bye");

    NLS::Core::SourceAssetDB db;
    std::string error;
    ASSERT_TRUE(db.Open(DbDir(root), &error)) << error;
    ASSERT_TRUE(db.Refresh(AssetRoots(root)).ok);

    NLS::Core::AssetId guid;
    {
        auto txn = db.Read();
        const auto found = txn.GetGUID(assetPath);
        ASSERT_TRUE(found.has_value());
        guid = *found;
    }
    const auto metaPath = NLS::Core::GetAssetMetaPath(assetPath);
    ASSERT_TRUE(std::filesystem::exists(metaPath));

    std::filesystem::remove(assetPath);
    const auto second = db.Refresh(AssetRoots(root));
    ASSERT_TRUE(second.ok);
    ASSERT_EQ(second.changes.removed.size(), 1u);
    EXPECT_FALSE(std::filesystem::exists(metaPath));

    {
        auto after = db.Read();
        EXPECT_FALSE(after.GetGUID(assetPath).has_value());
        const auto deletedPath = after.GetPathForDeleted(guid);
        ASSERT_TRUE(deletedPath.has_value());
        EXPECT_EQ(NLS::Core::NormalizeAssetPath(*deletedPath), NLS::Core::NormalizeAssetPath(assetPath));
        const auto deletedGuid = after.GetGUIDForDeleted(assetPath);
        ASSERT_TRUE(deletedGuid.has_value());
        EXPECT_EQ(*deletedGuid, guid);
    }

    db.Close();
    std::filesystem::remove_all(root);
}

TEST(SourceAssetDBTests, ReadonlyGuidIsDeterministicAcrossEnvironments)
{
    const auto root = MakeTestRoot("readonly");
    const auto assetPath = root / "Pkg" / "thing.txt";
    WriteTextFile(assetPath, "payload");

    const std::vector<NLS::Core::SourceAssetRoot> roots { { root / "Pkg", true, "pkg" } };

    NLS::Core::AssetId firstGuid;
    {
        NLS::Core::SourceAssetDB db;
        std::string error;
        ASSERT_TRUE(db.Open(DbDir(root), &error)) << error;
        ASSERT_TRUE(db.Refresh(roots).ok);
        {
            auto txn = db.Read();
            const auto guid = txn.GetGUID(assetPath);
            ASSERT_TRUE(guid.has_value());
            firstGuid = *guid;
        }
        EXPECT_FALSE(std::filesystem::exists(NLS::Core::GetAssetMetaPath(assetPath)));
        db.Close();
    }
    {
        // Fresh environment: deterministic identity must not depend on stored state.
        std::filesystem::remove_all(DbDir(root));
        NLS::Core::SourceAssetDB db;
        std::string error;
        ASSERT_TRUE(db.Open(DbDir(root), &error)) << error;
        ASSERT_TRUE(db.Refresh(roots).ok);
        auto txn = db.Read();
        const auto guid = txn.GetGUID(assetPath);
        ASSERT_TRUE(guid.has_value());
        EXPECT_EQ(*guid, firstGuid);
        db.Close();
    }

    std::filesystem::remove_all(root);
}

TEST(SourceAssetDBTests, DuplicateGuidInWritableRootIsRepaired)
{
    const auto root = MakeTestRoot("dup");
    const auto aPath = root / "Assets" / "a.txt";
    const auto bPath = root / "Assets" / "b.txt";
    WriteTextFile(aPath, "a");
    WriteTextFile(bPath, "b");

    NLS::Core::SourceAssetDB db;
    std::string error;
    ASSERT_TRUE(db.Open(DbDir(root), &error)) << error;
    ASSERT_TRUE(db.Refresh(AssetRoots(root)).ok);

    NLS::Core::AssetId guidA;
    {
        auto txn = db.Read();
        const auto found = txn.GetGUID(aPath);
        ASSERT_TRUE(found.has_value());
        guidA = *found;
    }

    // Copy A's meta over B's: both now claim the same GUID.
    std::filesystem::copy_file(
        NLS::Core::GetAssetMetaPath(aPath), NLS::Core::GetAssetMetaPath(bPath),
        std::filesystem::copy_options::overwrite_existing);
    BumpMtime(NLS::Core::GetAssetMetaPath(bPath));

    const auto second = db.Refresh(AssetRoots(root));
    ASSERT_TRUE(second.ok);

    NLS::Core::AssetId guidB;
    {
        auto after = db.Read();
        ASSERT_TRUE(after.GetGUID(aPath).has_value());
        ASSERT_TRUE(after.GetGUID(bPath).has_value());
        EXPECT_EQ(*after.GetGUID(aPath), guidA);
        EXPECT_NE(*after.GetGUID(bPath), guidA);
        guidB = *after.GetGUID(bPath);
    }

    const auto repairedMeta = NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(bPath));
    ASSERT_TRUE(repairedMeta.has_value());
    EXPECT_EQ(repairedMeta->id, guidB);

    db.Close();
    std::filesystem::remove_all(root);
}
