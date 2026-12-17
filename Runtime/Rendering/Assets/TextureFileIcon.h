#pragma once

#include "RenderDef.h"
#include "Rendering/Assets/TextureArtifact.h"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace NLS::Core
{
struct ArtifactPayload;
struct SerializedFileMetadata;
class AssetId;
} // namespace NLS::Core

namespace NLS::Render
{
/// @brief An imported file icon, stored as top-first RGBA8 rows.
struct TextureFileIcon
{
    static constexpr uint32_t Size = 16;
    static constexpr int64_t ObjectId = INT64_MIN;
    std::array<uint8_t, Size * Size * 4u> pixels{};
};

/**
 * @brief Propagates the nearest visible colour into transparent texels before filtering.
 * @param pixels Interleaved top-first RGBA8 pixels.
 * @param width Source width in texels.
 * @param height Source height in texels.
 */
NLS_RENDER_API void ExtendTransparentPreviewColors(std::vector<uint8_t>& pixels, uint32_t width, uint32_t height);

/// @brief Chooses authored levels or a linear working level before platform conversion.
enum class TextureFileIconMipSource
{
    Supplied,
    FilterFromBase
};

/**
 * @brief Samples the nearest suitable uncompressed mip for the file icon.
 * @param source Decoded texture before platform compression.
 * @param alphaIsTransparency Preserve source alpha and extend edge colours.
 * @param normalMap Interpret the two stored components as a normal.
 * @param format Target storage format used for channel selection.
 * @param mipSource Whether mip values were supplied or need filtering before platform processing.
 * @return Centred icon for a supported 2D texture, otherwise no value.
 */
NLS_RENDER_API std::optional<TextureFileIcon> BuildTextureFileIcon(
    const TextureArtifactData& source,
    bool alphaIsTransparency,
    bool normalMap,
    TextureFormat format,
    TextureFileIconMipSource mipSource = TextureFileIconMipSource::Supplied);

/**
 * @brief Adds a separately verified icon to a serialized texture payload.
 * @param artifact Texture payload and any indexed mip ranges.
 * @param primaryId Asset-local texture identity.
 * @param icon Icon sampled from the uncompressed texture.
 * @return True when the icon and its file entry were appended.
 */
NLS_RENDER_API bool AppendTextureFileIcon(Core::ArtifactPayload& artifact, int64_t primaryId, const TextureFileIcon& icon);

/**
 * @brief Finds the texture payload boundary without including its optional file icon.
 * @param metadata Validated object directory.
 * @param bytes Stored payload byte count.
 * @return Size of the texture or zero for a malformed icon entry.
 */
NLS_RENDER_API uint64_t TexturePayloadSize(const Core::SerializedFileMetadata& metadata, uint64_t bytes);

/**
 * @brief Reads a verified icon using the serialized object directory.
 * @param path Physical path of the imported texture.
 * @param sourceId Expected source asset.
 * @param subAssetKey Expected texture key, or empty for the main texture.
 * @return A file icon, or no value for legacy, unreadable or mismatched files.
 */
NLS_RENDER_API std::optional<TextureFileIcon> LoadTextureFileIcon(
    const std::filesystem::path& path, const Core::AssetId& sourceId, const std::string& subAssetKey);
} // namespace NLS::Render
