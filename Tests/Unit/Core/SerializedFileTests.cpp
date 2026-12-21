#include <gtest/gtest.h>

#include "Assets/ArtifactReader.h"
#include "Assets/LocalIdentifier.h"
#include "Assets/SerializedFile.h"
#include "Rendering/Assets/MeshArtifact.h"
#include "Rendering/Assets/ShaderArtifact.h"
#include "Rendering/Assets/TextureArtifact.h"

#include <cstdint>
#include <filesystem>
#include <fstream>

using namespace NLS::Core;

namespace
{
std::vector<uint8_t> MakePayload()
{
    return {0x10u, 0x20u, 0x30u, 0x40u, 0x50u};
}

void WriteU64(std::vector<uint8_t>& bytes, const size_t offset, const uint64_t value)
{
    ASSERT_LE(offset + sizeof(uint64_t), bytes.size());
    for (uint32_t byteIndex = 0u; byteIndex < 8u; ++byteIndex)
        bytes[offset + byteIndex] = static_cast<uint8_t>((value >> (byteIndex * 8u)) & 0xFFu);
}
}

TEST(SerializedFileTests, WritesMagicHeaderMetadataAndPayloadHash)
{
    SerializedFileMetadata metadata;
    metadata.artifactType = ArtifactType::Mesh;
    metadata.schemaName = "mesh";
    metadata.schemaVersion = 7u;
    metadata.sourceAssetId = AssetId(NLS::Guid::Parse("11111111-2222-4333-8444-555555555555"));
    metadata.subAssetKey = "mesh:body";
    metadata.importerId = "scene-model";
    metadata.importerVersion = 5u;
    metadata.targetPlatform = "editor";
    metadata.dependencies.push_back({
        AssetDependencyKind::SourceFileHash,
        "Assets/Models/Hero.fbx",
        "123:456"
    });

    const auto payload = MakePayload();
    const auto bytes = WriteSerializedFile(metadata, payload);

    ASSERT_GE(bytes.size(), SerializedFileHeaderSize());
    EXPECT_EQ(bytes[0], 'N');
    EXPECT_EQ(bytes[1], 'L');
    EXPECT_EQ(bytes[2], 'S');
    EXPECT_EQ(bytes[3], 'A');

    const auto parsed = ReadSerializedFile(bytes, ArtifactType::Mesh, 7u);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->metadata.artifactType, ArtifactType::Mesh);
    EXPECT_EQ(parsed->metadata.schemaName, "mesh");
    EXPECT_EQ(parsed->metadata.schemaVersion, 7u);
    EXPECT_EQ(parsed->metadata.containerVersion, 2u);
    ASSERT_EQ(parsed->metadata.types.size(), 1u);
    ASSERT_EQ(parsed->metadata.objects.size(), 1u);
    EXPECT_EQ(parsed->metadata.objects.front().localIdentifierInFile,
              MakeLocalIdentifierInFile(metadata.sourceAssetId.GetGuid(), metadata.subAssetKey));
    EXPECT_EQ(parsed->metadata.objects.front().byteSize, payload.size());
    EXPECT_EQ(parsed->metadata.sourceAssetId, metadata.sourceAssetId);
    EXPECT_EQ(parsed->metadata.subAssetKey, "mesh:body");
    EXPECT_EQ(parsed->metadata.importerId, "scene-model");
    EXPECT_EQ(parsed->metadata.importerVersion, 5u);
    EXPECT_EQ(parsed->metadata.targetPlatform, "editor");
    ASSERT_EQ(parsed->metadata.dependencies.size(), 1u);
    EXPECT_EQ(parsed->metadata.dependencies[0].kind, AssetDependencyKind::SourceFileHash);
    EXPECT_EQ(parsed->metadata.dependencies[0].value, "Assets/Models/Hero.fbx");
    EXPECT_EQ(parsed->metadata.dependencies[0].hashOrVersion, "123:456");
    EXPECT_EQ(parsed->metadata.payloadHash, ComputeSerializedFilePayloadHash(payload));
    EXPECT_EQ(parsed->metadata.dependencyHash, ComputeSerializedFileDependencyHash(metadata.dependencies));
    EXPECT_EQ(parsed->payload, payload);
}

