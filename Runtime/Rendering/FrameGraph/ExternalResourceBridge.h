#pragma once

#include <fg/Blackboard.hpp>
#include <fg/FrameGraph.hpp>

#include <initializer_list>
#include <memory>
#include <optional>
#include <vector>

#include "Rendering/Context/RenderScenePackage.h"
#include "Rendering/Data/FrameDescriptor.h"
#include "Rendering/FrameGraph/FrameGraphTexture.h"
#include "Rendering/RHI/Core/RHISwapchain.h"
#include "RenderDef.h"

namespace NLS::Render
{
    struct NLS_RENDER_API SceneRenderTargetsData
    {
        FrameGraphResource color = -1;
        FrameGraphResource depth = -1;
    };

    struct NLS_RENDER_API ExternalSceneOutputAttachments
    {
        std::shared_ptr<NLS::Render::RHITextureView> colorView;
        std::shared_ptr<NLS::Render::RHITextureView> depthStencilView;
    };

    struct NLS_RENDER_API ExternalSceneOutputSummary
    {
        bool targetsSwapchain = true;
        bool hasExternalOutput = false;
        uint64_t identity = 0u;
        std::vector<uint64_t> identities;
        uint32_t textureCount = 0u;
    };

    NLS_RENDER_API FrameGraphTexture::Desc MakeSceneColorTargetDesc(uint16_t width, uint16_t height);
    NLS_RENDER_API FrameGraphTexture::Desc MakeSceneDepthTargetDesc(uint16_t width, uint16_t height);
    NLS_RENDER_API bool FrameTargetsSwapchain(const NLS::Render::FrameDescriptor& frame);
    NLS_RENDER_API NLS::Render::Framebuffer* ResolveExternalSceneOutputFramebuffer(
        const NLS::Render::FrameDescriptor& frame);
    NLS_RENDER_API void SetExternalSceneOutputFramebuffer(
        NLS::Render::FrameDescriptor& frame,
        NLS::Render::Framebuffer* framebuffer);
    NLS_RENDER_API NLS::Render::FrameDescriptor CaptureExternalSceneOutputSnapshot(
        const NLS::Render::FrameDescriptor& frame);

    /**
     * A frame descriptor whose per-frame camera is owned by the snapshot.
     *
     * The live FrameDescriptor holds a raw camera pointer that the game
     * thread rewrites every frame, so it must not be read by work that runs on
     * another thread or after the next BeginFrame. FrozenFrameDescriptor is the
     * supported input for that work.
     */
    struct NLS_RENDER_API FrozenFrameDescriptor
    {
        NLS::Render::FrameDescriptor descriptor{};
        std::shared_ptr<NLS::Maths::Transform> cameraTransform;
        std::shared_ptr<NLS::Render::Camera> camera;
    };

    /**
     * Copies every render-relevant frame input, including an owned camera.
     *
     * The camera copy carries position, rotation, projection settings, clear
     * flags, frustum-culling flags and the visible layer mask, and has its
     * matrices cached for the frozen resolution. Output textures/views keep their
     * shared ownership, so they outlive the source descriptor as well.
     */
    NLS_RENDER_API FrozenFrameDescriptor FreezeFrameDescriptor(
        const NLS::Render::FrameDescriptor& frame);

    NLS_RENDER_API void ImportSceneRenderTargets(
        ::FrameGraph& frameGraph,
        FrameGraphBlackboard& blackboard,
        const NLS::Render::FrameDescriptor& frame,
        const char* colorResourceName,
        const char* depthResourceName);

    NLS_RENDER_API ExternalSceneOutputAttachments ResolveExternalSceneOutputAttachments(
        const NLS::Render::FrameDescriptor& frame,
        const char* colorViewName,
        const char* depthViewName);

    NLS_RENDER_API SceneRenderTargetsData ResolveImportedSceneRenderTargets(
        const FrameGraphBlackboard& blackboard);

    NLS_RENDER_API bool ApplyExternalSceneOutputAttachments(
        NLS::Render::RenderScenePackage& package,
        const ExternalSceneOutputAttachments& attachments,
        std::initializer_list<NLS::Render::RenderPassCommandKind> passKinds);

    NLS_RENDER_API bool ApplyExternalSceneOutputAttachments(
        std::vector<NLS::Render::RenderPassCommandInput>& passInputs,
        const ExternalSceneOutputAttachments& attachments,
        std::initializer_list<NLS::Render::RenderPassCommandKind> passKinds);

    NLS_RENDER_API bool ApplyExternalSceneOutputAttachments(
        NLS::Render::RenderScenePackage& package,
        const NLS::Render::FrameDescriptor& frame,
        const char* colorViewName,
        const char* depthViewName,
        std::initializer_list<NLS::Render::RenderPassCommandKind> passKinds);

    NLS_RENDER_API bool RegisterExternalSceneOutputExtractions(
        NLS::Render::RenderScenePackage& package,
        const NLS::Render::FrameDescriptor& frame);
    NLS_RENDER_API bool RegisterPreferredReadbackTexture(
        NLS::Render::RenderScenePackage& package,
        const std::shared_ptr<NLS::Render::RHITexture>& texture,
        uint64_t generation = 0u);
    NLS_RENDER_API ExternalSceneOutputSummary BuildExternalSceneOutputSummary(
        const NLS::Render::FrameDescriptor& frame);
    NLS_RENDER_API ExternalSceneOutputSummary BuildExternalSceneOutputSummary(
        const NLS::Render::RenderScenePackage& renderScenePackage);
    NLS_RENDER_API uint32_t CountExternalSceneOutputTextures(
        const NLS::Render::FrameDescriptor& frame);
    NLS_RENDER_API uint32_t CountExternalSceneOutputTextures(
        const NLS::Render::RenderScenePackage& renderScenePackage);
    NLS_RENDER_API uint32_t CountExternalSceneOutputSampledTextures(
        const NLS::Render::RenderScenePackage& renderScenePackage);
    NLS_RENDER_API bool HasExternalSceneOutput(
        const NLS::Render::RenderScenePackage& renderScenePackage);

    NLS_RENDER_API std::shared_ptr<NLS::Render::RHITexture> ResolveFrameReadbackTexture(
        const NLS::Render::RenderScenePackage* renderScenePackage,
        const NLS::Render::RHIFrameContext* frameContext);
    NLS_RENDER_API uint64_t ResolveFrameReadbackTextureGeneration(
        const NLS::Render::RenderScenePackage* renderScenePackage,
        const NLS::Render::RHIFrameContext* frameContext);

    NLS_RENDER_API std::shared_ptr<NLS::Render::RHITexture> ResolveActiveExplicitReadbackTexture(
        const NLS::Render::RHIFrameContext* frameContext);
    NLS_RENDER_API std::optional<NLS::Render::TextureVisibilityTransition> BuildSampledAttachmentEndTransition(
        const std::shared_ptr<NLS::Render::RHITextureView>& view,
        bool depthStencilAttachment);
    NLS_RENDER_API void TransitionExternalSceneOutputToShaderRead(
        NLS::Render::Driver& driver,
        const NLS::Render::FrameDescriptor& frame);

    NLS_RENDER_API NLS::Render::RenderPassCommandInput BuildExtractionVisibilityPassInput(
        const NLS::Render::RenderScenePackage& renderScenePackage);
}
