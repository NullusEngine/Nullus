#pragma once

#include "Assets/SerializedFile.h"
#include "Assets/AssetReference.h"
#include "Serialize/AssetDefinitionSerializer.h"

#include <functional>

namespace NLS::Core
{
/// @brief Stable payload encoding used by structured serialized types.
inline constexpr std::string_view kBinaryTransferCodec = "nullus.binary-transfer.v1";

/// @brief Detects the binary transfer signature without decoding object data.
/// @param bytes Encoded definition or bare transfer.
/// @return True for the binary transfer signature.
NLS_CORE_API bool IsBinaryTransfer(std::span<const uint8_t> bytes);

/// @brief Reads the root layout used by the serialized type table.
/// @param bytes Complete binary transfer.
/// @return Ordered field names and types, or no value for malformed data.
NLS_CORE_API std::optional<std::vector<SerializedField>> BinaryTransferLayout(std::span<const uint8_t> bytes);

/// @brief Rewrites a cooked binary transfer for a serialized player file.
/// @param bytes Input transfer with its cooked type and field layout.
/// @param source Expected owner of the cooked definition.
/// @param fileName Portable name of the output file.
/// @param remap Maps each nonempty typed asset reference as its value is transferred.
/// @return A player transfer preserving unrecognized fields and scalar encodings.
/// @throws std::invalid_argument For a malformed input or inconsistent identity.
NLS_CORE_API std::vector<uint8_t> TransferBinaryForPlayer(
    std::span<const uint8_t> bytes, AssetId source, std::string_view fileName,
    const std::function<AssetReference(const AssetReference&)>& remap);

/// @brief Writes one reflected definition or custom transfer without building a JSON document.
/// @param value Borrowed object to transfer.
/// @param definition Optional definition identity. Omit for a bare archive.
/// @param purpose Field-selection policy.
/// @return Binary transfer bytes.
std::vector<uint8_t> WriteBinaryTransfer(
    const meta::Variant& value, const AssetDefinitionWriteOptions* definition, TransferPurpose purpose);

/// @brief Restores one reflected value by matching names against the stored layout.
/// @param value Writable reflected value.
/// @param bytes Complete binary transfer.
/// @param definition Expected definition identity. Omit for a bare archive.
/// @param diagnostics Receives layout migration warnings and decoding errors.
/// @return True after a complete, type-compatible transfer.
bool ReadBinaryTransfer(
    meta::Variant& value, std::span<const uint8_t> bytes, const AssetDefinitionReadOptions* definition,
    std::vector<AssetDefinitionDiagnostic>& diagnostics);
} // namespace NLS::Core
