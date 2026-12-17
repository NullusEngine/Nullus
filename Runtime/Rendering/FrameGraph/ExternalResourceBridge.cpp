#include "Rendering/FrameGraph/ExternalResourceBridge.h"

#include <algorithm>
#include <cstdint>

#include "Rendering/Context/DriverAccess.h"
#include "Rendering/FrameGraph/FrameGraphExecutionContext.h"

namespace NLS::Render
{
    namespace
    {
        bool ApplyExternalSceneOutputAttachmentsToPassInput(
            NLS::Render::RenderPassCommandInput& passInput,
            const NLS::Render::ExternalSceneOutputAttachments& attachments)
        {
            bool applied = false;
            if (passInput.usesColorAttachment &&
                attachments.colorView != nullptr &&
                passInput.colorAttachmentViews.empty())
            {
                passInput.colorAttachmentViews = { attachments.colorView };
                applied = true;
            }

            if (passInput.usesDepthStencilAttachment &&
                attachments.depthStencilView != nullptr &&
                passInput.depthStencilAttachmentView == nullptr)
            {
                passInput.depthStencilAttachmentView = attachments.depthStencilView;
                applied = true;
            }

            return applied;
        }

        void AppendUniqueTexture(
            std::vector<std::shared_ptr<NLS::Render::RHITexture>>& textures,
            const std::shared_ptr<NLS::Render::RHITexture>& texture)
        {
            if (texture == nullptr)
                return;

            const auto found = std::find(textures.begin(), textures.end(), texture);
            if (found == textures.end())
                textures.push_back(texture);
        }

        void AppendUniqueExtractionRange(
            std::vector<NLS::Render::TextureVisibilityTransition>& transitions,
            const std::shared_ptr<NLS::Render::RHITexture>& texture,
            const NLS::Render::RHISubresourceRange& range)
        {
            if (texture == nullptr)
                return;

            const auto found = std::find_if(
                transitions.begin(),
                transitions.end(),
                [&texture, &range](const NLS::Render::TextureVisibilityTransition& transition)
                {
                    return transition.texture == texture &&
                        transition.subresourceRange.baseMipLevel == range.baseMipLevel &&
                        transition.subresourceRange.mipLevelCount == range.mipLevelCount &&
                        transition.subresourceRange.baseArrayLayer == range.baseArrayLayer &&
                        transition.subresourceRange.arrayLayerCount == range.arrayLayerCount;
                });
            if (found != transitions.end())
                return;

            transitions.push_back({
                texture,
                range,
                NLS::Render::ResourceState::Unknown,
                NLS::Render::ResourceState::ShaderRead,
                NLS::Render::PipelineStageMask::AllGraphics,
                NLS::Render::PipelineStageMask::FragmentShader | NLS::Render::PipelineStageMask::ComputeShader,
                NLS::Render::AccessMask::ColorAttachmentWrite | NLS::Render::AccessMask::DepthStencilWrite,
                NLS::Render::AccessMask::ShaderRead
            });
        }

        std::shared_ptr<NLS::Render::RHITexture> ResolveExternalSceneOutputColorTexture(
            const NLS::Render::FrameDescriptor& frame)
        {
            auto* outputBuffer = ResolveExternalSceneOutputFramebuffer(frame);
            if (frame.outputColorTexture != nullptr)
                return frame.outputColorTexture;
            if (outputBuffer != nullptr)
                return outputBuffer->GetExplicitTextureHandle();
            if (frame.outputColorView != nullptr)
                return frame.outputColorView->GetTexture();
            return {};
        }

        std::shared_ptr<NLS::Render::RHITexture> ResolveExternalSceneOutputDepthTexture(
            const NLS::Render::FrameDescriptor& frame)
        {
            auto* outputBuffer = ResolveExternalSceneOutputFramebuffer(frame);
            if (frame.outputDepthStencilTexture != nullptr)
                return frame.outputDepthStencilTexture;
            if (outputBuffer != nullptr)
                return outputBuffer->GetExplicitDepthStencilTextureHandle();
            if (frame.outputDepthStencilView != nullptr)
                return frame.outputDepthStencilView->GetTexture();
            return {};
        }

