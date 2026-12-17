#pragma once

#include "Assets/ArtifactManifest.h"
#include "CoreDef.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace NLS::Core
{
inline constexpr uint32_t kSerializedFileVersion = 2u;

/// @brief Validated extent of the stored metadata and payload.
struct SerializedFileHeader
{
    uint32_t containerVersion = 0;
    ArtifactType artifactType = ArtifactType::Unknown;
    uint32_t schemaVersion = 0;
    uint64_t metadataSize = 0;
    uint64_t payloadSize = 0;
    uint64_t payloadOffset = 0;
    uint64_t tableOffset = 0;
    uint64_t metadataHash = 0;
};

/// @brief A field in the transfer layout, ordered by declaration.
struct SerializedField
{
    std::string name;
    std::string typeName;
    friend bool operator==(const SerializedField&, const SerializedField&) = default;
};

/// @brief Type and layout used to decode objects in the file.
struct SerializedType
{
    ArtifactType artifactType = ArtifactType::Unknown;
    std::string schemaName;
    uint32_t schemaVersion = 1;
    std::string codecId;
    std::vector<SerializedField> fields;
    friend bool operator==(const SerializedType&, const SerializedType&) = default;
};

/// @brief One independently readable object with a payload-relative byte range.
struct SerializedObjectInfo
{
    int64_t localIdentifierInFile = 0;
    uint32_t typeIndex = 0;
    uint64_t byteStart = 0;
    uint64_t byteSize = 0;
    uint64_t contentHash = 0;
    friend bool operator==(const SerializedObjectInfo&, const SerializedObjectInfo&) = default;
};

/// @brief An external file addressed by GUID in development or by portable path in a package.
struct SerializedFileExternal
{
    AssetId assetId;
    std::string path;
    friend bool operator==(const SerializedFileExternal&, const SerializedFileExternal&) = default;
};

/// @brief Import provenance, integrity information and binary object tables.
struct SerializedFileMetadata
{
    ArtifactType artifactType = ArtifactType::Unknown;
    std::string schemaName;
    uint32_t schemaVersion = 1u;
    AssetId sourceAssetId;
    std::string subAssetKey;
    std::string displayName;
    std::string importerId;
    uint32_t importerVersion = 0u;
    std::string targetPlatform;
    std::vector<AssetDependencyRecord> dependencies;
    std::string payloadHash;
    std::string dependencyHash;
    std::string codecId;
    uint32_t containerVersion = kSerializedFileVersion;
    std::vector<SerializedType> types;
    std::vector<SerializedObjectInfo> objects;
    std::vector<SerializedFileExternal> externals;

    /// @brief Looks up an object in the validated, sorted file index.
    /// @param localIdentifierInFile File-local object number.
    /// @return Object extent, or null when the object is absent.
    [[nodiscard]] NLS_CORE_API const SerializedObjectInfo* FindObject(int64_t localIdentifierInFile) const;
};

struct SerializedFile
{
    SerializedFileMetadata metadata;
    std::vector<uint8_t> payload;
};

struct SerializedFileView
{
    SerializedFileMetadata metadata;
    const uint8_t* payloadData = nullptr;
    size_t payloadSize = 0u;
};

struct SerializedFilePayloadPrefix
{
    SerializedFileMetadata metadata;
    std::vector<uint8_t> bytes;
    uint64_t payloadSize = 0u;
    uint64_t payloadOffset = 0u;
};

struct SerializedFilePayloadText
{
    SerializedFileMetadata metadata;
    std::string payload;
};

/**
 * @brief One contiguous destination range for SerializedFileFileStream::ReadRanges.
 */
struct SerializedFileReadRange
{
    void* destination = nullptr;
    size_t byteSize = 0u;
};

/**
 * @brief Single-open random-access reader for one native artifact container file.
 * @note Supports mounted content sources and plain files behind one open handle,
 * so header, metadata, prefix, and payload reads share one open instead of
 * reopening the file per stage.
 */
class NLS_CORE_API SerializedFileFileStream
{
public:
    /**
     * @brief Opens the artifact file (or resolves it through content mounts).
     * @param path Artifact file path, or mounted content path.
     */
    explicit SerializedFileFileStream(std::filesystem::path path);

    SerializedFileFileStream(const SerializedFileFileStream&) = delete;
    SerializedFileFileStream& operator=(const SerializedFileFileStream&) = delete;

    /**
     * @brief Closes the underlying stream.
     */
    ~SerializedFileFileStream();

    /**
     * @brief Returns whether the backing source was opened successfully.
     * @return True when open with a known size.
     */
    [[nodiscard]] bool IsOpen() const;

    /**
     * @brief Returns the size of the backing source in bytes.
     * @return Source size, or 0 when not open.
     */
    [[nodiscard]] uint64_t Size() const;

    /**
     * @brief Reads one byte range at an absolute offset.
     * @param offset Byte offset in the source.
     * @param destination Output buffer; must hold byteCount bytes when byteCount is nonzero.
     * @param byteCount Number of bytes to read.
     * @return True when the full range was copied.
     */
    bool ReadAt(uint64_t offset, void* destination, size_t byteCount);

    /**
     * @brief Reads contiguous ranges in order starting at an absolute offset.
     * @param offset Byte offset of the first range in the source.
     * @param ranges Destination ranges laid out contiguously from offset.
     * @param cancellationFlag Optional flag checked between chunks.
     * @return True when every range was copied.
     */
    bool ReadRanges(
        uint64_t offset,
        std::span<const SerializedFileReadRange> ranges,
        const std::atomic_bool* cancellationFlag = nullptr);

    /**
     * @brief Reads and validates the container header, metadata, and payload prefix.
     * @param expectedType Required artifact type.
     * @param expectedSchemaVersion Required container schema version.
     * @param prefixSize Number of payload prefix bytes to read.
     * @param maxMetadataBytes Maximum accepted metadata size in bytes.
     * @return Parsed prefix, or std::nullopt on any validation failure.
     */
    std::optional<SerializedFilePayloadPrefix> ReadPrefix(
        ArtifactType expectedType,
        uint32_t expectedSchemaVersion,
        size_t prefixSize,
        uint64_t maxMetadataBytes = UINT64_MAX);

    /// @brief Reads one indexed object and verifies its own checksum without reading sibling payloads.
    /// @param expectedType File's primary asset type.
    /// @param expectedSchemaVersion Required primary schema.
    /// @param localIdentifierInFile Object number in this file.
    /// @param maxObjectBytes Largest allowed allocation for the requested object.
    /// @return The selected payload, or no value for invalid, missing or oversized objects.
    [[nodiscard]] std::optional<std::vector<uint8_t>> ReadObject(
        ArtifactType expectedType, uint32_t expectedSchemaVersion,
        int64_t localIdentifierInFile, uint64_t maxObjectBytes = UINT64_MAX);

    /**
     * @brief Reads and verifies one object using the index already read from this stream.
     * @param prefix Validated file prefix from ReadPrefix on the same open file.
     * @param localIdentifierInFile File-local object number.
     * @param maxObjectBytes Maximum bytes to allocate for this object.
     * @param cancellationFlag Optional signal checked between read chunks.
     * @return The object bytes, or no value on cancellation or validation failure.
     */
    [[nodiscard]] std::optional<std::vector<uint8_t>> ReadObject(
        const SerializedFilePayloadPrefix& prefix,
        int64_t localIdentifierInFile,
        uint64_t maxObjectBytes,
        const std::atomic_bool* cancellationFlag = nullptr);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

enum class SerializedFilePayloadValidation : uint8_t
{
    VerifyHash,
    // Only use after IsContentStorageArtifactPath and runtime authorization succeed.
    // ArtifactWriter hashes the complete stored blob and verifies an existing blob before reuse.
    TrustContentAddressedStorage
};

/// @brief Validates a serialized file header and its ranges without reading the payload.
/// @param bytes At least the fixed header bytes.
/// @param fileSize Complete container size in bytes.
/// @param diagnostics Optional reason for failure.
/// @return Validated ranges, or no value on a malformed or unsupported header.
NLS_CORE_API std::optional<SerializedFileHeader> ReadSerializedFileHeader(
    std::span<const uint8_t> bytes, uint64_t fileSize, std::string* diagnostics = nullptr);

/// @brief Derives the same object indices, type information and checksums used for storage and reuse.
/// @param metadata Destination metadata, including optional explicitly supplied object tables.
/// @param payload Object bytes before storage.
/// @return True if all types, file references and ranges are valid.
NLS_CORE_API bool PrepareSerializedFileMetadata(SerializedFileMetadata& metadata, std::span<const uint8_t> payload);

NLS_CORE_API size_t SerializedFileHeaderSize();
NLS_CORE_API ArtifactType ArtifactTypeFromName(const std::string& name);
NLS_CORE_API const char* ArtifactTypeName(ArtifactType type);
NLS_CORE_API std::string ComputeSerializedFilePayloadHash(const std::vector<uint8_t>& payload);
NLS_CORE_API std::string ComputeSerializedFilePayloadHash(const uint8_t* payload, size_t payloadSize);
NLS_CORE_API std::string ComputeSerializedFileDependencyHash(const std::vector<AssetDependencyRecord>& dependencies);
NLS_CORE_API std::vector<uint8_t> WriteSerializedFile(
    SerializedFileMetadata metadata,
    std::span<const uint8_t> payload);
NLS_CORE_API std::vector<uint8_t> WriteSerializedFile(
    SerializedFileMetadata metadata,
    const std::vector<uint8_t>& payload);
NLS_CORE_API std::optional<SerializedFile> ReadSerializedFile(
    const std::vector<uint8_t>& bytes,
    ArtifactType expectedType,
    uint32_t expectedSchemaVersion);
NLS_CORE_API std::optional<SerializedFileView> ReadSerializedFileView(
    const std::vector<uint8_t>& bytes,
    ArtifactType expectedType,
    uint32_t expectedSchemaVersion,
    std::string* diagnostics = nullptr);
NLS_CORE_API std::optional<SerializedFileView> ReadSerializedFileView(
    const std::vector<uint8_t>& bytes,
    ArtifactType expectedType,
    uint32_t expectedSchemaVersion,
    SerializedFilePayloadValidation payloadValidation,
    std::string* diagnostics = nullptr);
NLS_CORE_API std::optional<SerializedFileView> ReadSerializedFileView(
    std::span<const uint8_t> bytes,
    ArtifactType expectedType,
    uint32_t expectedSchemaVersion,
    SerializedFilePayloadValidation payloadValidation,
    std::string* diagnostics = nullptr);
NLS_CORE_API bool IsSerializedFile(const std::vector<uint8_t>& bytes);
NLS_CORE_API bool IsSerializedFile(std::span<const uint8_t> bytes);
NLS_CORE_API std::optional<SerializedFilePayloadPrefix> ReadSerializedFilePayloadPrefix(
    const std::vector<uint8_t>& bytes,
    ArtifactType expectedType,
    uint32_t expectedSchemaVersion,
    size_t prefixSize);
NLS_CORE_API std::optional<SerializedFilePayloadPrefix> ReadSerializedFilePayloadPrefixFromFile(
    const std::filesystem::path& path,
    ArtifactType expectedType,
    uint32_t expectedSchemaVersion,
    size_t prefixSize,
    uint64_t maxMetadataBytes = UINT64_MAX);
NLS_CORE_API std::optional<SerializedFilePayloadText> ReadSerializedFilePayloadTextFromFile(
    const std::filesystem::path& path,
    ArtifactType expectedType,
    uint32_t expectedSchemaVersion,
    uint64_t maxMetadataBytes = UINT64_MAX);
}
