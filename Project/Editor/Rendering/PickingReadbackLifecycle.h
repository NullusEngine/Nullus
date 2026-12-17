#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <GameObject.h>

#include "Panels/SceneViewPickingPolicy.h"

namespace NLS::Render
{
    class RHITexture;
}

namespace NLS::Editor
{
/// @brief Pixel coordinates in the picking texture.
struct PickingPoint
{
    uint32_t x;
    uint32_t y;
};

/// @brief A single tightly packed readback for a hover or a tolerant scene click.
struct PickingRegion
{
    static constexpr uint32_t Radius = 2u;
    static constexpr uint32_t Diameter = 2u * Radius + 1u;
    using Pixels = std::array<uint8_t, Diameter * Diameter * 3u>;

    std::array<PickingPoint, 9> points{};
    uint32_t count = 0u;
    uint32_t left = 0u;
    uint32_t top = 0u;
    uint32_t width = 0u;
    uint32_t height = 0u;

    /**
     * @brief Keeps the center, axis and diagonal selection order at texture edges.
     * @param point Pointer position in render pixels.
     * @param extent Picking texture width and height.
     * @param kind Clicks also probe nearby pixels.
     * @return Clipped readback rectangle and unique candidate pixels.
     */
    static PickingRegion Around(PickingPoint point, PickingPoint extent, HitProxyPickingRequestKind kind)
    {
        PickingRegion region;
        if (point.x >= extent.x || point.y >= extent.y)
            return region;

        const auto radius = kind == HitProxyPickingRequestKind::Click ? Radius : 0u;
        const auto x = point.x;
        const auto y = point.y;
        const auto left = x - (std::min)(x, radius);
        const auto top = y - (std::min)(y, radius);
        const auto right = x + (std::min)(extent.x - 1u - x, radius);
        const auto bottom = y + (std::min)(extent.y - 1u - y, radius);
        region.left = left;
        region.top = top;
        region.width = right - left + 1u;
        region.height = bottom - top + 1u;
        region.points[region.count++] = point;
        if (radius == 0u)
            return region;

        for (auto column : {left, right})
            if (column != x)
                region.points[region.count++] = {column, y};
        for (auto row : {top, bottom})
            if (row != y)
                region.points[region.count++] = {x, row};
        for (auto row : {top, bottom})
            for (auto column : {left, right})
                if (row != y && column != x)
                    region.points[region.count++] = {column, row};
        return region;
    }

    /**
     * @brief Decodes the RGB identifier for a candidate inside this region.
     * @param pixels Packed rows returned by the render backend.
     * @param point One of the sampled coordinates.
     * @return 24-bit picking ID, with zero reserved for the background.
     */
    [[nodiscard]] uint32_t Decode(const Pixels& pixels, PickingPoint point) const
    {
        const auto offset = ((point.y - top) * width + point.x - left) * 3u;
        return pixels[offset] | (pixels[offset + 1u] << 8u) | (pixels[offset + 2u] << 16u);
    }
};

    template<typename SceneT>
    struct PickingReadbackFrame
    {
        SceneT* scene = nullptr;
        uint16_t width = 0u;
        uint16_t height = 0u;
        uint64_t serial = 0u;
        std::shared_ptr<NLS::Render::RHITexture> readbackTexture;
        uint64_t readbackGeneration = 0u;
        std::vector<NLS::InstanceID> pickRegistry;
        NLS::Editor::HitProxyPickingSignature signature {};

        bool IsValid() const
        {
            return scene != nullptr && width > 0u && height > 0u;
        }
    };

    template<typename SceneT>
    class PickingReadbackLifecycle
    {
    public:
        using Frame = PickingReadbackFrame<SceneT>;

        void QueueSubmittedFrame(Frame frame)
        {
            if (frame.IsValid())
                m_pendingFrame = std::move(frame);
            else
                m_pendingFrame.reset();
        }

        void PromotePendingFrameIfReadbackAvailable(const bool readbackAvailable)
        {
            if (!readbackAvailable || !m_pendingFrame.has_value())
                return;

            m_readableFrame = std::move(m_pendingFrame);
            m_pendingFrame.reset();
        }

        void MarkSubmittedFrameImmediatelyReadable(Frame frame)
        {
            QueueSubmittedFrame(std::move(frame));
            PromotePendingFrameIfReadbackAvailable(true);
        }

        void ResetSubmittedFrame()
        {
            m_pendingFrame.reset();
            m_readableFrame.reset();
            m_pixelReadbackInFlight = false;
        }

        bool CancelPendingFrame(const uint64_t serial)
        {
            if (!m_pendingFrame.has_value() || m_pendingFrame->serial != serial)
                return false;
            m_pendingFrame.reset();
            return true;
        }

        const Frame* GetReadableFrame() const
        {
            return m_readableFrame.has_value() ? &m_readableFrame.value() : nullptr;
        }

        const Frame* GetPendingFrame() const
        {
            return m_pendingFrame.has_value() ? &m_pendingFrame.value() : nullptr;
        }

        bool TryBeginPixelReadback()
        {
            if (m_pixelReadbackInFlight)
                return false;

            m_pixelReadbackInFlight = true;
            return true;
        }

        void EndPixelReadback()
        {
            m_pixelReadbackInFlight = false;
        }

    private:
        std::optional<Frame> m_pendingFrame;
        std::optional<Frame> m_readableFrame;
        bool m_pixelReadbackInFlight = false;
    };
    } // namespace NLS::Editor