        std::vector<std::shared_ptr<NLS::Render::RHITexture>> CollectExternalSceneOutputTextures(
            const NLS::Render::RenderScenePackage& renderScenePackage)
        {
            std::vector<std::shared_ptr<NLS::Render::RHITexture>> textures;
            const auto isKnownExternalTexture =
                [&renderScenePackage](const std::shared_ptr<NLS::Render::RHITexture>& texture)
            {
                return texture != nullptr &&
                    texture != renderScenePackage.preferredReadbackTexture &&
                    std::find(
                        renderScenePackage.extractedTextures.begin(),
                        renderScenePackage.extractedTextures.end(),
                        texture) != renderScenePackage.extractedTextures.end();
            };

            for (const auto& passInput : renderScenePackage.passCommandInputs)
            {
                for (const auto& colorView : passInput.colorAttachmentViews)
                {
                    if (colorView != nullptr && isKnownExternalTexture(colorView->GetTexture()))
                        AppendUniqueTexture(textures, colorView->GetTexture());
                }

                if (passInput.depthStencilAttachmentView != nullptr &&
                    isKnownExternalTexture(passInput.depthStencilAttachmentView->GetTexture()))
                {
                    AppendUniqueTexture(textures, passInput.depthStencilAttachmentView->GetTexture());
                }
            }

            for (const auto& texture : renderScenePackage.extractedTextures)
            {
                if (texture != renderScenePackage.preferredReadbackTexture)
                    AppendUniqueTexture(textures, texture);
            }

            return textures;
        }

        uint64_t BuildExternalSceneOutputIdentity(const NLS::Render::FrameDescriptor& frame)
        {
            const auto colorTexture = ResolveExternalSceneOutputColorTexture(frame);
            if (colorTexture != nullptr)
                return static_cast<uint64_t>(reinterpret_cast<std::uintptr_t>(colorTexture.get()));
            const auto depthTexture = ResolveExternalSceneOutputDepthTexture(frame);
            if (depthTexture != nullptr)
                return static_cast<uint64_t>(reinterpret_cast<std::uintptr_t>(depthTexture.get()));
            if (frame.outputColorView != nullptr)
                return static_cast<uint64_t>(reinterpret_cast<std::uintptr_t>(frame.outputColorView.get()));
            if (frame.outputDepthStencilView != nullptr)
                return static_cast<uint64_t>(reinterpret_cast<std::uintptr_t>(frame.outputDepthStencilView.get()));
            return 0u;
        }

        void AppendUniqueIdentity(std::vector<uint64_t>& identities, const uint64_t identity)
        {
            if (identity == 0u)
                return;

            if (std::find(identities.begin(), identities.end(), identity) == identities.end())
                identities.push_back(identity);
        }

        std::vector<uint64_t> BuildExternalSceneOutputIdentities(const NLS::Render::FrameDescriptor& frame)
        {
            std::vector<uint64_t> identities;
            const auto colorTexture = ResolveExternalSceneOutputColorTexture(frame);
            if (colorTexture != nullptr)
            {
                AppendUniqueIdentity(
                    identities,
                    static_cast<uint64_t>(reinterpret_cast<std::uintptr_t>(colorTexture.get())));
            }
            else if (frame.outputColorView != nullptr)
            {
                AppendUniqueIdentity(
                    identities,
                    static_cast<uint64_t>(reinterpret_cast<std::uintptr_t>(frame.outputColorView.get())));
            }

            const auto depthTexture = ResolveExternalSceneOutputDepthTexture(frame);
            if (depthTexture != nullptr)
            {
                AppendUniqueIdentity(
                    identities,
                    static_cast<uint64_t>(reinterpret_cast<std::uintptr_t>(depthTexture.get())));
            }
            else if (frame.outputDepthStencilView != nullptr)
            {
                AppendUniqueIdentity(
                    identities,
                    static_cast<uint64_t>(reinterpret_cast<std::uintptr_t>(frame.outputDepthStencilView.get())));
            }

            return identities;
        }
    }

    FrameGraphTexture::Desc MakeSceneColorTargetDesc(uint16_t width, uint16_t height)
    {
        FrameGraphTexture::Desc desc;
        desc.extent.width = width;
        desc.extent.height = height;
        desc.extent.depth = 1u;
        desc.format = NLS::Render::TextureFormat::RGBA8;
        desc.usage = NLS::Render::TextureUsageFlags::ColorAttachment | NLS::Render::TextureUsageFlags::Sampled;
        desc.debugName = "SceneColor";
        return desc;
    }

