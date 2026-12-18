#include "Rendering/Assets/MeshArtifact.h"
#include "Assets/ArtifactReader.h"
#include "Rendering/Assets/ArtifactFileReader.h"
#include "Rendering/Geometry/BoundingSphereUtils.h"
#include "Assets/ArtifactManifest.h"
#include "Assets/ArtifactLoadTelemetry.h"
#include "Assets/SerializedFile.h"

#include <cstring>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>

namespace NLS::Render
{
namespace
{
constexpr uint32_t kMeshArtifactMagic = 0x484D4E4Eu; // "NNMH" little-endian.
constexpr uint32_t kMeshArtifactVersion = 1u;
constexpr uint32_t kMeshArtifactVersionWithBoundingSphere = 2u;
constexpr uint32_t kMeshArtifactVersionPacked = 3u;
constexpr uint32_t kMeshArtifactVersionSubMeshes = 4u;
constexpr size_t kSubMeshRecordBytes = 4u * sizeof(uint32_t);
constexpr uint32_t kMeshArtifactContainerSchemaVersion = 3u;
constexpr uint32_t kMeshArtifactBundleMagic = 0x444F4C4Eu; // "NLOD"
constexpr uint32_t kMeshArtifactBundleVersion = 2u;

// Vertex format v3. Positions and UVs stay full precision; the three basis
// vectors are stored as signed normalized bytes, and indices use 16 bits when
// the mesh fits. This roughly halves mesh artifact size without changing the
// runtime's float vertex layout.
struct PackedMeshVertex
{
    float position[3];
    float texCoords[2];
    int8_t normals[3];
    int8_t tangent[3];
    int8_t bitangent[3];
    uint8_t padding[3];
};

static_assert(sizeof(PackedMeshVertex) == 32u);
static_assert(sizeof(Vertex) == 56u);

struct MeshArtifactHeader
{
    uint32_t magic = kMeshArtifactMagic;
    uint32_t version = kMeshArtifactVersionPacked;
    uint32_t vertexStride = sizeof(PackedMeshVertex);
    uint32_t vertexCount = 0u;
    uint32_t indexCount = 0u;
    uint32_t materialIndex = 0u;
};

static_assert(sizeof(MeshArtifactHeader) == 24u);

constexpr uint32_t MeshVertexStride(const uint32_t version)
{
    return version >= kMeshArtifactVersionPacked
        ? sizeof(PackedMeshVertex)
        : sizeof(Vertex);
}

constexpr uint32_t MeshIndexStride(const uint32_t version, const uint32_t vertexCount)
{
    return version >= kMeshArtifactVersionPacked && vertexCount <= 0xFFFFu
        ? sizeof(uint16_t)
        : sizeof(uint32_t);
}

int8_t QuantizeNormalComponent(const float value)
{
    if (!std::isfinite(value))
        return 0;
    const auto clamped = std::clamp(value, -1.0f, 1.0f);
    return static_cast<int8_t>(std::lround(clamped * 127.0f));
}

float DequantizeNormalComponent(const int8_t value)
{
    return static_cast<float>(value) / 127.0f;
}

struct ByteView
{
    const uint8_t* data = nullptr;
    size_t size = 0u;
};

void AppendUInt32(std::vector<uint8_t>& bytes, const uint32_t value)
{
    bytes.push_back(static_cast<uint8_t>(value & 0xFFu));
    bytes.push_back(static_cast<uint8_t>((value >> 8u) & 0xFFu));
    bytes.push_back(static_cast<uint8_t>((value >> 16u) & 0xFFu));
    bytes.push_back(static_cast<uint8_t>((value >> 24u) & 0xFFu));
}

template<typename T>
void AppendArray(std::vector<uint8_t>& bytes, const std::vector<T>& values)
{
    if (values.empty())
        return;

    const auto* begin = reinterpret_cast<const uint8_t*>(values.data());
    bytes.insert(bytes.end(), begin, begin + values.size() * sizeof(T));
}

void AppendFloat32(std::vector<uint8_t>& bytes, const float value)
{
    uint32_t bits = 0u;
    static_assert(sizeof(bits) == sizeof(value));
    std::memcpy(&bits, &value, sizeof(bits));
    AppendUInt32(bytes, bits);
}

void AppendBoundingSphere(std::vector<uint8_t>& bytes, const BoundingSphere& boundingSphere)
{
    AppendFloat32(bytes, boundingSphere.position.x);
    AppendFloat32(bytes, boundingSphere.position.y);
    AppendFloat32(bytes, boundingSphere.position.z);
    AppendFloat32(bytes, boundingSphere.radius);
}

void AppendHeader(std::vector<uint8_t>& bytes, const MeshArtifactHeader& header)
{
    AppendUInt32(bytes, header.magic);
    AppendUInt32(bytes, header.version);
    AppendUInt32(bytes, header.vertexStride);
    AppendUInt32(bytes, header.vertexCount);
    AppendUInt32(bytes, header.indexCount);
    AppendUInt32(bytes, header.materialIndex);
}

bool ReadUInt32(const ByteView bytes, size_t& offset, uint32_t& value)
{
    if (offset + sizeof(uint32_t) > bytes.size)
        return false;

    value =
        static_cast<uint32_t>(bytes.data[offset]) |
        (static_cast<uint32_t>(bytes.data[offset + 1u]) << 8u) |
        (static_cast<uint32_t>(bytes.data[offset + 2u]) << 16u) |
        (static_cast<uint32_t>(bytes.data[offset + 3u]) << 24u);
    offset += sizeof(uint32_t);
    return true;
}

bool ReadHeader(const ByteView bytes, MeshArtifactHeader& header)
{
    if (bytes.size < sizeof(MeshArtifactHeader))
        return false;

    size_t offset = 0u;
    if (!ReadUInt32(bytes, offset, header.magic) ||
        !ReadUInt32(bytes, offset, header.version) ||
        !ReadUInt32(bytes, offset, header.vertexStride) ||
        !ReadUInt32(bytes, offset, header.vertexCount) ||
        !ReadUInt32(bytes, offset, header.indexCount) ||
        !ReadUInt32(bytes, offset, header.materialIndex))
    {
        return false;
    }

    return header.magic == kMeshArtifactMagic && (header.version == kMeshArtifactVersion || header.version == kMeshArtifactVersionWithBoundingSphere || header.version == kMeshArtifactVersionPacked || header.version == kMeshArtifactVersionSubMeshes) && header.vertexStride == MeshVertexStride(header.version);
}

bool ReadFloat(const ByteView bytes, size_t& offset, float& value)
{
    uint32_t bits = 0u;
    if (!ReadUInt32(bytes, offset, bits))
        return false;

    static_assert(sizeof(bits) == sizeof(value));
    std::memcpy(&value, &bits, sizeof(value));
    return true;
}

bool ReadBoundingSphere(const ByteView bytes, size_t& offset, BoundingSphere& boundingSphere)
{
    return ReadFloat(bytes, offset, boundingSphere.position.x) &&
        ReadFloat(bytes, offset, boundingSphere.position.y) &&
        ReadFloat(bytes, offset, boundingSphere.position.z) &&
        ReadFloat(bytes, offset, boundingSphere.radius);
}

}

std::vector<uint8_t> SerializeMeshArtifactPayload(const MeshArtifactData& mesh)
{
    if (mesh.vertices.size() > std::numeric_limits<uint32_t>::max() ||
        mesh.indices.size() > std::numeric_limits<uint32_t>::max())
    {
        return {};
    }

    MeshArtifactHeader header;
    header.vertexCount = static_cast<uint32_t>(mesh.vertices.size());
    header.indexCount = static_cast<uint32_t>(mesh.indices.size());
    if (!ValidSubMeshRanges(mesh.subMeshes, header.indexCount))
        return {};
    if (!mesh.subMeshes.empty())
    {
        if (std::any_of(mesh.indices.begin(), mesh.indices.end(), [&](uint32_t index)
                        { return index >= header.vertexCount; }))
            return {};
        header.version = kMeshArtifactVersionSubMeshes;
    }
    header.materialIndex = mesh.subMeshes.empty() ? mesh.materialIndex : mesh.subMeshes.front().materialIndex;
    const auto boundingSphere = mesh.hasBoundingSphere
        ? mesh.boundingSphere
        : ComputeBoundingSphere(mesh.vertices);

    const bool use16BitIndices =
        MeshIndexStride(header.version, header.vertexCount) == sizeof(uint16_t);
    const uint64_t indexBytes =
        static_cast<uint64_t>(header.indexCount) *
        static_cast<uint64_t>(use16BitIndices ? sizeof(uint16_t) : sizeof(uint32_t));

    std::vector<uint8_t> bytes;
    bytes.reserve(
        sizeof(MeshArtifactHeader) + sizeof(float) * 4u + mesh.vertices.size() * sizeof(PackedMeshVertex) + static_cast<size_t>(indexBytes) + mesh.subMeshes.size() * kSubMeshRecordBytes);
    AppendHeader(bytes, header);
    AppendBoundingSphere(bytes, boundingSphere);
    for (const auto& range : mesh.subMeshes)
    {
        AppendUInt32(bytes, range.firstIndex);
        AppendUInt32(bytes, range.indexCount);
        AppendUInt32(bytes, range.materialIndex);
        AppendUInt32(bytes, range.sourceMaterialIndex);
    }

    std::vector<PackedMeshVertex> packedVertices;
    packedVertices.reserve(mesh.vertices.size());
    for (const auto& vertex : mesh.vertices)
    {
        PackedMeshVertex packed {};
        std::copy(std::begin(vertex.position), std::end(vertex.position), packed.position);
        std::copy(std::begin(vertex.texCoords), std::end(vertex.texCoords), packed.texCoords);
        for (uint32_t component = 0u; component < 3u; ++component)
        {
            packed.normals[component] = QuantizeNormalComponent(vertex.normals[component]);
            packed.tangent[component] = QuantizeNormalComponent(vertex.tangent[component]);
            packed.bitangent[component] = QuantizeNormalComponent(vertex.bitangent[component]);
        }
        packedVertices.push_back(packed);
    }
    AppendArray(bytes, packedVertices);

    if (use16BitIndices)
    {
        std::vector<uint16_t> indices;
        indices.reserve(mesh.indices.size());
        for (const auto index : mesh.indices)
            indices.push_back(static_cast<uint16_t>(index));
        AppendArray(bytes, indices);
    }
    else
    {
        AppendArray(bytes, mesh.indices);
    }
    return bytes;
}

std::vector<uint8_t> SerializeMeshArtifact(const MeshArtifactData& mesh)
{
    auto payload = SerializeMeshArtifactPayload(mesh);
    if (payload.empty())
        return {};

    NLS::Core::SerializedFileMetadata metadata;
    metadata.artifactType = NLS::Core::ArtifactType::Mesh;
    metadata.schemaName = "mesh";
    metadata.schemaVersion = kMeshArtifactContainerSchemaVersion;
    return NLS::Core::WriteSerializedFile(std::move(metadata), payload);
}

namespace
{
struct MeshArtifactPayloadLayout
{
    MeshArtifactHeader header;
    BoundingSphere boundingSphere;
    uint64_t vertexBytes = 0u;
    uint64_t indexBytes = 0u;
    size_t dataOffset = 0u;
    uint32_t indexStride = sizeof(uint32_t);
    bool hasBoundingSphere = false;
    bool packed = false;
    std::vector<SubMesh> subMeshes;
};

std::optional<MeshArtifactPayloadLayout> ParseMeshArtifactPayloadLayout(
    ByteView payloadPrefix,
    const uint64_t payloadSize,
    NLS::Core::SerializedFileFileStream* stream = nullptr,
    uint64_t payloadOffset = 0u)
{
    MeshArtifactPayloadLayout layout;
    if (!ReadHeader(payloadPrefix, layout.header))
        return std::nullopt;

    layout.packed = layout.header.version >= kMeshArtifactVersionPacked;
    layout.indexStride = MeshIndexStride(layout.header.version, layout.header.vertexCount);
    layout.vertexBytes =
        static_cast<uint64_t>(layout.header.vertexCount) * layout.header.vertexStride;
    layout.indexBytes =
        static_cast<uint64_t>(layout.header.indexCount) * layout.indexStride;
    const auto boundsBytes = layout.header.version >= kMeshArtifactVersionWithBoundingSphere
        ? sizeof(float) * 4u
        : 0u;
    if (layout.vertexBytes > (std::numeric_limits<uint64_t>::max)() - layout.indexBytes)
        return std::nullopt;

    const auto dataBytes = layout.vertexBytes + layout.indexBytes;
    const auto headerAndBoundsBytes = static_cast<uint64_t>(sizeof(MeshArtifactHeader) + boundsBytes);
    if (dataBytes > (std::numeric_limits<uint64_t>::max)() - headerAndBoundsBytes || headerAndBoundsBytes + dataBytes > payloadSize)
    {
        return std::nullopt;
    }

    layout.dataOffset = sizeof(MeshArtifactHeader);
    if (layout.header.version >= kMeshArtifactVersionWithBoundingSphere)
    {
        if (!ReadBoundingSphere(payloadPrefix, layout.dataOffset, layout.boundingSphere))
            return std::nullopt;
        layout.hasBoundingSphere = true;
    }

    const auto rangeBytes = payloadSize - headerAndBoundsBytes - dataBytes;
    if (layout.header.version == kMeshArtifactVersionSubMeshes)
    {
        if (!rangeBytes || rangeBytes % kSubMeshRecordBytes || rangeBytes / kSubMeshRecordBytes > layout.header.indexCount / 3u)
            return std::nullopt;
        std::vector<uint8_t> table;
        size_t offset = layout.dataOffset;
        if (rangeBytes > payloadPrefix.size - offset)
        {
            if (!stream || rangeBytes > (std::numeric_limits<size_t>::max)())
                return std::nullopt;
            table.resize(static_cast<size_t>(rangeBytes));
            if (!stream->ReadAt(payloadOffset + offset, table.data(), table.size()))
                return std::nullopt;
            payloadPrefix = {table.data(), table.size()};
            offset = 0u;
        }
        layout.dataOffset += static_cast<size_t>(rangeBytes);
        layout.subMeshes.resize(static_cast<size_t>(rangeBytes / kSubMeshRecordBytes));
        for (auto& range : layout.subMeshes)
        {
            if (!ReadUInt32(payloadPrefix, offset, range.firstIndex) || !ReadUInt32(payloadPrefix, offset, range.indexCount) || !ReadUInt32(payloadPrefix, offset, range.materialIndex) || !ReadUInt32(payloadPrefix, offset, range.sourceMaterialIndex))
                return std::nullopt;
        }
        if (!ValidSubMeshRanges(layout.subMeshes, layout.header.indexCount) || layout.subMeshes.front().materialIndex != layout.header.materialIndex)
            return std::nullopt;
    }
    else if (rangeBytes != 0)
        return std::nullopt;
    return layout;
}

void DecodePackedVertices(
    const uint8_t* data,
    const size_t vertexCount,
    std::vector<Vertex>& vertices)
{
    vertices.resize(vertexCount);
    for (size_t vertexIndex = 0u; vertexIndex < vertexCount; ++vertexIndex)
    {
        PackedMeshVertex packed {};
        std::memcpy(
            &packed,
            data + vertexIndex * sizeof(PackedMeshVertex),
            sizeof(PackedMeshVertex));
        auto& vertex = vertices[vertexIndex];
        std::memcpy(vertex.position, packed.position, sizeof(packed.position));
        std::memcpy(vertex.texCoords, packed.texCoords, sizeof(packed.texCoords));
        for (uint32_t component = 0u; component < 3u; ++component)
        {
            vertex.normals[component] = DequantizeNormalComponent(packed.normals[component]);
            vertex.tangent[component] = DequantizeNormalComponent(packed.tangent[component]);
            vertex.bitangent[component] = DequantizeNormalComponent(packed.bitangent[component]);
        }
    }
}

void DecodePackedIndices(
    const uint8_t* data,
    const size_t indexCount,
    const uint32_t indexStride,
    std::vector<uint32_t>& indices)
{
    indices.resize(indexCount);
    if (indexStride == sizeof(uint16_t))
    {
        for (size_t index = 0u; index < indexCount; ++index)
        {
            uint16_t value = 0u;
            std::memcpy(&value, data + index * sizeof(uint16_t), sizeof(value));
            indices[index] = value;
        }
    }
    else
    {
        if (indexCount > 0u)
        {
            std::memcpy(
                indices.data(),
                data,
                indexCount * sizeof(uint32_t));
        }
    }
}

std::optional<MeshArtifactData> DecodeMeshPayload(const ByteView payload)
{
    const auto deserializeBegin = std::chrono::steady_clock::now();
    struct ScopedDeserializeTelemetry
    {
        std::chrono::steady_clock::time_point begin;
        size_t byteCount;

        ~ScopedDeserializeTelemetry()
        {
            NLS::Core::RecordArtifactLoadTelemetry({
                NLS::Core::ArtifactLoadTelemetryStage::CpuDeserialize,
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - begin),
                byteCount});
        }
    } telemetry {deserializeBegin, payload.size};

