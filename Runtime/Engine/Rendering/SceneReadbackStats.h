#pragma once

#include "Rendering/Context/RenderFramePacket.h"

#include <cstdint>
#include <mutex>

namespace NLS::Engine
{
/**
 * @brief Publishes geometry counts for readbacks that validate a scene preview.
 * @param packet Captured frame with optional readback consumers.
 * @param visibility Visibility and overflow counters from this frame's scene gather.
 * @param submitted Geometry draws excluding full-screen lighting and depth-only repeats.
 */
inline void PublishSceneReadbackStats(
    const Render::RenderFramePacket& packet,
    const Render::DrawCallOptimizationStats& visibility,
    uint64_t submitted)
{
    for (const auto& readback : packet.postSubmitTextureReadbacks)
    {
        if (!readback.state)
            continue;
        std::lock_guard lock(readback.state->mutex);
        if (auto& stats = readback.state->sceneDrawStats)
        {
            *stats = visibility;
            stats->submittedSceneDrawCount = submitted;
        }
    }
}
} // namespace NLS::Engine
