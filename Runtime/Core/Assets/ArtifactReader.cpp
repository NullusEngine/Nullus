#include "Assets/ArtifactReader.h"

#include "Filesystem/FileSystemQuery.h"

#include "Assets/ArtifactManifest.h"
#include "Assets/ContentSource.h"

#include <algorithm>
#include <array>
#include <fstream>
#include <limits>
#include <utility>

namespace NLS::Core
{
namespace
{
void SetError(std::string* error, std::string message)
{
    if (error != nullptr)
        *error = std::move(message);
}

bool IsAuthorizedArtifactPath(
    const std::filesystem::path& path,
    const bool required)
{
    const auto portable = TryMakePortableContentArtifactPath(path.generic_string());
    if (portable.empty())
        return !required;
    return !required || IsRuntimeArtifactPathAuthorized(portable);
}
}

std::optional<std::vector<uint8_t>> ReadArtifactBytes(
    const std::filesystem::path& path,
    const uint64_t maximumBytes,
    const bool requireRuntimeAuthorization,
    std::string* error)
{
    if (!IsAuthorizedArtifactPath(path, requireRuntimeAuthorization))
    {
        SetError(error, "Runtime artifact path is not authorized: " + path.generic_string());
        return std::nullopt;
    }

    std::vector<uint8_t> bytes;
    if (HasContentMounts() && ContentSourceTable::Get().ReadAll(path, bytes, error))
    {
        if (bytes.size() > maximumBytes)
        {
            SetError(error, "Runtime artifact exceeds the configured size limit.");
            return std::nullopt;
        }
        return bytes;
    }

    // Previously one condition merged four outcomes and said "unavailable or exceeds the limit".
    // The reason now survives, so a reader can tell a permission failure from an oversized file.
    std::string sizeDiagnostics;
    const NLS::Core::QueryResult<uint64_t> sizeResult =
        NLS::Core::FilesystemQuery::FileSize(path, &sizeDiagnostics);
    const bool tooLarge = sizeResult.Ok() &&
        (sizeResult.value > maximumBytes ||
            sizeResult.value > static_cast<uint64_t>((std::numeric_limits<size_t>::max)()));
    if (!sizeResult.Ok() || tooLarge)
    {
        SetError(error, tooLarge
            ? "Runtime artifact exceeds the configured size limit: " + path.generic_string()
            : "Runtime artifact is unavailable (" +
                std::string(NLS::Core::FilesystemQuery::DescribeError(sizeResult.error)) + "): " +
                path.generic_string());
        return std::nullopt;
    }

    bytes.resize(static_cast<size_t>(sizeResult.value));
    std::ifstream input(path, std::ios::binary);
    if (!input || (!bytes.empty() && !input.read(
        reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))))
    {
        SetError(error, "Runtime artifact could not be read: " + path.generic_string());
        return std::nullopt;
    }
    return bytes;
}

std::optional<SerializedFile> ReadArtifactFile(
    const std::filesystem::path& path,
    const ArtifactReadOptions& options,
    std::string* error)
{
    return ReadArtifactFile(path, options, error, {});
}

std::optional<SerializedFile> ReadArtifactFile(
    const std::filesystem::path& path,
    const ArtifactReadOptions& options,
    std::string* error,
    const std::string_view expectedContentHash)
{
    if (options.expectedType == ArtifactType::Unknown)
    {
        SetError(error, "Artifact reader requires an expected artifact type.");
        return std::nullopt;
    }

    const auto bytes = ReadArtifactBytes(
        path,
        options.maximumBytes,
        options.requireRuntimeAuthorization,
        error);
    if (!bytes.has_value())
        return std::nullopt;

    if (!expectedContentHash.empty() &&
        expectedContentHash != "sha256:" + BuildArtifactStorageFileName(bytes->data(), bytes->size()))
    {
        SetError(error, "Runtime artifact content hash does not match its manifest: " + path.generic_string());
        return std::nullopt;
    }

    auto artifact = ReadSerializedFile(
        *bytes,
        options.expectedType,
        ArtifactSchemaVersion(options.expectedType));
    if (!artifact.has_value())
    {
        SetError(error, "Runtime artifact container validation failed: " + path.generic_string());
        return std::nullopt;
    }
    if (!options.expectedCodecId.empty() &&
        !artifact->metadata.codecId.empty() &&
        artifact->metadata.codecId != options.expectedCodecId)
    {
        SetError(error, "Runtime artifact codec identity does not match the requested codec: " + path.generic_string());
        return std::nullopt;
    }
    if (!options.expectedLoaderId.empty() &&
        artifact->metadata.schemaName != options.expectedLoaderId)
    {
        SetError(error, "Runtime artifact loader identity does not match its schema: " + path.generic_string());
        return std::nullopt;
    }
    if (error != nullptr)
        error->clear();
    return artifact;
}