    auto layout = ParseMeshArtifactPayloadLayout(payload, payload.size);
    if (!layout.has_value() ||
        layout->vertexBytes > (std::numeric_limits<size_t>::max)() ||
        layout->indexBytes > (std::numeric_limits<size_t>::max)())
    {
        return std::nullopt;
    }

    MeshArtifactData mesh;
    mesh.materialIndex = layout->header.materialIndex;
    mesh.subMeshes = std::move(layout->subMeshes);
    mesh.boundingSphere = layout->boundingSphere;
    mesh.hasBoundingSphere = layout->hasBoundingSphere;

    const auto payloadCopyBegin = std::chrono::steady_clock::now();
    size_t offset = layout->dataOffset;
    if (layout->packed)
    {
        DecodePackedVertices(
            payload.data + offset,
            layout->header.vertexCount,
            mesh.vertices);
        offset += static_cast<size_t>(layout->vertexBytes);
        DecodePackedIndices(
            payload.data + offset,
            layout->header.indexCount,
            layout->indexStride,
            mesh.indices);
    }
    else
    {
        mesh.vertices.resize(layout->header.vertexCount);
        mesh.indices.resize(layout->header.indexCount);
        if (!mesh.vertices.empty())
        {
            std::memcpy(
                mesh.vertices.data(),
                payload.data + offset,
                static_cast<size_t>(layout->vertexBytes));
            offset += static_cast<size_t>(layout->vertexBytes);
        }
        if (!mesh.indices.empty())
        {
            std::memcpy(
                mesh.indices.data(),
                payload.data + offset,
                static_cast<size_t>(layout->indexBytes));
        }
    }
    NLS::Core::RecordArtifactLoadTelemetry({
        NLS::Core::ArtifactLoadTelemetryStage::SerializedFilePayloadCopy,
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - payloadCopyBegin),
        static_cast<size_t>(layout->vertexBytes + layout->indexBytes)});
    if (layout->header.version < kMeshArtifactVersionWithBoundingSphere)
    {
        mesh.boundingSphere = ComputeBoundingSphere(mesh.vertices);
        mesh.hasBoundingSphere = true;
    }

