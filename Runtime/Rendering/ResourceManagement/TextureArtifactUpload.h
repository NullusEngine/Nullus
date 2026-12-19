#pragma once

#include "Rendering/Assets/TextureArtifact.h"
#include "Rendering/Context/AsyncTextureRuntimeUpload.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Utils/UploadContext/TextureUploadRegion.h"

#include <algorithm>
#include <atomic>
#include <optional>
#include <string>
#include <utility>

namespace NLS::Render
{
/**
 * @brief Owns mapped 2D mip bytes before handing a decoded texture to the editor thread.
 * @param artifact Decoded texture whose source storage is valid during the call.
 * @param cancelled Optional cancellation flag checked between levels.
 * @return False if the worker should discard the texture before publication.
 */
inline bool PrepareTextureUploadPixels(TextureArtifactData& artifact, const std::atomic_bool* cancelled)
{
    if (artifact.dimension != TextureDimension::Texture2D || artifact.depth != 1u || artifact.arrayLayers != 1u)
        return true;

    for (auto& mip : artifact.mips)
    {
        if (cancelled && cancelled->load(std::memory_order_acquire))
            return false;
        if (mip.pixelView.empty())
            continue;

        std::vector<uint8_t> owned(mip.pixelView.begin(), mip.pixelView.end());
        mip.pixels = std::move(owned);
        mip.pixelView = {};
    }
    artifact.backingBytes.reset();
    artifact.backingStorage.reset();
    return true;
}

/**
 * @brief Prepare all mip levels for the runtime upload queue in their source layout.
 * @param path Diagnostic name for the texture.
 * @param artifact Decoded 2D texture. Owned pixel buffers transfer only after validation.
 * @param capabilities Upload and sampling support on the target device.
 * @return A self-contained request, or an empty result when the texture cannot be queued.
 */
inline std::optional<TextureRuntimeUploadRequest> BuildRuntimeTextureUploadRequest(
    const std::string& path,
    TextureArtifactData& artifact,
    const RHIDeviceCapabilities& capabilities)
{
    const bool singleSurface = artifact.dimension == TextureDimension::Texture2D && artifact.depth == 1u && artifact.arrayLayers == 1u;
    if (!singleSurface || !artifact.width || !artifact.height || artifact.mips.empty() || artifact.mips.size() > 32u)
        return std::nullopt;

    const bool srgb = artifact.colorSpace == TextureArtifactColorSpace::Srgb;
    if (IsTextureFormatCompressed(artifact.format))
    {
        const auto& format = capabilities.GetTextureFormatCapability(artifact.format);
        if (!format.sampled || !format.upload || (srgb && !format.supportsSrgbView))
            return std::nullopt;
    }

    TextureRuntimeUploadRequest upload;
    upload.desc.extent = {artifact.width, artifact.height, 1u};
    upload.desc.dimension = TextureDimension::Texture2D;
    upload.desc.format = artifact.format;
    upload.desc.colorSpace = srgb ? TextureColorSpace::SRGB : TextureColorSpace::Linear;
    upload.desc.mipLevels = static_cast<uint32_t>(artifact.mips.size());
    upload.desc.usage = TextureUsageFlags::Sampled;
    upload.desc.debugName = path;
    upload.debugName = path;

    // UploadContext packs native staging rows. Compressed source rows span a block of texels.
    std::string error;
    for (size_t level = 0; level < artifact.mips.size(); ++level)
    {
        const auto& mip = artifact.mips[level];
        TextureUploadRegionLayout layout;
        if (mip.level != level || !mip.HasPixels() || !mip.rowPitch || !mip.slicePitch)
            return std::nullopt;
        const auto width = (std::max)(artifact.width >> level, 1u);
        const auto height = (std::max)(artifact.height >> level, 1u);
        if (mip.width != width || mip.height != height)
            return std::nullopt;

        const bool valid = ValidateTextureUploadRegion(
            upload.desc, mip.level, 0u, {}, {width, height, 1u}, mip.rowPitch, mip.slicePitch, mip.PixelSize(), layout, error);
        if (!valid)
            return std::nullopt;
    }

    upload.mips.reserve(artifact.mips.size());
    for (auto& mip : artifact.mips)
    {
        auto& dest = upload.mips.emplace_back();
        dest.level = mip.level;
        dest.width = mip.width;
        dest.height = mip.height;
        dest.rowPitch = mip.rowPitch;
        dest.slicePitch = mip.slicePitch;
        if (mip.pixelView.empty())
            dest.pixels = std::move(mip.pixels);
        else
            dest.pixels.assign(mip.pixelView.begin(), mip.pixelView.end());
    }
    return upload;
}
} // namespace NLS::Render
