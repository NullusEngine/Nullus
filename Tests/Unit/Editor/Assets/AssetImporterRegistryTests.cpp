#include "Assets/AssetImporterRegistry.h"
#include "Assets/ImporterConfigSettings.h"

#include <Reflection/Variant.h>

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace A = NLS::Editor;

TEST(AssetImporterRegistryTests, AcquireReturnsTheSameObjectForTheSameAsset)
{
    auto& registry = A::AssetImporterRegistry::Get();
    registry.Clear();

    // AssetImporter.GetAtPath() returns one stable object per asset.
    auto* first = registry.Acquire("asset-a", NLS_TYPEOF(A::ModelImporter));
    ASSERT_NE(first, nullptr);
    auto* second = registry.Acquire("asset-a", NLS_TYPEOF(A::ModelImporter));
    EXPECT_EQ(first, second);
    EXPECT_EQ(registry.Count(), 1u);

    // Different assets get independent importer objects.
    auto* other = registry.Acquire("asset-b", NLS_TYPEOF(A::ModelImporter));
    ASSERT_NE(other, nullptr);
    EXPECT_NE(other, first);
    EXPECT_EQ(registry.Count(), 2u);

    registry.Clear();
    EXPECT_EQ(registry.Count(), 0u);
}

TEST(AssetImporterRegistryTests, LoadSettingsRebuildsFromMetaAndKeepsDefaultsForMissingKeys)
{
    auto& registry = A::AssetImporterRegistry::Get();
    registry.Clear();

    std::map<std::string, std::string> settings {
        {"MIN_LOD", "2"},
        {"MAX_LOD", "3"},
        {"IMPORT_MESH_LODS", "true"},
    };
    ASSERT_TRUE(registry.LoadSettings("asset-a", NLS_TYPEOF(A::ModelImporter), settings));

    auto* importer = registry.Find("asset-a");
    ASSERT_NE(importer, nullptr);
    auto* model = dynamic_cast<A::ModelImporter*>(importer);
    ASSERT_NE(model, nullptr);
    EXPECT_EQ(model->minLod, 2u);
    EXPECT_EQ(model->maxLod, 3u);
    EXPECT_TRUE(model->importMeshLods);
    // A key that was never persisted keeps its C++ default.
    EXPECT_EQ(model->modelScale, 1.0);

    // Reloading must reinitialize from .meta, so a removed key falls back to the
    // C++ default instead of keeping the previously loaded value (the
    // LoadImporterSettings semantics).
    ASSERT_TRUE(registry.LoadSettings("asset-a", NLS_TYPEOF(A::ModelImporter),
        std::map<std::string, std::string>{{"MAX_LOD", "3"}}));
    importer = registry.Find("asset-a");
    model = dynamic_cast<A::ModelImporter*>(importer);
    ASSERT_NE(model, nullptr);
    EXPECT_EQ(model->minLod, 0u);
    EXPECT_EQ(model->maxLod, 3u);

    registry.Release("asset-a");
    EXPECT_EQ(registry.Find("asset-a"), nullptr);
    registry.Clear();
}

TEST(AssetImporterRegistryTests, SaveSettingsWritesEffectiveValuesAndKeepsUnknownKeys)
{
    auto& registry = A::AssetImporterRegistry::Get();
    registry.Clear();

    ASSERT_TRUE(registry.LoadSettings("asset-a", NLS_TYPEOF(A::ModelImporter),
        std::map<std::string, std::string>{{"MIN_LOD", "2"}}));
    auto* importer = registry.Find("asset-a");
    ASSERT_NE(importer, nullptr);
    auto* model = dynamic_cast<A::ModelImporter*>(importer);
    ASSERT_NE(model, nullptr);
    model->importMeshLods = true;

    // Unknown extension keys already present must survive encoding.
    std::map<std::string, std::string> settings {{"EXTENSION_KEY", "keep-me"}};
    ASSERT_TRUE(registry.SaveSettings("asset-a", settings));
    EXPECT_EQ(settings.at("EXTENSION_KEY"), "keep-me");
    // Effective values are written back with their historical .meta spelling.
    EXPECT_EQ(settings.at("MIN_LOD"), "2");
    EXPECT_EQ(settings.at("IMPORT_MESH_LODS"), "true");

    registry.Clear();
}

TEST(AssetImporterRegistryTests, ReplacingTheReflectedTypeRecreatesTheInstance)
{
    auto& registry = A::AssetImporterRegistry::Get();
    registry.Clear();

    auto* model = registry.Acquire("asset-a", NLS_TYPEOF(A::ModelImporter));
    ASSERT_NE(model, nullptr);
    // A persisted IMPORTER_ID change replaces the cached object rather than
    // reusing the old concrete type.
    auto* texture = registry.Acquire("asset-a", NLS_TYPEOF(A::TextureImporter));
    ASSERT_NE(texture, nullptr);
    EXPECT_NE(texture, model);
    EXPECT_NE(dynamic_cast<A::TextureImporter*>(texture), nullptr);
    EXPECT_EQ(registry.Count(), 1u);

    registry.Clear();
}

TEST(AssetImporterRegistryTests, RegistryOwnsTheSingleLiveImporterValue)
{
    auto& registry = A::AssetImporterRegistry::Get();
    registry.Clear();

    ASSERT_TRUE(registry.LoadSettings("asset-a", NLS_TYPEOF(A::ModelImporter),
        std::map<std::string, std::string>{{"MIN_LOD", "1"}}));

    // The registry holds exactly one owning Variant. Importers are value types,
    // so exposing that Variant is how the Inspector edits the live instance
    // without a copy that would detach the field writes.
    const auto* value = registry.FindValue("asset-a");
    ASSERT_NE(value, nullptr);
    ASSERT_TRUE(value->IsValid());
    EXPECT_EQ(value->GetType(), NLS_TYPEOF(A::ModelImporter));

    auto& model = value->GetValue<A::ModelImporter>();
    EXPECT_EQ(model.minLod, 1u);

    // A writable handle from FindMutableValue addresses the same storage.
    auto* mutableValue = registry.FindMutableValue("asset-a");
    ASSERT_NE(mutableValue, nullptr);
    mutableValue->GetValue<A::ModelImporter>().minLod = 5u;
    EXPECT_EQ(value->GetValue<A::ModelImporter>().minLod, 5u);

    registry.Clear();
}