    FrameGraphTexture::Desc MakeSceneDepthTargetDesc(uint16_t width, uint16_t height)
    {
        FrameGraphTexture::Desc desc;
        desc.extent.width = width;
        desc.extent.height = height;
        desc.extent.depth = 1u;
        desc.format = NLS::Render::TextureFormat::Depth24Stencil8;
        desc.usage = NLS::Render::TextureUsageFlags::DepthStencilAttachment | NLS::Render::TextureUsageFlags::Sampled;
        desc.debugName = "SceneDepth";
        return desc;
    }

    bool FrameTargetsSwapchain(const NLS::Render::FrameDescriptor& frame)
    {
        return ResolveExternalSceneOutputFramebuffer(frame) == nullptr &&
            frame.outputColorTexture == nullptr &&
            frame.outputDepthStencilTexture == nullptr &&
            frame.outputColorView == nullptr &&
            frame.outputDepthStencilView == nullptr;
    }

    NLS::Render::Framebuffer* ResolveExternalSceneOutputFramebuffer(
        const NLS::Render::FrameDescriptor& frame)
    {
        return frame.outputBuffer;
    }

    void SetExternalSceneOutputFramebuffer(
        NLS::Render::FrameDescriptor& frame,
        NLS::Render::Framebuffer* framebuffer)
    {
        frame.outputBuffer = framebuffer;
        frame.outputColorTexture.reset();
        frame.outputDepthStencilTexture.reset();
        frame.outputColorView.reset();
        frame.outputDepthStencilView.reset();

        if (framebuffer == nullptr)
            return;

        const auto resources = framebuffer->CaptureExplicitResourceSnapshot(
            "SceneOutputColorView",
            "SceneOutputDepthView");
        frame.outputColorTexture = resources.colorTexture;
        frame.outputDepthStencilTexture = resources.depthStencilTexture;
        frame.outputColorView = resources.colorView;
        frame.outputDepthStencilView = resources.depthStencilView;
    }

    NLS::Render::FrameDescriptor CaptureExternalSceneOutputSnapshot(
        const NLS::Render::FrameDescriptor& frame)
    {
        // Preserve every per-view option when freezing the frame. Resolve the
        // mutable framebuffer owner into retained attachment handles below.
        auto snapshot = frame;
        snapshot.outputBuffer = nullptr;
        auto* outputBuffer = ResolveExternalSceneOutputFramebuffer(frame);
        if (outputBuffer == nullptr)
        {
            snapshot.outputColorTexture = frame.outputColorTexture;
            snapshot.outputDepthStencilTexture = frame.outputDepthStencilTexture;
            snapshot.outputColorView = frame.outputColorView;
            snapshot.outputDepthStencilView = frame.outputDepthStencilView;
            return snapshot;
        }

        const auto resources = outputBuffer->CaptureExplicitResourceSnapshot(
            "SceneOutputColorView",
            "SceneOutputDepthView");
        snapshot.outputColorTexture = resources.colorTexture;
        snapshot.outputDepthStencilTexture = resources.depthStencilTexture;
        snapshot.outputColorView = resources.colorView;
        snapshot.outputDepthStencilView = resources.depthStencilView;
        return snapshot;
    }

    FrozenFrameDescriptor FreezeFrameDescriptor(
        const NLS::Render::FrameDescriptor& frame)
    {
        FrozenFrameDescriptor frozen;
        frozen.descriptor = CaptureExternalSceneOutputSnapshot(frame);

        if (frame.camera == nullptr)
            return frozen;

        frozen.cameraTransform = std::make_shared<NLS::Maths::Transform>();
        frozen.camera = std::make_shared<NLS::Render::Camera>(
            frozen.cameraTransform.get());

        frozen.cameraTransform->SetWorldPosition(frame.camera->GetPosition());
        frozen.cameraTransform->SetWorldRotation(frame.camera->GetRotation());
        frozen.camera->SetProjectionMode(frame.camera->GetProjectionMode());
        frozen.camera->SetFov(frame.camera->GetFov());
        frozen.camera->SetSize(frame.camera->GetSize());
        frozen.camera->SetNear(frame.camera->GetNear());
        frozen.camera->SetFar(frame.camera->GetFar());
        frozen.camera->SetClearColor(frame.camera->GetClearColor());
        frozen.camera->SetClearColorBuffer(frame.camera->GetClearColorBuffer());
        frozen.camera->SetClearDepthBuffer(frame.camera->GetClearDepthBuffer());
        frozen.camera->SetClearStencilBuffer(frame.camera->GetClearStencilBuffer());
        frozen.camera->SetFrustumGeometryCulling(frame.camera->HasFrustumGeometryCulling());
        frozen.camera->SetFrustumLightCulling(frame.camera->HasFrustumLightCulling());
        // Layer filtering is part of the frame's visibility result, so a frozen
        // camera that dropped it would silently render layers the view excluded.
        frozen.camera->SetVisibleLayerMask(frame.camera->GetVisibleLayerMask());
        frozen.camera->SetTransparencySortMode(frame.camera->GetTransparencySortMode());
        frozen.camera->SetTransparencySortAxis(frame.camera->GetTransparencySortAxis());
        frozen.camera->CacheMatrices(frame.renderWidth, frame.renderHeight);

        // Point at the owned camera so nothing downstream can reach the live one.
        frozen.descriptor.camera = frozen.camera.get();
        return frozen;
    }

