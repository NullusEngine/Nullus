#include "Rendering/Assets/TextureArtifact.h"
#include "Rendering/Assets/TextureFileIcon.h"
#include "Assets/ArtifactReader.h"
#include "Rendering/Assets/ArtifactFileReader.h"
#include "Rendering/Assets/TextureMipGenerator.h"
#include "Assets/ArtifactManifest.h"
#include "Assets/LocalIdentifier.h"
#include "Assets/ArtifactLoadTelemetry.h"
#include "Assets/SerializedFile.h"

#if NLS_HAS_DIRECTXTEX
    #include <DirectXTex.h>
#endif

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define stbi__tga_read_rgb16 nls_texture_artifact_stbi__tga_read_rgb16
#include <stb/stb_image.h>
#undef stbi__tga_read_rgb16

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <limits>

namespace NLS::Render
{
namespace
{
constexpr uint32_t kTextureArtifactMagic = 0x5845544Eu; // "NTEX" little-endian.
constexpr uint32_t kTextureArtifactVersion = 3u;
constexpr uint32_t kLegacyTextureArtifactVersion = 2u;
constexpr uint32_t kTextureArtifactContainerSchemaVersion = 4u;
constexpr uint32_t kLegacyTextureArtifactContainerSchemaVersion = 3u;
constexpr uint64_t kTextureArtifactHeaderBytes = 64u;
constexpr uint64_t kLegacyTextureArtifactHeaderBytes = 32u;
	constexpr uint64_t kTextureArtifactMipRecordBytes = 36u;
	constexpr uint64_t kTextureArtifactSubresourceRecordBytes = 48u;

    std::chrono::microseconds ElapsedTextureArtifactMicros(
        const std::chrono::steady_clock::time_point begin,
        const std::chrono::steady_clock::time_point end)
    {
        auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(end - begin);
        if (elapsed.count() == 0)
            elapsed = std::chrono::microseconds(1);
        return elapsed;
    }

    void RecordTextureArtifactTelemetry(
        const NLS::Core::ArtifactLoadTelemetryStage stage,
        const std::chrono::steady_clock::time_point begin,
        const std::chrono::steady_clock::time_point end,
        const size_t byteCount,
        const std::filesystem::path& path)
    {
        NLS::Core::RecordArtifactLoadTelemetry({
            stage,
            ElapsedTextureArtifactMicros(begin, end),
            byteCount,
            path.generic_string()
        });
    }

    struct ScopedTextureArtifactTelemetry
    {
        NLS::Core::ArtifactLoadTelemetryStage stage;
        std::chrono::steady_clock::time_point begin;
        size_t byteCount = 0u;
        std::filesystem::path path;

        ~ScopedTextureArtifactTelemetry()
        {
            RecordTextureArtifactTelemetry(
                stage,
                begin,
                std::chrono::steady_clock::now(),
                byteCount,
                path);
        }
	};