    if (!mesh.subMeshes.empty() && std::any_of(mesh.indices.begin(), mesh.indices.end(), [&](uint32_t index)
                                               { return index >= mesh.vertices.size(); }))
        return std::nullopt;
    return mesh;
}

std::optional<MeshArtifactData> DeserializeMeshArtifactInternal(
    const std::span<const uint8_t> bytes,
    const Core::SerializedFilePayloadValidation payloadValidation)
{
    const auto container = Core::ReadSerializedFileView(
        bytes, Core::ArtifactType::Mesh, kMeshArtifactContainerSchemaVersion, payloadValidation);
    if (!container)
        return std::nullopt;

    return DecodeMeshPayload({container->payloadData, container->payloadSize});
}

std::optional<MeshArtifactData> LoadContentAddressedMeshArtifactDirect(
    const std::filesystem::path& path,
    const std::atomic_bool* cancellationFlag)
{
    const auto isCancelled = [cancellationFlag]
    {
        return cancellationFlag != nullptr &&
            cancellationFlag->load(std::memory_order_acquire);
    };
    if (isCancelled())
        return std::nullopt;

    constexpr size_t kPayloadPrefixBytes =
        sizeof(MeshArtifactHeader) + sizeof(float) * 4u;
    const auto prefixReadBegin = std::chrono::steady_clock::now();
    // One open handle serves header, metadata, prefix, and payload ranges
    // (the previous path reopened the file per stage).
    NLS::Core::SerializedFileFileStream stream(path);
    auto prefix = stream.ReadPrefix(
        NLS::Core::ArtifactType::Mesh,
        kMeshArtifactContainerSchemaVersion,
        kPayloadPrefixBytes);
    const auto prefixReadElapsed = std::chrono::steady_clock::now() - prefixReadBegin;
    if (isCancelled() ||
        !prefix.has_value() ||
        prefix->metadata.dependencyHash !=
            NLS::Core::ComputeSerializedFileDependencyHash(prefix->metadata.dependencies))
    {
        return std::nullopt;
    }

    const uint64_t fileSize = stream.Size();
    if (prefix->payloadOffset > fileSize ||
        prefix->payloadSize != fileSize - prefix->payloadOffset)
    {
        return std::nullopt;
    }

    const auto cpuDeserializeBegin = std::chrono::steady_clock::now();
    const ByteView payloadPrefix {prefix->bytes.data(), prefix->bytes.size()};
    auto layout = ParseMeshArtifactPayloadLayout(payloadPrefix, prefix->payloadSize, &stream, prefix->payloadOffset);
    if (!layout.has_value() ||
        layout->vertexBytes > (std::numeric_limits<size_t>::max)() ||
        layout->indexBytes > (std::numeric_limits<size_t>::max)())
    {
        return std::nullopt;
    }

    MeshArtifactData mesh;
    mesh.materialIndex = layout->header.materialIndex;
    mesh.subMeshes = std::move(layout->subMeshes);
    mesh.boundingSphere = layout->boundingSphere;
    mesh.hasBoundingSphere = layout->hasBoundingSphere;
    const auto allocationBegin = std::chrono::steady_clock::now();
    std::vector<uint8_t> packedVertices;
    std::vector<uint8_t> packedIndices;
    if (layout->packed)
    {
        packedVertices.resize(static_cast<size_t>(layout->vertexBytes));
        packedIndices.resize(static_cast<size_t>(layout->indexBytes));
    }
    else
    {
        mesh.vertices.resize(layout->header.vertexCount);
        mesh.indices.resize(layout->header.indexCount);
    }
    const auto allocationEnd = std::chrono::steady_clock::now();
    NLS::Core::RecordArtifactLoadTelemetry({
        NLS::Core::ArtifactLoadTelemetryStage::SerializedFilePayloadCopy,
        std::chrono::duration_cast<std::chrono::microseconds>(allocationEnd - allocationBegin),
        static_cast<size_t>(layout->vertexBytes + layout->indexBytes)});
    auto cpuDeserializeElapsed = allocationEnd - cpuDeserializeBegin;

    const std::array<NLS::Core::SerializedFileReadRange, 2u> ranges {{
        {layout->packed
                ? static_cast<void*>(packedVertices.data())
                : static_cast<void*>(mesh.vertices.data()),
            static_cast<size_t>(layout->vertexBytes)},
        {layout->packed
                ? static_cast<void*>(packedIndices.data())
                : static_cast<void*>(mesh.indices.data()),
            static_cast<size_t>(layout->indexBytes)}
    }};
    const auto payloadReadBegin = std::chrono::steady_clock::now();
    if (!stream.ReadRanges(
        prefix->payloadOffset + layout->dataOffset,
        ranges,
        cancellationFlag))
    {
        return std::nullopt;
    }
    const auto payloadReadElapsed = std::chrono::steady_clock::now() - payloadReadBegin;

    if (layout->packed)
    {
        const auto decodeBegin = std::chrono::steady_clock::now();
        DecodePackedVertices(
            packedVertices.data(),
            layout->header.vertexCount,
            mesh.vertices);
        DecodePackedIndices(
            packedIndices.data(),
            layout->header.indexCount,
            layout->indexStride,
            mesh.indices);
        cpuDeserializeElapsed += std::chrono::steady_clock::now() - decodeBegin;
        std::vector<uint8_t>().swap(packedVertices);
        std::vector<uint8_t>().swap(packedIndices);
    }

    NLS::Core::RecordArtifactLoadTelemetry({
        NLS::Core::ArtifactLoadTelemetryStage::SerializedFileFileRead,
        std::chrono::duration_cast<std::chrono::microseconds>(
            prefixReadElapsed + payloadReadElapsed),
        static_cast<size_t>(fileSize),
        path.generic_string()});
    if (!mesh.subMeshes.empty() && std::any_of(mesh.indices.begin(), mesh.indices.end(), [&](uint32_t index)
                                               { return index >= mesh.vertices.size(); }))
        return std::nullopt;
    if (layout->header.version < kMeshArtifactVersionWithBoundingSphere)
    {
        const auto boundsBegin = std::chrono::steady_clock::now();
        mesh.boundingSphere = ComputeBoundingSphere(mesh.vertices);
        mesh.hasBoundingSphere = true;
        cpuDeserializeElapsed += std::chrono::steady_clock::now() - boundsBegin;
    }
    NLS::Core::RecordArtifactLoadTelemetry({
        NLS::Core::ArtifactLoadTelemetryStage::CpuDeserialize,
        std::chrono::duration_cast<std::chrono::microseconds>(cpuDeserializeElapsed),
        static_cast<size_t>(prefix->payloadSize)});
    return mesh;
}
}