    void ImportSceneRenderTargets(
        ::FrameGraph& frameGraph,
        FrameGraphBlackboard& blackboard,
        const NLS::Render::FrameDescriptor& frame,
        const char* colorResourceName,
        const char* depthResourceName)
    {
        auto* outputBuffer = ResolveExternalSceneOutputFramebuffer(frame);
        if (outputBuffer == nullptr &&
            frame.outputColorTexture == nullptr &&
            frame.outputDepthStencilTexture == nullptr)
            return;

        SceneRenderTargetsData targets;
        const auto colorTexture =
            frame.outputColorTexture != nullptr
                ? frame.outputColorTexture
                : (outputBuffer != nullptr ? outputBuffer->GetExplicitTextureHandle() : nullptr);
        const auto depthTexture =
            frame.outputDepthStencilTexture != nullptr
                ? frame.outputDepthStencilTexture
                : (outputBuffer != nullptr ? outputBuffer->GetExplicitDepthStencilTextureHandle() : nullptr);
        const auto colorView =
            frame.outputColorView != nullptr
                ? frame.outputColorView
                : (outputBuffer != nullptr ? outputBuffer->GetOrCreateExplicitColorView("SceneOutputColorView") : nullptr);
        const auto depthView =
            frame.outputDepthStencilView != nullptr
                ? frame.outputDepthStencilView
                : (outputBuffer != nullptr ? outputBuffer->GetOrCreateExplicitDepthStencilView("SceneOutputDepthView") : nullptr);

        if (colorTexture != nullptr)
        {
            targets.color = frameGraph.import<FrameGraphTexture>(
                colorResourceName,
                MakeSceneColorTargetDesc(frame.renderWidth, frame.renderHeight),
                FrameGraphTexture::WrapExternal(
                    colorTexture,
                    colorView));
        }
        if (depthTexture != nullptr)
        {
            targets.depth = frameGraph.import<FrameGraphTexture>(
                depthResourceName,
                MakeSceneDepthTargetDesc(frame.renderWidth, frame.renderHeight),
                FrameGraphTexture::WrapExternal(
                    depthTexture,
                    depthView));
        }

        blackboard.add<SceneRenderTargetsData>(targets);
    }

    ExternalSceneOutputAttachments ResolveExternalSceneOutputAttachments(
        const NLS::Render::FrameDescriptor& frame,
        const char* colorViewName,
        const char* depthViewName)
    {
        auto* outputBuffer = ResolveExternalSceneOutputFramebuffer(frame);
        if (outputBuffer == nullptr &&
            frame.outputColorView == nullptr &&
            frame.outputDepthStencilView == nullptr)
            return {};

        ExternalSceneOutputAttachments attachments;
        attachments.colorView =
            frame.outputColorView != nullptr
                ? frame.outputColorView
                : (outputBuffer != nullptr ? outputBuffer->GetOrCreateExplicitColorView(colorViewName) : nullptr);
        attachments.depthStencilView =
            frame.outputDepthStencilView != nullptr
                ? frame.outputDepthStencilView
                : (outputBuffer != nullptr ? outputBuffer->GetOrCreateExplicitDepthStencilView(depthViewName) : nullptr);
        return attachments;
    }

    SceneRenderTargetsData ResolveImportedSceneRenderTargets(const FrameGraphBlackboard& blackboard)
    {
        if (const auto* targets = blackboard.try_get<SceneRenderTargetsData>())
            return *targets;
        return {};
    }

