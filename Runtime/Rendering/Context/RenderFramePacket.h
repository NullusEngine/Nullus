#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "Math/Vector4.h"
#include "Rendering/Core/RenderClearValues.h"
#include "Rendering/Data/DrawCallOptimizationStats.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/Settings/EPixelDataFormat.h"
#include "Rendering/Settings/EPixelDataType.h"
#include "RenderDef.h"

namespace NLS::Render
{
    struct FrozenFrameDescriptor;
}

namespace NLS::Render
{
    struct NLS_RENDER_API PostSubmitTextureReadbackState
    {
        mutable std::mutex mutex;
        std::shared_ptr<RHICompletionToken> completion;
        RHIReadbackStatusCode resultCode = RHIReadbackStatusCode::InvalidArgument;
        std::string resultMessage;
        bool carriedIntoRenderScenePackage = false;
        uint64_t renderScenePackageFrameId = 0u;
        bool beginAttempted = false;
        bool beginInProgress = false;
        bool beginSucceeded = false;
        // Engaged by a readback consumer before submission. The render thread
        // fills it under mutex for this request before the copy can begin.
        std::optional<DrawCallOptimizationStats> sceneDrawStats;
    };

    enum class TextureReadbackSource : uint8_t
    {
        Texture,
        FrameSwapchain,
        /**
         * The frame's own offscreen scene color target.
         *
         * A swapchain image is owned by the presentation engine between
         * vkQueuePresentKHR and the next vkAcquireNextImageKHR, so a swapchain
         * readback can only run inside the frame, before Present. Comparing what
         * the frame rendered against what it presented therefore needs both
         * sources resolved in the same frame; FrameSceneColor does that without
         * the caller having to know which frame slot, and therefore which scene
         * color texture, this frame will use.
         */
        FrameSceneColor
    };

    struct NLS_RENDER_API PostSubmitTextureReadbackRequest
    {
        std::shared_ptr<RHITexture> texture;
        uint32_t x = 0u;
        uint32_t y = 0u;
        uint32_t width = 0u;
        uint32_t height = 0u;
        EPixelDataFormat format = EPixelDataFormat::RGBA;
        EPixelDataType type = EPixelDataType::UNSIGNED_BYTE;
        void* destination = nullptr;
        std::shared_ptr<PostSubmitTextureReadbackState> state;
        std::shared_ptr<void> destinationKeepAlive;
        TextureReadbackSource source = TextureReadbackSource::Texture;
        // Graphics commands that resolve the frame output into texture before the frame fence and copy.
        std::shared_ptr<RHICommandBuffer> resolveCommands;
    };

    // Scene contents, visibility and recorded commands belong to render output.
    // A queued frame carries only its immutable view, output and per-frame requests.
    struct NLS_RENDER_API RenderFramePacket
    {
        uint64_t frameId = 0u;
        uint32_t renderWidth = 0u;
        uint32_t renderHeight = 0u;
        bool targetsSwapchain = true;
        // The window whose swapchain this frame renders and presents to. It is captured when the
        // frame is queued: the editor may present a second native window later in the same tick, and
        // a frame still in flight must not be retargeted by that.
        std::shared_ptr<RHISwapchain> targetSwapchain;
        bool hasExternalOutput = false;
        Maths::Vector4 clearColor = DefaultOpaqueClearColor();
        bool clearColorBuffer = true;
        bool clearDepthBuffer = true;
        bool clearStencilBuffer = true;
        bool hasGeometryFrustum = false;
        bool hasLightFrustum = false;
        std::shared_ptr<const FrozenFrameDescriptor> view;
        uint64_t externalOutputIdentity = 0u;
        std::vector<uint64_t> externalOutputIdentities;
        uint32_t externalOutputTextureCount = 0u;
        std::shared_ptr<RHITextureView> externalOutputColorView;
        std::shared_ptr<RHITextureView> externalOutputDepthView;
        std::vector<PostSubmitTextureReadbackRequest> postSubmitTextureReadbacks;
    };
}