std::optional<MeshArtifactData> DeserializeMeshArtifact(const std::vector<uint8_t>& bytes)
{
    return DeserializeMeshArtifactInternal(
        bytes,
        NLS::Core::SerializedFilePayloadValidation::VerifyHash);
}

#if defined(NLS_ENABLE_TEST_HOOKS)
std::optional<MeshArtifactData> DeserializeMeshArtifactTrustedForTesting(
    const std::vector<uint8_t>& bytes)
{
    return DeserializeMeshArtifactInternal(
        bytes,
        NLS::Core::SerializedFilePayloadValidation::TrustContentAddressedStorage);
}
#endif

std::optional<MeshArtifactHeaderPreview> ReadMeshArtifactHeaderPreview(
    const std::filesystem::path& path,
    const uint64_t maxMetadataBytes)
{
    // Legacy raw bundles do not have a native container header from which a
    // bounded prefix can be read. Keep their established compatibility path;
    // imported native bundles take the lightweight path below.
    {
        uint32_t magic = 0u;
        if (ReadArtifactFilePrefix(path, &magic, sizeof(magic)) &&
            magic == kMeshArtifactBundleMagic)
        {
            const auto bundle = LoadMeshArtifactBundle(path);
            if (!bundle.has_value() || bundle->lodResources.empty())
                return std::nullopt;

            const auto& mesh = bundle->lodResources.front().mesh;
            MeshArtifactHeaderPreview preview;
            preview.vertexCount = static_cast<uint32_t>(mesh.vertices.size());
            preview.indexCount = static_cast<uint32_t>(mesh.indices.size());
            preview.materialIndex = mesh.materialIndex;
            preview.boundingSphere = mesh.boundingSphere;
            preview.hasBoundingSphere = mesh.hasBoundingSphere;
            preview.isLODBundle = true;
            return preview;
        }
    }

    const auto prefix = NLS::Core::ReadSerializedFilePayloadPrefixFromFile(
        path,
        NLS::Core::ArtifactType::Mesh,
        kMeshArtifactContainerSchemaVersion,
        sizeof(MeshArtifactHeader) + sizeof(float) * 4u,
        maxMetadataBytes);
    if (!prefix.has_value())
        return std::nullopt;

    const ByteView payload {prefix->bytes.data(), prefix->bytes.size()};
    size_t payloadMagicOffset = 0u;
    uint32_t payloadMagic = 0u;
    if (ReadUInt32(payload, payloadMagicOffset, payloadMagic) &&
        payloadMagic == kMeshArtifactBundleMagic)
    {
        // LOD bundles contain a native mesh artifact for each LOD. The
        // planning path only needs the first mesh header and bounds; loading
        // the complete bundle here used to deserialize every vertex/index
        // buffer once per prefab-plan inspection and made large prefabs stay
        // pending even when their persistent proxy was already cached.
        const auto bundlePrefixSize = static_cast<size_t>((std::min)(
            prefix->payloadSize,
            maxMetadataBytes));
        if (bundlePrefixSize < prefix->bytes.size())
            return std::nullopt;

        auto bundlePrefix = prefix;
        if (bundlePrefixSize > bundlePrefix->bytes.size())
        {
            bundlePrefix = NLS::Core::ReadSerializedFilePayloadPrefixFromFile(
                path,
                NLS::Core::ArtifactType::Mesh,
                kMeshArtifactContainerSchemaVersion,
                bundlePrefixSize,
                maxMetadataBytes);
        }
        if (!bundlePrefix.has_value())
            return std::nullopt;

        ByteView bundlePayload {
            bundlePrefix->bytes.data(),
            bundlePrefix->bytes.size()};
        size_t bundleOffset = 0u;
        uint32_t bundleMagic = 0u;
        uint32_t bundleVersion = 0u;
        uint32_t lodCount = 0u;
        uint32_t minLOD = 0u;
        if (!ReadUInt32(bundlePayload, bundleOffset, bundleMagic) ||
            !ReadUInt32(bundlePayload, bundleOffset, bundleVersion) ||
            !ReadUInt32(bundlePayload, bundleOffset, lodCount) ||
            bundleMagic != kMeshArtifactBundleMagic ||
            (bundleVersion != 1u && bundleVersion != kMeshArtifactBundleVersion) ||
            lodCount == 0u)
        {
            return std::nullopt;
        }
        if (bundleVersion >= 2u && !ReadUInt32(bundlePayload, bundleOffset, minLOD))
            return std::nullopt;
        if (minLOD >= lodCount)
            return std::nullopt;

        float screenSize = 0.0f;
        uint32_t meshByteCount = 0u;
        if (!ReadFloat(bundlePayload, bundleOffset, screenSize) || !ReadUInt32(bundlePayload, bundleOffset, meshByteCount) || meshByteCount < Core::SerializedFileHeaderSize() || meshByteCount > bundlePayload.size - bundleOffset)
        {
            return std::nullopt;
        }

        const auto inner = Core::ReadSerializedFileView(
            std::span<const uint8_t>(bundlePayload.data + bundleOffset, meshByteCount),
            Core::ArtifactType::Mesh,
            kMeshArtifactContainerSchemaVersion,
            Core::SerializedFilePayloadValidation::TrustContentAddressedStorage);
        if (!inner || inner->payloadSize < sizeof(MeshArtifactHeader))
            return std::nullopt;
        const ByteView innerPayload{inner->payloadData, inner->payloadSize};
        MeshArtifactHeader header;
        if (!ReadHeader(innerPayload, header))
            return std::nullopt;

        MeshArtifactHeaderPreview preview;
        preview.vertexCount = header.vertexCount;
        preview.indexCount = header.indexCount;
        preview.materialIndex = header.materialIndex;
        preview.isLODBundle = true;
        if (header.version >= kMeshArtifactVersionWithBoundingSphere)
        {
            size_t offset = sizeof(MeshArtifactHeader);
            if (!ReadBoundingSphere(innerPayload, offset, preview.boundingSphere))
                return std::nullopt;
            preview.hasBoundingSphere = true;
        }
        return preview;
    }

    MeshArtifactHeader header;
    if (!ReadHeader(payload, header))
        return std::nullopt;

    MeshArtifactHeaderPreview preview;
    preview.vertexCount = header.vertexCount;
    preview.indexCount = header.indexCount;
    preview.materialIndex = header.materialIndex;
    if (header.version >= kMeshArtifactVersionWithBoundingSphere)
    {
        size_t offset = sizeof(MeshArtifactHeader);
        if (!ReadBoundingSphere(payload, offset, preview.boundingSphere))
            return std::nullopt;
        preview.hasBoundingSphere = true;
    }
    return preview;
}

