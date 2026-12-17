#include "Assets/SerializedFile.h"
#include "Serialize/BinaryTransfer.h"

#include "Assets/ArtifactLoadTelemetry.h"
#include "Assets/AssetPath.h"
#include "Assets/BlockCacheReader.h"
#include "Assets/LocalIdentifier.h"

#include <algorithm>
#include <bit>
#include <unordered_set>
#include <charconv>
#include <array>
#include <chrono>
#include <filesystem>
#include <limits>
#include <optional>
#include <sstream>
#include <utility>

namespace NLS::Core
{
namespace
{
constexpr uint32_t kSerializedFileMagic = 0x41534C4Eu; // "NLSA" little-endian.
constexpr uint32_t kSerializedFileFlagsLittleEndian = 1u;
constexpr uint64_t kSerializedFileHeaderSize = 64u;

const char* ToMetadataString(const ArtifactType type)
{
    const auto* name = ArtifactSchemaName(type);
    return name[0] == '\0' ? "unknown" : name;
}

ArtifactType ArtifactTypeFromMetadataString(const std::string& value)
{
    for (auto ordinal = 1u; ordinal < static_cast<uint32_t>(ArtifactType::Count); ++ordinal)
    {
        const auto type = static_cast<ArtifactType>(ordinal);
        if (value == ArtifactSchemaName(type))
            return type;
    }
    return ArtifactType::Unknown;
}

const char* ToMetadataString(const AssetDependencyKind kind)
{
    switch (kind)
    {
    case AssetDependencyKind::SourceFileHash: return "source-file-hash";
    case AssetDependencyKind::SourceAssetGuid: return "source-asset-guid";
    case AssetDependencyKind::ImportedArtifact: return "imported-artifact";
    case AssetDependencyKind::PathToGuidMapping: return "path-to-guid-mapping";
    case AssetDependencyKind::BuildTarget: return "build-target";
    case AssetDependencyKind::ImporterVersion: return "importer-version";
    case AssetDependencyKind::PostprocessorVersion: return "postprocessor-version";
    case AssetDependencyKind::PrefabBase: return "prefab-base";
    case AssetDependencyKind::NestedPrefab: return "nested-prefab";
    case AssetDependencyKind::PrefabOverrideTarget: return "prefab-override-target";
    case AssetDependencyKind::RuntimeComponentCapability: return "runtime-component-capability";
    case AssetDependencyKind::RawPackageFile: return "raw-package-file";
    case AssetDependencyKind::PrefabValidation: return "prefab-validation";
    case AssetDependencyKind::ArtifactBuildInput: return "artifact-build-input";
    case AssetDependencyKind::LocalArtifactReference: return "local-artifact-reference";
    }
    return "unknown";
}

std::optional<AssetDependencyKind> DependencyKindFromMetadataString(const std::string& value)
{
    if (value == "source-file-hash") return AssetDependencyKind::SourceFileHash;
    if (value == "source-asset-guid") return AssetDependencyKind::SourceAssetGuid;
    if (value == "imported-artifact") return AssetDependencyKind::ImportedArtifact;
    if (value == "path-to-guid-mapping") return AssetDependencyKind::PathToGuidMapping;
    if (value == "build-target") return AssetDependencyKind::BuildTarget;
    if (value == "importer-version") return AssetDependencyKind::ImporterVersion;
    if (value == "postprocessor-version") return AssetDependencyKind::PostprocessorVersion;
    if (value == "prefab-base") return AssetDependencyKind::PrefabBase;
    if (value == "nested-prefab") return AssetDependencyKind::NestedPrefab;
    if (value == "prefab-override-target") return AssetDependencyKind::PrefabOverrideTarget;
    if (value == "runtime-component-capability") return AssetDependencyKind::RuntimeComponentCapability;
    if (value == "raw-package-file") return AssetDependencyKind::RawPackageFile;
    if (value == "prefab-validation") return AssetDependencyKind::PrefabValidation;
    if (value == "artifact-build-input") return AssetDependencyKind::ArtifactBuildInput;
    if (value == "local-artifact-reference") return AssetDependencyKind::LocalArtifactReference;
    return std::nullopt;
}

void AppendUInt32(std::vector<uint8_t>& bytes, const uint32_t value)
{
    bytes.push_back(static_cast<uint8_t>(value & 0xFFu));
    bytes.push_back(static_cast<uint8_t>((value >> 8u) & 0xFFu));
    bytes.push_back(static_cast<uint8_t>((value >> 16u) & 0xFFu));
    bytes.push_back(static_cast<uint8_t>((value >> 24u) & 0xFFu));
}

void AppendUInt64(std::vector<uint8_t>& bytes, const uint64_t value)
{
    for (uint32_t byteIndex = 0u; byteIndex < 8u; ++byteIndex)
        bytes.push_back(static_cast<uint8_t>((value >> (byteIndex * 8u)) & 0xFFu));
}

bool ReadUInt32(const std::span<const uint8_t> bytes, size_t& offset, uint32_t& value)
{
    if (offset + sizeof(uint32_t) > bytes.size())
        return false;
    value =
        static_cast<uint32_t>(bytes[offset]) |
        (static_cast<uint32_t>(bytes[offset + 1u]) << 8u) |
        (static_cast<uint32_t>(bytes[offset + 2u]) << 16u) |
        (static_cast<uint32_t>(bytes[offset + 3u]) << 24u);
    offset += sizeof(uint32_t);
    return true;
}

bool ReadUInt64(const std::span<const uint8_t> bytes, size_t& offset, uint64_t& value)
{
    if (offset + sizeof(uint64_t) > bytes.size())
        return false;
    value = 0u;
    for (uint32_t byteIndex = 0u; byteIndex < 8u; ++byteIndex)
        value |= static_cast<uint64_t>(bytes[offset + byteIndex]) << (byteIndex * 8u);
    offset += sizeof(uint64_t);
    return true;
}

void AppendHeader(std::vector<uint8_t>& bytes, const SerializedFileHeader& header)
{
    AppendUInt32(bytes, kSerializedFileMagic);
    AppendUInt32(bytes, header.containerVersion);
    AppendUInt32(bytes, static_cast<uint32_t>(kSerializedFileHeaderSize));
    AppendUInt32(bytes, kSerializedFileFlagsLittleEndian);
    AppendUInt32(bytes, static_cast<uint32_t>(header.artifactType));
    AppendUInt32(bytes, header.schemaVersion);
    AppendUInt64(bytes, header.metadataSize);
    AppendUInt64(bytes, header.payloadSize);
    AppendUInt64(bytes, header.payloadOffset);
    AppendUInt64(bytes, header.tableOffset);
    AppendUInt64(bytes, header.metadataHash);
}

bool ReadHeader(std::span<const uint8_t> bytes, SerializedFileHeader& header, uint64_t fileSize, std::string* diagnostics = nullptr)
{
    const auto fail = [diagnostics](const char* message)
    {
        if (diagnostics)
            *diagnostics = message;
        return false;
    };
    if (bytes.size() < kSerializedFileHeaderSize || fileSize < kSerializedFileHeaderSize)
        return fail("Native artifact container is smaller than the header.");

    size_t offset = 0;
    uint32_t magic = 0, headerSize = 0, flags = 0, type = 0;
    if (!ReadUInt32(bytes, offset, magic) || !ReadUInt32(bytes, offset, header.containerVersion) || !ReadUInt32(bytes, offset, headerSize) || !ReadUInt32(bytes, offset, flags) || !ReadUInt32(bytes, offset, type) || !ReadUInt32(bytes, offset, header.schemaVersion) || !ReadUInt64(bytes, offset, header.metadataSize) || !ReadUInt64(bytes, offset, header.payloadSize) || !ReadUInt64(bytes, offset, header.payloadOffset) || !ReadUInt64(bytes, offset, header.tableOffset) || !ReadUInt64(bytes, offset, header.metadataHash))
        return fail("Native artifact container header is truncated.");

    if (magic != kSerializedFileMagic || headerSize != kSerializedFileHeaderSize || (header.containerVersion != 1u && header.containerVersion != kSerializedFileVersion) || flags != kSerializedFileFlagsLittleEndian || type == 0u || type >= static_cast<uint32_t>(ArtifactType::Count) || header.schemaVersion == 0u)
        return fail("Native artifact container header is invalid.");
    header.artifactType = static_cast<ArtifactType>(type);
    if (header.metadataSize > fileSize - kSerializedFileHeaderSize || header.metadataSize > static_cast<uint64_t>((std::numeric_limits<std::ptrdiff_t>::max)()) || header.payloadOffset != kSerializedFileHeaderSize + header.metadataSize || header.payloadSize != fileSize - header.payloadOffset || fileSize > static_cast<uint64_t>((std::numeric_limits<std::ptrdiff_t>::max)()))
        return fail("Native artifact payload is missing or truncated.");

    if (header.containerVersion == 1u)
    {
        if (header.tableOffset || header.metadataHash)
            return fail("Invalid reserved fields in version 1.");
        header.tableOffset = header.metadataSize;
    }
    else if (header.tableOffset == 0u || header.tableOffset >= header.metadataSize)
        return fail("Invalid object table offset.");
    return true;
}

std::string EscapeValue(std::string_view value)
{
    std::string escaped;
    escaped.reserve(value.size());
    for (const char character : value)
    {
        switch (character)
        {
        case '\\': escaped += "\\\\"; break;
        case '\n': escaped += "\\n"; break;
        case '\r': escaped += "\\r"; break;
        case '\t': escaped += "\\t"; break;
        case '|': escaped += "\\p"; break;
        default: escaped.push_back(character); break;
        }
    }
    return escaped;
}

std::string UnescapeValue(std::string_view value)
{
    std::string unescaped;
    unescaped.reserve(value.size());
    bool escaping = false;
    for (const char character : value)
    {
        if (!escaping)
        {
            if (character == '\\')
                escaping = true;
            else
                unescaped.push_back(character);
            continue;
        }

        switch (character)
        {
        case 'n': unescaped.push_back('\n'); break;
        case 'r': unescaped.push_back('\r'); break;
        case 't': unescaped.push_back('\t'); break;
        case 'p': unescaped.push_back('|'); break;
        default: unescaped.push_back(character); break;
        }
        escaping = false;
    }
    if (escaping)
        unescaped.push_back('\\');
    return unescaped;
}

std::vector<std::string> SplitEscapedList(std::string_view text)
{
    std::vector<std::string> parts;
    std::string current;
    bool escaping = false;
    for (const char character : text)
    {
        if (!escaping && character == '|')
        {
            parts.push_back(current);
            current.clear();
            continue;
        }

        current.push_back(character);
        escaping = !escaping && character == '\\';
        if (escaping)
            continue;
        escaping = false;
    }
    parts.push_back(current);
    return parts;
}

std::optional<uint32_t> ParseUInt32(const std::string& text)
{
    uint32_t value = 0u;
    const auto* begin = text.data();
    const auto* end = text.data() + text.size();
    const auto result = std::from_chars(begin, end, value);
    if (result.ec != std::errc {} || result.ptr != end)
        return std::nullopt;
    return value;
}

void AppendMetadataLine(std::string& output, const std::string& key, std::string_view value)
{
    output += key;
    output.push_back('=');
    output += EscapeValue(value);
    output.push_back('\n');
}

std::string SerializeMetadata(const SerializedFileMetadata& metadata)
{
    std::string text;
    AppendMetadataLine(text, "ARTIFACT_TYPE", ToMetadataString(metadata.artifactType));
    AppendMetadataLine(text, "SCHEMA_NAME", metadata.schemaName);
    AppendMetadataLine(text, "SCHEMA_VERSION", std::to_string(metadata.schemaVersion));
    if (metadata.sourceAssetId.IsValid())
        AppendMetadataLine(text, "SOURCE_ASSET_ID", metadata.sourceAssetId.ToString());
    AppendMetadataLine(text, "SUB_ASSET_KEY", metadata.subAssetKey);
    AppendMetadataLine(text, "DISPLAY_NAME", metadata.displayName);
    AppendMetadataLine(text, "IMPORTER_ID", metadata.importerId);
    AppendMetadataLine(text, "IMPORTER_VERSION", std::to_string(metadata.importerVersion));
    AppendMetadataLine(text, "TARGET_PLATFORM", metadata.targetPlatform);
    AppendMetadataLine(text, "CODEC_ID", metadata.codecId);
    AppendMetadataLine(text, "PAYLOAD_HASH", metadata.payloadHash);
    AppendMetadataLine(text, "DEPENDENCY_HASH", metadata.dependencyHash);
    for (const auto& dependency : metadata.dependencies)
    {
        std::string value = ToMetadataString(dependency.kind);
        value.push_back('|');
        value += EscapeValue(dependency.value);
        value.push_back('|');
        value += EscapeValue(dependency.hashOrVersion);
        AppendMetadataLine(text, "DEPENDENCY", value);
    }
    return text;
}

std::optional<SerializedFileMetadata> DeserializeMetadata(std::string_view text)
{
    SerializedFileMetadata metadata;
    std::stringstream stream {std::string(text)};
    std::string line;
    while (std::getline(stream, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;

        const auto equals = line.find('=');
        if (equals == std::string::npos)
            return std::nullopt;

        const auto key = line.substr(0u, equals);
        const auto value = UnescapeValue(std::string_view(line).substr(equals + 1u));
        if (key == "ARTIFACT_TYPE")
            metadata.artifactType = ArtifactTypeFromMetadataString(value);
        else if (key == "SCHEMA_NAME")
            metadata.schemaName = value;
        else if (key == "SCHEMA_VERSION")
        {
            const auto parsed = ParseUInt32(value);
            if (!parsed.has_value())
                return std::nullopt;
            metadata.schemaVersion = *parsed;
        }
        else if (key == "SOURCE_ASSET_ID")
        {
            if (!value.empty())
            {
                const auto parsed = NLS::Guid::TryParse(value);
                if (!parsed.has_value())
                    return std::nullopt;
                metadata.sourceAssetId = AssetId(*parsed);
            }
        }
        else if (key == "SUB_ASSET_KEY")
            metadata.subAssetKey = value;
        else if (key == "DISPLAY_NAME")
            metadata.displayName = value;
        else if (key == "IMPORTER_ID")
            metadata.importerId = value;
        else if (key == "IMPORTER_VERSION")
        {
            const auto parsed = ParseUInt32(value);
            if (!parsed.has_value())
                return std::nullopt;
            metadata.importerVersion = *parsed;
        }
        else if (key == "TARGET_PLATFORM")
            metadata.targetPlatform = value;
        else if (key == "CODEC_ID")
            metadata.codecId = value;
        else if (key == "PAYLOAD_HASH")
            metadata.payloadHash = value;
        else if (key == "DEPENDENCY_HASH")
            metadata.dependencyHash = value;
        else if (key == "DEPENDENCY")
        {
            const auto parts = SplitEscapedList(value);
            if (parts.size() != 3u)
                return std::nullopt;
            const auto kind = DependencyKindFromMetadataString(parts[0]);
            if (!kind.has_value())
                return std::nullopt;
            metadata.dependencies.push_back({
                *kind,
                UnescapeValue(parts[1]),
                UnescapeValue(parts[2])
            });
        }
    }

    if (metadata.artifactType == ArtifactType::Unknown ||
        metadata.schemaName.empty() ||
        metadata.schemaVersion == 0u ||
        metadata.payloadHash.empty() ||
        metadata.dependencyHash.empty())
    {
        return std::nullopt;
    }
    return metadata;
}

uint64_t Fnv1a64(std::string_view bytes)
{
    uint64_t hash = 1469598103934665603ull;
    for (const auto byte : bytes)
    {
        hash ^= static_cast<uint8_t>(byte);
        hash *= 1099511628211ull;
    }
    return hash;
}

uint64_t HashRange(std::span<const uint8_t> bytes)
{
    return Fnv1a64(bytes.empty() ? std::string_view{} :
                                   std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
}

bool ValidateTables(const SerializedFileMetadata& metadata, uint64_t payloadSize)
{
    if (metadata.types.empty() || metadata.objects.empty() || metadata.types.size() > UINT32_MAX || metadata.objects.size() > UINT32_MAX || metadata.externals.size() > INT32_MAX)
        return false;
    const auto& primary = metadata.types.front();
    if (primary.artifactType != metadata.artifactType || primary.schemaName != metadata.schemaName || primary.schemaVersion != metadata.schemaVersion || (primary.codecId != metadata.codecId && primary.codecId != kBinaryTransferCodec))
        return false;
    for (const auto& type : metadata.types)
    {
        if (type.artifactType == ArtifactType::Unknown || type.artifactType >= ArtifactType::Count || type.schemaName.empty() || !type.schemaVersion || type.fields.size() > UINT32_MAX)
            return false;
        std::unordered_set<std::string_view> names;
        for (const auto& field : type.fields)
        {
            if (field.name.empty() || field.typeName.empty() || !names.emplace(field.name).second)
                return false;
        }
    }
    std::vector<std::pair<uint64_t, uint64_t>> ranges;
    std::optional<int64_t> previous;
    for (const auto& object : metadata.objects)
    {
        if (!object.localIdentifierInFile || (previous && object.localIdentifierInFile <= *previous) || object.typeIndex >= metadata.types.size() || object.byteStart > payloadSize || object.byteSize > payloadSize - object.byteStart)
            return false;
        previous = object.localIdentifierInFile;
        if (object.byteSize)
            ranges.emplace_back(object.byteStart, object.byteStart + object.byteSize);
    }
    std::sort(ranges.begin(), ranges.end());
    for (size_t index = 1u; index < ranges.size(); ++index)
    {
        if (ranges[index].first < ranges[index - 1u].second)
            return false;
    }
    std::unordered_set<AssetId> ids;
    std::unordered_set<std::string_view> paths;
    for (const auto& external : metadata.externals)
    {
        if (external.assetId.IsValid())
        {
            if (external.assetId == metadata.sourceAssetId || !ids.insert(external.assetId).second)
                return false;
            continue;
        }
        const std::filesystem::path path(external.path);
        if (external.path.empty() || external.path.find_first_of("\\:") != std::string::npos || external.path.find('\0') != std::string::npos || path.has_root_path() || path.lexically_normal().generic_string() != external.path || *path.begin() == ".." || path.filename().empty() || external.path == "." || !paths.insert(external.path).second)
            return false;
    }
    return true;
}

void CollectExternals(SerializedFileMetadata& metadata)
{
    std::unordered_set<AssetId> seen;
    for (const auto& dependency : metadata.dependencies)
    {
        switch (dependency.kind)
        {
            case AssetDependencyKind::ImportedArtifact:
            case AssetDependencyKind::LocalArtifactReference:
            case AssetDependencyKind::NestedPrefab:
            case AssetDependencyKind::PrefabBase:
            case AssetDependencyKind::ArtifactBuildInput:
                break;
            default:
                continue;
        }
        const auto guid = NLS::Guid::TryParse(std::string_view(dependency.value).substr(0, dependency.value.find('#')));
        if (!guid || !guid->IsValid())
            continue;
        const AssetId asset(*guid);
        if (asset != metadata.sourceAssetId && seen.insert(asset).second)
            metadata.externals.push_back({asset, {}});
    }
}

bool AppendTables(std::string& metadataText, const SerializedFileMetadata& metadata)
{
    std::vector<uint8_t> bytes;
    const auto writeString = [&](const std::string& value)
    {
        if (value.size() > UINT32_MAX)
            return false;
        AppendUInt32(bytes, static_cast<uint32_t>(value.size()));
        bytes.insert(bytes.end(), value.begin(), value.end());
        return true;
    };
    AppendUInt32(bytes, static_cast<uint32_t>(metadata.types.size()));
    AppendUInt32(bytes, static_cast<uint32_t>(metadata.objects.size()));
    AppendUInt32(bytes, static_cast<uint32_t>(metadata.externals.size()));
    for (const auto& type : metadata.types)
    {
        AppendUInt32(bytes, static_cast<uint32_t>(type.artifactType));
        AppendUInt32(bytes, type.schemaVersion);
        if (!writeString(type.schemaName) || !writeString(type.codecId))
            return false;
        AppendUInt32(bytes, static_cast<uint32_t>(type.fields.size()));
        for (const auto& field : type.fields)
        {
            if (!writeString(field.name) || !writeString(field.typeName))
                return false;
        }
    }
    for (const auto& object : metadata.objects)
    {
        AppendUInt64(bytes, std::bit_cast<uint64_t>(object.localIdentifierInFile));
        AppendUInt32(bytes, object.typeIndex);
        AppendUInt64(bytes, object.byteStart);
        AppendUInt64(bytes, object.byteSize);
        AppendUInt64(bytes, object.contentHash);
    }
    for (const auto& external : metadata.externals)
    {
        if (!writeString(external.assetId.IsValid() ? external.assetId.ToString() : std::string{}) || !writeString(external.path))
            return false;
    }
    metadataText.append(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    return true;
}

bool ReadTables(std::span<const uint8_t> bytes, SerializedFileMetadata& metadata)
{
    size_t offset = 0;
    const auto readString = [&](std::string& value)
    {
        uint32_t size = 0;
        if (!ReadUInt32(bytes, offset, size) || size > bytes.size() - offset)
            return false;
        value.assign(reinterpret_cast<const char*>(bytes.data() + offset), size);
        offset += size;
        return true;
    };
    uint32_t types = 0, objects = 0, externals = 0;
    if (!ReadUInt32(bytes, offset, types) || !ReadUInt32(bytes, offset, objects) || !ReadUInt32(bytes, offset, externals) || 20ull * types + 36ull * objects + 8ull * externals > bytes.size() - offset)
        return false;
    for (uint32_t i = 0; i < types; ++i)
    {
        SerializedType type;
        uint32_t kind = 0, fields = 0;
        if (!ReadUInt32(bytes, offset, kind) || kind >= static_cast<uint32_t>(ArtifactType::Count) || !ReadUInt32(bytes, offset, type.schemaVersion) || !readString(type.schemaName) || !readString(type.codecId) || !ReadUInt32(bytes, offset, fields) || fields > (bytes.size() - offset) / 8u)
            return false;
        type.artifactType = static_cast<ArtifactType>(kind);
        for (uint32_t field = 0; field < fields; ++field)
        {
            auto& item = type.fields.emplace_back();
            if (!readString(item.name) || !readString(item.typeName))
                return false;
        }
        metadata.types.push_back(std::move(type));
    }
    for (uint32_t i = 0; i < objects; ++i)
    {
        auto& item = metadata.objects.emplace_back();
        uint64_t id = 0;
        if (!ReadUInt64(bytes, offset, id) || !ReadUInt32(bytes, offset, item.typeIndex) || !ReadUInt64(bytes, offset, item.byteStart) || !ReadUInt64(bytes, offset, item.byteSize) || !ReadUInt64(bytes, offset, item.contentHash))
            return false;
        item.localIdentifierInFile = std::bit_cast<int64_t>(id);
    }
    for (uint32_t i = 0; i < externals; ++i)
    {
        auto& external = metadata.externals.emplace_back();
        std::string text;
        if (!readString(text) || !readString(external.path))
            return false;
        if (!text.empty())
        {
            const auto id = NLS::Guid::TryParse(text);
            if (!id || !id->IsValid())
                return false;
            external.assetId = AssetId(*id);
        }
    }
    return offset == bytes.size();
}

std::optional<SerializedFileMetadata> ReadMetadata(const SerializedFileHeader& header, std::string_view text)
{
    if (header.metadataSize != text.size() || header.tableOffset > text.size())
        return std::nullopt;
    if (header.containerVersion >= 2u && Fnv1a64(text) != header.metadataHash)
        return std::nullopt;
    auto metadata = DeserializeMetadata(text.substr(0, static_cast<size_t>(header.tableOffset)));
    if (!metadata || metadata->artifactType != header.artifactType || metadata->schemaVersion != header.schemaVersion || metadata->dependencyHash != ComputeSerializedFileDependencyHash(metadata->dependencies))
        return std::nullopt;
    metadata->containerVersion = header.containerVersion;
    if (header.containerVersion == 1u)
        return metadata;
    const auto tables = text.substr(static_cast<size_t>(header.tableOffset));
    if (!ReadTables({reinterpret_cast<const uint8_t*>(tables.data()), tables.size()}, *metadata) || !ValidateTables(*metadata, header.payloadSize))
        return std::nullopt;
    return metadata;
}
} // namespace

std::optional<SerializedFileHeader> ReadSerializedFileHeader(
    std::span<const uint8_t> bytes, uint64_t fileSize, std::string* diagnostics)
{
    SerializedFileHeader header;
    if (!ReadHeader(bytes, header, fileSize, diagnostics))
        return std::nullopt;
    return header;
}

const SerializedObjectInfo* SerializedFileMetadata::FindObject(int64_t localIdentifierInFile) const
{
    const auto found = std::lower_bound(objects.begin(), objects.end(), localIdentifierInFile, [](const SerializedObjectInfo& object, int64_t key)
                                        { return object.localIdentifierInFile < key; });
    return found == objects.end() || found->localIdentifierInFile != localIdentifierInFile ? nullptr : &*found;
}

size_t SerializedFileHeaderSize()
{
    return static_cast<size_t>(kSerializedFileHeaderSize);
}

std::string ComputeSerializedFilePayloadHash(const std::vector<uint8_t>& payload)
{
    return ComputeSerializedFilePayloadHash(payload.data(), payload.size());
}

std::string ComputeSerializedFilePayloadHash(const uint8_t* payload, const size_t payloadSize)
{
    return "fnv1a64:" + std::to_string(HashRange({payload, payloadSize}));
}

std::string ComputeSerializedFileDependencyHash(const std::vector<AssetDependencyRecord>& dependencies)
{
    std::vector<std::string> normalized;
    normalized.reserve(dependencies.size());
    for (const auto& dependency : dependencies)
    {
        normalized.push_back(
            std::string(ToMetadataString(dependency.kind)) +
            "|" + dependency.value +
            "|" + dependency.hashOrVersion);
    }
    std::sort(normalized.begin(), normalized.end());

    std::string joined;
    for (const auto& dependency : normalized)
    {
        joined += dependency;
        joined.push_back('\n');
    }
    return "fnv1a64:" + std::to_string(Fnv1a64(joined));
}

ArtifactType ArtifactTypeFromName(const std::string& name) { return ArtifactTypeFromMetadataString(name); }
const char* ArtifactTypeName(ArtifactType type) { return ToMetadataString(type); }

bool PrepareSerializedFileMetadata(SerializedFileMetadata& metadata, std::span<const uint8_t> payload)
{
    metadata.containerVersion = kSerializedFileVersion;
    if (metadata.artifactType == ArtifactType::Unknown ||
        metadata.schemaName.empty() ||
        metadata.schemaVersion == 0u)
    {
        return false;
    }

    if (metadata.types.empty())
        metadata.types.push_back({metadata.artifactType, metadata.schemaName, metadata.schemaVersion, metadata.codecId, {}});
    if (IsBinaryTransfer(payload))
    {
        auto layout = BinaryTransferLayout(payload);
        if (!layout)
            return false;
        metadata.types.front().codecId = kBinaryTransferCodec;
        metadata.types.front().fields = std::move(*layout);
    }
    if (metadata.objects.empty())
    {
        const int64_t id = metadata.sourceAssetId.IsValid() ?
                               MakeLocalIdentifierInFile(metadata.sourceAssetId.GetGuid(), metadata.subAssetKey) :
                               1;
        metadata.objects.push_back({id, 0u, 0u, payload.size()});
    }
    if (metadata.externals.empty())
        CollectExternals(metadata);
    std::sort(metadata.objects.begin(), metadata.objects.end(), [](const auto& left, const auto& right)
              { return left.localIdentifierInFile < right.localIdentifierInFile; });
    if (!ValidateTables(metadata, payload.size()))
        return false;
    const auto payloadHash = HashRange(payload);
    metadata.payloadHash = "fnv1a64:" + std::to_string(payloadHash);
    for (auto& object : metadata.objects)
    {
        object.contentHash = object.byteSize == payload.size() ? payloadHash :
                                                                 HashRange(payload.subspan(static_cast<size_t>(object.byteStart), static_cast<size_t>(object.byteSize)));
    }
    metadata.dependencyHash = ComputeSerializedFileDependencyHash(metadata.dependencies);
    return true;
}

std::vector<uint8_t> WriteSerializedFile(
    SerializedFileMetadata metadata,
    const std::span<const uint8_t> payload)
{
    if (!PrepareSerializedFileMetadata(metadata, payload))
        return {};
    auto metadataText = SerializeMetadata(metadata);
    const auto tableOffset = metadataText.size();
    if (!AppendTables(metadataText, metadata))
        return {};

    if (metadataText.size() > std::numeric_limits<uint64_t>::max() ||
        payload.size() > std::numeric_limits<uint64_t>::max() ||
        static_cast<uint64_t>(metadataText.size()) > std::numeric_limits<uint64_t>::max() - kSerializedFileHeaderSize ||
        static_cast<uint64_t>(payload.size()) > std::numeric_limits<uint64_t>::max() - kSerializedFileHeaderSize - static_cast<uint64_t>(metadataText.size()))
    {
        return {};
    }

    SerializedFileHeader header;
    header.containerVersion = kSerializedFileVersion;
    header.artifactType = metadata.artifactType;
    header.schemaVersion = metadata.schemaVersion;
    header.tableOffset = tableOffset;
    header.metadataHash = Fnv1a64(metadataText);
    header.metadataSize = static_cast<uint64_t>(metadataText.size());
    header.payloadSize = static_cast<uint64_t>(payload.size());
    header.payloadOffset = kSerializedFileHeaderSize + header.metadataSize;

    std::vector<uint8_t> bytes;
    bytes.reserve(static_cast<size_t>(header.payloadOffset + header.payloadSize));
    AppendHeader(bytes, header);
    bytes.insert(bytes.end(), metadataText.begin(), metadataText.end());
    bytes.insert(bytes.end(), payload.begin(), payload.end());
    return bytes;
}

std::vector<uint8_t> WriteSerializedFile(
    SerializedFileMetadata metadata,
    const std::vector<uint8_t>& payload)
{
    return WriteSerializedFile(
        std::move(metadata),
        std::span<const uint8_t>(payload.data(), payload.size()));
}

std::optional<SerializedFile> ReadSerializedFile(
    const std::vector<uint8_t>& bytes,
    const ArtifactType expectedType,
    const uint32_t expectedSchemaVersion)
{
    auto view = ReadSerializedFileView(bytes, expectedType, expectedSchemaVersion);
    if (!view.has_value())
        return std::nullopt;

    SerializedFile container;
    container.metadata = std::move(view->metadata);
    container.payload.assign(view->payloadData, view->payloadData + view->payloadSize);
    RecordArtifactLoadTelemetry({
        ArtifactLoadTelemetryStage::SerializedFilePayloadCopy,
        {},
        view->payloadSize});
    return container;
}

std::optional<SerializedFileView> ReadSerializedFileView(
    const std::vector<uint8_t>& bytes,
    const ArtifactType expectedType,
    const uint32_t expectedSchemaVersion,
    std::string* diagnostics)
{
    return ReadSerializedFileView(
        std::span<const uint8_t>(bytes.data(), bytes.size()),
        expectedType,
        expectedSchemaVersion,
        SerializedFilePayloadValidation::VerifyHash,
        diagnostics);
}

std::optional<SerializedFileView> ReadSerializedFileView(
    const std::vector<uint8_t>& bytes,
    const ArtifactType expectedType,
    const uint32_t expectedSchemaVersion,
    const SerializedFilePayloadValidation payloadValidation,
    std::string* diagnostics)
{
    return ReadSerializedFileView(
        std::span<const uint8_t>(bytes.data(), bytes.size()),
        expectedType,
        expectedSchemaVersion,
        payloadValidation,
        diagnostics);
}

std::optional<SerializedFileView> ReadSerializedFileView(
    const std::span<const uint8_t> bytes,
    const ArtifactType expectedType,
    const uint32_t expectedSchemaVersion,
    const SerializedFilePayloadValidation payloadValidation,
    std::string* diagnostics)
{
    const auto parseBegin = std::chrono::steady_clock::now();
    struct ScopedParseTelemetry
    {
        std::chrono::steady_clock::time_point begin;
        size_t byteCount;

        ~ScopedParseTelemetry()
        {
            RecordArtifactLoadTelemetry({
                ArtifactLoadTelemetryStage::NativeContainerParseHash,
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - begin),
                byteCount});
        }
    } telemetry {parseBegin, bytes.size()};

    SerializedFileHeader header;
    if (!ReadHeader(bytes, header, bytes.size(), diagnostics) || header.artifactType != expectedType || header.schemaVersion != expectedSchemaVersion)
    {
        if (diagnostics && diagnostics->empty())
            *diagnostics = "Native artifact header type or schema does not match the expected artifact.";
        return std::nullopt;
    }

    const auto metadataBegin = bytes.data() + static_cast<size_t>(kSerializedFileHeaderSize);
    const std::string metadataText(
        reinterpret_cast<const char*>(metadataBegin),
        static_cast<size_t>(header.metadataSize));
    auto metadata = ReadMetadata(header, metadataText);
    if (!metadata)
    {
        if (diagnostics)
            *diagnostics = "Native artifact metadata is invalid or does not match the expected artifact.";
        return std::nullopt;
    }

    const auto payloadData = bytes.data() + static_cast<size_t>(header.payloadOffset);
    const auto payloadSize = static_cast<size_t>(header.payloadSize);
    if (payloadValidation == SerializedFilePayloadValidation::VerifyHash &&
        metadata->payloadHash != ComputeSerializedFilePayloadHash(payloadData, payloadSize))
    {
        if (diagnostics)
            *diagnostics = "Native artifact payload hash mismatch.";
        return std::nullopt;
    }

    RecordArtifactLoadTelemetry({
        ArtifactLoadTelemetryStage::SerializedFileLowCopyView,
        {},
        payloadSize});

    SerializedFileView view;
    view.metadata = std::move(*metadata);
    view.payloadData = payloadData;
    view.payloadSize = payloadSize;
    return view;
}

bool IsSerializedFile(const std::vector<uint8_t>& bytes)
{
    return IsSerializedFile(std::span<const uint8_t>(bytes.data(), bytes.size()));
}

bool IsSerializedFile(const std::span<const uint8_t> bytes)
{
    if (bytes.size() < sizeof(uint32_t))
        return false;

    size_t offset = 0u;
    uint32_t magic = 0u;
    return ReadUInt32(bytes, offset, magic) && magic == kSerializedFileMagic;
}

std::optional<SerializedFilePayloadPrefix> ReadSerializedFilePayloadPrefix(
    const std::vector<uint8_t>& bytes,
    const ArtifactType expectedType,
    const uint32_t expectedSchemaVersion,
    const size_t prefixSize)
{
    SerializedFileHeader header;
    if (!ReadHeader(bytes, header, bytes.size()) || header.artifactType != expectedType || header.schemaVersion != expectedSchemaVersion || header.payloadSize < prefixSize)
    {
        return std::nullopt;
    }

    const auto metadataBegin = bytes.begin() + static_cast<std::ptrdiff_t>(kSerializedFileHeaderSize);
    const auto metadataEnd = metadataBegin + static_cast<std::ptrdiff_t>(header.metadataSize);
    const std::string metadataText(metadataBegin, metadataEnd);
    auto metadata = ReadMetadata(header, metadataText);
    if (!metadata)
    {
        return std::nullopt;
    }

    SerializedFilePayloadPrefix result;
    result.metadata = std::move(*metadata);
    result.bytes.resize(prefixSize);
    if (prefixSize > 0u)
    {
        const auto payloadBegin = bytes.begin() + static_cast<std::ptrdiff_t>(header.payloadOffset);
        std::copy(payloadBegin, payloadBegin + static_cast<std::ptrdiff_t>(prefixSize), result.bytes.begin());
    }
    result.payloadSize = header.payloadSize;
    result.payloadOffset = header.payloadOffset;
    return result;
}

struct SerializedFileFileStream::Impl
{
    explicit Impl(std::filesystem::path source)
        : path(std::move(source))
        , reader(path)
    {
    }

    std::filesystem::path path;
    BlockCacheReader reader;
};

SerializedFileFileStream::SerializedFileFileStream(std::filesystem::path path)
    : m_impl(std::make_unique<Impl>(std::move(path)))
{
}

SerializedFileFileStream::~SerializedFileFileStream() = default;

bool SerializedFileFileStream::IsOpen() const
{
    return m_impl->reader.IsOpen();
}

uint64_t SerializedFileFileStream::Size() const
{
    return m_impl->reader.Size();
}

bool SerializedFileFileStream::ReadAt(
    const uint64_t offset,
    void* destination,
    const size_t byteCount)
{
    return m_impl->reader.ReadRange(offset, destination, byteCount);
}

bool SerializedFileFileStream::ReadRanges(
    const uint64_t offset,
    const std::span<const SerializedFileReadRange> ranges,
    const std::atomic_bool* cancellationFlag)
{
    const auto isCancelled = [cancellationFlag]
    {
        return cancellationFlag != nullptr &&
            cancellationFlag->load(std::memory_order_acquire);
    };
    if (!IsOpen() || isCancelled())
        return false;

    uint64_t totalByteSize = 0u;
    for (const auto& range : ranges)
    {
        if ((range.byteSize > 0u && range.destination == nullptr) ||
            range.byteSize > (std::numeric_limits<uint64_t>::max)() - totalByteSize)
        {
            return false;
        }
        totalByteSize += range.byteSize;
    }
    if (offset > Size() || totalByteSize > Size() - offset)
        return false;

    uint64_t currentOffset = offset;
    for (const auto& range : ranges)
    {
        if (!m_impl->reader.ReadRange(currentOffset, range.destination, range.byteSize, cancellationFlag))
            return false;
        currentOffset += range.byteSize;
    }
    return !isCancelled();
}

std::optional<SerializedFilePayloadPrefix> SerializedFileFileStream::ReadPrefix(
    const ArtifactType expectedType,
    const uint32_t expectedSchemaVersion,
    const size_t prefixSize,
    const uint64_t maxMetadataBytes)
{
    if (!IsOpen())
        return std::nullopt;

    const auto bytesBefore = m_impl->reader.GetStats().bytesRead;
    const auto failedRead = [&]
    {
        const auto bytesRead = m_impl->reader.GetStats().bytesRead - bytesBefore;
        if (bytesRead)
            RecordArtifactLoadTelemetry({ArtifactLoadTelemetryStage::SerializedFileFileRead, {}, static_cast<size_t>(bytesRead), m_impl->path.generic_string()});
        return std::nullopt;
    };

    std::array<uint8_t, kSerializedFileHeaderSize> headerBytes{};
    SerializedFileHeader header;
    if (!ReadAt(0u, headerBytes.data(), headerBytes.size()) || !ReadHeader(headerBytes, header, Size()) || header.artifactType != expectedType || header.schemaVersion != expectedSchemaVersion || header.payloadSize < prefixSize || header.metadataSize > maxMetadataBytes)
        return failedRead();

    std::string metadataText;
    metadataText.resize(static_cast<size_t>(header.metadataSize));
    if (header.metadataSize > 0u &&
        !ReadAt(kSerializedFileHeaderSize, metadataText.data(), metadataText.size()))
    {
        return failedRead();
    }

    auto metadata = ReadMetadata(header, metadataText);
    if (!metadata)
    {
        return failedRead();
    }

    SerializedFilePayloadPrefix result;
    result.metadata = std::move(*metadata);
    result.bytes.resize(prefixSize);
    if (prefixSize > 0u &&
        !ReadAt(header.payloadOffset, result.bytes.data(), result.bytes.size()))
    {
        return failedRead();
    }
    if (prefixSize)
        RecordArtifactLoadTelemetry({ArtifactLoadTelemetryStage::SerializedFileFileRead, {}, prefixSize, m_impl->path.generic_string()});
    result.payloadSize = header.payloadSize;
    result.payloadOffset = header.payloadOffset;
    return result;
}

std::optional<std::vector<uint8_t>> SerializedFileFileStream::ReadObject(
    ArtifactType expectedType, uint32_t expectedSchemaVersion, int64_t localIdentifierInFile, uint64_t maxObjectBytes)
{
    const auto prefix = ReadPrefix(expectedType, expectedSchemaVersion, 0u);
    if (!prefix)
        return std::nullopt;
    return ReadObject(*prefix, localIdentifierInFile, maxObjectBytes);
}

std::optional<std::vector<uint8_t>> SerializedFileFileStream::ReadObject(
    const SerializedFilePayloadPrefix& prefix,
    int64_t localIdentifierInFile,
    uint64_t maxObjectBytes,
    const std::atomic_bool* cancellationFlag)
{
    const auto* object = prefix.metadata.FindObject(localIdentifierInFile);
    if (cancellationFlag && cancellationFlag->load(std::memory_order_acquire))
        return std::nullopt;
    if (!object || object->byteSize > maxObjectBytes || object->byteSize > SIZE_MAX)
        return std::nullopt;
    if (prefix.payloadOffset > Size() || prefix.payloadSize > Size() - prefix.payloadOffset)
        return std::nullopt;
    if (object->byteStart > prefix.payloadSize || object->byteSize > prefix.payloadSize - object->byteStart)
        return std::nullopt;

    std::vector<uint8_t> bytes(static_cast<size_t>(object->byteSize));
    const SerializedFileReadRange range{bytes.data(), bytes.size()};
    if (!ReadRanges(prefix.payloadOffset + object->byteStart, {&range, 1u}, cancellationFlag) || HashRange(bytes) != object->contentHash)
        return std::nullopt;
    return bytes;
}

std::optional<SerializedFilePayloadPrefix> ReadSerializedFilePayloadPrefixFromFile(
    const std::filesystem::path& path,
    const ArtifactType expectedType,
    const uint32_t expectedSchemaVersion,
    const size_t prefixSize,
    const uint64_t maxMetadataBytes)
{
    SerializedFileFileStream stream(path);
    return stream.ReadPrefix(expectedType, expectedSchemaVersion, prefixSize, maxMetadataBytes);
}

std::optional<SerializedFilePayloadText> ReadSerializedFilePayloadTextFromFile(
    const std::filesystem::path& path,
    const ArtifactType expectedType,
    const uint32_t expectedSchemaVersion,
    const uint64_t maxMetadataBytes)
{
    SerializedFileFileStream stream(path);
    auto prefix = stream.ReadPrefix(expectedType, expectedSchemaVersion, 0u, maxMetadataBytes);
    if (!prefix || prefix->payloadSize > static_cast<uint64_t>((std::numeric_limits<size_t>::max)()) || prefix->payloadSize > static_cast<uint64_t>((std::numeric_limits<std::streamsize>::max)()))
        return std::nullopt;

    RecordArtifactLoadTelemetry({ArtifactLoadTelemetryStage::SerializedFileFileRead,
                                 {},
                                 static_cast<size_t>(stream.Size()),
                                 path.generic_string()});
    std::string payload(static_cast<size_t>(prefix->payloadSize), '\0');
    if (!stream.ReadAt(prefix->payloadOffset, payload.data(), payload.size()))
        return std::nullopt;

    RecordArtifactLoadTelemetry({
        ArtifactLoadTelemetryStage::NativeContainerParseHash,
        {},
        payload.size(),
        path.generic_string()
    });

    const auto* payloadData = reinterpret_cast<const uint8_t*>(payload.data());
    if (prefix->metadata.payloadHash != ComputeSerializedFilePayloadHash(payloadData, payload.size()))
        return std::nullopt;

    SerializedFilePayloadText result;
    result.metadata = std::move(prefix->metadata);
    result.payload = std::move(payload);
    return result;
}
}
