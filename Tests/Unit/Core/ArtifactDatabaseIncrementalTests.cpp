#include <gtest/gtest.h>
#include "Assets/ArtifactDatabasePatch.h"

namespace
{
namespace ca=NLS::Core;
ca::ArtifactManifest Manifest(ca::AssetId source,const std::string& target,const std::string& value)
{
    ca::ArtifactManifest result;result.sourceAssetId=source;result.targetPlatform=target;result.importerId="test";
    result.primarySubAssetKey="mesh:Main";
    const auto hash=ca::ToHexString(ca::ComputeSha256(reinterpret_cast<const uint8_t*>(value.data()),value.size()));
    result.subAssets.push_back({source,"mesh:Main",ca::ArtifactType::Mesh,"mesh",target,"Library/Artifacts/"+hash.substr(0,2)+"/"+hash,"sha256:"+hash,value});
    result.dependencies.push_back({ca::AssetDependencyKind::SourceFileHash,"Assets/Model.obj",value});
    return result;
}
std::filesystem::path DatabasePath()
{return std::filesystem::path(NLS_ROOT_DIR)/"build/artifact-patch-tests"/NLS::Guid::New().ToString();}
}

TEST(ArtifactDatabaseIncrementalTests, SourceTransactionsPreserveOtherSourcesAndTargets)
{
    const auto path=DatabasePath();const auto a=ca::AssetId::New(),b=ca::AssetId::New();
    const auto original=Manifest(a,"editor","a"),otherTarget=Manifest(a,"win64-dx12","cooked"),other=Manifest(b,"editor","b");
    ca::ImportedAssetDB initial;
    initial.UpsertManifest(original, "Assets/A.obj", ca::ArtifactRecordStatus::UpToDate);
    initial.UpsertManifest(otherTarget,"Assets/A.obj",ca::ArtifactRecordStatus::UpToDate);
    initial.UpsertManifest(other,"Assets/B.obj",ca::ArtifactRecordStatus::UpToDate);ASSERT_TRUE(initial.Save(path));
    auto expected=ca::ReadArtifactDatabaseManifest(path,a,"editor");ASSERT_TRUE(expected);
    auto changedOther=Manifest(b,"editor","b-new");
    ASSERT_TRUE(ca::WriteArtifactDatabaseManifest(path,changedOther,"Assets/B.obj",ca::ArtifactRecordStatus::UpToDate));
    auto changed=Manifest(a,"editor","a-new");
    auto field=Manifest(a,"editor","df").subAssets.front();field.subAssetKey="distancefield:mesh:Main";
    field.artifactType=ca::ArtifactType::MeshDistanceField;field.loaderId="mesh-distance-field";changed.subAssets.push_back(std::move(field));
    std::string error;ASSERT_TRUE(ca::WriteArtifactDatabaseManifest(path,changed,"Assets/A.obj",ca::ArtifactRecordStatus::UpToDate,&*expected,&error))<<error;
    ca::ImportedAssetDB complete;
    ASSERT_TRUE(complete.Load(path)) << complete.GetLastError();
    const auto first=complete.BuildManifestForSource(a,"editor"),second=complete.BuildManifestForSource(b,"editor"),target=complete.BuildManifestForSource(a,"win64-dx12");
    ASSERT_TRUE(first && second && target);EXPECT_EQ(first->subAssets.size(),2u);
    ASSERT_NE(first->FindPrimaryArtifact(),nullptr);ASSERT_NE(second->FindPrimaryArtifact(),nullptr);ASSERT_NE(target->FindPrimaryArtifact(),nullptr);
    EXPECT_EQ(first->FindPrimaryArtifact()->contentHash,changed.subAssets.front().contentHash);EXPECT_EQ(second->FindPrimaryArtifact()->contentHash,changedOther.subAssets.front().contentHash);
    EXPECT_EQ(target->FindPrimaryArtifact()->contentHash,otherTarget.subAssets.front().contentHash);
    EXPECT_FALSE(ca::WriteArtifactDatabaseManifest(path,original,"Assets/A.obj",ca::ArtifactRecordStatus::UpToDate,&*expected,&error));
    const auto unchanged=ca::ReadArtifactDatabaseManifest(path,a,"editor");ASSERT_TRUE(unchanged);
    ASSERT_NE(unchanged->FindPrimaryArtifact(),nullptr);EXPECT_EQ(unchanged->FindPrimaryArtifact()->contentHash,changed.subAssets.front().contentHash);
}

