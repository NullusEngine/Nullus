#pragma once

#include "Assets/SerializedFile.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::Core
{
struct NLS_CORE_API ArtifactReadOptions
{
    ArtifactType expectedType = ArtifactType::Unknown;
    std::string expectedLoaderId;
    SerializedFilePayloadValidation payloadValidation = SerializedFilePayloadValidation::VerifyHash;
    uint64_t maximumBytes = UINT64_MAX;
    bool requireRuntimeAuthorization = true;
    std::string expectedCodecId;
};

NLS_CORE_API std::optional<std::vector<uint8_t>> ReadArtifactBytes(
    const std::filesystem::path& path,
    uint64_t maximumBytes = UINT64_MAX,
    bool requireRuntimeAuthorization = true,
    std::string* error = nullptr);

NLS_CORE_API std::optional<SerializedFile> ReadArtifactFile(
    const std::filesystem::path& path,
    const ArtifactReadOptions& options,
    std::string* error = nullptr);

// Also verifies the manifest's SHA-256 of the complete stored container.
// An empty hash means the caller has no manifest hash to verify.
NLS_CORE_API std::optional<SerializedFile> ReadArtifactFile(
    const std::filesystem::path& path,
    const ArtifactReadOptions& options,
    std::string* error,
    std::string_view expectedContentHash);

/**
 * @brief Reads an artifact container by streaming only its payload range from the backing file.
 * @param path Artifact file path, or mounted content path.
 * @param options Expected type, payload validation, size limit, and authorization requirements.
 * @param error Receives a diagnostic message on failure when non-null.
 * @param expectedContentHash When non-empty, falls back to the whole-file reader because the
 * stored-content hash covers the complete container bytes.
 * @return The parsed container with payload bytes, or std::nullopt on any validation failure.
 * @note Peak allocation is the payload plus one read chunk, never the whole container file
 * plus a payload copy. Header and metadata are read through the bounded prefix reader.
 */
NLS_CORE_API std::optional<SerializedFile> ReadArtifactFileChunked(
    const std::filesystem::path& path,
    const ArtifactReadOptions& options,
    std::string* error,
    std::string_view expectedContentHash = {});
}