TEST(SerializedFileTests, ReadsLegacyUnindexedFileAndRewritesItWithTables)
{
    SerializedFileMetadata metadata;
    metadata.artifactType = ArtifactType::Material;
    metadata.schemaName = "material";
    const auto payload = MakePayload();
    auto legacy = WriteSerializedFile(metadata, payload);
    const auto header = ReadSerializedFileHeader(legacy, legacy.size());
    ASSERT_TRUE(header);
    ASSERT_GT(header->metadataSize, header->tableOffset);
    const auto offset = SerializedFileHeaderSize() + header->tableOffset;
    legacy.erase(legacy.begin() + offset, legacy.begin() + header->payloadOffset);
    legacy[4] = 1;
    WriteU64(legacy, 24, header->tableOffset);
    WriteU64(legacy, 40, offset);
    WriteU64(legacy, 48, 0);
    WriteU64(legacy, 56, 0);
    const auto previous = ReadSerializedFile(legacy, ArtifactType::Material, 1u);
    ASSERT_TRUE(previous);
    EXPECT_EQ(previous->metadata.containerVersion, 1u);
    EXPECT_TRUE(previous->metadata.objects.empty());
    EXPECT_EQ(previous->payload, payload);
    const auto upgraded = WriteSerializedFile(previous->metadata, previous->payload);
    const auto current = ReadSerializedFile(upgraded, ArtifactType::Material, 1u);
    ASSERT_TRUE(current);
    EXPECT_EQ(current->metadata.containerVersion, 2u);
    ASSERT_NE(current->metadata.FindObject(1), nullptr);
    EXPECT_EQ(current->payload, payload);
}

TEST(SerializedFileTests, IndexedReadsCheckOnlyRequestedObjectAndPreserveExternalOrder)
{
    SerializedFileMetadata metadata;
    metadata.artifactType = ArtifactType::Mesh;
    metadata.schemaName = "mesh";
    metadata.types = {
        {ArtifactType::Mesh, "mesh", 1, {}, {{"vertices", "float3[]"}}},
        {ArtifactType::Material, "material", 2, "material", {{"name", "string"}}}};
    metadata.objects = {{28, 0, 0, 3}, {9, 1, 3, 2}};
    metadata.externals = {{AssetId::New(), {}}, {{}, "sharedassets0.assets"}};
    const auto payload = MakePayload();
    auto bytes = WriteSerializedFile(metadata, payload);
    const auto prefix = ReadSerializedFilePayloadPrefix(bytes, ArtifactType::Mesh, 1u, 0u);
    ASSERT_TRUE(prefix);
    EXPECT_EQ(prefix->metadata.types, metadata.types);
    EXPECT_EQ(prefix->metadata.externals, metadata.externals);
    const auto* material = prefix->metadata.FindObject(9);
    ASSERT_NE(material, nullptr);
    EXPECT_EQ(material->typeIndex, 1u);
    EXPECT_EQ(material->byteStart, 3u);
    EXPECT_EQ(prefix->metadata.FindObject(17), nullptr);
    const auto file = std::filesystem::temp_directory_path() / ("indexed-" + NLS::Guid::New().ToString());
    bytes[prefix->payloadOffset] ^= 1u;
    {
        std::ofstream output(file, std::ios::binary);
        output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(output.good());
    }
    {
        SerializedFileFileStream stream(file);
        ASSERT_TRUE(stream.IsOpen());
        EXPECT_FALSE(stream.ReadObject(ArtifactType::Mesh, 1u, 28));
        EXPECT_FALSE(stream.ReadObject(ArtifactType::Mesh, 1u, 9, 1));
        EXPECT_FALSE(stream.ReadObject(ArtifactType::Mesh, 1u, 17));
        const auto part = stream.ReadObject(ArtifactType::Mesh, 1u, 9);
        ASSERT_TRUE(part);
        EXPECT_EQ(*part, (std::vector<uint8_t>{0x40, 0x50}));
    }
    std::filesystem::remove(file);
    EXPECT_FALSE(ReadSerializedFile(bytes, ArtifactType::Mesh, 1u));
}

