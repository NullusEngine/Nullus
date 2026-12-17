#include <gtest/gtest.h>

#include "Core/AssemblyCore.h"
#include "Tests/Fixtures/AssetName/AssetNameFixture.h"
#include "Assets/SerializedFile.h"
#include "Assets/StructuredArtifactCodec.h"
#include "Guid.h"
#include "Reflection/Field.h"
#include "Reflection/Type.h"
#include "Serialize/AssetDefinitionSerializer.h"

#include <algorithm>

TEST(AssetNameTests, AssetBaseNameIsTheOnlySerializedNameAndUsesNamedObjectAccess)
{
    NLS::AssemblyCore::Initialize();

    NLS::Tests::AssetNameFixtureAsset source;
    source.SetName("Inventory Item");

    NLS::NamedObject* named = &source;
    ASSERT_EQ(named->GetName(), source.name);

    const auto type = NLS_TYPEOF(NLS::Tests::AssetNameFixtureAsset);
    ASSERT_TRUE(type.IsValid());
    ASSERT_EQ(type.GetReflectedBaseKey(), NLS::Core::Asset::StaticMetaTypeKey());
    const auto fields = type.GetAllFields();
    const auto nameFieldIt = std::find_if(fields.begin(), fields.end(), [](const auto& field)
    {
        return field.GetName() == "name";
    });
    ASSERT_NE(nameFieldIt, fields.end());
    const auto nameField = *nameFieldIt;
    ASSERT_EQ(std::count_if(fields.begin(), fields.end(), [](const auto& field)
    {
        return field.GetName() == "name";
    }), 1);

    for (const auto& candidate : NLS::meta::Type::GetTypes())
    {
        if (candidate.GetReflectedBaseKey() != NLS::Core::Asset::StaticMetaTypeKey())
            continue;
        const auto inherited = candidate.GetAllFields();
        EXPECT_EQ(std::count_if(inherited.begin(), inherited.end(), [](const auto& field)
        {
            return field.GetName() == "name";
        }), 1) << candidate.GetName();
    }

    const auto payload = NLS::Core::AssetDefinitionSerializer::SerializeFields(
        NLS::meta::Variant(source, NLS::meta::variant_policy::NoCopy {}));
    ASSERT_TRUE(payload.contains("name"));
    EXPECT_EQ(payload.at("name").get<std::string>(), "Inventory Item");

    NLS::Tests::AssetNameFixtureAsset restored;
    NLS::meta::Variant target(restored, NLS::meta::variant_policy::NoCopy {});
    NLS::Core::AssetDefinitionSerializer::DeserializeFields(target, payload);
    EXPECT_EQ(restored.GetName(), "Inventory Item");

    named = &restored;
    named->SetName("Renamed Item");
    EXPECT_EQ(restored.name, "Renamed Item");
    EXPECT_EQ(restored.GetName(), "Renamed Item");

    NLS::Tests::AssetNameFixtureAsset inspectorEdited;
    NLS::meta::Variant inspectorTarget(inspectorEdited, NLS::meta::variant_policy::NoCopy {});
    ASSERT_TRUE(nameField.SetValue(inspectorTarget, NLS::meta::Variant(std::string("Inspector Item"))));
    EXPECT_EQ(inspectorEdited.GetName(), "Inspector Item");

    NLS::Tests::AssetNameFixtureAsset undoCopy;
    NLS::meta::Variant undoTarget(undoCopy, NLS::meta::variant_policy::NoCopy {});
    NLS::Core::AssetDefinitionSerializer::CopyFields(undoTarget, inspectorTarget);
    EXPECT_EQ(undoCopy.GetName(), "Inspector Item");

    NLS::Core::StructuredArtifactCodecOptions codecOptions;
    codecOptions.assetTypeId = NLS::Core::MakeAssetTypeId("test.asset:name");
    codecOptions.assetId = NLS::Core::AssetId(NLS::Guid::New());
    codecOptions.schemaId = "test.asset.name";
    codecOptions.schemaVersion = 1u;
    std::vector<uint8_t> payloadBytes;
    std::vector<NLS::Core::AssetDefinitionDiagnostic> diagnostics;
    ASSERT_TRUE(NLS::Core::GenericStructuredArtifactCodec::Encode(
        NLS::meta::Variant(source, NLS::meta::variant_policy::NoCopy {}),
        codecOptions,
        payloadBytes,
        diagnostics));

    NLS::Core::SerializedFileMetadata metadata;
    metadata.artifactType = NLS::Core::ArtifactType::Structured;
    metadata.schemaName = NLS::Core::ArtifactSchemaName(metadata.artifactType);
    metadata.schemaVersion = NLS::Core::ArtifactSchemaVersion(metadata.artifactType);
    metadata.sourceAssetId = codecOptions.assetId;
    metadata.subAssetKey = "structured:main";
    metadata.targetPlatform = "editor";
    metadata.codecId = "structured";
    const auto containerBytes = NLS::Core::WriteSerializedFile(metadata, payloadBytes);
    const auto container = NLS::Core::ReadSerializedFile(
        containerBytes,
        NLS::Core::ArtifactType::Structured,
        NLS::Core::ArtifactSchemaVersion(NLS::Core::ArtifactType::Structured));
    ASSERT_TRUE(container.has_value());

    NLS::Tests::AssetNameFixtureAsset artifactRestored;
    NLS::meta::Variant artifactTarget(artifactRestored, NLS::meta::variant_policy::NoCopy {});
    ASSERT_TRUE(NLS::Core::GenericStructuredArtifactCodec::Decode(
        artifactTarget,
        container->payload,
        codecOptions,
        diagnostics));
    EXPECT_EQ(artifactRestored.GetName(), "Inventory Item");
}
