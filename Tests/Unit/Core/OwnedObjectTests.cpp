#include "Assets/AssetImporter.h"
#include "Assets/AssetImporterRegistry.h"
#include "Assets/ImporterConfigCodec.h"
#include "Assets/ImporterConfigSettings.h"

#include <Math/Vector2.h>
#include <Reflection/Constructor.h>
#include <Reflection/Field.h>
#include <Reflection/Type.h>
#include <Reflection/Variant.h>

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace A = NLS::Editor;

// Importers are plain reflected value types, not NLS::Object instances.
// meta::Variant owns them directly, so there is no manual ownership holder to
// test: these cases pin the value semantics the registry and codec rely on.

TEST(OwnedObjectTests, VariantOwnsAConcreteImporterValue)
{
    const auto type = NLS_TYPEOF(A::ModelImporter);
    ASSERT_TRUE(type.IsValid());
    ASSERT_TRUE(type.IsClass());

    // A value-type constructor returns an owning Variant.
    const auto constructor = type.GetConstructor();
    ASSERT_TRUE(constructor.IsValid());

    auto instance = constructor.Invoke();
    ASSERT_TRUE(instance.IsValid());

    auto& importer = instance.GetValue<A::ModelImporter>();
    EXPECT_STREQ(importer.ImporterId(), "scene-model");
    EXPECT_EQ(importer.ConfigType(), type);
}

TEST(OwnedObjectTests, VariantIsNotAnObjectWrapper)
{
    const auto type = NLS_TYPEOF(A::ModelImporter);
    auto instance = A::MakeImporterConfigInstance(type);
    ASSERT_TRUE(instance.IsValid());

    // No Object wrapping: the concrete type is reported directly and the value
    // is writable in place.
    EXPECT_EQ(instance.view.GetType(), type);
    EXPECT_FALSE(instance.view.IsConst());
}

TEST(OwnedObjectTests, MovingTheVariantTransfersOwnership)
{
    auto source = A::MakeImporterConfigInstance(NLS_TYPEOF(A::ModelImporter));
    ASSERT_TRUE(source.IsValid());

    auto moved = std::move(source);
    ASSERT_TRUE(moved.IsValid());

    auto& importer = moved.view.GetValue<A::ModelImporter>();
    importer.minLod = 7u;
    EXPECT_EQ(importer.minLod, 7u);
}

TEST(OwnedObjectTests, RejectsInvalidAndNonImporterTypes)
{
    EXPECT_FALSE(A::MakeImporterConfigInstance(NLS::meta::Type::Invalid()).IsValid());
    // A math value type has no importer base, so no importer instance is built.
    EXPECT_FALSE(A::MakeImporterConfigInstance(NLS_TYPEOF(NLS::Maths::Vector2)).IsValid());
}

TEST(OwnedObjectTests, AssigningAWritableViewKeepsItWritable)
{
    auto instance = A::MakeImporterConfigInstance(NLS_TYPEOF(A::ModelImporter));
    ASSERT_TRUE(instance.IsValid());

    // Assigning a non-const view into a default-constructed Variant must carry
    // the source const-ness. Regression guard for meta::Variant's templated
    // operator=(T&&): it swaps only the payload and previously left the target
    // marked const, which silently blocked every reflected field write.
    NLS::meta::Variant assigned;
    assigned = instance.view;
    ASSERT_TRUE(assigned.IsValid());
    EXPECT_FALSE(assigned.IsConst());

    const auto field = NLS_TYPEOF(A::ModelImporter).GetField("minLod");
    ASSERT_TRUE(field.IsValid());
    EXPECT_TRUE(field.SetValue(assigned, NLS::meta::Variant(static_cast<uint32_t>(4u))));
    EXPECT_EQ(field.GetValue(assigned).GetValue<uint32_t>(), 4u);
}

TEST(OwnedObjectTests, CodecDecodeWritesIntoImporterInstance)
{
    const auto type = NLS_TYPEOF(A::ModelImporter);
    auto instance = A::MakeImporterConfigInstance(type);
    ASSERT_TRUE(instance.IsValid());

    std::map<std::string, std::string> settings {
        {"MIN_LOD", "2"},
        {"IMPORT_MESH_LODS", "true"},
        {"GENERATE_HLOD_PROXIES", "false"}};
    ASSERT_TRUE(A::DecodeImporterConfig(type, settings, instance.view));

    auto& importer = instance.view.GetValue<A::ModelImporter>();
    EXPECT_EQ(importer.minLod, 2u);
    EXPECT_TRUE(importer.importMeshLods);
    EXPECT_FALSE(importer.generateHlodProxies);

    // Materializing every effective value back must preserve the authored
    // values (this mirrors ImporterDraft setting seeding).
    std::map<std::string, std::string> materialized;
    A::EncodeImporterConfig(type, instance.view, materialized, nullptr, false);
    ASSERT_TRUE(materialized.contains("MIN_LOD"));
    EXPECT_EQ(materialized.at("MIN_LOD"), "2");
    ASSERT_TRUE(materialized.contains("IMPORT_MESH_LODS"));
    EXPECT_EQ(materialized.at("IMPORT_MESH_LODS"), "true");
}