bool IsMeshArtifactFile(const std::filesystem::path& path)
{
    uint32_t prefixMagic = 0u;
    if (!ReadArtifactFilePrefix(path, &prefixMagic, sizeof(prefixMagic)))
        return false;

    if (prefixMagic == kMeshArtifactBundleMagic)
    {
        return LoadMeshArtifactBundle(path).has_value();
    }

    Core::SerializedFileFileStream stream(path);
    return stream.ReadPrefix(Core::ArtifactType::Mesh, kMeshArtifactContainerSchemaVersion, 0u).has_value();
}

std::optional<MeshArtifactData> LoadMeshArtifact(const std::filesystem::path& path)
{
    return LoadMeshArtifact(path, nullptr);
}

std::optional<MeshArtifactData> LoadMeshArtifact(
    const std::filesystem::path& path,
    const std::atomic_bool* cancellationFlag)
{
    const auto portableArtifactPath =
        NLS::Core::TryMakePortableContentArtifactPath(path.generic_string());
    if (!portableArtifactPath.empty() &&
        !NLS::Core::IsRuntimeArtifactPathAuthorized(portableArtifactPath))
    {
        return std::nullopt;
    }
    const auto payloadValidation = portableArtifactPath.empty()
        ? NLS::Core::SerializedFilePayloadValidation::VerifyHash
        : NLS::Core::SerializedFilePayloadValidation::TrustContentAddressedStorage;

    auto isCancelled = [cancellationFlag]
    {
        return cancellationFlag != nullptr && cancellationFlag->load(std::memory_order_acquire);
    };
    if (isCancelled())
        return std::nullopt;

    if (payloadValidation ==
        NLS::Core::SerializedFilePayloadValidation::TrustContentAddressedStorage)
    {
        auto directArtifact = LoadContentAddressedMeshArtifactDirect(path, cancellationFlag);
        if (directArtifact.has_value() || isCancelled())
            return directArtifact;
    }

    const auto fileReadBegin = std::chrono::steady_clock::now();
    std::string readError;
    auto readBytes = NLS::Core::ReadArtifactBytes(path, UINT64_MAX, !portableArtifactPath.empty(), &readError);
    if (!readBytes.has_value())
        return std::nullopt;
    auto bytes = std::move(*readBytes);

    NLS::Core::RecordArtifactLoadTelemetry({
        NLS::Core::ArtifactLoadTelemetryStage::SerializedFileFileRead,
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - fileReadBegin),
        bytes.size(),
        path.generic_string()
    });

    if (auto bundle = DeserializeMeshArtifactBundle(bytes);
        bundle.has_value() && !bundle->lodResources.empty())
    {
        return std::move(bundle->lodResources.front().mesh);
    }

    auto artifact = DeserializeMeshArtifactInternal(
        bytes,
        payloadValidation);
    if (isCancelled())
        return std::nullopt;
    return artifact;
}