	struct TextureArtifactHeader
{
    uint32_t magic = kTextureArtifactMagic;
    uint32_t version = kTextureArtifactVersion;
    uint32_t width = 0u;
    uint32_t height = 0u;
    uint32_t depth = 1u;
    uint32_t dimension = static_cast<uint32_t>(TextureDimension::Texture2D);
    uint32_t arrayLayers = 1u;
    uint32_t format = static_cast<uint32_t>(TextureFormat::RGBA8);
    uint32_t colorSpace = static_cast<uint32_t>(TextureArtifactColorSpace::Linear);
    uint32_t mipCount = 0u;
    uint32_t subresourceCount = 0u;
    uint64_t metadataStringTableOffset = 0u;
    uint64_t metadataStringTableSize = 0u;
    uint32_t reserved1 = 0u;
};

struct LegacyTextureArtifactHeader
{
    uint32_t magic = kTextureArtifactMagic;
    uint32_t version = kLegacyTextureArtifactVersion;
    uint32_t width = 0u;
    uint32_t height = 0u;
    uint32_t format = static_cast<uint32_t>(TextureFormat::RGBA8);
    uint32_t colorSpace = static_cast<uint32_t>(TextureArtifactColorSpace::Linear);
    uint32_t mipCount = 0u;
    uint32_t reserved = 0u;
};

struct TextureArtifactMipRecord
{
    uint32_t level = 0u;
    uint32_t width = 0u;
    uint32_t height = 0u;
    uint32_t rowPitch = 0u;
    uint32_t slicePitch = 0u;
    uint64_t dataOffset = 0u;
    uint64_t dataSize = 0u;
};

struct TextureArtifactSubresourceRecord
{
    uint32_t level = 0u;
    uint32_t arrayLayer = 0u;
    uint32_t face = static_cast<uint32_t>(TextureArtifactCubeFace::None);
    uint32_t width = 0u;
    uint32_t height = 0u;
    uint32_t depth = 1u;
    uint32_t rowPitch = 0u;
    uint32_t slicePitch = 0u;
    uint64_t dataOffset = 0u;
    uint64_t dataSize = 0u;
};

static_assert(sizeof(LegacyTextureArtifactHeader) == kLegacyTextureArtifactHeaderBytes);

struct ByteView
{
    const uint8_t* data = nullptr;
    size_t size = 0u;
};

bool IsSupportedTextureFormat(const TextureFormat format)
{
    switch (format)
    {
    case TextureFormat::R8:
    case TextureFormat::RG8:
    case TextureFormat::RGB8:
    case TextureFormat::RGBA8:
    case TextureFormat::R16F:
    case TextureFormat::RG16F:
    case TextureFormat::RGBA16F:
    case TextureFormat::R32F:
    case TextureFormat::RG32F:
    case TextureFormat::RGBA32F:
    case TextureFormat::BC1:
    case TextureFormat::BC3:
    case TextureFormat::BC5:
    case TextureFormat::BC7:
        return true;
    case TextureFormat::Depth32F:
    case TextureFormat::Depth24Stencil8:
    default:
        return false;
    }
}

bool IsSupportedColorSpace(const TextureArtifactColorSpace colorSpace)
{
    return colorSpace == TextureArtifactColorSpace::Linear ||
        colorSpace == TextureArtifactColorSpace::Srgb;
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

void AppendHeader(std::vector<uint8_t>& bytes, const TextureArtifactHeader& header)
{
    AppendUInt32(bytes, header.magic);
    AppendUInt32(bytes, header.version);
    AppendUInt32(bytes, header.width);
    AppendUInt32(bytes, header.height);
    AppendUInt32(bytes, header.depth);
    AppendUInt32(bytes, header.dimension);
    AppendUInt32(bytes, header.arrayLayers);
    AppendUInt32(bytes, header.format);
    AppendUInt32(bytes, header.colorSpace);
    AppendUInt32(bytes, header.mipCount);
    AppendUInt32(bytes, header.subresourceCount);
    AppendUInt64(bytes, header.metadataStringTableOffset);
    AppendUInt64(bytes, header.metadataStringTableSize);
    AppendUInt32(bytes, header.reserved1);
}

void AppendMipRecord(std::vector<uint8_t>& bytes, const TextureArtifactMipRecord& record)
{
    AppendUInt32(bytes, record.level);
    AppendUInt32(bytes, record.width);
    AppendUInt32(bytes, record.height);
    AppendUInt32(bytes, record.rowPitch);
    AppendUInt32(bytes, record.slicePitch);
    AppendUInt64(bytes, record.dataOffset);
    AppendUInt64(bytes, record.dataSize);
}

void AppendSubresourceRecord(std::vector<uint8_t>& bytes, const TextureArtifactSubresourceRecord& record)
{
    AppendUInt32(bytes, record.level);
    AppendUInt32(bytes, record.arrayLayer);
    AppendUInt32(bytes, record.face);
    AppendUInt32(bytes, record.width);
    AppendUInt32(bytes, record.height);
    AppendUInt32(bytes, record.depth);
    AppendUInt32(bytes, record.rowPitch);
    AppendUInt32(bytes, record.slicePitch);
    AppendUInt64(bytes, record.dataOffset);
    AppendUInt64(bytes, record.dataSize);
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

bool ReadUInt64(const ByteView bytes, size_t& offset, uint64_t& value)
{
    if (offset + sizeof(uint64_t) > bytes.size)
        return false;

    value = 0u;
    for (uint32_t byteIndex = 0u; byteIndex < 8u; ++byteIndex)
        value |= static_cast<uint64_t>(bytes.data[offset + byteIndex]) << (byteIndex * 8u);
    offset += sizeof(uint64_t);
    return true;
}

bool ReadHeader(const ByteView bytes, TextureArtifactHeader& header)
{
    if (bytes.size < 8u)
        return false;

    size_t offset = 0u;
    uint32_t magic = 0u;
    uint32_t version = 0u;
    if (!ReadUInt32(bytes, offset, magic) || !ReadUInt32(bytes, offset, version))
        return false;

    offset = 0u;
    if (magic != kTextureArtifactMagic)
        return false;

    if (version == kLegacyTextureArtifactVersion)
    {
        if (bytes.size < kLegacyTextureArtifactHeaderBytes)
            return false;

        LegacyTextureArtifactHeader legacyHeader;
        if (!ReadUInt32(bytes, offset, legacyHeader.magic) ||
            !ReadUInt32(bytes, offset, legacyHeader.version) ||
            !ReadUInt32(bytes, offset, legacyHeader.width) ||
            !ReadUInt32(bytes, offset, legacyHeader.height) ||
            !ReadUInt32(bytes, offset, legacyHeader.format) ||
            !ReadUInt32(bytes, offset, legacyHeader.colorSpace) ||
            !ReadUInt32(bytes, offset, legacyHeader.mipCount) ||
            !ReadUInt32(bytes, offset, legacyHeader.reserved))
        {
            return false;
        }

        header.magic = legacyHeader.magic;
        header.version = legacyHeader.version;
        header.width = legacyHeader.width;
        header.height = legacyHeader.height;
        header.depth = 1u;
        header.dimension = static_cast<uint32_t>(TextureDimension::Texture2D);
        header.arrayLayers = 1u;
        header.format = legacyHeader.format;
        header.colorSpace = legacyHeader.colorSpace;
        header.mipCount = legacyHeader.mipCount;
        header.subresourceCount = legacyHeader.mipCount;
        header.metadataStringTableOffset = 0u;
        header.metadataStringTableSize = 0u;
        header.reserved1 = 0u;
    }
    else if (version == kTextureArtifactVersion)
    {
        if (bytes.size < kTextureArtifactHeaderBytes)
            return false;

        if (!ReadUInt32(bytes, offset, header.magic) ||
            !ReadUInt32(bytes, offset, header.version) ||
            !ReadUInt32(bytes, offset, header.width) ||
            !ReadUInt32(bytes, offset, header.height) ||
            !ReadUInt32(bytes, offset, header.depth) ||
            !ReadUInt32(bytes, offset, header.dimension) ||
            !ReadUInt32(bytes, offset, header.arrayLayers) ||
            !ReadUInt32(bytes, offset, header.format) ||
            !ReadUInt32(bytes, offset, header.colorSpace) ||
            !ReadUInt32(bytes, offset, header.mipCount) ||
            !ReadUInt32(bytes, offset, header.subresourceCount) ||
            !ReadUInt64(bytes, offset, header.metadataStringTableOffset) ||
            !ReadUInt64(bytes, offset, header.metadataStringTableSize) ||
            !ReadUInt32(bytes, offset, header.reserved1))
        {
            return false;
        }
    }
    else
    {
        return false;
    }

    if (header.width == 0u ||
        header.height == 0u ||
        header.depth == 0u ||
        header.arrayLayers == 0u ||
        header.mipCount == 0u ||
        header.subresourceCount == 0u)
    {
        return false;
    }

    const auto format = static_cast<TextureFormat>(header.format);
    const auto colorSpace = static_cast<TextureArtifactColorSpace>(header.colorSpace);
    return IsSupportedTextureFormat(format) && IsSupportedColorSpace(colorSpace);
}

bool ReadMipRecord(const ByteView bytes, size_t& offset, TextureArtifactMipRecord& record)
{
    return ReadUInt32(bytes, offset, record.level) &&
        ReadUInt32(bytes, offset, record.width) &&
        ReadUInt32(bytes, offset, record.height) &&
        ReadUInt32(bytes, offset, record.rowPitch) &&
        ReadUInt32(bytes, offset, record.slicePitch) &&
        ReadUInt64(bytes, offset, record.dataOffset) &&
        ReadUInt64(bytes, offset, record.dataSize);
}

bool ReadSubresourceRecord(const ByteView bytes, size_t& offset, TextureArtifactSubresourceRecord& record)
{
    return ReadUInt32(bytes, offset, record.level) &&
        ReadUInt32(bytes, offset, record.arrayLayer) &&
        ReadUInt32(bytes, offset, record.face) &&
        ReadUInt32(bytes, offset, record.width) &&
        ReadUInt32(bytes, offset, record.height) &&
        ReadUInt32(bytes, offset, record.depth) &&
        ReadUInt32(bytes, offset, record.rowPitch) &&
        ReadUInt32(bytes, offset, record.slicePitch) &&
        ReadUInt64(bytes, offset, record.dataOffset) &&
        ReadUInt64(bytes, offset, record.dataSize);
}

bool ValidateMip(
    const TextureArtifactMip& mip,
    const TextureFormat format,
    const uint32_t expectedLevel,
    const uint32_t expectedWidth,
    const uint32_t expectedHeight)
{
    if (mip.level != expectedLevel ||
        mip.width != expectedWidth ||
        mip.height != expectedHeight)
    {
        return false;
    }

    const uint64_t minimumRowPitch = CalculateTextureRowPitch(format, mip.width);
    const uint64_t minimumSlicePitch = CalculateTextureSlicePitch(format, mip.width, mip.height, 1u);
    return mip.rowPitch == minimumRowPitch &&
        mip.slicePitch == minimumSlicePitch &&
        mip.PixelSize() == mip.slicePitch;
}

bool ValidateMipRecordLayout(
    const TextureArtifactMip& mip,
    const TextureFormat format,
    const uint32_t expectedLevel,
    const uint32_t expectedWidth,
    const uint32_t expectedHeight,
    const uint64_t dataSize)
{
    if (mip.level != expectedLevel ||
        mip.width != expectedWidth ||
        mip.height != expectedHeight)
    {
        return false;
    }

    const uint64_t minimumRowPitch = CalculateTextureRowPitch(format, mip.width);
    const uint64_t minimumSlicePitch = CalculateTextureSlicePitch(format, mip.width, mip.height, 1u);
    return mip.rowPitch == minimumRowPitch &&
        mip.slicePitch == minimumSlicePitch &&
        dataSize == mip.slicePitch;
}

bool IsSupportedFace(const TextureArtifactCubeFace face)
{
    switch (face)
    {
    case TextureArtifactCubeFace::None:
    case TextureArtifactCubeFace::PositiveX:
    case TextureArtifactCubeFace::NegativeX:
    case TextureArtifactCubeFace::PositiveY:
    case TextureArtifactCubeFace::NegativeY:
    case TextureArtifactCubeFace::PositiveZ:
    case TextureArtifactCubeFace::NegativeZ:
        return true;
    default:
        return false;
    }
}

uint32_t NextMipDimension(const uint32_t value)
{
    return value > 1u ? value / 2u : 1u;
}

uint32_t MipDimensionAtLevel(uint32_t value, const uint32_t level)
{
    for (uint32_t index = 0u; index < level && value > 1u; ++index)
        value = NextMipDimension(value);
    return value;
}

uint32_t CountMipLevels(const std::vector<TextureArtifactMip>& mips)
{
    uint32_t mipCount = 0u;
    uint32_t lastLevel = std::numeric_limits<uint32_t>::max();
    for (const auto& mip : mips)
    {
        if (mip.level != lastLevel)
        {
            ++mipCount;
            lastLevel = mip.level;
        }
    }
    return mipCount;
}

bool HasContiguousMipLevels(const std::vector<TextureArtifactMip>& mips)
{
    if (mips.empty())
        return false;

    uint32_t expectedLevel = 0u;
    uint32_t lastLevel = std::numeric_limits<uint32_t>::max();
    for (const auto& mip : mips)
    {
        if (mip.level == lastLevel)
            continue;
        if (mip.level != expectedLevel)
            return false;
        lastLevel = mip.level;
        ++expectedLevel;
    }
    return true;
}

TextureArtifactCubeFace ExpectedCubeFaceForLayer(const uint32_t arrayLayer)
{
    switch (arrayLayer)
    {
    case 0u: return TextureArtifactCubeFace::PositiveX;
    case 1u: return TextureArtifactCubeFace::NegativeX;
    case 2u: return TextureArtifactCubeFace::PositiveY;
    case 3u: return TextureArtifactCubeFace::NegativeY;
    case 4u: return TextureArtifactCubeFace::PositiveZ;
    case 5u: return TextureArtifactCubeFace::NegativeZ;
    default: return TextureArtifactCubeFace::None;
    }
}

bool HasValidSubresourceLayout(const TextureArtifactData& texture)
{
    if (texture.subresources.empty())
        return texture.dimension == TextureDimension::Texture2D;

    if (texture.dimension == TextureDimension::Texture2D)
    {
        return std::all_of(
            texture.subresources.begin(),
            texture.subresources.end(),
            [](const TextureArtifactSubresource& subresource)
            {
                return subresource.arrayLayer == 0u &&
                    subresource.face == TextureArtifactCubeFace::None;
            });
    }

    if (texture.dimension != TextureDimension::TextureCube ||
        texture.arrayLayers != 6u ||
        texture.subresources.size() != static_cast<size_t>(CountMipLevels(texture.mips)) * 6u)
    {
        return false;
    }

    uint32_t currentLevel = std::numeric_limits<uint32_t>::max();
    uint32_t faceIndex = 0u;
    for (const auto& subresource : texture.subresources)
    {
        if (subresource.level != currentLevel)
        {
            currentLevel = subresource.level;
            faceIndex = 0u;
        }
        if (faceIndex >= 6u ||
            subresource.arrayLayer != faceIndex ||
            subresource.face != ExpectedCubeFaceForLayer(faceIndex))
        {
            return false;
        }
        ++faceIndex;
    }
    return true;
}

uint64_t HeaderSizeForVersion(const uint32_t version)
{
    return version == kLegacyTextureArtifactVersion
        ? kLegacyTextureArtifactHeaderBytes
        : kTextureArtifactHeaderBytes;
}

void AppendLengthPrefixedString(std::vector<uint8_t>& bytes, const std::string& value)
{
    AppendUInt32(bytes, static_cast<uint32_t>(value.size()));
    bytes.insert(bytes.end(), value.begin(), value.end());
}

std::vector<uint8_t> BuildMetadataStringTable(const TextureArtifactData& texture)
{
    std::vector<uint8_t> bytes;
    AppendLengthPrefixedString(bytes, texture.targetPlatform);
    AppendLengthPrefixedString(bytes, texture.buildIdentity);
    AppendLengthPrefixedString(bytes, texture.encoderId);
    AppendUInt32(bytes, texture.encoderVersion);
    return bytes;
}

bool ReadLengthPrefixedString(
    const ByteView bytes,
    size_t& offset,
    const size_t endOffset,
    std::string& value)
{
    uint32_t length = 0u;
    if (!ReadUInt32(bytes, offset, length))
        return false;
    if (offset > endOffset || length > endOffset - offset)
        return false;

    value.assign(
        reinterpret_cast<const char*>(bytes.data + offset),
        reinterpret_cast<const char*>(bytes.data + offset + length));
    offset += length;
    return true;
}

bool ReadMetadataStringTable(const ByteView payload, const TextureArtifactHeader& header, TextureArtifactData& texture)
{
    if (header.metadataStringTableOffset == 0u && header.metadataStringTableSize == 0u)
        return true;
    if (header.metadataStringTableOffset > std::numeric_limits<size_t>::max() ||
        header.metadataStringTableSize > std::numeric_limits<size_t>::max())
    {
        return false;
    }

    const size_t begin = static_cast<size_t>(header.metadataStringTableOffset);
    const size_t size = static_cast<size_t>(header.metadataStringTableSize);
    if (begin > payload.size || size > payload.size - begin)
        return false;

    size_t offset = begin;
    const size_t endOffset = begin + size;
    return ReadLengthPrefixedString(payload, offset, endOffset, texture.targetPlatform) &&
        ReadLengthPrefixedString(payload, offset, endOffset, texture.buildIdentity) &&
        ReadLengthPrefixedString(payload, offset, endOffset, texture.encoderId) &&
        ReadUInt32(payload, offset, texture.encoderVersion) &&
        offset == endOffset;
}

std::vector<uint8_t> SerializeTextureArtifactPayloadImpl(
    const TextureArtifactData& texture,
    std::vector<Core::SerializedObjectInfo>* objects,
    int64_t primaryId)
{
    if (objects)
        objects->clear();
    if (primaryId <= 0)
        return {};
    if (texture.width == 0u ||
        texture.height == 0u ||
        texture.depth != 1u ||
        (texture.dimension != TextureDimension::Texture2D &&
            texture.dimension != TextureDimension::TextureCube) ||
        texture.arrayLayers == 0u ||
        texture.mips.empty() ||
        texture.mips.size() > std::numeric_limits<uint32_t>::max() ||
        (!texture.subresources.empty() && texture.subresources.size() != texture.mips.size()) ||
        !IsSupportedTextureFormat(texture.format) ||
        !IsSupportedColorSpace(texture.colorSpace) ||
        !HasContiguousMipLevels(texture.mips) ||
        !HasValidSubresourceLayout(texture))
    {
        return {};
    }

    for (uint32_t mipIndex = 0u; mipIndex < texture.mips.size(); ++mipIndex)
    {
        const auto& mip = texture.mips[mipIndex];
        if (!ValidateMip(
                mip,
                texture.format,
                mip.level,
                MipDimensionAtLevel(texture.width, mip.level),
                MipDimensionAtLevel(texture.height, mip.level)))
        {
            return {};
        }
        if (!texture.subresources.empty())
        {
            const auto& subresource = texture.subresources[mipIndex];
            if (!IsSupportedFace(subresource.face) ||
                subresource.level != mip.level ||
                subresource.arrayLayer >= texture.arrayLayers ||
                subresource.width != mip.width ||
                subresource.height != mip.height ||
                subresource.depth != 1u ||
                subresource.rowPitch != mip.rowPitch ||
                subresource.slicePitch != mip.slicePitch ||
                (subresource.dataSize != 0u && subresource.dataSize != mip.PixelSize()))
            {
                return {};
            }
        }
    }

    const uint64_t tableBytes = kTextureArtifactHeaderBytes +
        static_cast<uint64_t>(texture.mips.size()) * kTextureArtifactMipRecordBytes +
        static_cast<uint64_t>(texture.mips.size()) * kTextureArtifactSubresourceRecordBytes;
    if (tableBytes > std::numeric_limits<size_t>::max())
        return {};

    const auto metadataBytes = BuildMetadataStringTable(texture);
    if (metadataBytes.size() > std::numeric_limits<uint64_t>::max() - tableBytes)
        return {};

    std::vector<TextureArtifactMipRecord> records;
    records.reserve(texture.mips.size());
    std::vector<TextureArtifactSubresourceRecord> subresourceRecords;
    subresourceRecords.reserve(texture.mips.size());
    uint64_t dataOffset = tableBytes + metadataBytes.size();
    for (size_t mipIndex = 0u; mipIndex < texture.mips.size(); ++mipIndex)
    {
        const auto& mip = texture.mips[mipIndex];
        records.push_back({
            mip.level,
            mip.width,
            mip.height,
            mip.rowPitch,
            mip.slicePitch,
            dataOffset,
            static_cast<uint64_t>(mip.PixelSize())
        });
        const TextureArtifactSubresource defaultSubresource{
            mip.level,
            0u,
            mip.width,
            mip.height,
            1u,
            TextureArtifactCubeFace::None,
            mip.rowPitch,
            mip.slicePitch,
            dataOffset,
            static_cast<uint64_t>(mip.PixelSize())
        };
        const auto& subresource = texture.subresources.empty()
            ? defaultSubresource
            : texture.subresources[mipIndex];
        subresourceRecords.push_back({
            mip.level,
            subresource.arrayLayer,
            static_cast<uint32_t>(subresource.face),
            mip.width,
            mip.height,
            subresource.depth,
            mip.rowPitch,
            mip.slicePitch,
            dataOffset,
            static_cast<uint64_t>(mip.PixelSize())
        });
        dataOffset += mip.PixelSize();
    }
    if (dataOffset > std::numeric_limits<size_t>::max())
        return {};

    TextureArtifactHeader header;
    header.width = texture.width;
    header.height = texture.height;
    header.depth = texture.depth;
    header.dimension = static_cast<uint32_t>(texture.dimension);
    header.arrayLayers = texture.arrayLayers;
    header.format = static_cast<uint32_t>(texture.format);
    header.colorSpace = static_cast<uint32_t>(texture.colorSpace);
    header.mipCount = CountMipLevels(texture.mips);
    header.subresourceCount = static_cast<uint32_t>(texture.mips.size());
    header.metadataStringTableOffset = tableBytes;
    header.metadataStringTableSize = metadataBytes.size();

    std::vector<uint8_t> bytes;
    bytes.reserve(static_cast<size_t>(dataOffset));
    AppendHeader(bytes, header);
    for (const auto& record : records)
        AppendMipRecord(bytes, record);
    for (const auto& record : subresourceRecords)
        AppendSubresourceRecord(bytes, record);
    bytes.insert(bytes.end(), metadataBytes.begin(), metadataBytes.end());
    for (const auto& mip : texture.mips)
    {
        const auto* pixels = mip.PixelData();
        if (pixels == nullptr)
            return {};
        bytes.insert(bytes.end(), pixels, pixels + mip.PixelSize());
    }
    if (objects && texture.dimension == TextureDimension::Texture2D && texture.arrayLayers == 1u && records.size() > 1u && records.size() == header.mipCount)
    {
        // Asset IDs are positive. Negative local IDs address private mip ranges without becoming sub-assets.
        objects->reserve(records.size() + 1u);
        objects->push_back({primaryId, 0u, 0u, records.front().dataOffset});
        for (const auto& record : records)
            objects->push_back({-1 - static_cast<int64_t>(record.level), 0u, record.dataOffset, record.dataSize});
    }
    return bytes;
}

std::optional<TextureArtifactData> DecodeTextureLayout(const ByteView payload, const uint64_t payloadSize)
{
    TextureArtifactHeader header;
    if (!ReadHeader(payload, header))
        return std::nullopt;

    const uint32_t storedSubresourceCount = header.version == kLegacyTextureArtifactVersion
        ? header.mipCount
        : header.subresourceCount;
    const uint64_t tableBytes = HeaderSizeForVersion(header.version) +
        static_cast<uint64_t>(storedSubresourceCount) * kTextureArtifactMipRecordBytes +
        (header.version == kLegacyTextureArtifactVersion
            ? 0u
            : static_cast<uint64_t>(storedSubresourceCount) * kTextureArtifactSubresourceRecordBytes);
    if (tableBytes > payload.size || tableBytes > std::numeric_limits<size_t>::max())
        return std::nullopt;

    std::vector<TextureArtifactMipRecord> records;
    records.resize(storedSubresourceCount);
    size_t offset = static_cast<size_t>(HeaderSizeForVersion(header.version));
    for (auto& record : records)
    {
        if (!ReadMipRecord(payload, offset, record))
            return std::nullopt;
    }
    std::vector<TextureArtifactSubresourceRecord> subresourceRecords;
    if (header.version != kLegacyTextureArtifactVersion)
    {
        if (header.subresourceCount == 0u)
            return std::nullopt;
        subresourceRecords.resize(header.subresourceCount);
        for (auto& record : subresourceRecords)
        {
            if (!ReadSubresourceRecord(payload, offset, record))
                return std::nullopt;
        }
    }

    TextureArtifactData texture;
    texture.width = header.width;
    texture.height = header.height;
    texture.depth = header.depth;
    texture.dimension = static_cast<TextureDimension>(header.dimension);
    texture.arrayLayers = header.arrayLayers;
    texture.format = static_cast<TextureFormat>(header.format);
    texture.colorSpace = static_cast<TextureArtifactColorSpace>(header.colorSpace);
    texture.mips.reserve(storedSubresourceCount);
    texture.subresources.reserve(storedSubresourceCount);
    if (!ReadMetadataStringTable(payload, header, texture))
        return std::nullopt;

    for (uint32_t mipIndex = 0u; mipIndex < records.size(); ++mipIndex)
    {
        const auto& record = records[mipIndex];
        const TextureArtifactSubresourceRecord subresourceRecord = header.version == kLegacyTextureArtifactVersion
            ? TextureArtifactSubresourceRecord{
                record.level,
                0u,
                static_cast<uint32_t>(TextureArtifactCubeFace::None),
                record.width,
                record.height,
                1u,
                record.rowPitch,
                record.slicePitch,
                record.dataOffset,
                record.dataSize
            }
            : subresourceRecords[mipIndex];
        if (record.dataSize > SIZE_MAX || record.dataOffset > SIZE_MAX || record.level >= header.mipCount)
            return std::nullopt;
        if (record.dataOffset > payloadSize || record.dataSize > payloadSize - record.dataOffset)
            return std::nullopt;

        TextureArtifactMip mip;
        mip.level = record.level;
        mip.width = record.width;
        mip.height = record.height;
        mip.rowPitch = record.rowPitch;
        mip.slicePitch = record.slicePitch;
        if (!ValidateMipRecordLayout(
                mip,
                texture.format,
                record.level,
                MipDimensionAtLevel(texture.width, record.level),
                MipDimensionAtLevel(texture.height, record.level),
                record.dataSize))
        {
            return std::nullopt;
        }
        const auto face = static_cast<TextureArtifactCubeFace>(subresourceRecord.face);
        if (!IsSupportedFace(face) ||
            subresourceRecord.level != record.level ||
            subresourceRecord.arrayLayer >= texture.arrayLayers ||
            subresourceRecord.width != record.width ||
            subresourceRecord.height != record.height ||
            subresourceRecord.depth != 1u ||
            subresourceRecord.rowPitch != record.rowPitch ||
            subresourceRecord.slicePitch != record.slicePitch ||
            subresourceRecord.dataOffset != record.dataOffset ||
            subresourceRecord.dataSize != record.dataSize)
        {
            return std::nullopt;
        }

        texture.mips.push_back(std::move(mip));
        texture.subresources.push_back({
            record.level,
            subresourceRecord.arrayLayer,
            record.width,
            record.height,
            subresourceRecord.depth,
            face,
            record.rowPitch,
            record.slicePitch,
            record.dataOffset,
            record.dataSize
        });
    }

    if (CountMipLevels(texture.mips) != header.mipCount ||
        !HasContiguousMipLevels(texture.mips) ||
        !HasValidSubresourceLayout(texture))
    {
        return std::nullopt;
    }

    return texture;
}

#if NLS_HAS_DIRECTXTEX
std::optional<TextureArtifactData> DecodeDdsTexture(
    const uint8_t* data,
    const size_t size,
    const TextureMipGeneratorSettings& settings,
    const bool flipVertically)
{
    // The importer generates mips after applying the texture's size and filtering settings.
    constexpr auto flags = DirectX::DDS_FLAGS_IGNORE_MIPS;
    DirectX::TexMetadata metadata{};
    if (FAILED(DirectX::GetMetadataFromDDSMemory(data, size, flags, metadata)) || metadata.dimension != DirectX::TEX_DIMENSION_TEXTURE2D || metadata.arraySize != 1u || metadata.IsCubemap())
        return std::nullopt;

    const auto format = DirectX::MakeLinear(metadata.format);
    if (format != DXGI_FORMAT_BC1_UNORM && format != DXGI_FORMAT_BC3_UNORM && format != DXGI_FORMAT_BC5_UNORM)
        return std::nullopt;

    DirectX::ScratchImage source;
    if (FAILED(DirectX::LoadFromDDSMemory(data, size, flags, nullptr, source)))
        return std::nullopt;

    // Preserve encoded channel values. The import settings determine the color space.
    const auto* base = source.GetImage(0, 0, 0);
    if (!base)
        return std::nullopt;
    auto blockImage = *base;
    blockImage.format = format;
    DirectX::ScratchImage decoded;
    if (FAILED(DirectX::Decompress(blockImage, DXGI_FORMAT_R8G8B8A8_UNORM, decoded)))
        return std::nullopt;

    const auto* image = decoded.GetImage(0, 0, 0);
    if (!image)
        return std::nullopt;
    const auto rowBytes = image->width * 4u;
    std::vector<uint8_t> pixels(rowBytes * image->height);
    for (size_t y = 0; y < image->height; ++y)
    {
        const auto srcY = flipVertically ? image->height - 1u - y : y;
        auto* row = pixels.data() + y * rowBytes;
        std::memcpy(row, image->pixels + srcY * image->rowPitch, rowBytes);
        if (format == DXGI_FORMAT_BC5_UNORM && settings.intent == TextureMipIntent::Normal)
        {
            // Normal filtering requires XYZ, while BC5 stores only XY.
            for (size_t offset = 0; offset < rowBytes; offset += 4u)
            {
                const auto nx = DecodeTextureNormalChannel(row[offset]);
                const auto ny = DecodeTextureNormalChannel(row[offset + 1u]);
                row[offset + 2u] = EncodeTextureNormalChannel(std::sqrt((std::max)(0.0f, 1.0f - nx * nx - ny * ny)));
            }
        }
    }
    return GenerateTextureMipChain(static_cast<uint32_t>(image->width), static_cast<uint32_t>(image->height), std::move(pixels), settings);
}
#endif

std::optional<TextureArtifactData> DecodeTexturePayload(
    const ByteView payload,
    std::shared_ptr<void> backingStorage,
    std::shared_ptr<std::vector<uint8_t>> backingBytes,
    const bool usePixelViews)
{
    const ScopedTextureArtifactTelemetry deserializeTelemetry{
        NLS::Core::ArtifactLoadTelemetryStage::CpuDeserialize,
        std::chrono::steady_clock::now(),
        payload.size,
        {}};
    auto texture = DecodeTextureLayout(payload, payload.size);
    if (!texture)
        return std::nullopt;

    for (size_t i = 0; i < texture->mips.size(); ++i)
    {
        auto& mip = texture->mips[i];
        const auto& range = texture->subresources[i];
        const auto* begin = payload.data + static_cast<size_t>(range.dataOffset);
        const auto size = static_cast<size_t>(range.dataSize);
        if (usePixelViews)
            mip.pixelView = std::span<const uint8_t>(begin, size);
        else
            mip.pixels.assign(begin, begin + size);
    }
    if (usePixelViews)
    {
        texture->backingBytes = std::move(backingBytes);
        texture->backingStorage = std::move(backingStorage);
    }
    return texture;
}

std::optional<TextureArtifactData> DeserializeTextureArtifactInternal(
    const std::span<const uint8_t> bytes,
    std::shared_ptr<void> backingStorage,
    std::shared_ptr<std::vector<uint8_t>> backingBytes,
    const bool usePixelViews,
    const NLS::Core::SerializedFilePayloadValidation payloadValidation)
{
    if (bytes.empty())
        return std::nullopt;

    auto container = NLS::Core::ReadSerializedFileView(
        bytes,
        NLS::Core::ArtifactType::Texture,
        kTextureArtifactContainerSchemaVersion,
        payloadValidation);
    if (!container)
    {
        container = NLS::Core::ReadSerializedFileView(
            bytes,
            NLS::Core::ArtifactType::Texture,
            kLegacyTextureArtifactContainerSchemaVersion,
            payloadValidation);
    }
    if (!container)
        return std::nullopt;

    return DecodeTexturePayload(
        {container->payloadData, container->payloadSize},
        std::move(backingStorage), std::move(backingBytes), usePixelViews);
}

std::optional<TextureArtifactData> LoadTextureArtifactBufferedInternal(
    const std::filesystem::path& path,
    const std::atomic_bool* cancellationFlag,
    const NLS::Core::SerializedFilePayloadValidation payloadValidation)
{
    if (cancellationFlag != nullptr && cancellationFlag->load(std::memory_order_acquire))
        return std::nullopt;
    const auto fileReadBegin = std::chrono::steady_clock::now();

    // Chunked path: probe header/metadata for the payload range (current schema
    // first, legacy fallback), then stream only the payload bytes. Callers have
    // already enforced portable-path runtime authorization.
    auto probe = NLS::Core::ReadSerializedFilePayloadPrefixFromFile(
        path, NLS::Core::ArtifactType::Texture, kTextureArtifactContainerSchemaVersion, 0u);
    if (!probe.has_value())
    {
        probe = NLS::Core::ReadSerializedFilePayloadPrefixFromFile(
            path, NLS::Core::ArtifactType::Texture, kLegacyTextureArtifactContainerSchemaVersion, 0u);
    }
    if (!probe.has_value() ||
        probe->payloadSize > static_cast<uint64_t>((std::numeric_limits<size_t>::max)()))
    {
        return std::nullopt;
    }

    auto bytes = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(probe->payloadSize));
    if (probe->payloadSize > 0u)
    {
        const ArtifactFileReadRange range {bytes->data(), bytes->size()};
        const std::array<ArtifactFileReadRange, 1u> ranges {range};
        if (!ReadArtifactFileRanges(path, probe->payloadOffset, ranges, cancellationFlag))
            return std::nullopt;
    }
    const auto fileReadEnd = std::chrono::steady_clock::now();

    if (payloadValidation == NLS::Core::SerializedFilePayloadValidation::VerifyHash &&
        probe->metadata.payloadHash !=
            NLS::Core::ComputeSerializedFilePayloadHash(bytes->data(), bytes->size()))
    {
        return std::nullopt;
    }
    if (probe->metadata.dependencyHash !=
        NLS::Core::ComputeSerializedFileDependencyHash(probe->metadata.dependencies))
    {
        return std::nullopt;
    }

    RecordTextureArtifactTelemetry(
        NLS::Core::ArtifactLoadTelemetryStage::SerializedFileFileRead,
        fileReadBegin,
        fileReadEnd,
        static_cast<size_t>(probe->payloadOffset + probe->payloadSize),
        path);
    return DecodeTexturePayload(
        {bytes->data(), bytes->size()},
        bytes,
        bytes,
        true);
}

}

bool IsNativeTextureArtifact(const std::vector<uint8_t>& bytes)
{
    return NLS::Core::IsSerializedFile(bytes);
}

std::vector<uint8_t> SerializeTextureArtifactPayload(
    const TextureArtifactData& texture,
    std::vector<Core::SerializedObjectInfo>* objects,
    int64_t primaryId)
{
    return SerializeTextureArtifactPayloadImpl(texture, objects, primaryId);
}

std::vector<uint8_t> SerializeTextureArtifact(const TextureArtifactData& texture)
{
    NLS::Core::SerializedFileMetadata metadata;
    auto payload = SerializeTextureArtifactPayload(texture, &metadata.objects);
    if (payload.empty())
        return {};

    metadata.artifactType = NLS::Core::ArtifactType::Texture;
    metadata.schemaName = "texture";
    metadata.schemaVersion = kTextureArtifactContainerSchemaVersion;
    return NLS::Core::WriteSerializedFile(std::move(metadata), payload);
}

std::optional<TextureArtifactData> DeserializeTextureArtifact(const std::vector<uint8_t>& bytes)
{
    return DeserializeTextureArtifactInternal(
        bytes,
        {},
        {},
        false,
        NLS::Core::SerializedFilePayloadValidation::VerifyHash);
}

std::optional<TextureArtifactData> DecodeTextureArtifact(const Core::SerializedFile& artifact)
{
    if (artifact.metadata.artifactType != Core::ArtifactType::Texture ||
        (artifact.metadata.schemaVersion != kTextureArtifactContainerSchemaVersion &&
         artifact.metadata.schemaVersion != kLegacyTextureArtifactContainerSchemaVersion))
        return std::nullopt;

    return DecodeTexturePayload({artifact.payload.data(), artifact.payload.size()}, {}, {}, false);
}

std::optional<TextureArtifactData> DecodeTextureArtifactShared(
    std::shared_ptr<Core::SerializedFile> artifact)
{
    if (!artifact || artifact->metadata.artifactType != Core::ArtifactType::Texture ||
        (artifact->metadata.schemaVersion != kTextureArtifactContainerSchemaVersion &&
         artifact->metadata.schemaVersion != kLegacyTextureArtifactContainerSchemaVersion))
        return std::nullopt;
    const auto* data = artifact->payload.data();
    const auto size = artifact->payload.size();
    return DecodeTexturePayload({data, size}, std::move(artifact), {}, true);
}

std::optional<TextureArtifactHeaderPreview> ReadTextureArtifactHeaderPreview(
    const std::filesystem::path& path,
    const uint64_t maxMetadataBytes)
{
    auto prefix = NLS::Core::ReadSerializedFilePayloadPrefixFromFile(
        path,
        NLS::Core::ArtifactType::Texture,
        kTextureArtifactContainerSchemaVersion,
        static_cast<size_t>(kTextureArtifactHeaderBytes),
        maxMetadataBytes);
    if (!prefix.has_value())
    {
        prefix = NLS::Core::ReadSerializedFilePayloadPrefixFromFile(
            path,
            NLS::Core::ArtifactType::Texture,
            kLegacyTextureArtifactContainerSchemaVersion,
            static_cast<size_t>(kLegacyTextureArtifactHeaderBytes),
            maxMetadataBytes);
    }
    if (!prefix.has_value())
        return std::nullopt;

    const ByteView payload {prefix->bytes.data(), prefix->bytes.size()};
    TextureArtifactHeader header;
    if (!ReadHeader(payload, header))
        return std::nullopt;

    return TextureArtifactHeaderPreview {
        header.width,
        header.height,
        static_cast<TextureArtifactColorSpace>(header.colorSpace)
    };
}

std::optional<TextureArtifactData> LoadTextureArtifact(const std::filesystem::path& path)
{
    return LoadTextureArtifact(path, nullptr);
}

std::optional<TextureArtifactData> LoadTextureArtifact(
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

    if (!portableArtifactPath.empty())
    {
        const auto mapBegin = std::chrono::steady_clock::now();
        auto mapping = MapArtifactFileReadOnly(path, cancellationFlag);
        const auto mapEnd = std::chrono::steady_clock::now();
        if (mapping.has_value())
        {
            RecordTextureArtifactTelemetry(
                NLS::Core::ArtifactLoadTelemetryStage::SerializedFileFileMap,
                mapBegin,
                mapEnd,
                mapping->size,
                path);
            return DeserializeTextureArtifactInternal(
                std::span<const uint8_t>(mapping->data, mapping->size),
                std::move(mapping->owner),
                nullptr,
                true,
                payloadValidation);
        }
    }

    return LoadTextureArtifactBufferedInternal(path, cancellationFlag, payloadValidation);
}

std::optional<TextureArtifactData> LoadTextureArtifactForSize(
    const std::filesystem::path& path,
    const uint32_t dimension,
    const TextureMipSelection selection,
    const std::atomic_bool* cancellationFlag)
{
    const auto cancelled = [cancellationFlag]
    {
        return cancellationFlag && cancellationFlag->load(std::memory_order_acquire);
    };
    const auto portable = Core::TryMakePortableContentArtifactPath(path.generic_string());
    if (!dimension || cancelled() || (!portable.empty() && !Core::IsRuntimeArtifactPathAuthorized(portable)))
        return std::nullopt;

    constexpr uint64_t maxDirectoryBytes = 1024u * 1024u;
    Core::SerializedFileFileStream stream(path);
    auto prefix = stream.ReadPrefix(Core::ArtifactType::Texture, kTextureArtifactContainerSchemaVersion, 0u, maxDirectoryBytes);
    if (!prefix)
        prefix = stream.ReadPrefix(Core::ArtifactType::Texture, kLegacyTextureArtifactContainerSchemaVersion, 0u, maxDirectoryBytes);
    if (!prefix || cancelled())
        return std::nullopt;

    const auto& metadata = prefix->metadata;
    const auto payloadSize = TexturePayloadSize(metadata, prefix->payloadSize);
    if (!payloadSize)
        return std::nullopt;
    const auto objectCount = metadata.objects.size() - (payloadSize != prefix->payloadSize ? 1u : 0u);
    const bool indexed = objectCount > 1u;
    std::optional<TextureArtifactData> texture;
    if (indexed)
    {
        const auto primaryId = metadata.sourceAssetId.IsValid() ? Core::MakeLocalIdentifierInFile(metadata.sourceAssetId.GetGuid(), metadata.subAssetKey) : 1;
        const auto* primary = metadata.FindObject(primaryId);
        if (!primary || primary->byteStart != 0u || primary->typeIndex != 0u)
            return std::nullopt;

        const auto readBegin = std::chrono::steady_clock::now();
        const auto directory = stream.ReadObject(*prefix, primaryId, maxDirectoryBytes, cancellationFlag);
        if (!directory || cancelled())
            return std::nullopt;
        RecordTextureArtifactTelemetry(Core::ArtifactLoadTelemetryStage::SerializedFileFileRead,
                                       readBegin,
                                       std::chrono::steady_clock::now(),
                                       static_cast<size_t>(prefix->payloadOffset) + directory->size(),
                                       path);
        texture = DecodeTextureLayout({directory->data(), directory->size()}, payloadSize);
        if (!texture || texture->dimension != TextureDimension::Texture2D || texture->arrayLayers != 1u || objectCount != texture->mips.size() + 1u)
            return std::nullopt;

        uint64_t offset = directory->size();
        for (size_t i = 0; i < texture->subresources.size(); ++i)
        {
            const auto& range = texture->subresources[i];
            const auto* object = metadata.FindObject(-1 - static_cast<int64_t>(i));
            if (!object || object->typeIndex != 0u || object->byteStart != offset || object->byteSize != range.dataSize)
                return std::nullopt;
            if (range.level != i || range.dataOffset != offset)
                return std::nullopt;
            offset += range.dataSize;
        }
        if (offset != payloadSize)
            return std::nullopt;
    }
    else
    {
        // Older files have only a whole-payload checksum.
        texture = LoadTextureArtifact(path, cancellationFlag);
        if (!texture || texture->dimension != TextureDimension::Texture2D || texture->arrayLayers != 1u)
            return texture;
    }

    size_t selected = 0u;
    for (size_t i = 0; i < texture->mips.size(); ++i)
    {
        const auto& mip = texture->mips[i];
        const auto extent = (std::max)(mip.width, mip.height);
        if (selection != TextureMipSelection::Cover && extent <= dimension)
        {
            selected = i;
            break;
        }
        if (selection == TextureMipSelection::Cover && extent >= dimension)
            selected = i;
    }

    if (texture->mips.empty() || texture->subresources.size() != texture->mips.size())
        return std::nullopt;
    const auto& first = texture->mips[selected];
    texture->width = first.width;
    texture->height = first.height;
    const bool keepChain = selection == TextureMipSelection::FitMipChain && (std::max)(first.width, first.height) <= dimension;
    const size_t count = keepChain ? texture->mips.size() - selected : 1u;
    texture->mips.erase(texture->mips.begin(), texture->mips.begin() + selected);
    texture->subresources.erase(texture->subresources.begin(), texture->subresources.begin() + selected);
    texture->mips.resize(count);
    texture->subresources.resize(count);

    uint64_t offset = 0u;
    for (size_t i = 0u; i < count; ++i)
    {
        if (cancelled())
            return std::nullopt;
        auto& mip = texture->mips[i];
        if (indexed)
        {
            const auto begin = std::chrono::steady_clock::now();
            auto bytes = stream.ReadObject(*prefix, -1 - static_cast<int64_t>(selected + i), mip.slicePitch, cancellationFlag);
            if (!bytes || cancelled() || bytes->size() != mip.slicePitch)
                return std::nullopt;
            RecordTextureArtifactTelemetry(Core::ArtifactLoadTelemetryStage::SerializedFileFileRead,
                                           begin,
                                           std::chrono::steady_clock::now(),
                                           bytes->size(),
                                           path);
            mip.pixels = std::move(*bytes);
        }
        auto& range = texture->subresources[i];
        mip.level = static_cast<uint32_t>(i);
        range.level = mip.level;
        range.dataOffset = offset;
        offset += range.dataSize;
    }
    return texture;
}

std::optional<TextureArtifactData> LoadTextureArtifactBufferedForTesting(
    const std::filesystem::path& path)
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
    return LoadTextureArtifactBufferedInternal(path, nullptr, payloadValidation);
}

std::optional<TextureArtifactData> DecodeTextureArtifactFromEncodedImage(
    const uint8_t* encodedData,
    const size_t encodedDataSize,
    const TextureArtifactColorSpace colorSpace,
    const bool flipVertically)
{
    TextureMipGeneratorSettings settings;
    settings.intent = TextureMipIntent::Color;
    settings.colorSpace = colorSpace;
    settings.format = TextureFormat::RGBA8;
    settings.mipmapEnabled = true;
    return DecodeTextureArtifactFromEncodedImage(encodedData, encodedDataSize, settings, flipVertically);
}

std::optional<TextureArtifactData> DecodeTextureArtifactFromEncodedImage(
    const uint8_t* encodedData,
    const size_t encodedDataSize,
    const TextureMipGeneratorSettings& settings,
    const bool flipVertically)
{
    if (encodedData == nullptr ||
        encodedDataSize == 0u ||
        encodedDataSize > static_cast<size_t>(std::numeric_limits<int>::max()) ||
        !IsSupportedColorSpace(settings.colorSpace))
    {
        return std::nullopt;
    }

#if NLS_HAS_DIRECTXTEX
    if (encodedDataSize >= 4u && std::memcmp(encodedData, "DDS ", 4u) == 0)
        return DecodeDdsTexture(encodedData, encodedDataSize, settings, flipVertically);
#endif

    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_set_flip_vertically_on_load_thread(flipVertically);

    // Radiance HDR sources decode to an RGBA16F artifact so the full dynamic
    // range survives instead of the 8-bit clamped conversion of stbi_load.
    const bool isRadianceHdr =
        encodedDataSize >= 2u && encodedData[0] == '#' && encodedData[1] == '?';
    if (isRadianceHdr)
    {
        float* decodedFloat = stbi_loadf_from_memory(
            encodedData,
            static_cast<int>(encodedDataSize),
            &width,
            &height,
            &channels,
            4);
        if (!decodedFloat || width <= 0 || height <= 0)
        {
            if (decodedFloat)
                stbi_image_free(decodedFloat);
            return std::nullopt;
        }

        const size_t texelCount = static_cast<size_t>(width) * static_cast<size_t>(height);
        std::vector<uint8_t> halfPixels;
        halfPixels.reserve(texelCount * 4u * 2u);
        for (size_t texel = 0u; texel < texelCount; ++texel)
        {
            for (uint32_t channel = 0u; channel < 4u; ++channel)
            {
                const uint16_t half = FloatToHalfBits(decodedFloat[texel * 4u + channel]);
                halfPixels.push_back(static_cast<uint8_t>(half & 0xFFu));
                halfPixels.push_back(static_cast<uint8_t>((half >> 8u) & 0xFFu));
            }
        }
        stbi_image_free(decodedFloat);

        TextureMipGeneratorSettings hdrSettings = settings;
        hdrSettings.format = TextureFormat::RGBA16F;
        return GenerateTextureMipChain(
            static_cast<uint32_t>(width),
            static_cast<uint32_t>(height),
            std::move(halfPixels),
            hdrSettings);
    }

    unsigned char* decoded = stbi_load_from_memory(
        encodedData,
        static_cast<int>(encodedDataSize),
        &width,
        &height,
        &channels,
        4);
    if (!decoded || width <= 0 || height <= 0)
    {
        if (decoded)
            stbi_image_free(decoded);
        return std::nullopt;
    }

    std::vector<uint8_t> basePixels(
        decoded,
        decoded + static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
    stbi_image_free(decoded);

    return GenerateTextureMipChain(
        static_cast<uint32_t>(width),
        static_cast<uint32_t>(height),
        std::move(basePixels),
        settings);
}
}