    bool ApplyExternalSceneOutputAttachments(
        NLS::Render::RenderScenePackage& package,
        const ExternalSceneOutputAttachments& attachments,
        std::initializer_list<NLS::Render::RenderPassCommandKind> passKinds)
    {
        if (package.targetsSwapchain || (attachments.colorView == nullptr && attachments.depthStencilView == nullptr))
            return false;

        auto matchesPassKind = [&passKinds](NLS::Render::RenderPassCommandKind kind)
        {
            for (const auto expectedKind : passKinds)
            {
                if (expectedKind == kind)
                    return true;
            }

            return false;
        };

        bool applied = false;
        for (auto& passInput : package.passCommandInputs)
        {
            if (!matchesPassKind(passInput.kind))
                continue;

            applied = ApplyExternalSceneOutputAttachmentsToPassInput(passInput, attachments) || applied;
        }

        for (auto& workUnit : package.parallelCommandWorkUnits)
        {
            if (!matchesPassKind(workUnit.commandInput.kind))
                continue;

            applied = ApplyExternalSceneOutputAttachmentsToPassInput(workUnit.commandInput, attachments) || applied;
        }

        return applied;
    }

    bool ApplyExternalSceneOutputAttachments(
        std::vector<NLS::Render::RenderPassCommandInput>& passInputs,
        const ExternalSceneOutputAttachments& attachments,
        std::initializer_list<NLS::Render::RenderPassCommandKind> passKinds)
    {
        if (attachments.colorView == nullptr && attachments.depthStencilView == nullptr)
            return false;

        auto matchesPassKind = [&passKinds](NLS::Render::RenderPassCommandKind kind)
        {
            for (const auto expectedKind : passKinds)
            {
                if (expectedKind == kind)
                    return true;
            }

            return false;
        };

        bool applied = false;
        for (auto& passInput : passInputs)
        {
            if (!matchesPassKind(passInput.kind))
                continue;

            applied = ApplyExternalSceneOutputAttachmentsToPassInput(passInput, attachments) || applied;
        }

        return applied;
    }

    bool ApplyExternalSceneOutputAttachments(
        NLS::Render::RenderScenePackage& package,
        const NLS::Render::FrameDescriptor& frame,
        const char* colorViewName,
        const char* depthViewName,
        std::initializer_list<NLS::Render::RenderPassCommandKind> passKinds)
    {
        return ApplyExternalSceneOutputAttachments(
            package,
            ResolveExternalSceneOutputAttachments(frame, colorViewName, depthViewName),
            passKinds);
    }

    bool RegisterExternalSceneOutputExtractions(
        NLS::Render::RenderScenePackage& package,
        const NLS::Render::FrameDescriptor& frame)
    {
        auto* outputBuffer = ResolveExternalSceneOutputFramebuffer(frame);
        if (package.targetsSwapchain ||
            (outputBuffer == nullptr &&
                frame.outputColorTexture == nullptr &&
                frame.outputDepthStencilTexture == nullptr &&
                frame.outputColorView == nullptr &&
                frame.outputDepthStencilView == nullptr))
            return false;

        bool registered = false;
        uint32_t externalOutputTextureCount = 0u;
        const auto appendIfMissing = [&package, &registered](const std::shared_ptr<NLS::Render::RHITexture>& texture)
        {
            if (texture == nullptr)
                return;

            const auto found = std::find(
                package.extractedTextures.begin(),
                package.extractedTextures.end(),
                texture);
            if (found == package.extractedTextures.end())
            {
                package.extractedTextures.push_back(texture);
                registered = true;
            }
        };

        const auto colorTexture = ResolveExternalSceneOutputColorTexture(frame);
        appendIfMissing(colorTexture);
        if (colorTexture != nullptr || frame.outputColorView != nullptr)
            ++externalOutputTextureCount;

        // Depth/stencil attachments contribute to the external output summary, but are not
        // pushed into extractedTextures unless a later consumer explicitly samples/reads them.
        if (ResolveExternalSceneOutputDepthTexture(frame) != nullptr || frame.outputDepthStencilView != nullptr)
        {
            ++externalOutputTextureCount;
        }

        package.externalSceneOutputTextureCount = externalOutputTextureCount;
        package.externalSceneOutputIdentity = externalOutputTextureCount > 0u
            ? BuildExternalSceneOutputIdentity(frame)
            : 0u;
        package.externalSceneOutputIdentities = externalOutputTextureCount > 0u
            ? BuildExternalSceneOutputIdentities(frame)
            : std::vector<uint64_t>{};
        return registered;
    }