std::vector<uint8_t> SerializeMeshArtifactBundle(const MeshArtifactBundle& bundle)
{
    if (bundle.lodResources.empty() ||
        bundle.lodResources.size() > std::numeric_limits<uint32_t>::max())
    {
        return {};
    }

    std::vector<uint8_t> bytes;
    AppendUInt32(bytes, kMeshArtifactBundleMagic);
    AppendUInt32(bytes, kMeshArtifactBundleVersion);
    AppendUInt32(bytes, static_cast<uint32_t>(bundle.lodResources.size()));
    AppendUInt32(bytes, bundle.minLOD);
    for (const auto& lod : bundle.lodResources)
    {
        const auto meshBytes = SerializeMeshArtifact(lod.mesh);
        if (meshBytes.empty() || meshBytes.size() > std::numeric_limits<uint32_t>::max())
            return {};
        AppendFloat32(bytes, lod.screenSize);
        AppendUInt32(bytes, static_cast<uint32_t>(meshBytes.size()));
        bytes.insert(bytes.end(), meshBytes.begin(), meshBytes.end());
    }
    return bytes;
}

namespace
{
std::optional<MeshArtifactBundle> DecodeMeshLodBundle(const ByteView view)
{
    size_t offset = 0u;
    uint32_t magic = 0u;
    uint32_t version = 0u;
    uint32_t lodCount = 0u;
    if (!ReadUInt32(view, offset, magic) || magic != kMeshArtifactBundleMagic ||
        !ReadUInt32(view, offset, version) ||
        !ReadUInt32(view, offset, lodCount) ||
        (version != 1u && version != kMeshArtifactBundleVersion) ||
        lodCount == 0u || lodCount > (view.size - offset) / (sizeof(float) + sizeof(uint32_t)))
    {
        return std::nullopt;
    }

    MeshArtifactBundle bundle;
    bundle.schemaVersion = version;
    if (version >= 2u && !ReadUInt32(view, offset, bundle.minLOD))
        return std::nullopt;
    bundle.lodResources.reserve(lodCount);
    for (uint32_t lodIndex = 0u; lodIndex < lodCount; ++lodIndex)
    {
        float screenSize = 0.0f;
        uint32_t meshByteCount = 0u;
        if (!ReadFloat(view, offset, screenSize) ||
            !ReadUInt32(view, offset, meshByteCount) ||
            meshByteCount > view.size - offset)
        {
            return std::nullopt;
        }
        // The serialized LOD bundle stores a native mesh container for each LOD.
        const std::span<const uint8_t> meshBytes(view.data + offset, meshByteCount);
        offset += meshByteCount;
        auto mesh = DeserializeMeshArtifactInternal(meshBytes, Core::SerializedFilePayloadValidation::VerifyHash);
        if (!mesh.has_value())
            return std::nullopt;
        bundle.lodResources.push_back({std::move(*mesh), screenSize});
    }
    if (bundle.minLOD >= bundle.lodResources.size())
        return std::nullopt;
    if (offset != view.size)
        return std::nullopt;
    return bundle;
}

std::optional<MeshArtifactBundle> DecodeMeshBundlePayload(const ByteView payload)
{
    size_t offset = 0u;
    uint32_t magic = 0u;
    if (!ReadUInt32(payload, offset, magic))
        return std::nullopt;
    if (magic != kMeshArtifactMagic)
        return DecodeMeshLodBundle(payload);

    auto mesh = DecodeMeshPayload(payload);
    if (!mesh)
        return std::nullopt;

    MeshArtifactBundle bundle;
    bundle.lodResources.push_back({std::move(*mesh), 1.0f});
    return bundle;
}
}

