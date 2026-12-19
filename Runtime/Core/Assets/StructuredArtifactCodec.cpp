#include "Assets/StructuredArtifactCodec.h"

#include "Serialize/AssetDefinitionSerializer.h"
#include "Serialize/BinaryTransfer.h"
#include "Serialize/Serializer.h"

#include <string_view>

namespace NLS::Core
{
bool GenericStructuredArtifactCodec::Encode(
    const meta::Variant& source,
    const StructuredArtifactCodecOptions& options,
    std::vector<uint8_t>& payload,
    std::vector<AssetDefinitionDiagnostic>& diagnostics)
{
    AssetDefinitionWriteOptions writeOptions;
    writeOptions.assetTypeId = options.assetTypeId;
    writeOptions.assetId = options.assetId;
    writeOptions.schemaId = options.schemaId;
    writeOptions.schemaVersion = options.schemaVersion;
    writeOptions.pretty = false;
    writeOptions.purpose = options.purpose;

    payload.clear();
    if (!AssetDefinitionSerializer::Serialize(
            source,
            writeOptions,
            NLS::SerializationFormat::Binary,
            payload,
            diagnostics))
    {
        return false;
    }
    if (payload.size() > options.maxBytes)
    {
        payload.clear();
        diagnostics.push_back({
            AssetDefinitionDiagnosticSeverity::Error,
            "structured-artifact-size-limit",
            "Structured artifact payload exceeds the configured size limit.",
            {},
            {}});
        return false;
    }

    return true;
}

bool GenericStructuredArtifactCodec::Encode(
    const meta::Variant& source,
    const StructuredArtifactCodecOptions& options,
    NLS::Vector<uint8_t, NLS::Base::AllocationCategory::Engine>& payload,
    std::vector<AssetDefinitionDiagnostic>& diagnostics)
{
    std::vector<uint8_t> encoded;
    const bool success = Encode(source, options, encoded, diagnostics);
    payload = std::move(encoded);
    return success;
}

bool GenericStructuredArtifactCodec::Decode(
    meta::Variant& target,
    const std::span<const uint8_t> payload,
    const StructuredArtifactCodecOptions& options,
    std::vector<AssetDefinitionDiagnostic>& diagnostics)
{
    if (payload.size() > options.maxBytes)
    {
        diagnostics.push_back({
            AssetDefinitionDiagnosticSeverity::Error,
            "structured-artifact-size-limit",
            "Structured artifact payload exceeds the configured size limit.",
            {},
            {}});
        return false;
    }

    AssetDefinitionReadOptions readOptions;
    readOptions.expectedAssetTypeId = options.assetTypeId;
    readOptions.expectedAssetId = options.assetId;
    readOptions.expectedSchemaId = options.schemaId;
    readOptions.expectedSchemaVersion = options.schemaVersion;
    readOptions.minimumSchemaVersion = options.minimumSchemaVersion;
    readOptions.maxBytes = options.maxBytes;
    readOptions.maxDepth = options.maxDepth;

    return AssetDefinitionSerializer::Deserialize(
        target,
        IsBinaryTransfer(payload) ? NLS::SerializationFormat::Binary : NLS::SerializationFormat::Cbor,
        payload.data(),
        payload.size(),
        readOptions,
        diagnostics);
}
}
