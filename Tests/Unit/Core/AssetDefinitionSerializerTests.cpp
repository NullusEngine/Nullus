#include "Tests/Support/ReflectionRuntimeTestFixture.h"

#include "Animation/Graph.h"
#include "Assets/AssetMeta.h"
#include "Assets/SerializedFile.h"
#include "Assets/StructuredArtifactCodec.h"
#include "Engine/Assets/AssetLoadService.h"
#include "Engine/Assets/RuntimeAssetDatabase.h"
#include "Guid.h"
#include "Properties/CurveValue.h"
#include "Serialize/AssetDefinitionSerializer.h"
#include "Serialize/BinaryTransfer.h"
#include "Serialize/Serializer.h"

#include <Reflection/Variant.h>
#include <Json/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>

namespace
{
class AssetDefinitionSerializerTest : public ReflectionRuntimeTestFixture
{
protected:
    static void SetUpTestSuite()
    {
        ReflectionRuntimeTestFixture::SetUpTestSuite();
    }
};
}

TEST_F(AssetDefinitionSerializerTest, RoundTripsAReflectedValueTypeWithHeader)
{
    NLS::Editor::CurveValue source;
    source.channels = 4u;
    NLS::Editor::CurveValueKey key;
    key.time = 0.75;
    key.value = {1.0f, 2.0f, 3.0f, 4.0f};
    key.inTangent = {-0.25f, 0.5f, 0.75f, 1.0f};
    key.outTangent = {0.5f, -0.75f, 1.0f, 2.0f};
    key.interpolation = 2;
    source.keys.push_back(key);

    const auto assetId = NLS::Core::AssetId(NLS::Guid::New());
    const NLS::Core::AssetDefinitionWriteOptions writeOptions {
        NLS::Core::MakeAssetTypeId("test.module:curve"),
        assetId,
        "test.curve",
        1u,
        false};

    std::string serialized;
    std::vector<NLS::Core::AssetDefinitionDiagnostic> diagnostics;
    ASSERT_TRUE(NLS::Core::AssetDefinitionSerializer::Serialize(
        NLS::meta::Variant(source),
        writeOptions,
        serialized,
        diagnostics));
    ASSERT_TRUE(diagnostics.empty());

    NLS::Editor::CurveValue restored;
    NLS::meta::Variant target(restored, NLS::meta::variant_policy::NoCopy {});
    const NLS::Core::AssetDefinitionReadOptions readOptions {
        writeOptions.assetTypeId,
        assetId,
        writeOptions.schemaId,
        writeOptions.schemaVersion};
    ASSERT_TRUE(NLS::Core::AssetDefinitionSerializer::Deserialize(
        target,
        serialized,
        readOptions,
        diagnostics));
    ASSERT_TRUE(diagnostics.empty());

    EXPECT_EQ(restored.channels, source.channels);
    ASSERT_EQ(restored.keys.size(), 1u);
    EXPECT_DOUBLE_EQ(restored.keys[0].time, source.keys[0].time);
    EXPECT_EQ(restored.keys[0].value, source.keys[0].value);
    EXPECT_EQ(restored.keys[0].inTangent, source.keys[0].inTangent);
    EXPECT_EQ(restored.keys[0].outTangent, source.keys[0].outTangent);
    EXPECT_EQ(restored.keys[0].interpolation, source.keys[0].interpolation);
}

TEST_F(AssetDefinitionSerializerTest, PlayerTransferRewritesMarkedStringsInArraysWithoutChangingNames)
{
    using namespace NLS;
    Animation::GraphAsset graph;
    const auto id = Guid::New().ToString();
    auto& node = graph.nodes.emplace_back();
    node.id = 1;
    node.name = id;
    node.clip = id;
    graph.output = node.id;
    const Core::AssetDefinitionWriteOptions write{Core::MakeAssetTypeId("animation-graph"), Core::AssetId::New(), "animation-graph", 1u, false, Core::TransferPurpose::GameRelease};
    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
    std::vector<uint8_t> cooked;
    ASSERT_TRUE(Core::AssetDefinitionSerializer::Serialize(meta::Variant(graph, meta::variant_policy::NoCopy{}),
                                                           write,
                                                           SerializationFormat::Binary,
                                                           cooked,
                                                           diagnostics))
        << (diagnostics.empty() ? "" : diagnostics.back().message);
    size_t visited = 0;
    const auto remap = [&](const Core::AssetReference& value)
    {
        EXPECT_EQ(value.guid, id);
        ++visited;
        return Core::AssetReference{{}, "clip:main", "sharedassets/2", 1};
    };
    const auto payload = Core::TransferBinaryForPlayer(cooked, write.assetId, "resources/3", remap);
    EXPECT_EQ(visited, 1u);
    Animation::GraphAsset restored;
    meta::Variant target(restored, meta::variant_policy::NoCopy{});
    Core::AssetDefinitionReadOptions read{write.assetTypeId, {}, write.schemaId, write.schemaVersion};
    ASSERT_TRUE(Core::AssetDefinitionSerializer::Deserialize(target, SerializationFormat::Binary, payload.data(), payload.size(), read, diagnostics)) << (diagnostics.empty() ? "" : diagnostics.back().message);
    ASSERT_EQ(restored.nodes.size(), 1u);
    EXPECT_EQ(restored.nodes.front().name, id);
    EXPECT_EQ(restored.nodes.front().clip, "sharedassets/2");
}

