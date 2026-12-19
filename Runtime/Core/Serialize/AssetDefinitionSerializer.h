#pragma once

#include "Assets/AssetMeta.h"
#include "CoreDef.h"
#include "JsonFwd.h"
#include "Reflection/Variant.h"
#include "Serialize/ObjectArchive.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace NLS
{
enum class SerializationFormat : uint8_t;
}

namespace NLS::Core
{
class Asset;

enum class AssetDefinitionDiagnosticSeverity : uint8_t
{
    Error,
    Warning
};

struct NLS_CORE_API AssetDefinitionDiagnostic
{
    AssetDefinitionDiagnosticSeverity severity = AssetDefinitionDiagnosticSeverity::Error;
    std::string code;
    std::string message;
    std::filesystem::path path;
    std::string fieldPath;
};

struct NLS_CORE_API AssetDefinitionReadOptions
{
    AssetTypeId expectedAssetTypeId;
    AssetId expectedAssetId;
    std::string expectedSchemaId;
    uint32_t expectedSchemaVersion = 1u;
    size_t maxBytes = 64u * 1024u * 1024u;
    size_t maxDepth = 128u;
    bool allowLegacyValue = false;
    uint32_t minimumSchemaVersion = 0u;

    /// @brief Checks the version interval explicitly supported by the caller.
    /// @param version Stored schema revision.
    /// @return True for the requested version or an opted-in older revision.
    [[nodiscard]] bool AcceptsSchemaVersion(uint64_t version) const
    {
        return version == expectedSchemaVersion || (minimumSchemaVersion != 0u && minimumSchemaVersion <= version && version < expectedSchemaVersion);
    }
};

struct NLS_CORE_API AssetDefinitionWriteOptions
{
    AssetTypeId assetTypeId;
    AssetId assetId;
    std::string schemaId;
    uint32_t schemaVersion = 1u;
    bool pretty = true;
    TransferPurpose purpose = TransferPurpose::Document;
};

class NLS_CORE_API AssetDefinitionSerializer final
{
public:
    // Bump when shared reflected definition bytes change.
    static constexpr uint32_t EncodingRevision = 4u;
    /// @brief Writes an asset or a reflected value with a consistent field policy.
    /// @param value Input value.
    /// @param payload Destination value tree.
    /// @param purpose Document or player release transfer.
    static void SerializeValue(const meta::Variant& value, nlohmann::json& payload, TransferPurpose purpose = TransferPurpose::Document);
    static void DeserializeValue(meta::Variant& target, const nlohmann::json& payload);
    // JSON remains a document/backend boundary. Asset classes participate in
    // the format-neutral Transfer contract through these adapters.
    /// @brief Invokes the asset's transfer method for the requested consumer.
    /// @param asset Asset to serialize.
    /// @param payload Destination value tree.
    /// @param purpose Document or player release transfer.
    static void SerializeTransfer(const Asset& asset, nlohmann::json& payload, TransferPurpose purpose = TransferPurpose::Document);
    static void DeserializeTransfer(Asset& asset, const nlohmann::json& payload);
    // Both wire formats visit the asset through the same Transfer implementation.
    /// @brief Encodes the asset through its transfer method.
    /// @param asset Asset to serialize.
    /// @param format Output encoding.
    /// @param output Destination bytes.
    /// @param error Failure details.
    /// @param purpose Document or player release transfer.
    /// @return True if the asset was encoded.
    static bool SerializeTransfer(const Asset& asset, NLS::SerializationFormat format,
                                  std::vector<uint8_t>& output, std::string& error, TransferPurpose purpose = TransferPurpose::Document);
    static bool DeserializeTransfer(Asset& asset, NLS::SerializationFormat format,
        const uint8_t* data, size_t size, std::string& error);

    // For native codecs that combine reflected fields with a specialized
    // section (for example a graph, typed curves or UI node properties).
    static nlohmann::json SerializeFields(const meta::Variant& value);
    static void DeserializeFields(meta::Variant& target, const nlohmann::json& object,
        std::initializer_list<std::string_view> required = {});
    // Copies writable reflected fields without copying non-reflected object state.
    static void CopyFields(meta::Variant& target, const meta::Variant& source);
    static bool SerializeDefault(
        const AssetMeta& asset,
        std::string& output,
        std::vector<AssetDefinitionDiagnostic>& diagnostics);
    static bool Serialize(
        const meta::Variant& source,
        const AssetDefinitionWriteOptions& options,
        std::string& output,
        std::vector<AssetDefinitionDiagnostic>& diagnostics);

    static bool Serialize(
        const meta::Variant& source,
        const AssetDefinitionWriteOptions& options,
        NLS::SerializationFormat format,
        std::vector<uint8_t>& output,
        std::vector<AssetDefinitionDiagnostic>& diagnostics);

    /// @brief Reads one validated document for a type-specific migration before field transfer.
    /// @param source Serialized JSON definition or an explicitly allowed bare value.
    /// @param options Required identity, schema and size limits.
    /// @param value Receives the inner value only after validation succeeds.
    /// @param diagnostics Receives parse and validation errors.
    /// @param identity Optional destination for the envelope identity, empty for a bare value.
    /// @return True if the document can be transferred.
    static bool ReadDocument(std::string_view source, const AssetDefinitionReadOptions& options,
                             nlohmann::json& value, std::vector<AssetDefinitionDiagnostic>& diagnostics,
                             AssetId* identity = nullptr);

    static bool Deserialize(
        meta::Variant& target,
        std::string_view source,
        const AssetDefinitionReadOptions& options,
        std::vector<AssetDefinitionDiagnostic>& diagnostics);

    static bool Deserialize(
        meta::Variant& target,
        NLS::SerializationFormat format,
        const uint8_t* source,
        size_t sourceSize,
        const AssetDefinitionReadOptions& options,
        std::vector<AssetDefinitionDiagnostic>& diagnostics);

    static bool ReadFile(
        meta::Variant& target,
        const std::filesystem::path& path,
        const AssetDefinitionReadOptions& options,
        std::vector<AssetDefinitionDiagnostic>& diagnostics);

    static bool WriteFile(
        const meta::Variant& source,
        const std::filesystem::path& path,
        const AssetDefinitionWriteOptions& options,
        std::vector<AssetDefinitionDiagnostic>& diagnostics);
};
}