std::optional<SerializedFile> ReadArtifactFileChunked(
    const std::filesystem::path& path,
    const ArtifactReadOptions& options,
    std::string* error,
    const std::string_view expectedContentHash)
{
    if (options.expectedType == ArtifactType::Unknown)
    {
        SetError(error, "Artifact reader requires an expected artifact type.");
        return std::nullopt;
    }

    if (!IsAuthorizedArtifactPath(path, options.requireRuntimeAuthorization))
    {
        SetError(error, "Runtime artifact path is not authorized: " + path.generic_string());
        return std::nullopt;
    }

    SerializedFileFileStream stream(path);
    if (!stream.IsOpen())
    {
        SetError(error, "Runtime artifact is unavailable: " + path.generic_string());
        return std::nullopt;
    }
    if (stream.Size() > options.maximumBytes || stream.Size() > static_cast<uint64_t>((std::numeric_limits<size_t>::max)()))
    {
        SetError(error, "Runtime artifact exceeds the configured size limit: " + path.generic_string());
        return std::nullopt;
    }

    const auto prefix = stream.ReadPrefix(
        options.expectedType,
        ArtifactSchemaVersion(options.expectedType),
        0u,
        options.maximumBytes);
    if (!prefix.has_value() || prefix->payloadOffset > stream.Size() || prefix->payloadSize > stream.Size() - prefix->payloadOffset || prefix->payloadOffset + prefix->payloadSize != stream.Size())
    {
        SetError(error, "Runtime artifact container validation failed: " + path.generic_string());
        return std::nullopt;
    }

    std::optional<Sha256Hasher> hash;
    if (!expectedContentHash.empty())
    {
        hash.emplace();
        std::array<uint8_t, 16384> buffer;
        for (uint64_t offset = 0; offset < prefix->payloadOffset;)
        {
            const auto size = static_cast<size_t>((std::min<uint64_t>)(buffer.size(), prefix->payloadOffset - offset));
            if (!stream.ReadAt(offset, buffer.data(), size) || !hash->Update(buffer.data(), size))
            {
                SetError(error, "Cannot verify serialized file header: " + path.generic_string());
                return std::nullopt;
            }
            offset += size;
        }
    }

    SerializedFile artifact;
    artifact.metadata = prefix->metadata;
    artifact.payload.resize(static_cast<size_t>(prefix->payloadSize));
    if (prefix->payloadSize > 0u && !stream.ReadAt(prefix->payloadOffset, artifact.payload.data(), artifact.payload.size()))
    {
        SetError(error, "Runtime artifact could not be read: " + path.generic_string());
        return std::nullopt;
    }

    if (hash && ((!artifact.payload.empty() && !hash->Update(artifact.payload.data(), artifact.payload.size())) || expectedContentHash != "sha256:" + ToHexString(hash->Finalize())))
    {
        SetError(error, "Runtime artifact content hash does not match its manifest: " + path.generic_string());
        return std::nullopt;
    }
    if (options.payloadValidation == SerializedFilePayloadValidation::VerifyHash &&
        artifact.metadata.payloadHash != ComputeSerializedFilePayloadHash(artifact.payload.data(), artifact.payload.size()))
    {
        SetError(error, "Runtime artifact container validation failed: " + path.generic_string());
        return std::nullopt;
    }
    if (artifact.metadata.dependencyHash != ComputeSerializedFileDependencyHash(artifact.metadata.dependencies))
    {
        SetError(error, "Runtime artifact container validation failed: " + path.generic_string());
        return std::nullopt;
    }
    if (!options.expectedCodecId.empty() &&
        !artifact.metadata.codecId.empty() &&
        artifact.metadata.codecId != options.expectedCodecId)
    {
        SetError(error, "Runtime artifact codec identity does not match the requested codec: " + path.generic_string());
        return std::nullopt;
    }
    if (!options.expectedLoaderId.empty() &&
        artifact.metadata.schemaName != options.expectedLoaderId)
    {
        SetError(error, "Runtime artifact loader identity does not match its schema: " + path.generic_string());
        return std::nullopt;
    }
    if (error != nullptr)
        error->clear();
    return artifact;
}
}