TEST_F(AssetDefinitionSerializerTest, PlayerTransferRemapsTypedReferencesAndPreservesTheirLayout)
{
    using namespace NLS;
    const Core::AssetDefinitionWriteOptions write{Core::MakeAssetTypeId("test.module:ref"), Core::AssetId::New(), "test.ref", 1u, false, Core::TransferPurpose::GameRelease};
    Core::AssetReference reference{Guid::New().ToString(), "texture:main", "Assets/Image.png"};
    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
    std::vector<uint8_t> cooked;
    ASSERT_TRUE(Core::AssetDefinitionSerializer::Serialize(
        meta::Variant(reference), write, SerializationFormat::Binary, cooked, diagnostics));
    size_t transfers = 0;
    const auto remap = [&](const Core::AssetReference& input)
    {
        EXPECT_EQ(input, reference);
        ++transfers;
        return Core::AssetReference{{}, input.subAssetKey, "sharedassets/3"};
    };
    const auto player = Core::TransferBinaryForPlayer(cooked, write.assetId, "resources/1", remap);
    EXPECT_EQ(transfers, 1u);
    const std::string data(player.begin(), player.end());
    EXPECT_EQ(data.find(reference.guid), std::string::npos);
    EXPECT_EQ(data.find(write.assetId.ToString()), std::string::npos);
    EXPECT_EQ(Core::BinaryTransferLayout(cooked), Core::BinaryTransferLayout(player));
    Core::AssetReference restored;
    meta::Variant target(restored, meta::variant_policy::NoCopy{});
    Core::AssetDefinitionReadOptions read{write.assetTypeId, {}, write.schemaId, write.schemaVersion};
    ASSERT_TRUE(Core::AssetDefinitionSerializer::Deserialize(target, SerializationFormat::Binary, player.data(), player.size(), read, diagnostics))
        << (diagnostics.empty() ? "" : diagnostics.back().message);
    EXPECT_EQ(restored.path, "sharedassets/3");
    EXPECT_TRUE(restored.guid.empty());
    EXPECT_EQ(restored.subAssetKey, reference.subAssetKey);
    read.expectedAssetId = write.assetId;
    EXPECT_FALSE(Core::AssetDefinitionSerializer::Deserialize(target, SerializationFormat::Binary, player.data(), player.size(), read, diagnostics));
    EXPECT_THROW(Core::TransferBinaryForPlayer(cooked, Core::AssetId::New(), "resources/1", remap), std::invalid_argument);
    cooked.pop_back();
    EXPECT_THROW(Core::TransferBinaryForPlayer(cooked, write.assetId, "resources/1", remap), std::invalid_argument);
}