std::optional<MeshArtifactBundle> DeserializeMeshArtifactBundle(const std::vector<uint8_t>& bytes)
{
    if (const auto container = Core::ReadSerializedFileView(
            bytes, Core::ArtifactType::Mesh, kMeshArtifactContainerSchemaVersion))
        return DecodeMeshBundlePayload({container->payloadData, container->payloadSize});

    return DecodeMeshLodBundle({bytes.data(), bytes.size()});
}

std::optional<MeshArtifactBundle> DecodeMeshArtifactBundle(const Core::SerializedFile& artifact)
{
    if (artifact.metadata.artifactType != Core::ArtifactType::Mesh ||
        artifact.metadata.schemaVersion != kMeshArtifactContainerSchemaVersion)
        return std::nullopt;

    return DecodeMeshBundlePayload({artifact.payload.data(), artifact.payload.size()});
}

uint32_t SelectMeshArtifactLOD(
    const MeshArtifactBundle& bundle,
    const float screenSize,
    const uint32_t minLOD,
    const uint32_t maxLOD)
{
    if (bundle.lodResources.empty())
        return 0u;

    uint32_t selectedLOD = static_cast<uint32_t>(bundle.lodResources.size() - 1u);
    for (size_t index = 0u; index < bundle.lodResources.size(); ++index)
    {
        if (screenSize >= bundle.lodResources[index].screenSize)
        {
            selectedLOD = static_cast<uint32_t>(index);
            break;
        }
    }

    const auto availableMax = static_cast<uint32_t>(bundle.lodResources.size() - 1u);
    const auto clampedMin = (std::min)(minLOD, availableMax);
    const auto clampedMax = (std::min)((std::max)(maxLOD, clampedMin), availableMax);
    return std::clamp(selectedLOD, clampedMin, clampedMax);
}

