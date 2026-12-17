#include <gtest/gtest.h>

#include "Engine/GameObject.h"
#include "Engine/Assets/GUIDPersistentManager.h"
#include "Engine/Serialize/ObjectGraphDocument.h"
#include "Engine/Serialize/PersistentManager.h"

namespace NLS::Tests
{
namespace
{
using PersistentManager = NLS::Engine::PersistentManager;
} // namespace

TEST(PersistentManagerReservationTests, PackagedFileIdentityIsScopedAndReversible)
{
    using namespace NLS::Engine;
    RuntimeAssetManifest manifest;
    manifest.schemaVersion = kPathNameManifestVersion;
    for (const auto* file : {"levels/first", "levels/second"})
    {
        RuntimeAssetManifestEntry item;
        item.filePath = file;
        item.localIdentifierInFile = 1;
        item.primary = true;
        manifest.entries.push_back(item);
    }
    const RuntimeAssetDatabase database(std::move(manifest));
    database.Activate();
    const auto manager = PersistentManager::Acquire();
    struct Release
    {
        const RuntimeAssetDatabase& database;
        ~Release()
        {
            PersistentManager::Instance().Clear();
            database.Deactivate();
        }
    } release{database};
    manager->Clear();
    const auto first = ObjectIdentifier::Packaged("levels/./first", 1);
    const auto second = ObjectIdentifier::Packaged("levels/second", 1);
    EXPECT_EQ(first.filePath, "levels/first");
    EXPECT_NE(first, second);
    EXPECT_FALSE(first.guid.IsValid());
    EXPECT_TRUE(first.IsAsset());
    EXPECT_FALSE(first.IsLocalObject());
    EXPECT_EQ(first.ToSerializedObjectIdentifier().serializedFileIndex, 1);
    EXPECT_FALSE(ObjectIdentifier::Packaged("../other", 1).IsValid());
    EXPECT_FALSE(ObjectIdentifier::Packaged("Assets/Materials/Missing.mat", 1).IsValid());
    EXPECT_FALSE(ObjectIdentifier::Packaged("/other", 1).IsValid());
    EXPECT_FALSE(ObjectIdentifier::Packaged("C:/other", 1).IsValid());
    EXPECT_FALSE(ObjectIdentifier::Packaged("levels/first", 0).IsValid());
    EXPECT_EQ(database.ResolveObject(first), &database.GetManifest().entries.front());
    EXPECT_EQ(database.ResolveObject(second), &database.GetManifest().entries.back());
    EXPECT_EQ(database.Resolve(database.GetManifest().entries.front().Reference()), database.ResolveObject(first));
    EXPECT_EQ(manager->ResolvePrimary({{}, FileType::SerializedAssetType, "levels/second"}), database.ResolveObject(second));
    EXPECT_EQ(database.ResolveObject(ObjectIdentifier::Packaged("levels/first", 9)), nullptr);
    EXPECT_EQ(database.Resolve(NLS::Core::AssetId::New(), "levels/first"), nullptr);
    const auto before = manager->ReservationMark();
    const auto a = manager->RegisterObjectIdentifier(first);
    const auto b = manager->RegisterObjectIdentifier(second);
    EXPECT_NE(a, b);
    LocalSerializedObjectIdentifier left, right;
    manager->InstanceIDToLocalSerializedObjectIdentifier(a, left);
    manager->InstanceIDToLocalSerializedObjectIdentifier(b, right);
    EXPECT_NE(left.localSerializedFileIndex, right.localSerializedFileIndex);
    EXPECT_EQ(left.localIdentifierInFile, right.localIdentifierInFile);
    NLS::InstanceID restored = NLS::InstanceID_None;
    manager->LocalSerializedObjectIdentifierToInstanceID(left, restored);
    EXPECT_EQ(restored, a);
    manager->LocalSerializedObjectIdentifierToInstanceID(right, restored);
    EXPECT_EQ(restored, b);
    GameObject live("live");
    EXPECT_EQ(manager->BindObjectIdentifier(live, first), a);
    manager->ReleaseReservationsSince(before);
    EXPECT_FALSE(manager->TryGetInstanceID(second, restored));
    EXPECT_TRUE(manager->TryGetInstanceID(first, restored));
    EXPECT_EQ(restored, a);
}

TEST(PersistentManagerReservationTests, RejectsAmbiguousPackagedFilesAndPreservesGuidHints)
{
    using namespace NLS::Engine;
    const auto id = Engine::AssetId(NLS::Guid::New());
    EXPECT_EQ(ObjectIdentifier::Asset(id, 1, "old"), ObjectIdentifier::Asset(id, 1, "new"));
    RuntimeAssetManifest manifest;
    manifest.schemaVersion = kPathNameManifestVersion;
    RuntimeAssetManifestEntry entry;
    entry.filePath = "shared/surface";
    entry.localIdentifierInFile = 4;
    manifest.entries = {entry, entry};
    EXPECT_THROW((void)RuntimeAssetDatabase{manifest}, std::invalid_argument);
    manifest.entries.resize(1);
    manifest.entries.front().filePath = "../escape";
    EXPECT_THROW((void)RuntimeAssetDatabase{manifest}, std::invalid_argument);
}

TEST(PersistentManagerReservationTests, ReplacingThePublicationKeepsBoundObjectsAndGraphScopes)
{
    using namespace NLS::Engine;
    const auto source = NLS::Core::AssetId::New();
    const auto build = [&](const std::string& tag)
    {
        RuntimeAssetManifest manifest;
        RuntimeAssetManifestEntry entry;
        entry.assetId = source;
        entry.subAssetKey = "prefab:Hero";
        entry.primary = true;
        entry.contentHash = tag;
        manifest.entries.push_back(entry);
        return RuntimeAssetDatabase(std::move(manifest));
    };
    auto first = build("old");
    auto second = build("new");
    struct Release
    {
        RuntimeAssetDatabase& first;
        RuntimeAssetDatabase& second;
        ~Release()
        {
            second.Deactivate();
            first.Deactivate();
            PersistentManager::Instance().Clear();
        }
    } release{first, second};
    first.Activate();
    auto before = PersistentManager::Acquire();
    before->Clear();
    const auto local = MakeLocalIdentifierInFile(source.GetGuid(), "prefab:Hero");
    const auto reference = ObjectIdentifier::Asset(Engine::AssetId(source.GetGuid()), local);
    const auto* original = before->ResolveObject(reference);
    ASSERT_TRUE(original);
    EXPECT_EQ(original, first.Resolve(source, "prefab:Hero"));
    GameObject scope("scope");
    GameObject live("live");
    const auto graphId = before->GetOrCreateObjectGraphId(scope, live);
    const auto instance = before->BindObjectIdentifier(live, reference);
    ASSERT_NE(instance, NLS::InstanceID_None);
    LocalSerializedObjectIdentifier serialized;
    before->InstanceIDToLocalSerializedObjectIdentifier(instance, serialized);
    EXPECT_GT(serialized.localSerializedFileIndex, 0);
    const auto mark = before->ReservationMark();
    const auto temporary = ObjectIdentifier::LocalObject(12);
    ASSERT_NE(before->RegisterObjectIdentifier(temporary), NLS::InstanceID_None);

    second.Activate();
    first.Deactivate();
    auto after = PersistentManager::Acquire();
    EXPECT_NE(after, before);
    ASSERT_NE(after->ResolveObject(reference), nullptr);
    EXPECT_EQ(after->ResolveObject(reference)->contentHash, "new");
    EXPECT_EQ(before->ResolveObject(reference)->contentHash, "old");
    EXPECT_EQ(after->FindObjectGraphId(scope, live), graphId);
    NLS::InstanceID restored = NLS::InstanceID_None;
    after->LocalSerializedObjectIdentifierToInstanceID(serialized, restored);
    EXPECT_EQ(restored, instance);
    after->ReleaseReservationsSince(mark);
    EXPECT_FALSE(after->TryGetInstanceID(temporary, restored));
    EXPECT_TRUE(after->TryGetInstanceID(reference, restored));
    EXPECT_EQ(restored, instance);
}

TEST(PersistentManagerReservationTests, ReversedExternalFileReservationsAreRolledBack)
{
    auto& manager = PersistentManager::Instance();
    manager.Clear();
    const auto value = Engine::ObjectIdentifier::Asset(Engine::AssetId(NLS::Guid::New()), 1);
    const auto first = manager.ObjectIdentifierToInstanceID(value);
    Engine::LocalSerializedObjectIdentifier local;
    manager.InstanceIDToLocalSerializedObjectIdentifier(first, local);
    const auto mark = manager.ReservationMark();
    ++local.localIdentifierInFile;
    NLS::InstanceID unbound = NLS::InstanceID_None;
    manager.LocalSerializedObjectIdentifierToInstanceID(local, unbound);
    EXPECT_NE(unbound, NLS::InstanceID_None);
    EXPECT_NE(unbound, first);
    manager.ReleaseReservationsSince(mark);
    auto other = value;
    ++other.localIdentifierInFile;
    EXPECT_FALSE(manager.TryGetInstanceID(other, unbound));
    EXPECT_TRUE(manager.TryGetInstanceID(value, unbound));
    manager.Clear();
}

TEST(PersistentManagerReservationTests, ClearResetsTheReservationCursorAndDropsOldMappings)
{
    auto& manager = PersistentManager::Instance();
    manager.Clear();
    const auto first = Engine::ObjectIdentifier::LocalObject(21);
    ASSERT_NE(manager.ObjectIdentifierToInstanceID(first), InstanceID_None);
    ASSERT_GT(manager.ReservationMark(), 0u);
    manager.Clear();
    EXPECT_EQ(manager.ReservationMark(), 0u);
    InstanceID slot = InstanceID_None;
    EXPECT_FALSE(manager.TryGetInstanceID(first, slot));
    const auto second = Engine::ObjectIdentifier::LocalObject(22);
    const auto mark = manager.ReservationMark();
    ASSERT_NE(manager.ObjectIdentifierToInstanceID(second), InstanceID_None);
    manager.ReleaseReservationsSince(mark);
    EXPECT_FALSE(manager.TryGetInstanceID(second, slot));
    manager.Clear();
}

TEST(PersistentManagerReservationTests, RollbackDropsUnboundReservationsOnly)
{
    auto& manager = PersistentManager::Instance();
    manager.Clear();

    const auto mark = manager.ReservationMark();

    // An identifier nothing has bound yet: reserving maps it to a fresh slot.
    const auto unbound = NLS::Engine::ObjectIdentifier::LocalObject(1);
    const auto reservedId = manager.ObjectIdentifierToInstanceID(unbound);
    InstanceID lookedUp = InstanceID_None;
    ASSERT_TRUE(manager.TryGetInstanceID(unbound, lookedUp));
    EXPECT_EQ(lookedUp, reservedId);

    // A bound object must keep its identity across the same sweep.
    NLS::Engine::GameObject bound("bound");
    const auto boundIdentifier = NLS::Engine::ObjectIdentifier::LocalObject(2);
    manager.BindObjectIdentifier(bound, boundIdentifier);
    ASSERT_TRUE(manager.TryGetInstanceID(boundIdentifier, lookedUp));

    manager.ReleaseReservationsSince(mark);

    EXPECT_FALSE(manager.TryGetInstanceID(unbound, lookedUp))
        << "an unbound reservation has to be rolled back";
    lookedUp = InstanceID_None;
    EXPECT_TRUE(manager.TryGetInstanceID(boundIdentifier, lookedUp))
        << "a bound object keeps the identity it was given";

    manager.Clear();
}
} // namespace NLS::Tests