TEST(SerializedFileTests, RejectsInvalidTablesAndDamagedMetadataInAllViews)
{
    SerializedFileMetadata metadata;
    metadata.artifactType = ArtifactType::Prefab;
    metadata.schemaName = "prefab";
    const auto payload = MakePayload();
    metadata.objects = {{1, 0, 0, 3}, {2, 0, 2, 2}};
    EXPECT_TRUE(WriteSerializedFile(metadata, payload).empty());
    metadata.objects = {{1, 0, 0, 3}, {1, 0, 3, 2}};
    EXPECT_TRUE(WriteSerializedFile(metadata, payload).empty());
    metadata.objects = {{1, 1, 0, 5}};
    EXPECT_TRUE(WriteSerializedFile(metadata, payload).empty());
    metadata.objects = {{1, 0, UINT64_MAX, 5}};
    EXPECT_TRUE(WriteSerializedFile(metadata, payload).empty());
    metadata.objects.clear();
    metadata.externals = {{{}, "../outside.assets"}};
    EXPECT_TRUE(WriteSerializedFile(metadata, payload).empty());
    metadata.externals.clear();
    const auto dependency = AssetId::New();
    metadata.dependencies.push_back({AssetDependencyKind::ImportedArtifact, dependency.ToString(), "mesh:Hero"});
    metadata.dependencies.push_back({AssetDependencyKind::LocalArtifactReference, dependency.ToString(), "27"});
    auto bytes = WriteSerializedFile(metadata, payload);
    const auto prefix = ReadSerializedFilePayloadPrefix(bytes, ArtifactType::Prefab, 1u, 0u);
    ASSERT_TRUE(prefix);
    ASSERT_EQ(prefix->metadata.externals.size(), 1u);
    EXPECT_EQ(prefix->metadata.externals.front().assetId, dependency);
    bytes[prefix->payloadOffset - 1] ^= 1u;
    EXPECT_FALSE(ReadSerializedFilePayloadPrefix(bytes, ArtifactType::Prefab, 1u, 0u));
    EXPECT_FALSE(ReadSerializedFileView(bytes, ArtifactType::Prefab, 1u, SerializedFilePayloadValidation::TrustContentAddressedStorage));
    WriteU64(bytes, 48, UINT64_MAX);
    EXPECT_FALSE(ReadSerializedFileHeader(bytes, bytes.size()));
}

TEST(SerializedFileTests, RoundTripsPrefabValidationDependency)
{
    SerializedFileMetadata metadata;
    metadata.artifactType = ArtifactType::Prefab;
    metadata.schemaName = "prefab";
    metadata.schemaVersion = 1u;
    metadata.dependencies.push_back({
        AssetDependencyKind::PrefabValidation,
        "prefab:main",
        "123456789"
    });

    const auto payload = MakePayload();
    const auto bytes = WriteSerializedFile(metadata, payload);
    const auto parsed = ReadSerializedFile(bytes, ArtifactType::Prefab, 1u);

    ASSERT_TRUE(parsed.has_value());
    ASSERT_EQ(parsed->metadata.dependencies.size(), 1u);
    EXPECT_EQ(parsed->metadata.dependencies[0].kind, AssetDependencyKind::PrefabValidation);
    EXPECT_EQ(parsed->metadata.dependencies[0].value, "prefab:main");
    EXPECT_EQ(parsed->metadata.dependencies[0].hashOrVersion, "123456789");
}

