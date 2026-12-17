#include "Assets/AssetImporter.h"
#include "Assets/ImporterConfigCodec.h"
#include "Assets/ImporterConfigSettings.h"
#include "Assets/ImporterTypeRegistry.h"

#include <Reflection/Variant.h>

#include <gtest/gtest.h>

#include <string>

namespace A = NLS::Editor;

TEST(ImporterPluginMappingTests, PluginIdResolvesToTheGenericImporterConfig)
{
    // Plugin ScriptedImporters map onto a shared importer surface. Here the
    // plugin keeps its own IMPORTER_ID in .meta while its reflected config is the
    // generic one.
    EXPECT_EQ(A::ResolveImporterConfigType("plugin:org.example.importer"),
        NLS_TYPEOF(A::GenericImporter));
}

TEST(ImporterPluginMappingTests, PluginRegistrationIsIdempotent)
{
    auto& registry = A::ImporterTypeRegistry::Get();
    registry.Clear();
    A::EnsureBuiltinImportersRegistered();

    registry.RegisterPluginImporter("plugin:org.example.importer");
    const auto first = registry.FindById("plugin:org.example.importer");
    ASSERT_NE(first, nullptr);
    EXPECT_EQ(first->type, NLS_TYPEOF(A::GenericImporter));

    // A refresh must not accumulate descriptors, and must keep the existing one.
    registry.RegisterPluginImporter("plugin:org.example.importer");
    const auto second = registry.FindById("plugin:org.example.importer");
    ASSERT_NE(second, nullptr);
    EXPECT_EQ(second, first);

    registry.Clear();
}

TEST(ImporterPluginMappingTests, PluginImporterCreatesAGenericInstance)
{
    auto& registry = A::ImporterTypeRegistry::Get();
    registry.Clear();
    A::EnsureBuiltinImportersRegistered();
    registry.RegisterPluginImporter("plugin:org.example.importer");

    auto value = registry.CreateImporter("plugin:org.example.importer");
    ASSERT_TRUE(value.IsValid());
    EXPECT_EQ(value.GetType(), NLS_TYPEOF(A::GenericImporter));

    auto& importer = value.GetValue<A::GenericImporter>();
    EXPECT_STREQ(importer.ImporterId(), A::kGenericImporterId);

    registry.Clear();
}

TEST(ImporterPluginMappingTests, UnknownPluginIdStillFallsBackToGeneric)
{
    auto& registry = A::ImporterTypeRegistry::Get();
    registry.Clear();
    A::EnsureBuiltinImportersRegistered();

    // Even without an explicit plugin registration a plugin id yields an
    // editable surface rather than nothing.
    auto value = registry.CreateImporter("plugin:unregistered");
    ASSERT_TRUE(value.IsValid());
    EXPECT_EQ(value.GetType(), NLS_TYPEOF(A::GenericImporter));

    registry.Clear();
}

TEST(ImporterPluginMappingTests, PluginMetaRoundTripsThroughGenericKeys)
{
    const auto type = A::ResolveImporterConfigType("plugin:org.example.importer");
    auto instance = A::MakeImporterConfigInstance(type);
    ASSERT_TRUE(instance.IsValid());

    // The generic importer declares the historical keys, so a plugin .meta keeps
    // working untouched.
    std::map<std::string, std::string> settings {
        {"IMPORT_COMMENT", "hello"},
        {"MODEL_GLOBAL_SCALE", "2.5"}};
    ASSERT_TRUE(A::DecodeImporterConfig(type, settings, instance.view));

    auto& importer = instance.view.GetValue<A::GenericImporter>();
    EXPECT_EQ(importer.comment, "hello");
    EXPECT_DOUBLE_EQ(importer.modelScale, 2.5);
}