TEST(ArtifactDatabaseIncrementalTests, WarmReadersObserveOnlyCommittedRowsAcrossSelectedAndExternalWrites)
{
    const auto path = std::filesystem::temp_directory_path() / NLS::Guid::New().ToString();
    const auto first = ca::AssetId::New();
    const auto second = ca::AssetId::New();
    ca::ImportedAssetDB writer;
    const auto original = Manifest(first, "editor", "original");
    const auto other = Manifest(second, "editor", "other");
    writer.UpsertManifest(original, "Assets/A.obj", ca::ArtifactRecordStatus::UpToDate);
    writer.UpsertManifest(other, "Assets/B.obj", ca::ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(writer.Save(path));
    ca::ImportedAssetDB earlier;
    ASSERT_TRUE(earlier.Load(path));
    const auto selected = Manifest(first, "editor", "selected");
    writer.UpsertManifest(selected, "Assets/A.obj", ca::ArtifactRecordStatus::UpToDate);
    writer.UpsertManifest(Manifest(second, "editor", "unpublished"), "Assets/B.obj", ca::ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(writer.SaveSourcesIfUnchanged(path, {selected}, {}));
    ca::ImportedAssetDB current;
    ASSERT_TRUE(current.Load(path));
    EXPECT_EQ(current.SnapshotRevision(), writer.SnapshotRevision());
    const auto check = [](const ca::ImportedAssetDB& db, const ca::ArtifactManifest& expected)
    {
        const auto manifest = db.BuildManifestForSource(expected.sourceAssetId, expected.targetPlatform);
        ASSERT_TRUE(manifest);
        ASSERT_NE(manifest->FindPrimaryArtifact(), nullptr);
        EXPECT_EQ(manifest->FindPrimaryArtifact()->contentHash, expected.subAssets.front().contentHash);
        EXPECT_EQ(manifest->dependencies, expected.dependencies);
    };
    check(earlier, original);
    check(current, selected);
    check(current, other);
    const auto external = Manifest(second, "editor", "external");
    ASSERT_TRUE(ca::WriteArtifactDatabaseManifest(path, external, "Assets/B.obj", ca::ArtifactRecordStatus::UpToDate));
    EXPECT_FALSE(current.IsSnapshotCurrent(path));
    EXPECT_FALSE(current.SaveSourcesIfUnchanged(path, {selected}, {}));
    ASSERT_TRUE(current.Load(path));
    check(current, selected);
    check(current, external);
    std::filesystem::remove_all(path);
}

TEST(ArtifactDatabaseIncrementalTests, SelectedBatchLeavesUnselectedChangesAndOtherTargetsOnDiskUntouched)
{
    const auto path = std::filesystem::temp_directory_path() / NLS::Guid::New().ToString();
    const auto first = ca::AssetId::New();
    const auto second = ca::AssetId::New();
    const auto other = ca::AssetId::New();
    ca::ImportedAssetDB database;
    const auto stage = [&](ca::AssetId source, const std::string& platform, const std::string& value)
    {
        auto row = Manifest(source, platform, value);
        database.UpsertManifest(row, "Assets/Model.obj", ca::ArtifactRecordStatus::UpToDate);
        return row;
    };
    stage(first, "editor", "old");
    const auto originalOther = stage(other, "editor", "original");
    const auto originalTarget = stage(first, "win64", "player");
    ASSERT_TRUE(database.Save(path));
    const auto a = stage(first, "editor", "updated");
    const auto b = stage(second, "editor", "added");
    stage(other, "editor", "not selected");
    stage(first, "win64", "not selected");
    ASSERT_TRUE(database.SaveSourcesIfUnchanged(path, {a, b}, {})) << database.GetLastError();
    ca::ImportedAssetDB persisted;
    ASSERT_TRUE(persisted.Load(path)) << persisted.GetLastError();
    for (const auto& expected : {a, b, originalOther, originalTarget})
    {
        const auto actual = persisted.BuildManifestForSource(expected.sourceAssetId, expected.targetPlatform);
        ASSERT_TRUE(actual);
        ASSERT_NE(actual->FindPrimaryArtifact(), nullptr);
        EXPECT_EQ(actual->FindPrimaryArtifact()->contentHash, expected.subAssets.front().contentHash);
    }
    std::filesystem::remove_all(path);
}

TEST(ArtifactDatabaseIncrementalTests, CookUpsertsSurviveRejectionAndLeaveUnrelatedRowsUntouched)
{
    const auto path = std::filesystem::temp_directory_path() / NLS::Guid::New().ToString();
    const auto model = ca::AssetId::New();
    const auto texture = ca::AssetId::New();
    const auto original = Manifest(model, "editor", "original");
    const auto replacement = Manifest(model, "editor", "replacement");
    const auto otherTarget = Manifest(model, "win64", "player");
    const auto nested = Manifest(texture, "editor", "embedded");
    ca::ImportedAssetDB database;
    database.UpsertManifest(original, "Assets/A.obj", ca::ArtifactRecordStatus::UpToDate);
    database.UpsertManifest(otherTarget, "Assets/A.obj", ca::ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(database.Save(path)) << database.GetLastError();

    database.MarkStatus(model, ca::ArtifactRecordStatus::Stale);
    database.UpsertManifest(nested, "Assets/Embedded/A", ca::ArtifactRecordStatus::UpToDate);
    database.UpsertManifest(replacement, "Assets/A.obj", ca::ArtifactRecordStatus::UpToDate);
    const auto reject = [](std::string& error)
    {
        error = "metadata changed";
        return false;
    };
    EXPECT_FALSE(database.SaveUpsertsIfUnchanged(path, reject));
    EXPECT_EQ(database.GetLastSaveStatus(), ca::ArtifactDatabaseSaveStatus::ValidationFailed);
    EXPECT_FALSE(ca::ReadArtifactDatabaseManifest(path, texture, "editor"));
    const auto unchanged = ca::ReadArtifactDatabaseManifest(path, model, "editor");
    ASSERT_TRUE(unchanged && unchanged->FindPrimaryArtifact());
    EXPECT_EQ(unchanged->FindPrimaryArtifact()->contentHash, original.subAssets.front().contentHash);

    ASSERT_TRUE(database.SaveUpsertsIfUnchanged(path, {})) << database.GetLastError();
    database.MarkStatus(texture, ca::ArtifactRecordStatus::Failed);
    database.UpsertManifest(replacement, "Assets/A.obj", ca::ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(database.SaveUpsertsIfUnchanged(path, {})) << database.GetLastError();

    ca::ImportedAssetDB persisted;
    ASSERT_TRUE(persisted.Load(path)) << persisted.GetLastError();
    for (const auto& expected : {replacement, otherTarget, nested})
    {
        const auto* record = persisted.Find(expected.sourceAssetId, expected.primarySubAssetKey, expected.targetPlatform);
        ASSERT_NE(record, nullptr);
        EXPECT_EQ(record->contentHash, expected.subAssets.front().contentHash);
        EXPECT_EQ(record->status, ca::ArtifactRecordStatus::UpToDate);
    }
    std::filesystem::remove_all(path);
}

TEST(ArtifactDatabaseIncrementalTests, ExplicitPublicationClearsOnlySelectedPendingTargets)
{
    const auto path = std::filesystem::temp_directory_path() / NLS::Guid::New().ToString();
    const auto id = ca::AssetId::New();
    const auto editor = Manifest(id, "editor", "editor");
    const auto player = Manifest(id, "win64", "player");
    ca::ImportedAssetDB database;
    database.UpsertManifest(editor, "Assets/A.obj", ca::ArtifactRecordStatus::UpToDate);
    database.UpsertManifest(player, "Assets/A.obj", ca::ArtifactRecordStatus::UpToDate);
    ASSERT_TRUE(database.SaveSourcesIfUnchanged(path, {editor}, {})) << database.GetLastError();
    EXPECT_FALSE(ca::ReadArtifactDatabaseManifest(path, id, "win64"));
    database.MarkStatus(id, ca::ArtifactRecordStatus::Stale);
    ASSERT_TRUE(database.SaveUpsertsIfUnchanged(path, {})) << database.GetLastError();

    ca::ImportedAssetDB persisted;
    ASSERT_TRUE(persisted.Load(path)) << persisted.GetLastError();
    const auto* first = persisted.Find(id, editor.primarySubAssetKey, "editor");
    const auto* second = persisted.Find(id, player.primarySubAssetKey, "win64");
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    EXPECT_EQ(first->status, ca::ArtifactRecordStatus::UpToDate);
    EXPECT_EQ(second->status, ca::ArtifactRecordStatus::Stale);
    std::filesystem::remove_all(path);
}

TEST(ArtifactDatabaseIncrementalTests, SelectedBatchRejectsAllRowsWhenValidationFails)
{
    const auto path = std::filesystem::temp_directory_path() / NLS::Guid::New().ToString();
    ca::ImportedAssetDB database;
    const auto first = Manifest(ca::AssetId::New(), "editor", "first");
    const auto second = Manifest(ca::AssetId::New(), "editor", "second");
    database.UpsertManifest(first, "Assets/A.obj", ca::ArtifactRecordStatus::UpToDate);
    database.UpsertManifest(second, "Assets/B.obj", ca::ArtifactRecordStatus::UpToDate);
    const auto reject = [](std::string& error)
    {
        error = "source changed";
        return false;
    };
    EXPECT_FALSE(database.SaveSourcesIfUnchanged(path, {first, second}, reject));
    EXPECT_EQ(database.GetLastSaveStatus(), ca::ArtifactDatabaseSaveStatus::ValidationFailed);
    EXPECT_FALSE(ca::ReadArtifactDatabaseManifest(path, first.sourceAssetId, "editor"));
    EXPECT_FALSE(ca::ReadArtifactDatabaseManifest(path, second.sourceAssetId, "editor"));
    ASSERT_TRUE(database.SaveSourcesIfUnchanged(path, {first, second}, {})) << database.GetLastError();
    std::filesystem::remove_all(path);
}

TEST(ArtifactDatabaseIncrementalTests, ShrinkingDependenciesAndInjectedFailureRemainAtomic)
{
    const auto path=DatabasePath();auto original=Manifest(ca::AssetId::New(),"editor","old");
    original.dependencies.push_back({ca::AssetDependencyKind::SourceFileHash,"Assets/More.bin","more"});
    ASSERT_TRUE(ca::WriteArtifactDatabaseManifest(path,original,"Assets/A.obj",ca::ArtifactRecordStatus::UpToDate));
    auto expected=ca::ReadArtifactDatabaseManifest(path,original.sourceAssetId,"editor");ASSERT_TRUE(expected);
    auto changed=original;changed.dependencies.clear();changed.subAssets.front().contentHash="sha256:new";
#if defined(NLS_ENABLE_TEST_HOOKS)
    ca::SetArtifactDatabaseFailNextSaveForTesting(true);
    EXPECT_FALSE(ca::WriteArtifactDatabaseManifest(path,changed,"Assets/A.obj",ca::ArtifactRecordStatus::UpToDate,&*expected));
    auto retained=ca::ReadArtifactDatabaseManifest(path,original.sourceAssetId,"editor");ASSERT_TRUE(retained);
    ASSERT_NE(retained->FindPrimaryArtifact(),nullptr);EXPECT_EQ(retained->dependencies.size(),2u);EXPECT_EQ(retained->FindPrimaryArtifact()->contentHash,original.subAssets.front().contentHash);
#endif
    ASSERT_TRUE(ca::WriteArtifactDatabaseManifest(path,changed,"Assets/A.obj",ca::ArtifactRecordStatus::UpToDate,&*expected));
    ca::ImportedAssetDB complete;
    ASSERT_TRUE(complete.Load(path)) << complete.GetLastError();
    auto result=complete.BuildManifestForSource(original.sourceAssetId,"editor");ASSERT_TRUE(result);
    ASSERT_NE(result->FindPrimaryArtifact(),nullptr);EXPECT_TRUE(result->dependencies.empty());EXPECT_EQ(result->FindPrimaryArtifact()->contentHash,"sha256:new");
}