    bool RegisterPreferredReadbackTexture(
        NLS::Render::RenderScenePackage& package,
        const std::shared_ptr<NLS::Render::RHITexture>& texture,
        const uint64_t generation)
    {
        if (texture == nullptr)
            return false;

        bool changed =
            package.preferredReadbackTexture != texture ||
            package.preferredReadbackTextureGeneration != generation;
        package.preferredReadbackTexture = texture;
        package.preferredReadbackTextureGeneration = generation;

        const auto found = std::find(
            package.extractedTextures.begin(),
            package.extractedTextures.end(),
            texture);
        if (found == package.extractedTextures.begin())
            return changed;

        if (found != package.extractedTextures.end())
        {
            package.extractedTextures.erase(found);
            package.extractedTextures.insert(package.extractedTextures.begin(), texture);
            return true;
        }

        package.extractedTextures.insert(package.extractedTextures.begin(), texture);
        return true;
    }

    ExternalSceneOutputSummary BuildExternalSceneOutputSummary(
        const NLS::Render::FrameDescriptor& frame)
    {
        ExternalSceneOutputSummary summary;
        summary.targetsSwapchain = FrameTargetsSwapchain(frame);
        summary.textureCount = CountExternalSceneOutputTextures(frame);
        summary.hasExternalOutput = !summary.targetsSwapchain && summary.textureCount > 0u;
        summary.identity = summary.hasExternalOutput ? BuildExternalSceneOutputIdentity(frame) : 0u;
        summary.identities = summary.hasExternalOutput
            ? BuildExternalSceneOutputIdentities(frame)
            : std::vector<uint64_t>{};
        return summary;
    }

    ExternalSceneOutputSummary BuildExternalSceneOutputSummary(
        const NLS::Render::RenderScenePackage& renderScenePackage)
    {
        ExternalSceneOutputSummary summary;
        summary.targetsSwapchain = renderScenePackage.targetsSwapchain;
        summary.textureCount = renderScenePackage.externalSceneOutputTextureCount;
        summary.hasExternalOutput = !summary.targetsSwapchain && summary.textureCount > 0u;
        summary.identity = summary.hasExternalOutput ? renderScenePackage.externalSceneOutputIdentity : 0u;
        summary.identities = summary.hasExternalOutput
            ? renderScenePackage.externalSceneOutputIdentities
            : std::vector<uint64_t>{};
        if (summary.identities.empty() && summary.identity != 0u)
            summary.identities.push_back(summary.identity);
        return summary;
    }

    uint32_t CountExternalSceneOutputTextures(const NLS::Render::FrameDescriptor& frame)
    {
        auto* outputBuffer = ResolveExternalSceneOutputFramebuffer(frame);
        if (outputBuffer == nullptr &&
            frame.outputColorTexture == nullptr &&
            frame.outputDepthStencilTexture == nullptr &&
            frame.outputColorView == nullptr &&
            frame.outputDepthStencilView == nullptr)
            return 0u;

        uint32_t textureCount = 0u;
        if (ResolveExternalSceneOutputColorTexture(frame) != nullptr || frame.outputColorView != nullptr)
            ++textureCount;
        if (ResolveExternalSceneOutputDepthTexture(frame) != nullptr || frame.outputDepthStencilView != nullptr)
            ++textureCount;
        return textureCount;
    }

    uint32_t CountExternalSceneOutputTextures(
        const NLS::Render::RenderScenePackage& renderScenePackage)
    {
        return static_cast<uint32_t>(CollectExternalSceneOutputTextures(renderScenePackage).size());
    }

    uint32_t CountExternalSceneOutputSampledTextures(
        const NLS::Render::RenderScenePackage& renderScenePackage)
    {
        return static_cast<uint32_t>(std::count_if(
            renderScenePackage.extractedTextures.begin(),
            renderScenePackage.extractedTextures.end(),
            [&renderScenePackage](const std::shared_ptr<NLS::Render::RHITexture>& texture)
            {
                return texture != nullptr &&
                    texture != renderScenePackage.preferredReadbackTexture &&
                    NLS::Render::HasTextureUsage(
                        texture->GetDesc().usage,
                        NLS::Render::TextureUsageFlags::Sampled);
            }));
    }

