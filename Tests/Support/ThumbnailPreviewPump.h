#pragma once

#include "Assets/AssetThumbnailService.h"

#include <chrono>
#include <optional>
#include <thread>

namespace NLS::Tests
{
/**
 * @brief Pumps deferred request resolution until the renderer can report its first result.
 * @param service Thumbnail service owning the queued request.
 * @param renderer Preview renderer to poll.
 * @param includeHeavyGpuPreviews Whether heavy previews may run.
 * @return The first result past resolution, or no result if resolution did not finish.
 */
template<typename Renderer>
std::optional<NLS::Editor::AssetThumbnailServiceResult> PumpUntilDeferredPreviewResolves(
    NLS::Editor::AssetThumbnailService& service,
    Renderer& renderer,
    const bool includeHeavyGpuPreviews = true)
{
    for (int attempt = 0; attempt < 200; ++attempt)
    {
        auto generated = service.GenerateNextThumbnail(renderer, includeHeavyGpuPreviews);
        if (generated.has_value() && generated->diagnostic != "thumbnail-preview-request-resolution-pending")
        {
            return generated;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return std::nullopt;
}
} // namespace NLS::Tests