TEST_F(AssetDefinitionSerializerTest, BinaryLayoutKeepsMissingDefaultsAndSkipsRemovedFields)
{
    using namespace NLS;
    Editor::CurveValue source;
    source.channels = 3u;
    Editor::CurveValueKey key;
    key.time = 0.375;
    key.value = {1.f, 2.f, 3.f, 4.f};
    source.keys.push_back(key);
    const Core::AssetDefinitionWriteOptions write{
        Core::MakeAssetTypeId("test.module:curve"), Core::AssetId::New(), "test.curve", 1u, false};
    const Core::AssetDefinitionReadOptions read{write.assetTypeId, write.assetId, write.schemaId, write.schemaVersion};
    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
    std::vector<uint8_t> bytes;
    ASSERT_TRUE(Core::AssetDefinitionSerializer::Serialize(
        meta::Variant(source), write, SerializationFormat::Binary, bytes, diagnostics))
        << (diagnostics.empty() ? "" : diagnostics.back().message);
    ASSERT_TRUE(Core::IsBinaryTransfer(bytes));
    const auto layout = Core::BinaryTransferLayout(bytes);
    ASSERT_TRUE(layout);
    EXPECT_TRUE(std::any_of(layout->begin(), layout->end(), [](const auto& field)
                            { return field.name == "channels" && !field.typeName.empty(); }));

    Editor::CurveValue restored;
    meta::Variant value(restored, meta::variant_policy::NoCopy{});
    const auto decode = [&]
    { return Core::AssetDefinitionSerializer::Deserialize(value, SerializationFormat::Binary, bytes.data(), bytes.size(), read, diagnostics); };
    ASSERT_TRUE(decode()) << (diagnostics.empty() ? "" : diagnostics.back().message);
    EXPECT_EQ(restored.channels, 3u);
    ASSERT_EQ(restored.keys.size(), 1u);
    EXPECT_DOUBLE_EQ(restored.keys.front().time, key.time);
    EXPECT_EQ(restored.keys.front().value, key.value);
    const std::string original = "channels";
    const auto location = std::search(bytes.begin(), bytes.end(), original.begin(), original.end());
    ASSERT_NE(location, bytes.end());
    *location = 'X';
    restored.channels = 7u;
    diagnostics.clear();
    ASSERT_TRUE(decode());
    EXPECT_EQ(restored.channels, 7u);
    EXPECT_TRUE(std::any_of(diagnostics.begin(), diagnostics.end(), [](const auto& item)
                            { return item.code == "binary-field-missing" && item.fieldPath == "channels"; }));
    EXPECT_TRUE(std::any_of(diagnostics.begin(), diagnostics.end(), [](const auto& item)
                            { return item.code == "binary-field-removed" && item.fieldPath == "Xhannels"; }));
    bytes.pop_back();
    EXPECT_FALSE(decode());
}

TEST_F(AssetDefinitionSerializerTest, RoundTripsTheFullDefinitionEnvelopeAsCbor)
{
    NLS::Editor::CurveValue source;
    source.channels = 3u;
    NLS::Editor::CurveValueKey key;
    key.time = 0.5;
    key.value = {0.25f, 0.5f, 0.75f, 1.0f};
    source.keys.push_back(key);

    const auto assetId = NLS::Core::AssetId(NLS::Guid::New());
    const NLS::Core::AssetDefinitionWriteOptions writeOptions {
        NLS::Core::MakeAssetTypeId("test.module:curve"), assetId, "test.curve", 2u, false};
    std::vector<uint8_t> encoded;
    std::vector<NLS::Core::AssetDefinitionDiagnostic> diagnostics;
    ASSERT_TRUE(NLS::Core::AssetDefinitionSerializer::Serialize(
        NLS::meta::Variant(source), writeOptions, NLS::SerializationFormat::Cbor, encoded, diagnostics));
    ASSERT_FALSE(encoded.empty());
    ASSERT_TRUE(diagnostics.empty());

    const auto envelope = nlohmann::json::from_cbor(encoded);
    EXPECT_EQ(envelope.at("format"), "Nullus.AssetDefinition");
    EXPECT_EQ(envelope.at("assetTypeId"), writeOptions.assetTypeId.value);
    EXPECT_EQ(envelope.at("assetId"), assetId.ToString());
    EXPECT_EQ(envelope.at("schemaId"), writeOptions.schemaId);
    EXPECT_EQ(envelope.at("schemaVersion"), writeOptions.schemaVersion);

    NLS::Editor::CurveValue legacy;
    NLS::meta::Variant legacyTarget(legacy, NLS::meta::variant_policy::NoCopy{});
    const NLS::Core::StructuredArtifactCodecOptions legacyOptions{
        writeOptions.assetTypeId, assetId, writeOptions.schemaId, writeOptions.schemaVersion};
    ASSERT_TRUE(NLS::Core::GenericStructuredArtifactCodec::Decode(legacyTarget, encoded, legacyOptions, diagnostics));
    EXPECT_EQ(legacy.channels, source.channels);
    ASSERT_EQ(legacy.keys.size(), 1u);
    EXPECT_EQ(legacy.keys.front().value, source.keys.front().value);

    NLS::Editor::CurveValue restored;
    NLS::meta::Variant target(restored, NLS::meta::variant_policy::NoCopy {});
    const NLS::Core::AssetDefinitionReadOptions readOptions {
        writeOptions.assetTypeId, assetId, writeOptions.schemaId, writeOptions.schemaVersion};
    ASSERT_TRUE(NLS::Core::AssetDefinitionSerializer::Deserialize(
        target, NLS::SerializationFormat::Cbor, encoded.data(), encoded.size(), readOptions, diagnostics));
    ASSERT_TRUE(diagnostics.empty());
    EXPECT_EQ(restored.channels, source.channels);
    ASSERT_EQ(restored.keys.size(), 1u);
    EXPECT_EQ(restored.keys.front().value, source.keys.front().value);
}