    bool HasExternalSceneOutput(const NLS::Render::RenderScenePackage& renderScenePackage)
    {
        return BuildExternalSceneOutputSummary(renderScenePackage).hasExternalOutput;
    }

    std::shared_ptr<NLS::Render::RHITexture> ResolveFrameReadbackTexture(
        const NLS::Render::RenderScenePackage* renderScenePackage,
        const NLS::Render::RHIFrameContext* frameContext)
    {
        if (renderScenePackage != nullptr)
        {
            if (renderScenePackage->preferredReadbackTexture != nullptr)
                return renderScenePackage->preferredReadbackTexture;

            for (const auto& texture : renderScenePackage->extractedTextures)
            {
                if (texture != nullptr)
                    return texture;
            }
        }

        return ResolveActiveExplicitReadbackTexture(frameContext);
    }

    uint64_t ResolveFrameReadbackTextureGeneration(
        const NLS::Render::RenderScenePackage* renderScenePackage,
        const NLS::Render::RHIFrameContext* frameContext)
    {
        if (renderScenePackage != nullptr &&
            renderScenePackage->preferredReadbackTexture != nullptr)
        {
            return renderScenePackage->preferredReadbackTextureGeneration;
        }

        return frameContext != nullptr
            ? frameContext->explicitReadbackTextureGeneration
            : 0u;
    }

    std::shared_ptr<NLS::Render::RHITexture> ResolveActiveExplicitReadbackTexture(
        const NLS::Render::RHIFrameContext* frameContext)
    {
        if (frameContext == nullptr)
            return nullptr;

        if (frameContext->explicitReadbackTexture != nullptr)
            return frameContext->explicitReadbackTexture;

        if (frameContext->swapchainBackbufferView == nullptr)
            return nullptr;

        return frameContext->swapchainBackbufferView->GetTexture();
    }

    std::optional<NLS::Render::TextureVisibilityTransition> BuildSampledAttachmentEndTransition(
        const std::shared_ptr<NLS::Render::RHITextureView>& view,
        const bool depthStencilAttachment)
    {
        const auto& texture = view != nullptr ? view->GetTexture() : nullptr;
        if (texture == nullptr ||
            !NLS::Render::HasTextureUsage(
                texture->GetDesc().usage,
                NLS::Render::TextureUsageFlags::Sampled))
        {
            return std::nullopt;
        }

        NLS::Render::TextureVisibilityTransition transition;
        transition.texture = texture;
        transition.subresourceRange = view->GetDesc().subresourceRange;
        transition.before = NLS::Render::ResourceState::Unknown;
        if (depthStencilAttachment)
        {
            transition.after =
                NLS::Render::ResourceState::DepthRead |
                NLS::Render::ResourceState::ShaderRead;
            transition.sourceStages = NLS::Render::PipelineStageMask::DepthStencil;
            transition.destinationStages =
                NLS::Render::PipelineStageMask::DepthStencil |
                NLS::Render::PipelineStageMask::FragmentShader;
            transition.sourceAccess =
                NLS::Render::AccessMask::DepthStencilRead |
                NLS::Render::AccessMask::DepthStencilWrite;
            transition.destinationAccess =
                NLS::Render::AccessMask::DepthStencilRead |
                NLS::Render::AccessMask::ShaderRead;
        }
        else
        {
            transition.after = NLS::Render::ResourceState::ShaderRead;
            transition.sourceStages = NLS::Render::PipelineStageMask::RenderTarget;
            transition.destinationStages =
                NLS::Render::PipelineStageMask::FragmentShader |
                NLS::Render::PipelineStageMask::ComputeShader;
            transition.sourceAccess =
                NLS::Render::AccessMask::ColorAttachmentRead |
                NLS::Render::AccessMask::ColorAttachmentWrite;
            transition.destinationAccess = NLS::Render::AccessMask::ShaderRead;
        }
        return transition;
    }