TEST(SerializedFileTests, RejectsPayloadTampering)
{
    SerializedFileMetadata metadata;
    metadata.artifactType = ArtifactType::Texture;
    metadata.schemaName = "texture";
    metadata.schemaVersion = 2u;

    auto bytes = WriteSerializedFile(metadata, MakePayload());
    ASSERT_FALSE(bytes.empty());
    bytes.back() ^= 0x7Fu;

    EXPECT_FALSE(ReadSerializedFile(bytes, ArtifactType::Texture, 2u).has_value());
}

TEST(SerializedFileTests, ContentAddressedStorageMaySkipRedundantPayloadHash)
{
    SerializedFileMetadata metadata;
    metadata.artifactType = ArtifactType::Texture;
    metadata.schemaName = "texture";
    metadata.schemaVersion = 2u;

    auto bytes = WriteSerializedFile(metadata, MakePayload());
    ASSERT_FALSE(bytes.empty());
    bytes.back() ^= 0x7Fu;

    EXPECT_FALSE(ReadSerializedFileView(
        bytes,
        ArtifactType::Texture,
        2u,
        SerializedFilePayloadValidation::VerifyHash).has_value());
    EXPECT_TRUE(ReadSerializedFileView(
        bytes,
        ArtifactType::Texture,
        2u,
        SerializedFilePayloadValidation::TrustContentAddressedStorage).has_value());
}

TEST(SerializedFileTests, RejectsWrongKindOrSchema)
{
    SerializedFileMetadata metadata;
    metadata.artifactType = ArtifactType::Material;
    metadata.schemaName = "material";
    metadata.schemaVersion = 3u;

    const auto bytes = WriteSerializedFile(metadata, MakePayload());
    EXPECT_FALSE(ReadSerializedFile(bytes, ArtifactType::Mesh, 3u).has_value());
    EXPECT_FALSE(ReadSerializedFile(bytes, ArtifactType::Material, 4u).has_value());
}

TEST(SerializedFileTests, RejectsOverflowingHeaderSizesBeforeSlicingPayload)
{
    SerializedFileMetadata metadata;
    metadata.artifactType = ArtifactType::Mesh;
    metadata.schemaName = "mesh";
    metadata.schemaVersion = 3u;

    auto bytes = WriteSerializedFile(metadata, MakePayload());
    ASSERT_GE(bytes.size(), SerializedFileHeaderSize());

    constexpr size_t metadataSizeOffset = 24u;
    constexpr size_t payloadSizeOffset = 32u;
    constexpr size_t payloadOffsetOffset = 40u;

    auto overflowingMetadata = bytes;
    WriteU64(overflowingMetadata, metadataSizeOffset, UINT64_MAX);
    WriteU64(overflowingMetadata, payloadOffsetOffset, SerializedFileHeaderSize() - 1u);
    EXPECT_FALSE(ReadSerializedFile(overflowingMetadata, ArtifactType::Mesh, 3u).has_value());

    auto overflowingPayload = bytes;
    WriteU64(overflowingPayload, payloadSizeOffset, UINT64_MAX);
    EXPECT_FALSE(ReadSerializedFile(overflowingPayload, ArtifactType::Mesh, 3u).has_value());
}

