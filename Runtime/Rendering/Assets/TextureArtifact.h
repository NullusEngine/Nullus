#pragma once

#include "RenderDef.h"
#include "Rendering/RHI/RHITypes.h"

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
struct SerializedFile;
struct SerializedObjectInfo;
} // namespace NLS::Core

namespace NLS::Render
{
struct TextureMipGeneratorSettings;

enum class TextureArtifactColorSpace : uint8_t
{
    Linear = 0,
    Srgb = 1
};

enum class TextureArtifactCubeFace : uint8_t
{
    None = 0,
    PositiveX,
    NegativeX,
    PositiveY,
    NegativeY,
    PositiveZ,
    NegativeZ
};

struct TextureArtifactMip
{
    uint32_t level = 0u;
    uint32_t width = 0u;
    uint32_t height = 0u;
    uint32_t rowPitch = 0u;
    uint32_t slicePitch = 0u;
    std::vector<uint8_t> pixels;
    std::span<const uint8_t> pixelView;

    bool HasPixels() const
    {
        return PixelData() != nullptr && PixelSize() != 0u;
    }

    const uint8_t* PixelData() const
    {
        if (!pixelView.empty())
            return pixelView.data();
        return pixels.empty() ? nullptr : pixels.data();
    }

    size_t PixelSize() const
    {
        return !pixelView.empty() ? pixelView.size() : pixels.size();
    }
};

struct TextureArtifactSubresource
{
    uint32_t level = 0u;
    uint32_t arrayLayer = 0u;
    uint32_t width = 0u;
    uint32_t height = 0u;
    uint32_t depth = 1u;
    TextureArtifactCubeFace face = TextureArtifactCubeFace::None;
    uint32_t rowPitch = 0u;
    uint32_t slicePitch = 0u;
    uint64_t dataOffset = 0u;
    uint64_t dataSize = 0u;
};

struct TextureArtifactData
{
    uint32_t width = 0u;
    uint32_t height = 0u;
    uint32_t depth = 1u;
    TextureDimension dimension = TextureDimension::Texture2D;
    uint32_t arrayLayers = 1u;
    TextureFormat format = TextureFormat::RGBA8;
    TextureArtifactColorSpace colorSpace = TextureArtifactColorSpace::Linear;
    std::string targetPlatform;
    std::string buildIdentity;
    std::string encoderId;
    uint32_t encoderVersion = 0u;
    std::vector<TextureArtifactMip> mips;
    std::vector<TextureArtifactSubresource> subresources;
    std::shared_ptr<std::vector<uint8_t>> backingBytes;
    std::shared_ptr<void> backingStorage;
};

struct TextureArtifactHeaderPreview
{
    uint32_t width = 0u;
    uint32_t height = 0u;
    TextureArtifactColorSpace colorSpace = TextureArtifactColorSpace::Linear;
};

/**
 * @brief Encodes a native texture and optionally indexes its 2D mip ranges for independent verification.
 * @param texture Texture with a complete subresource layout.
 * @param objects Receives the directory and mip object ranges for a serialized file.
 * @param primaryId Positive file-local identity of the texture.
 * @return The encoded payload, or an empty buffer for invalid input.
 */
NLS_RENDER_API std::vector<uint8_t> SerializeTextureArtifactPayload(
    const TextureArtifactData& texture,
    std::vector<Core::SerializedObjectInfo>* objects = nullptr,
    int64_t primaryId = 1);
NLS_RENDER_API std::vector<uint8_t> SerializeTextureArtifact(const TextureArtifactData& texture);
NLS_RENDER_API std::optional<TextureArtifactData> DeserializeTextureArtifact(const std::vector<uint8_t>& bytes);
NLS_RENDER_API std::optional<TextureArtifactData> DecodeTextureArtifact(const Core::SerializedFile& artifact);
// Keeps the validated container alive while mip pixels reference its payload.
NLS_RENDER_API std::optional<TextureArtifactData> DecodeTextureArtifactShared(
    std::shared_ptr<Core::SerializedFile> artifact);
NLS_RENDER_API std::optional<TextureArtifactHeaderPreview> ReadTextureArtifactHeaderPreview(
    const std::filesystem::path& path,
    uint64_t maxMetadataBytes = UINT64_MAX);
NLS_RENDER_API std::optional<TextureArtifactData> LoadTextureArtifact(const std::filesystem::path& path);
NLS_RENDER_API std::optional<TextureArtifactData> LoadTextureArtifact(
    const std::filesystem::path& path,
    const std::atomic_bool* cancellationFlag);
/// @brief Selects a stored mip or mip chain by its longer edge.
enum class TextureMipSelection
{
    Cover,
    Fit,
    FitMipChain
};

/**
 * @brief Reads verified 2D mip levels as a standalone texture. Cubemaps retain all faces and levels.
 * @param path Native texture artifact.
 * @param dimension Target length of the longer edge in pixels.
 * @param selection Cover selects the smallest sufficient mip. Fit selects the largest mip within the limit. FitMipChain also retains its smaller levels.
 * @param cancellationFlag Optional cancellation signal owned by the caller.
 * @return The selected texture, or no value for invalid, unavailable or cancelled input.
 * @note If no mip satisfies the constraint, the base level is returned for the caller to resize.
 */
NLS_RENDER_API std::optional<TextureArtifactData> LoadTextureArtifactForSize(
    const std::filesystem::path& path,
    uint32_t dimension,
    TextureMipSelection selection,
    const std::atomic_bool* cancellationFlag = nullptr);
NLS_RENDER_API std::optional<TextureArtifactData> LoadTextureArtifactBufferedForTesting(
    const std::filesystem::path& path);
NLS_RENDER_API bool IsNativeTextureArtifact(const std::vector<uint8_t>& bytes);
NLS_RENDER_API std::optional<TextureArtifactData> DecodeTextureArtifactFromEncodedImage(
    const uint8_t* encodedData,
    size_t encodedDataSize,
    TextureArtifactColorSpace colorSpace,
    bool flipVertically);
NLS_RENDER_API std::optional<TextureArtifactData> DecodeTextureArtifactFromEncodedImage(
    const uint8_t* encodedData,
    size_t encodedDataSize,
    const TextureMipGeneratorSettings& settings,
    bool flipVertically);
}