    void TransitionExternalSceneOutputToShaderRead(
        NLS::Render::Driver& driver,
        const NLS::Render::FrameDescriptor& frame)
    {
        auto* outputBuffer = ResolveExternalSceneOutputFramebuffer(frame);
        if (outputBuffer == nullptr && frame.outputColorTexture == nullptr)
            return;

        const auto texture =
            frame.outputColorTexture != nullptr
                ? frame.outputColorTexture
                : outputBuffer->GetExplicitTextureHandle();
        if (texture == nullptr)
            return;

        auto executionContext = NLS::Render::DriverRendererAccess::CreateFrameGraphExecutionContext(driver);
        if (!executionContext.CanTrackExplicitResourceState())
            return;

        NLS::Render::RHISubresourceRange fullRange;
        fullRange.baseMipLevel = 0u;
        fullRange.mipLevelCount = texture->GetDesc().mipLevels;
        fullRange.baseArrayLayer = 0u;
        fullRange.arrayLayerCount = texture->GetDesc().arrayLayers;

        NLS::Render::RHIBarrierDesc barrierDesc;
        barrierDesc.textureBarriers.push_back({
            texture,
            NLS::Render::ResourceState::Unknown,
            NLS::Render::ResourceState::ShaderRead,
            fullRange,
            NLS::Render::PipelineStageMask::AllCommands,
            NLS::Render::PipelineStageMask::AllGraphics | NLS::Render::PipelineStageMask::ComputeShader,
            NLS::Render::AccessMask::MemoryRead | NLS::Render::AccessMask::MemoryWrite,
            NLS::Render::AccessMask::ShaderRead
        });
        executionContext.RecordResourceBarriers(barrierDesc);
    }

    NLS::Render::RenderPassCommandInput BuildExtractionVisibilityPassInput(
        const NLS::Render::RenderScenePackage& renderScenePackage)
    {
        NLS::Render::RenderPassCommandInput passInput;
        passInput.kind = NLS::Render::RenderPassCommandKind::Helper;
        passInput.debugName = "PostPassExtractionVisibility";
        passInput.queueType = NLS::Render::QueueType::Graphics;
        passInput.queueDependencyPolicy = NLS::Render::QueueDependencyPolicy::Previous;
        passInput.requiresDependencyVisibility = !renderScenePackage.extractedTextures.empty();
        passInput.textureVisibilityTransitions.reserve(renderScenePackage.extractedTextures.size());

        const auto appendAttachmentRanges = [&](const NLS::Render::RenderPassCommandInput& commandInput)
        {
            for (const auto& colorView : commandInput.colorAttachmentViews)
            {
                if (colorView != nullptr &&
                    std::find(
                        renderScenePackage.extractedTextures.begin(),
                        renderScenePackage.extractedTextures.end(),
                        colorView->GetTexture()) != renderScenePackage.extractedTextures.end())
                {
                    AppendUniqueExtractionRange(
                        passInput.textureVisibilityTransitions,
                        colorView->GetTexture(),
                        colorView->GetDesc().subresourceRange);
                }
            }

            if (commandInput.depthStencilAttachmentView != nullptr &&
                std::find(
                    renderScenePackage.extractedTextures.begin(),
                    renderScenePackage.extractedTextures.end(),
                    commandInput.depthStencilAttachmentView->GetTexture()) != renderScenePackage.extractedTextures.end())
            {
                AppendUniqueExtractionRange(
                    passInput.textureVisibilityTransitions,
                    commandInput.depthStencilAttachmentView->GetTexture(),
                    commandInput.depthStencilAttachmentView->GetDesc().subresourceRange);
            }
        };

        for (const auto& passCommandInput : renderScenePackage.passCommandInputs)
            appendAttachmentRanges(passCommandInput);
        for (const auto& workUnit : renderScenePackage.parallelCommandWorkUnits)
            appendAttachmentRanges(workUnit.commandInput);

        for (const auto& texture : renderScenePackage.extractedTextures)
        {
            if (texture == nullptr)
                continue;

            const auto alreadyCovered = std::any_of(
                passInput.textureVisibilityTransitions.begin(),
                passInput.textureVisibilityTransitions.end(),
                [&texture](const NLS::Render::TextureVisibilityTransition& transition)
                {
                    return transition.texture == texture;
                });
            if (alreadyCovered)
                continue;

            NLS::Render::RHISubresourceRange fullRange;
            fullRange.baseMipLevel = 0u;
            fullRange.mipLevelCount = texture->GetDesc().mipLevels;
            fullRange.baseArrayLayer = 0u;
            fullRange.arrayLayerCount = texture->GetDesc().arrayLayers;
            AppendUniqueExtractionRange(
                passInput.textureVisibilityTransitions,
                texture,
                fullRange);
        }

        return passInput;
    }
}