TEST(SerializedFileTests, MeshAndTextureArtifactsUseNativeContainer)
{
    NLS::Render::MeshArtifactData mesh;
    mesh.indices = {0u, 1u, 2u};

    const auto meshBytes = NLS::Render::SerializeMeshArtifact(mesh);
    ASSERT_GE(meshBytes.size(), SerializedFileHeaderSize());
    EXPECT_EQ(meshBytes[0], 'N');
    EXPECT_EQ(meshBytes[1], 'L');
    EXPECT_EQ(meshBytes[2], 'S');
    EXPECT_EQ(meshBytes[3], 'A');
    EXPECT_TRUE(ReadSerializedFile(meshBytes, ArtifactType::Mesh, 3u).has_value());
    EXPECT_TRUE(NLS::Render::DeserializeMeshArtifact(meshBytes).has_value());

    NLS::Render::TextureArtifactData texture;
    texture.width = 1u;
    texture.height = 1u;
    texture.format = NLS::Render::TextureFormat::RGBA8;
    texture.colorSpace = NLS::Render::TextureArtifactColorSpace::Srgb;
    texture.mips.push_back({0u, 1u, 1u, 4u, 4u, {255u, 0u, 0u, 255u}});

    const auto textureBytes = NLS::Render::SerializeTextureArtifact(texture);
    ASSERT_GE(textureBytes.size(), SerializedFileHeaderSize());
    EXPECT_EQ(textureBytes[0], 'N');
    EXPECT_EQ(textureBytes[1], 'L');
    EXPECT_EQ(textureBytes[2], 'S');
    EXPECT_EQ(textureBytes[3], 'A');
    EXPECT_TRUE(ReadSerializedFile(textureBytes, ArtifactType::Texture, 4u).has_value());
    EXPECT_TRUE(NLS::Render::DeserializeTextureArtifact(textureBytes).has_value());
}

TEST(SerializedFileTests, ShaderArtifactUsesNativeContainerAndRejectsBarePayload)
{
    NLS::Render::ShaderArtifact artifact;
    artifact.sourcePath = "Assets/Shaders/Hero.hlsl";
    artifact.subAssetKey = "shader:Hero";
    artifact.targetPlatform = "editor";

    const auto bytes = NLS::Render::SerializeShaderArtifact(artifact);
    ASSERT_GE(bytes.size(), SerializedFileHeaderSize());
    EXPECT_EQ(bytes[0], 'N');
    EXPECT_EQ(bytes[1], 'L');
    EXPECT_EQ(bytes[2], 'S');
    EXPECT_EQ(bytes[3], 'A');

    const auto container = ReadSerializedFile(bytes, ArtifactType::Shader, 1u);
    ASSERT_TRUE(container.has_value());
    EXPECT_EQ(container->metadata.schemaName, "shader");
    EXPECT_TRUE(NLS::Render::DeserializeShaderArtifact(bytes).has_value());

    const std::string barePayload =
        "NULLUS_IMPORTED_SHADER_ARTIFACT=1\n"
        "SOURCE=Assets/Shaders/Hero.hlsl\n"
        "SUB_ASSET=shader:Hero\n"
        "TARGET_PLATFORM=editor\n";
    const std::vector<uint8_t> bareBytes(barePayload.begin(), barePayload.end());
    EXPECT_FALSE(NLS::Render::DeserializeShaderArtifact(bareBytes).has_value());
}

namespace
{
struct ScopedTempArtifactFile
{
    explicit ScopedTempArtifactFile(const std::vector<uint8_t>& bytes)
    {
        path = std::filesystem::temp_directory_path() /
            ("nullus_chunked_artifact_" + NLS::Guid::New().ToString() + ".bin");
        std::ofstream output(path, std::ios::binary);
        output.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    }

    ~ScopedTempArtifactFile()
    {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
    }

    std::filesystem::path path;
};

ArtifactReadOptions MakeChunkedMaterialOptions()
{
    ArtifactReadOptions options;
    options.expectedType = ArtifactType::Material;
    options.expectedLoaderId = "material";
    options.payloadValidation = SerializedFilePayloadValidation::VerifyHash;
    options.requireRuntimeAuthorization = false;
    return options;
}
}

