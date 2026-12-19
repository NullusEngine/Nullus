#pragma once

#include "Assets/AssetMeta.h"
#include "Containers/Vector.h"
#include "CoreDef.h"
#include "Reflection/Variant.h"
#include "Serialize/AssetDefinitionSerializer.h"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace NLS::Core
{
struct NLS_CORE_API StructuredArtifactCodecOptions
{
    AssetTypeId assetTypeId;
    AssetId assetId;
    std::string schemaId;
    uint32_t schemaVersion = 1u;
    size_t maxBytes = 64u * 1024u * 1024u;
    size_t maxDepth = 128u;
    TransferPurpose purpose = TransferPurpose::Document;
    uint32_t minimumSchemaVersion = 0u;
};

class NLS_CORE_API GenericStructuredArtifactCodec final
{
public:
    static bool Encode(
        const meta::Variant& source,
        const StructuredArtifactCodecOptions& options,
        std::vector<uint8_t>& payload,
        std::vector<AssetDefinitionDiagnostic>& diagnostics);

    /**
     * @brief Encodes into tracked payload storage.
     * @param source Source value to encode.
     * @param options Codec options.
     * @param payload Destination payload storage.
     * @param diagnostics Diagnostics collected during encoding.
     * @return True when encoding succeeds.
     */
    static bool Encode(
        const meta::Variant& source,
        const StructuredArtifactCodecOptions& options,
        NLS::Vector<uint8_t, NLS::Base::AllocationCategory::Engine>& payload,
        std::vector<AssetDefinitionDiagnostic>& diagnostics);

    static bool Decode(
        meta::Variant& target,
        std::span<const uint8_t> payload,
        const StructuredArtifactCodecOptions& options,
        std::vector<AssetDefinitionDiagnostic>& diagnostics);
};
}