TEST_F(AssetDefinitionSerializerTest, RejectsMismatchedSchemaAndAssetIdentity)
{
    NLS::Editor::CurveValue source;
    const auto assetId = NLS::Core::AssetId(NLS::Guid::New());
    const NLS::Core::AssetDefinitionWriteOptions writeOptions {
        NLS::Core::MakeAssetTypeId("test.module:curve"),
        assetId,
        "test.curve",
        2u,
        false};

    std::string serialized;
    std::vector<NLS::Core::AssetDefinitionDiagnostic> diagnostics;
    ASSERT_TRUE(NLS::Core::AssetDefinitionSerializer::Serialize(
        NLS::meta::Variant(source),
        writeOptions,
        serialized,
        diagnostics));

    NLS::Editor::CurveValue restored;
    NLS::meta::Variant target(restored, NLS::meta::variant_policy::NoCopy {});
    const NLS::Core::AssetDefinitionReadOptions readOptions {
        writeOptions.assetTypeId,
        NLS::Core::AssetId(NLS::Guid::New()),
        writeOptions.schemaId,
        1u};
    EXPECT_FALSE(NLS::Core::AssetDefinitionSerializer::Deserialize(
        target,
        serialized,
        readOptions,
        diagnostics));
    ASSERT_FALSE(diagnostics.empty());
    EXPECT_EQ(diagnostics.back().code, "definition-asset-id-mismatch");
}

TEST_F(AssetDefinitionSerializerTest, SchemaCompatibilityIsExplicitAcrossDocumentAndArtifactFormats)
{
    using namespace NLS;
    Editor::CurveValue source;
    source.channels = 3u;
    const Core::AssetDefinitionWriteOptions write{Core::MakeAssetTypeId("test.module:curve"), Core::AssetId::New(), "test.curve", 2u};
    for (const auto format : {SerializationFormat::JsonText, SerializationFormat::Cbor, SerializationFormat::Binary})
    {
        SCOPED_TRACE(static_cast<int>(format));
        std::vector<uint8_t> bytes;
        std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
        ASSERT_TRUE(Core::AssetDefinitionSerializer::Serialize(meta::Variant(source), write, format, bytes, diagnostics));
        Editor::CurveValue destination;
        destination.channels = 1u;
        meta::Variant target(destination, meta::variant_policy::NoCopy{});
        Core::AssetDefinitionReadOptions read{write.assetTypeId, write.assetId, write.schemaId, 3u};
        const auto restore = [&]
        {
            diagnostics.clear();
            return Core::AssetDefinitionSerializer::Deserialize(target, format, bytes.data(), bytes.size(), read, diagnostics);
        };
        EXPECT_FALSE(restore());
        ASSERT_FALSE(diagnostics.empty());
        EXPECT_EQ(diagnostics.front().code, "definition-schema-version-mismatch");
        EXPECT_EQ(destination.channels, 1u);
        read.minimumSchemaVersion = 2u;
        ASSERT_TRUE(restore());
        EXPECT_EQ(destination.channels, 3u);
        read.expectedAssetId = Core::AssetId::New();
        EXPECT_FALSE(restore());
        ASSERT_FALSE(diagnostics.empty());
        EXPECT_EQ(diagnostics.front().code, "definition-asset-id-mismatch");
    }
}

TEST_F(AssetDefinitionSerializerTest, ReportsReflectionDeserializationFailures)
{
    const auto assetId = NLS::Core::AssetId(NLS::Guid::New());
    NLS::Editor::CurveValue restored;
    restored.channels = 3u;
    NLS::meta::Variant target(restored, NLS::meta::variant_policy::NoCopy {});
    const NLS::Core::AssetDefinitionReadOptions options {
        NLS::Core::MakeAssetTypeId("test.module:curve"),
        assetId,
        "test.curve",
        1u};
    const auto source = std::string(
        "{\"format\":\"Nullus.AssetDefinition\",\"assetTypeId\":\"test.module:curve\","
        "\"assetId\":\"" + assetId.ToString() + "\",\"schemaId\":\"test.curve\","
        "\"schemaVersion\":1,\"value\":7}");
    std::vector<NLS::Core::AssetDefinitionDiagnostic> diagnostics;
    EXPECT_FALSE(NLS::Core::AssetDefinitionSerializer::Deserialize(
        target,
        source,
        options,
        diagnostics));
    ASSERT_FALSE(diagnostics.empty());
    EXPECT_EQ(diagnostics.back().code, "definition-deserialize-failed");
    EXPECT_EQ(restored.channels, 3u);
}