TEST(SerializedFileTests, ChunkedReaderMatchesWholeFileReader)
{
    SerializedFileMetadata metadata;
    metadata.artifactType = ArtifactType::Material;
    metadata.schemaName = "material";
    metadata.schemaVersion = ArtifactSchemaVersion(ArtifactType::Material);
    metadata.sourceAssetId = AssetId(NLS::Guid::Parse("11111111-2222-4333-8444-555555555555"));
    metadata.subAssetKey = "material:hero";
    metadata.dependencies.push_back({
        AssetDependencyKind::SourceFileHash,
        "Assets/Materials/Hero.mat",
        "42:1"});

    const auto payload = MakePayload();
    const auto bytes = WriteSerializedFile(metadata, payload);
    const ScopedTempArtifactFile file(bytes);

    const auto options = MakeChunkedMaterialOptions();
    std::string error;
    const auto whole = ReadArtifactFile(file.path, options, &error);
    ASSERT_TRUE(whole.has_value()) << error;
    const auto chunked = ReadArtifactFileChunked(file.path, options, &error);
    ASSERT_TRUE(chunked.has_value()) << error;

    EXPECT_EQ(chunked->payload, whole->payload);
    EXPECT_EQ(chunked->payload, payload);
    EXPECT_EQ(chunked->metadata.schemaName, whole->metadata.schemaName);
    EXPECT_EQ(chunked->metadata.sourceAssetId, whole->metadata.sourceAssetId);
    EXPECT_EQ(chunked->metadata.subAssetKey, whole->metadata.subAssetKey);
    EXPECT_EQ(chunked->metadata.payloadHash, whole->metadata.payloadHash);
    EXPECT_EQ(chunked->metadata.dependencies.size(), whole->metadata.dependencies.size());
}

TEST(SerializedFileTests, ChunkedReaderRejectsTamperedPayloadAndOversize)
{
    SerializedFileMetadata metadata;
    metadata.artifactType = ArtifactType::Material;
    metadata.schemaName = "material";
    metadata.schemaVersion = ArtifactSchemaVersion(ArtifactType::Material);

    auto tampered = WriteSerializedFile(metadata, MakePayload());
    ASSERT_FALSE(tampered.empty());
    tampered.back() ^= 0x7Fu;
    const ScopedTempArtifactFile tamperedFile(tampered);

    std::string error;
    EXPECT_FALSE(ReadArtifactFileChunked(tamperedFile.path, MakeChunkedMaterialOptions(), &error).has_value());
    EXPECT_FALSE(error.empty());

    const auto validBytes = WriteSerializedFile(metadata, MakePayload());
    const ScopedTempArtifactFile validFile(validBytes);
    auto limitedOptions = MakeChunkedMaterialOptions();
    limitedOptions.maximumBytes = 8u;
    EXPECT_FALSE(ReadArtifactFileChunked(validFile.path, limitedOptions, &error).has_value());
}

TEST(SerializedFileTests, ChunkedReaderChecksTheCompleteStoredContentHash)
{
    SerializedFileMetadata metadata;
    metadata.artifactType = ArtifactType::Material;
    metadata.schemaName = "material";
    metadata.schemaVersion = ArtifactSchemaVersion(ArtifactType::Material);

    const auto bytes = WriteSerializedFile(metadata, MakePayload());
    const ScopedTempArtifactFile file(bytes);
    const auto options = MakeChunkedMaterialOptions();
    const std::string expectedHash =
        "sha256:" + BuildArtifactStorageFileName(bytes.data(), bytes.size());

    std::string error;
    EXPECT_TRUE(ReadArtifactFileChunked(file.path, options, &error, expectedHash).has_value()) << error;
    EXPECT_FALSE(ReadArtifactFileChunked(
        file.path, options, &error, "sha256:0000000000000000000000000000000000000000000000000000000000000000").has_value());
}

TEST(SerializedFileTests, ArtifactStorageFileNameSupportsBoundedHashPrefixes)
{
    const std::string storageKey = "BuiltinMeshArtifact:Models/Cone.fbx";
    const auto fullName = BuildArtifactStorageFileName(storageKey);
    const auto shortName = BuildArtifactStorageFileName(storageKey, 32u);

    ASSERT_EQ(fullName.size(), 64u);
    EXPECT_EQ(shortName, fullName.substr(0u, 32u));
    EXPECT_TRUE(BuildArtifactStorageFileName(storageKey, 0u).empty());
    EXPECT_TRUE(BuildArtifactStorageFileName(storageKey, 65u).empty());
}