std::optional<MeshArtifactBundle> LoadMeshArtifactBundle(const std::filesystem::path& path)
{
    const auto portableArtifactPath =
        NLS::Core::TryMakePortableContentArtifactPath(path.generic_string());
    if (!portableArtifactPath.empty() &&
        !NLS::Core::IsRuntimeArtifactPathAuthorized(portableArtifactPath))
    {
        return std::nullopt;
    }

    const auto fileReadBegin = std::chrono::steady_clock::now();
    std::string readError;
    auto bytes = NLS::Core::ReadArtifactBytes(path, UINT64_MAX, !portableArtifactPath.empty(), &readError);
    if (!bytes.has_value())
        return std::nullopt;
    NLS::Core::RecordArtifactLoadTelemetry({
        NLS::Core::ArtifactLoadTelemetryStage::SerializedFileFileRead,
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - fileReadBegin),
        bytes->size(),
        path.generic_string()
    });
    return DeserializeMeshArtifactBundle(*bytes);
}

std::optional<MeshArtifactData> LoadMeshArtifactLOD(
    const std::filesystem::path& path,
    const float screenSize,
    const uint32_t minLOD,
    const uint32_t maxLOD)
{
    auto bundle = LoadMeshArtifactBundle(path);
    if (!bundle.has_value() || bundle->lodResources.empty())
        return std::nullopt;
    const auto selectedLOD = SelectMeshArtifactLOD(*bundle, screenSize, minLOD, maxLOD);
    return std::move(bundle->lodResources[selectedLOD].mesh);
}
}