TEST_F(AssetDefinitionSerializerTest, GenericStructuredCodecUsesTheSameDefinitionContract)
{
    NLS::Editor::CurveValue source;
    source.channels = 2u;
    const auto assetId = NLS::Core::AssetId(NLS::Guid::New());
    const NLS::Core::StructuredArtifactCodecOptions options {
        NLS::Core::MakeAssetTypeId("test.module:curve"),
        assetId,
        "test.curve",
        1u};

    std::vector<uint8_t> payload;
    std::vector<NLS::Core::AssetDefinitionDiagnostic> diagnostics;
    ASSERT_TRUE(NLS::Core::GenericStructuredArtifactCodec::Encode(
        NLS::meta::Variant(source),
        options,
        payload,
        diagnostics));
    ASSERT_FALSE(payload.empty());
    EXPECT_TRUE(NLS::Core::IsBinaryTransfer(payload));

    NLS::Editor::CurveValue restored;
    NLS::meta::Variant target(restored, NLS::meta::variant_policy::NoCopy {});
    ASSERT_TRUE(NLS::Core::GenericStructuredArtifactCodec::Decode(
        target,
        payload,
        options,
        diagnostics));
    EXPECT_EQ(restored.channels, source.channels);
}

TEST_F(AssetDefinitionSerializerTest, AssetLoadServiceLoadsGenericStructuredResource)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("NullusStructuredAsset-" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root);
    const auto cleanup = [&]()
    {
        std::error_code ignored;
        std::filesystem::remove_all(root, ignored);
    };

    const auto assetId = NLS::Core::AssetId(NLS::Guid::New());
    const NLS::Core::StructuredArtifactCodecOptions options {
        NLS::Core::MakeAssetTypeId("test.module:curve"),
        assetId,
        "test.curve",
        1u};
    NLS::Editor::CurveValue source;
    source.channels = 3u;
    std::vector<uint8_t> payload;
    std::vector<NLS::Core::AssetDefinitionDiagnostic> diagnostics;
    ASSERT_TRUE(NLS::Core::GenericStructuredArtifactCodec::Encode(
        NLS::meta::Variant(source),
        options,
        payload,
        diagnostics));

    NLS::Core::SerializedFileMetadata metadata;
    metadata.artifactType = NLS::Core::ArtifactType::Structured;
    metadata.schemaName = "structured";
    metadata.schemaVersion = NLS::Core::ArtifactSchemaVersion(metadata.artifactType);
    metadata.sourceAssetId = assetId;
    metadata.subAssetKey = "structured:main";
    metadata.targetPlatform = "win64";
    const auto bytes = NLS::Core::WriteSerializedFile(metadata, payload);
    const auto hash = NLS::Core::BuildArtifactStorageFileName(bytes.data(), bytes.size());
    const auto artifactPath = root / "Artifacts" / NLS::Core::BuildArtifactStorageRelativePath(hash);
    std::filesystem::create_directories(artifactPath.parent_path());
    {
        std::ofstream output(artifactPath, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(output);
        output.write(
            reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    }

    NLS::Engine::RuntimeAssetManifest manifest;
    manifest.targetPlatform = "win64";
    NLS::Engine::RuntimeAssetManifestEntry entry;
    entry.assetId = assetId;
    entry.subAssetKey = "structured:main";
    entry.artifactType = NLS::Core::ArtifactType::Structured;
    entry.loaderId = "structured";
    entry.artifactPath = artifactPath.generic_string();
    entry.contentHash = "sha256:" + hash;
    manifest.entries.push_back(std::move(entry));

    NLS::Engine::RuntimeAssetDatabase database(std::move(manifest));
    NLS::Core::ResourceLifetimeRegistry lifetime;
    NLS::Engine::AssetLoadService service(database, root, &lifetime);
    NLS::Engine::AssetLoadError error;
    ASSERT_TRUE(service.RegisterStructured<NLS::Editor::CurveValue>(
        options.assetTypeId,
        options.schemaId,
        options.schemaVersion,
        "structured",
        NLS::Core::ResourceLifetimeResourceType::GenericAsset,
        [](const NLS::Editor::CurveValue&) { return size_t(32u); },
        &error)) << error.message;

    const auto handle = service.Load<NLS::Editor::CurveValue>(
        {assetId, "structured:main"},
        "structured-load-test",
        error);
    ASSERT_TRUE(handle) << error.message;
    ASSERT_NE(handle.Get(), nullptr);
    EXPECT_EQ(handle.Get()->channels, source.channels);
    cleanup();
}
