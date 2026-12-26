#include "Rendering/UI/RHIUiOverlayRenderer.h"

#include "Core/ResourceManagement/ShaderManager.h"
#include "Core/ServiceLocator.h"
#include "Profiling/Profiler.h"
#include "Debug/Logger.h"
#include "Rendering/RHI/Core/RHICommand.h"
#include "Rendering/RHI/Core/RHIBinding.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Core/RHIPipeline.h"
#include "Rendering/RHI/Core/RHISubresourceRangeUtils.h"
#include "Rendering/Resources/Shader.h"
#include "UI/Text/UIFontTextShaper.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <optional>
#include <sstream>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace NLS::Render
{
    using NLS::UI::UiDrawCommandSnapshot;
    using NLS::UI::UiDrawCallbackKind;
    using NLS::UI::UiDrawListSnapshot;
    using NLS::UI::UiTextRunSnapshot;
    using NLS::UI::UiDrawVertex;
    using NLS::UI::UiTextureId;
    namespace
    {
        constexpr const char* kOverlayShaderPath = ":Shaders/RHIUiOverlay.hlsl";

        struct OverlayProjectionConstants
        {
            float scale[2] {};
            float translate[2] {};
            float clip[4] {};
            uint32_t clipIndex = 0u;
            uint32_t padding[3] {};
            float effectMode = 0.0f;
            float blurRadius = 0.0f;
            float effectPad[2] {};
            float effectColor[4] {};
            // SDF mask for the innermost RectMask2D layer: rect in framebuffer pixels, per-corner radii and
            // {softness, mode, 0, 0}. Mode 0 means no rect mask.
            float maskRect[4] {};
            float maskRadii[4] {};
            float maskParams[4] {};
        };

        bool IsSnapshotRecordable(const UiDrawDataSnapshot& snapshot)
        {
            return snapshot.hasVisibleDraws &&
                snapshot.displaySize[0] > 0.0f &&
                snapshot.displaySize[1] > 0.0f &&
                snapshot.framebufferScale[0] > 0.0f &&
                snapshot.framebufferScale[1] > 0.0f;
        }

        std::optional<RHIRect2D> BuildScissor(
            const UiDrawDataSnapshot& snapshot,
            const UiDrawCommandSnapshot& command)
        {
            const float clipMinX = (command.clipRect[0] - snapshot.displayPos[0]) * snapshot.framebufferScale[0];
            const float clipMinY = (command.clipRect[1] - snapshot.displayPos[1]) * snapshot.framebufferScale[1];
            const float clipMaxX = (command.clipRect[2] - snapshot.displayPos[0]) * snapshot.framebufferScale[0];
            const float clipMaxY = (command.clipRect[3] - snapshot.displayPos[1]) * snapshot.framebufferScale[1];

            const float framebufferWidth = snapshot.displaySize[0] * snapshot.framebufferScale[0];
            const float framebufferHeight = snapshot.displaySize[1] * snapshot.framebufferScale[1];
            const int32_t minX = static_cast<int32_t>(std::floor(std::clamp(clipMinX, 0.0f, framebufferWidth)));
            const int32_t minY = static_cast<int32_t>(std::floor(std::clamp(clipMinY, 0.0f, framebufferHeight)));
            const int32_t maxX = static_cast<int32_t>(std::ceil(std::clamp(clipMaxX, 0.0f, framebufferWidth)));
            const int32_t maxY = static_cast<int32_t>(std::ceil(std::clamp(clipMaxY, 0.0f, framebufferHeight)));
            if (maxX <= minX || maxY <= minY)
                return std::nullopt;

            RHIRect2D rect;
            rect.x = minX;
            rect.y = minY;
            rect.width = static_cast<uint32_t>(maxX - minX);
            rect.height = static_cast<uint32_t>(maxY - minY);
            return rect;
        }

        std::shared_ptr<RHIDevice> MakeNonOwningDeviceHandle(RHIDevice& device)
        {
            return std::shared_ptr<RHIDevice>(&device, [](RHIDevice*) {});
        }

        OverlayProjectionConstants BuildProjectionConstants(const UiDrawDataSnapshot& snapshot)
        {
            OverlayProjectionConstants constants;
            constants.scale[0] = 2.0f / snapshot.displaySize[0];
            constants.scale[1] = -2.0f / snapshot.displaySize[1];
            constants.translate[0] = -1.0f - snapshot.displayPos[0] * constants.scale[0];
            constants.translate[1] = 1.0f - snapshot.displayPos[1] * constants.scale[1];
            return constants;
        }

        // SDF RectMask2D is the innermost Rect layer of a command's stack. The shader takes one rounded rectangle per
        // draw; nested RectMask2D layers beyond the innermost are a later compositing step.
        void ApplyMaskConstants(
            const UiDrawDataSnapshot& snapshot,
            const uint32_t maskStackIndex,
            OverlayProjectionConstants& constants)
        {
            const auto* layer = NLS::UI::FindInnermostMaskLayer(snapshot, maskStackIndex, NLS::UI::UIMaskKind::Rect);
            if (layer == nullptr)
                return;
            const float scaleX = snapshot.framebufferScale[0];
            const float scaleY = snapshot.framebufferScale[1];
            const float scale = 0.5f * (scaleX + scaleY);
            constants.maskRect[0] = (layer->rect.left - snapshot.displayPos[0]) * scaleX;
            constants.maskRect[1] = (layer->rect.top - snapshot.displayPos[1]) * scaleY;
            constants.maskRect[2] = (layer->rect.right - snapshot.displayPos[0]) * scaleX;
            constants.maskRect[3] = (layer->rect.bottom - snapshot.displayPos[1]) * scaleY;
            constants.maskRadii[0] = layer->cornerRadii.x * scale;
            constants.maskRadii[1] = layer->cornerRadii.y * scale;
            constants.maskRadii[2] = layer->cornerRadii.z * scale;
            constants.maskRadii[3] = layer->cornerRadii.w * scale;
            constants.maskParams[0] = layer->softness * scale;
            constants.maskParams[1] = layer->inverted ? 2.0f : 1.0f;
        }

        Shader* ResolveOverlayShader()
        {
            if (!Core::ServiceLocator::Contains<Core::ShaderManager>())
                return nullptr;

            return Core::ServiceLocator::Get<Core::ShaderManager>().GetResource(
                kOverlayShaderPath,
                true);
        }

        void ResetOverlayPipelineCache(
            std::shared_ptr<RHIBindingLayout>& fontAtlasBindingLayout,
            std::shared_ptr<RHIPipelineLayout>& pipelineLayout,
            std::shared_ptr<RHIShaderModule>& vertexShaderModule,
            std::shared_ptr<RHIShaderModule>& fragmentShaderModule,
            std::shared_ptr<RHIGraphicsPipeline>& graphicsPipeline,
            uint64_t& pipelineDeviceCacheIdentity)
        {
            fontAtlasBindingLayout.reset();
            pipelineLayout.reset();
            vertexShaderModule.reset();
            fragmentShaderModule.reset();
            graphicsPipeline.reset();
            pipelineDeviceCacheIdentity = 0u;
        }
    }

    RHIUiOverlayRenderer::RHIUiOverlayRenderer(RHIUiTextureRegistry* textureRegistry)
        : m_textureRegistry(textureRegistry)
    {
    }

    namespace
{
bool BuildCommandStreamSnapshot(const RHIUiCommandStreamSnapshot& stream, UiDrawDataSnapshot& snapshot)
{
    NLS_PROFILE_NAMED_SCOPE("UIOverlay::BuildCommandStreamSnapshot");
    snapshot.frameId = stream.params.frameId;
    // The page prefix is append-only within one device generation, which is what lets UploadDynamicBuffers send only
    // the tail instead of re-uploading the whole flattened draw list.
    snapshot.fromCommandStream = true;
    snapshot.deviceGeneration = stream.device.GetGeneration();
    snapshot.displaySize[0] = static_cast<float>(stream.params.viewportWidth);
    snapshot.displaySize[1] = static_cast<float>(stream.params.viewportHeight);
    snapshot.framebufferScale[0] = stream.params.dpiScale > 0.0f ? stream.params.dpiScale : 1.0f;
    snapshot.framebufferScale[1] = stream.params.framebufferScaleY > 0.0f ? stream.params.framebufferScaleY : snapshot.framebufferScale[0];
    snapshot.textRuns.reserve(stream.textRuns.size());
    for (const auto& source : stream.textRuns)
    {
        UiTextRunSnapshot run;
        run.text = source.text;
        run.x = source.x;
        run.y = source.y;
        run.width = source.width;
        run.height = source.height;
        run.fontSize = source.fontSize;
        std::copy(source.color.begin(), source.color.end(), std::begin(run.color));
        run.clipIndex = source.clipIndex;
        run.fontAssetId = source.fontAssetId;
        run.sortKey = source.sortKey;
        run.fontPixelSize = source.fontPixelSize;
        run.maskStackIndex = source.maskStackIndex;
        snapshot.textRuns.push_back(std::move(run));
    }
    snapshot.containsDeferredText = !snapshot.textRuns.empty();
    snapshot.maskLayers = stream.maskLayers;
    snapshot.maskStacks = stream.maskStacks;

    UiDrawListSnapshot drawList;
    drawList.commands.reserve(stream.commands.GetCount());
    std::vector<uint32_t> pageVertexBase(stream.device.GetPageCount(), 0u);
    std::vector<uint32_t> pageIndexBase(stream.device.GetPageCount(), 0u);
    for (uint32_t pageIndex = 0u; pageIndex < stream.device.GetPageCount(); ++pageIndex)
    {
        const auto& page = stream.device.GetPage(pageIndex);
        pageVertexBase[pageIndex] = static_cast<uint32_t>(drawList.vertices.size());
        pageIndexBase[pageIndex] = static_cast<uint32_t>(drawList.indices.size());
        static_assert(std::is_trivially_copyable_v<UiDrawVertex> && std::is_trivially_copyable_v<NLS::UI::UIDrawVertex>);
        // UiDrawVertex is an alias of NLS::UI::UIDrawVertex (see the using above), so the memcpy
        // below needs no layout compatibility check beyond the size being the four vectors.
        static_assert(sizeof(UiDrawVertex) == sizeof(float) * 9u);
        static_assert(offsetof(UiDrawVertex, position) == 0u);
        if (!page.vertices.empty())
        {
            const auto first = drawList.vertices.size();
            drawList.vertices.resize(first + page.vertices.size());
            std::memcpy(drawList.vertices.data() + first, page.vertices.data(), page.vertices.size() * sizeof(UiDrawVertex));
        }
        drawList.indices.insert(drawList.indices.end(), page.indices.begin(), page.indices.end());
    }

    for (const auto& command : stream.commands.GetCommands())
    {
        if (command.allocation.vertexCount == 0u || command.allocation.indexCount == 0u)
            continue;
        if (command.allocation.page >= pageVertexBase.size())
            continue;
        const auto vertexOffset = pageVertexBase[command.allocation.page] + command.allocation.firstVertex;
        const auto indexOffset = pageIndexBase[command.allocation.page] + command.allocation.firstIndex;
        if (vertexOffset + command.allocation.vertexCount > drawList.vertices.size() ||
            indexOffset + command.allocation.indexCount > drawList.indices.size())
            continue;

        if (command.textureId == 0u)
        {
            for (uint32_t index = 0u; index < command.allocation.vertexCount; ++index)
            {
                auto& vertex = drawList.vertices[vertexOffset + index];
                vertex.uv[0] = stream.params.adaptOptions.whitePixelUv[0];
                vertex.uv[1] = stream.params.adaptOptions.whitePixelUv[1];
            }
        }

        UiDrawCommandSnapshot output;
        output.elementCount = command.allocation.indexCount;
        output.clipTextureIndex = command.clipTextureIndex;
        output.indexOffset = indexOffset;
        // Page indices already include the allocation offset, so adjacent draws share a vertex base.
        output.vertexOffset = pageVertexBase[command.allocation.page];
        output.clipRect[0] = command.clip.left;
        output.clipRect[1] = command.clip.top;
        output.clipRect[2] = command.clip.right;
        output.clipRect[3] = command.clip.bottom;
        output.textureId = command.textureId == 0u
            ? UiTextureId{ stream.params.adaptOptions.untexturedTextureId, stream.params.adaptOptions.untexturedTextureGeneration }
            : UiTextureId{ command.textureId, command.textureGeneration == 0u ? 1u : command.textureGeneration };
        output.usesFontAtlas = command.textureId == 0u || output.textureId.IsFontAtlas();
        output.effect = command.effect;
        output.maskStackIndex = command.maskStackIndex;
        output.stencilWriteRef = command.stencilWriteRef;
        output.stencilClear = command.stencilClear;
        drawList.commands.push_back(output);
    }

    if (drawList.commands.empty())
        return false;

    snapshot.totalVertexCount = static_cast<uint32_t>(drawList.vertices.size());
    snapshot.totalIndexCount = static_cast<uint32_t>(drawList.indices.size());
    snapshot.drawListCount = 1u;
    snapshot.drawLists.push_back(std::move(drawList));
    snapshot.hasVisibleDraws = true;
    const auto& cached = stream.preparedDrawSignature;
    snapshot.contentSignature = cached ? cached->load(std::memory_order_relaxed) : 0u;
    if (snapshot.contentSignature == 0u)
    {
        snapshot.contentSignature = NLS::UI::ComputeUiDrawDataContentSignature(snapshot);
        if (cached)
            cached->store(snapshot.contentSignature, std::memory_order_relaxed);
    }
    return true;
}
}

bool RHIUiOverlayRenderer::EnsureClipTexture(
    RHIDevice& device,
    RHICommandBuffer& commandBuffer,
    const RHIUiCommandStreamSnapshot& stream,
    std::string& errorMessage)
{
    const auto& entries = stream.clipTexture.GetEntries();
    if (entries.empty())
        return true;

    constexpr uint32_t width = 256u;
    const uint32_t height = static_cast<uint32_t>((entries.size() + width - 1u) / width);
    if (m_clipTexture == nullptr || m_clipTextureEntryCount != entries.size())
    {
        RHITextureDesc desc;
        desc.extent.width = width;
        desc.extent.height = height;
        desc.extent.depth = 1u;
        desc.dimension = TextureDimension::Texture2D;
        desc.format = TextureFormat::RGBA32F;
        desc.colorSpace = TextureColorSpace::Linear;
        desc.usage = TextureUsageFlags::Sampled | TextureUsageFlags::CopyDst;
        desc.memoryUsage = MemoryUsage::GPUOnly;
        desc.debugName = "RHIUiClipTexture";
        m_clipTexture = device.CreateTexture(desc);
        if (m_clipTexture == nullptr)
        {
            errorMessage = "failed to create UI clip texture";
            return false;
        }
        RHITextureViewDesc viewDesc;
        viewDesc.viewType = TextureViewType::Texture2D;
        viewDesc.format = TextureFormat::RGBA32F;
        viewDesc.colorSpace = TextureColorSpace::Linear;
        viewDesc.subresourceRange = { 0u, 1u, 0u, 1u };
        viewDesc.debugName = "RHIUiClipTextureView";
        m_clipTextureView = device.CreateTextureView(m_clipTexture, viewDesc);
        if (m_clipTextureView == nullptr)
        {
            errorMessage = "failed to create UI clip texture view";
            return false;
        }
        m_clipTextureEntryCount = static_cast<uint32_t>(entries.size());

        if (m_clipBindingLayout == nullptr)
        {
            RHIBindingLayoutDesc layoutDesc;
            layoutDesc.debugName = "RHIUiClipTextureBindingLayout";
            layoutDesc.entries.push_back({
                "ClipTexture", BindingType::Texture, 1u, 0u, 1u,
                ShaderStageMask::Fragment, 1u, 0u
            });
            m_clipBindingLayout = device.CreateBindingLayout(layoutDesc);
        }
        if (m_clipBindingLayout != nullptr && m_clipTextureView != nullptr)
        {
            RHIBindingSetDesc setDesc;
            setDesc.layout = m_clipBindingLayout;
            setDesc.debugName = "RHIUiClipTextureBindingSet";
            RHIBindingSetEntry entry;
            entry.binding = 0u;
            entry.type = BindingType::Texture;
            entry.textureView = m_clipTextureView;
            entry.textureState = ResourceState::ShaderRead;
            setDesc.entries.push_back(std::move(entry));
            m_clipBindingSet = device.CreateBindingSet(setDesc);
        }

        std::vector<float> pixels(static_cast<size_t>(width) * height * 4u, 0.0f);
        for (size_t index = 0u; index < entries.size(); ++index)
        {
            for (uint32_t component = 0u; component < 4u; ++component)
                pixels[index * 4u + component] = entries[index][component];
        }
        RHIBufferDesc stagingDesc;
        stagingDesc.size = static_cast<uint32_t>(pixels.size() * sizeof(float));
        stagingDesc.usage = BufferUsageFlags::CopySrc;
        stagingDesc.memoryUsage = MemoryUsage::CPUToGPU;
        stagingDesc.debugName = "RHIUiClipTextureStaging";
        RHIBufferUploadDesc uploadDesc;
        uploadDesc.data = pixels.data();
        uploadDesc.dataSize = stagingDesc.size;
        auto staging = device.CreateBuffer(stagingDesc, uploadDesc);
        if (staging == nullptr)
        {
            errorMessage = "failed to create UI clip texture staging buffer";
            return false;
        }

        RHIBarrierDesc barrier;
        barrier.textureBarriers.push_back({ m_clipTexture, m_clipTexture->GetState(),
            ResourceState::CopyDst, { 0u, 1u, 0u, 1u }, PipelineStageMask::AllCommands,
            PipelineStageMask::Copy, AccessMask::MemoryRead | AccessMask::MemoryWrite,
            AccessMask::CopyWrite });
        commandBuffer.Barrier(barrier);

        RHIBufferToTextureCopyDesc copy;
        copy.source = staging;
        copy.destination = m_clipTexture;
        copy.extent = { width, height, 1u };
        copy.rowPitch = width * 4u * static_cast<uint32_t>(sizeof(float));
        copy.slicePitch = copy.rowPitch * height;
        commandBuffer.CopyBufferToTexture(copy);

        RHIBarrierDesc readBarrier;
        readBarrier.textureBarriers.push_back({ m_clipTexture, ResourceState::CopyDst,
            ResourceState::GenericRead, { 0u, 1u, 0u, 1u }, PipelineStageMask::Copy,
            PipelineStageMask::FragmentShader, AccessMask::CopyWrite, AccessMask::ShaderRead });
        commandBuffer.Barrier(readBarrier);
    }
    return true;
}

void RHIUiOverlayRenderer::StageCommandStream(const std::shared_ptr<const RHIUiCommandStreamSnapshot>& stream,
                                              const size_t frameResourceSlot)
{
    auto snapshot = std::make_shared<UiDrawDataSnapshot>();
    if (!stream || !BuildCommandStreamSnapshot(*stream, *snapshot))
        snapshot.reset();

    std::lock_guard lock(m_mutex);
    auto& slot = m_dynamicBuffersByFrameSlot[frameResourceSlot];
    slot.stagedStream = stream;
    slot.stagedDrawData = std::move(snapshot);
}
RHIUiOverlayRecordingResult RHIUiOverlayRenderer::PrepareCommandStreamResources(
    RHIDevice& device,
    RHICommandBuffer& commandBuffer,
    const RHIUiCommandStreamSnapshot& stream,
    const size_t frameResourceSlot,
    const RHIRenderTargetLayoutDesc& renderTargetLayout)
{
    std::shared_ptr<UiDrawDataSnapshot> snapshot;
    {
        std::lock_guard lock(m_mutex);
        auto& slot = m_dynamicBuffersByFrameSlot[frameResourceSlot];
        if (slot.stagedStream.get() == &stream && slot.stagedDrawData && slot.stagedDrawData->frameId == stream.params.frameId)
            snapshot = std::move(slot.stagedDrawData);
        slot.stagedStream.reset();
        slot.stagedDrawData.reset();
        slot.preparedStream = nullptr;
        slot.preparedStreamDrawData.reset();
    }
    if (!snapshot)
    {
        snapshot = std::make_shared<UiDrawDataSnapshot>();
        if (!BuildCommandStreamSnapshot(stream, *snapshot))
            return {false, false, {}, "UI command stream has no drawable commands"};
    }
    std::string clipError;
    if (!EnsureClipTexture(device, commandBuffer, stream, clipError))
        return {false, false, {}, clipError};
    m_lastEffect = {};
    for (const auto& command : stream.commands.GetCommands())
    {
        if (command.effect.type == NLS::UI::UIRenderEffectType::None)
            continue;
        m_lastEffect = command.effect;
        if (m_lastEffect.radius <= 0.0f)
            m_lastEffect.radius = 8.0f;
        break;
    }
    auto result = PrepareFrameResources(device, commandBuffer, *snapshot, frameResourceSlot, renderTargetLayout);
    if (result.success)
    {
        std::lock_guard lock(m_mutex);
        auto& slot = m_dynamicBuffersByFrameSlot.at(frameResourceSlot);
        slot.preparedStream = &stream;
        slot.preparedStreamDrawData = std::move(snapshot);
    }
    return result;
}

RHIUiOverlayRecordingResult RHIUiOverlayRenderer::RecordCommandStream(
    RHICommandBuffer& commandBuffer,
    const RHIUiCommandStreamSnapshot& stream,
    const size_t frameResourceSlot,
    const RHIUiCommandFilter filter)
{
    std::lock_guard lock(m_mutex);
    const auto slot = m_dynamicBuffersByFrameSlot.find(frameResourceSlot);
    if (slot == m_dynamicBuffersByFrameSlot.end() || slot->second.preparedStream != &stream || !slot->second.preparedStreamDrawData || slot->second.preparedStreamDrawData->frameId != stream.params.frameId)
        return {false, false, {}, "UI command stream was not prepared for this frame slot"};

    return RecordInternal(commandBuffer, *slot->second.preparedStreamDrawData, frameResourceSlot, true, filter);
}

RHIUiOverlayRecordingResult RHIUiOverlayRenderer::RenderCommandStream(
    RHIDevice& device,
    RHICommandBuffer& commandBuffer,
    const NLS::UI::UIRenderCommandList& commands,
    const NLS::UI::UIRenderDevice& uiDevice,
    const std::vector<NLS::UI::UIDrawTextRun>& textRuns,
    const RHIUiCommandFrameParams& params,
    const size_t frameResourceSlot,
    const RHIRenderTargetLayoutDesc& renderTargetLayout)
{
    RHIUiCommandStreamSnapshot stream;
    stream.commands = commands;
    stream.device = uiDevice;
    stream.textRuns = textRuns;
    stream.params = params;
    auto prepared = PrepareCommandStreamResources(device, commandBuffer, stream, frameResourceSlot, renderTargetLayout);
    if (!prepared.success)
        return prepared;
    return RecordCommandStream(commandBuffer, stream, frameResourceSlot);
}

    RHIUiOverlayRecordingResult RHIUiOverlayRenderer::PrepareFrameResources(
        RHIDevice& device,
        RHICommandBuffer& commandBuffer,
        const UiDrawDataSnapshot& snapshot,
        const size_t frameResourceSlot,
        const RHIRenderTargetLayoutDesc& renderTargetLayout)
    {
        NLS_PROFILE_NAMED_SCOPE("UIOverlay::PrepareFrameResources");
        std::unique_lock<std::mutex> lock;
        {
            NLS_PROFILE_NAMED_SCOPE("UIOverlay::PrepareLockWait");
            lock = std::unique_lock<std::mutex>(m_mutex);
        }
        RHIUiOverlayRecordingResult result;
        if (!IsSnapshotRecordable(snapshot))
        {
            result.success = true;
            result.message = "UI snapshot has no recordable visible draws";
            return result;
        }

        const auto telemetryBefore = m_dynamicBufferTelemetry;
        // The snapshot's totals describe the captured draw data. Hosts may append
        // geometry afterwards (the editor merges the retained in-game UI into the
        // overlay), so sizing the dynamic buffers from the declared totals
        // alone under-allocates and the upload writes past the end.
        size_t drawListVertexCount = 0u;
        size_t drawListIndexCount = 0u;
        for (const auto& drawList : snapshot.drawLists)
        {
            drawListVertexCount += drawList.vertices.size();
            drawListIndexCount += drawList.indices.size();
        }
        const size_t vertexBytes =
            (std::max)(drawListVertexCount, static_cast<size_t>(snapshot.totalVertexCount)) *
            sizeof(UiDrawVertex);
        const size_t indexBytes =
            (std::max)(drawListIndexCount, static_cast<size_t>(snapshot.totalIndexCount)) *
            sizeof(uint32_t);
        const uint64_t contentSignature = ResolveUiDrawDataContentSignature(snapshot);

        {
            NLS_PROFILE_NAMED_SCOPE("UIOverlay::EnsureGraphicsPipeline");
            if (!EnsureGraphicsPipeline(device, renderTargetLayout, result.message))
            {
                result.success = false;
                return result;
            }
        }
        {
            NLS_PROFILE_NAMED_SCOPE("UIOverlay::EnsureStencilPipelines");
            if (!EnsureStencilPipelines(device, snapshot, result.message))
            {
                result.success = false;
                return result;
            }
        }
        {
            NLS_PROFILE_NAMED_SCOPE("UIOverlay::EnsureFontAtlas");
            // Page textures are created and refreshed from the shared atlas here,
            // on this frame's command buffer, so glyphs rasterized on the game
            // thread before this frame are sampled by the same frame's draw.
            if (!m_fontAtlas.EnsureUploaded(
                    device,
                    commandBuffer,
                    m_fontAtlasBindingLayout,
                    snapshot.frameId,
                    result.message))
            {
                result.success = false;
                return result;
            }
        }
        {
            NLS_PROFILE_NAMED_SCOPE("UIOverlay::EnsureTextureBindingSets");
            if (!EnsureRegisteredTextureBindingSets(device, snapshot, result.message))
            {
                result.success = false;
                return result;
            }
        }
        {
            NLS_PROFILE_NAMED_SCOPE("UIOverlay::EnsureDynamicBuffers");
            if (!EnsureDynamicBuffers(
                    frameResourceSlot,
                    device,
                    vertexBytes,
                    indexBytes,
                    result.message))
            {
                result.success = false;
                return result;
            }
        }
        auto& buffers = m_dynamicBuffersByFrameSlot[frameResourceSlot];
        const bool canReuseUploadedContent =
            buffers.hasPreparedSnapshot &&
            !buffers.gpuBuffersRecreated &&
            buffers.preparedDeviceGeneration == snapshot.deviceGeneration &&
            buffers.preparedContentSignature == contentSignature &&
            buffers.preparedVertexCount == snapshot.totalVertexCount &&
            buffers.preparedIndexCount == snapshot.totalIndexCount;
        if (canReuseUploadedContent)
        {
            ++m_dynamicBufferTelemetry.contentCacheHitCount;
        }
        else
        {
            ++m_dynamicBufferTelemetry.contentCacheMissCount;
        }
        {
            NLS_PROFILE_NAMED_SCOPE("UIOverlay::UploadDynamicBuffers");
            const auto copyStart = std::chrono::steady_clock::now();
            uint64_t uploadedVertexBytes = 0u;
            uint64_t uploadedIndexBytes = 0u;
            if (!canReuseUploadedContent &&
                !UploadDynamicBuffers(frameResourceSlot, snapshot, result.message,
                    uploadedVertexBytes, uploadedIndexBytes))
            {
                result.success = false;
                return result;
            }
            if (!canReuseUploadedContent)
            {
                m_dynamicBufferTelemetry.uploadedVertexBytes += uploadedVertexBytes;
                m_dynamicBufferTelemetry.uploadedIndexBytes += uploadedIndexBytes;
                m_dynamicBufferTelemetry.totalCpuCopyTimeNanoseconds += static_cast<uint64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(
                        std::chrono::steady_clock::now() - copyStart).count());
            }
        }

        buffers.preparedFrameId = snapshot.frameId;
        buffers.preparedDeviceGeneration = snapshot.deviceGeneration;
        buffers.preparedVertexCount = snapshot.totalVertexCount;
        buffers.preparedIndexCount = snapshot.totalIndexCount;
        buffers.preparedSnapshotAddress = &snapshot;
        buffers.hasPreparedSnapshot = true;
        buffers.preparedGraphicsPipeline = m_graphicsPipeline;
        buffers.preparedFontAtlasTextureViews = m_fontAtlas.PageTextureViews();
        buffers.preparedFontAtlasUploadedTextureViews = m_fontAtlas.UploadedPageTextureViews();
        {
            NLS_PROFILE_NAMED_SCOPE("UIOverlay::PrepareDrawCommands");
            if (!PrepareDrawCommands(
                    snapshot,
                    frameResourceSlot,
                    contentSignature,
                    result.message))
            {
                result.success = false;
                return result;
            }
        }
        buffers.preparedContentSignature = contentSignature;
        result.dynamicBufferTelemetry.allocationCount =
            m_dynamicBufferTelemetry.allocationCount - telemetryBefore.allocationCount;
        result.dynamicBufferTelemetry.reallocationCount =
            m_dynamicBufferTelemetry.reallocationCount - telemetryBefore.reallocationCount;
        result.dynamicBufferTelemetry.contentCacheHitCount =
            m_dynamicBufferTelemetry.contentCacheHitCount - telemetryBefore.contentCacheHitCount;
        result.dynamicBufferTelemetry.contentCacheMissCount =
            m_dynamicBufferTelemetry.contentCacheMissCount - telemetryBefore.contentCacheMissCount;
        result.dynamicBufferTelemetry.uploadedVertexBytes =
            m_dynamicBufferTelemetry.uploadedVertexBytes - telemetryBefore.uploadedVertexBytes;
        result.dynamicBufferTelemetry.uploadedIndexBytes =
            m_dynamicBufferTelemetry.uploadedIndexBytes - telemetryBefore.uploadedIndexBytes;
        result.dynamicBufferTelemetry.totalCpuCopyTimeNanoseconds =
            m_dynamicBufferTelemetry.totalCpuCopyTimeNanoseconds - telemetryBefore.totalCpuCopyTimeNanoseconds;

        if (!canReuseUploadedContent)
        {
            NLS_PROFILE_NAMED_SCOPE("UIOverlay::UploadVisibilityBarrier");
            RecordDynamicBufferUploadVisibilityBarrier(frameResourceSlot, commandBuffer);
        }
        result.success = true;
        result.message = canReuseUploadedContent
            ? "reused prepared UI overlay content"
            : "prepared UI overlay dynamic buffers";
        return result;
    }

    std::shared_ptr<RHITextureView> RHIUiOverlayRenderer::EnsureOffscreenColorTarget(
        RHIDevice& device,
        const uint32_t width,
        const uint32_t height,
        const TextureFormat format,
        const TextureColorSpace colorSpace)
    {
        std::lock_guard lock(m_mutex);
        if (m_offscreenColorView != nullptr &&
            m_offscreenWidth == width &&
            m_offscreenHeight == height &&
            m_offscreenFormat == format &&
            m_offscreenColorSpace == colorSpace)
        {
            return m_offscreenColorView;
        }

        m_offscreenColorView.reset();
        m_offscreenColorTexture.reset();
        m_offscreenEffectLayerView.reset();
        m_offscreenEffectLayerTexture.reset();
        m_effectLayerView.reset();
        m_effectLayerBindingSet.reset();
        RHITextureDesc desc;
        desc.extent = { width, height, 1u };
        desc.format = format;
        desc.colorSpace = colorSpace;
        desc.usage = TextureUsageFlags::ColorAttachment |
            TextureUsageFlags::Sampled |
            TextureUsageFlags::CopySrc |
            TextureUsageFlags::CopyDst;
        desc.memoryUsage = MemoryUsage::GPUOnly;
        desc.debugName = "UiOverlayOffscreenColor";
        auto texture = device.CreateTexture(desc);
        if (texture == nullptr)
        {
            m_offscreenWidth = 0u;
            m_offscreenHeight = 0u;
            return nullptr;
        }

        RHITextureViewDesc viewDesc;
        viewDesc.format = format;
        viewDesc.colorSpace = colorSpace;
        viewDesc.subresourceRange = GetFullTextureSubresourceRange(desc);
        viewDesc.debugName = "UiOverlayOffscreenColorView";
        auto view = device.CreateTextureView(texture, viewDesc);
        if (view == nullptr)
        {
            m_offscreenWidth = 0u;
            m_offscreenHeight = 0u;
            return nullptr;
        }

        m_offscreenColorTexture = std::move(texture);
        m_offscreenColorView = std::move(view);
        m_offscreenWidth = width;
        m_offscreenHeight = height;
        m_offscreenFormat = format;
        m_offscreenColorSpace = colorSpace;
        return m_offscreenColorView;
    }

    void RHIUiOverlayRenderer::ReleaseOffscreenColorTarget()
    {
        std::lock_guard lock(m_mutex);
        m_offscreenColorView.reset();
        m_offscreenColorTexture.reset();
        m_offscreenWidth = 0u;
        m_offscreenHeight = 0u;
    }

    std::shared_ptr<RHITextureView> RHIUiOverlayRenderer::GetOffscreenColorView() const
    {
        std::lock_guard lock(m_mutex);
        return m_offscreenColorView;
    }

    std::shared_ptr<RHITextureView> RHIUiOverlayRenderer::EnsureOffscreenEffectLayerTarget(
        RHIDevice& device,
        const uint32_t width,
        const uint32_t height,
        const TextureFormat format,
        const TextureColorSpace colorSpace)
    {
        std::lock_guard lock(m_mutex);
        if (m_offscreenEffectLayerView != nullptr &&
            m_offscreenEffectLayerWidth == width &&
            m_offscreenEffectLayerHeight == height &&
            m_offscreenEffectLayerFormat == format &&
            m_offscreenEffectLayerColorSpace == colorSpace)
        {
            return m_offscreenEffectLayerView;
        }

        RHITextureDesc desc;
        desc.extent = { width, height, 1u };
        desc.format = format;
        desc.colorSpace = colorSpace;
        desc.usage = TextureUsageFlags::ColorAttachment | TextureUsageFlags::Sampled;
        desc.memoryUsage = MemoryUsage::GPUOnly;
        desc.debugName = "UiOverlayEffectLayer";
        auto texture = device.CreateTexture(desc);
        if (texture == nullptr)
            return nullptr;
        RHITextureViewDesc viewDesc;
        viewDesc.format = format;
        viewDesc.colorSpace = colorSpace;
        viewDesc.subresourceRange = GetFullTextureSubresourceRange(desc);
        viewDesc.debugName = "UiOverlayEffectLayerView";
        auto view = device.CreateTextureView(texture, viewDesc);
        if (view == nullptr)
            return nullptr;

        m_offscreenEffectLayerTexture = std::move(texture);
        m_offscreenEffectLayerView = std::move(view);
        m_effectLayerView.reset();
        m_effectLayerBindingSet.reset();
        m_offscreenEffectLayerWidth = width;
        m_offscreenEffectLayerHeight = height;
        m_offscreenEffectLayerFormat = format;
        m_offscreenEffectLayerColorSpace = colorSpace;
        return m_offscreenEffectLayerView;
    }

    std::shared_ptr<RHITextureView> RHIUiOverlayRenderer::GetOffscreenEffectLayerView() const
    {
        std::lock_guard lock(m_mutex);
        return m_offscreenEffectLayerView;
    }

    RHIUiOverlayRecordingResult RHIUiOverlayRenderer::RecordOffscreenEffect(
        RHIDevice& device,
        RHICommandBuffer& commandBuffer,
        const std::shared_ptr<RHITextureView>& sourceView,
        const std::shared_ptr<RHITextureView>& effectLayerView,
        const size_t frameResourceSlot,
        const RHIRenderTargetLayoutDesc& renderTargetLayout,
        const NLS::UI::UIRenderEffect& effect,
        const uint32_t width,
        const uint32_t height)
    {
        RHIUiOverlayRecordingResult result;
        std::lock_guard lock(m_mutex);
        if (sourceView == nullptr || sourceView->GetTexture() == nullptr)
        {
            result.message = "UI effect pass has no offscreen source texture";
            return result;
        }

        std::string errorMessage;
        if (!EnsureGraphicsPipeline(device, renderTargetLayout, errorMessage))
        {
            result.message = errorMessage;
            return result;
        }
        if (m_graphicsPipeline == nullptr)
        {
            result.message = "UI graphics pipeline is not available for the effect pass";
            return result;
        }

        if (m_effectVertexBuffer == nullptr || m_effectIndexBuffer == nullptr)
        {
            constexpr UiDrawVertex vertices[4] = {
                { { 0.0f, 0.0f }, { 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f, 1.0f }, 0.0f },
                { { 1.0f, 0.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f, 1.0f, 1.0f }, 0.0f },
                { { 1.0f, 1.0f }, { 1.0f, 1.0f }, { 1.0f, 1.0f, 1.0f, 1.0f }, 0.0f },
                { { 0.0f, 1.0f }, { 0.0f, 1.0f }, { 1.0f, 1.0f, 1.0f, 1.0f }, 0.0f }
            };
            constexpr uint32_t indices[6] = { 0u, 1u, 2u, 0u, 2u, 3u };
            RHIBufferDesc vertexDesc;
            vertexDesc.size = sizeof(vertices);
            vertexDesc.usage = BufferUsageFlags::Vertex;
            vertexDesc.memoryUsage = MemoryUsage::GPUOnly;
            vertexDesc.debugName = "UIEffectVertexBuffer";
            RHIBufferUploadDesc vertexUpload;
            vertexUpload.data = vertices;
            vertexUpload.dataSize = sizeof(vertices);
            m_effectVertexBuffer = device.CreateBuffer(vertexDesc, vertexUpload);

            RHIBufferDesc indexDesc;
            indexDesc.size = sizeof(indices);
            indexDesc.usage = BufferUsageFlags::Index;
            indexDesc.memoryUsage = MemoryUsage::GPUOnly;
            indexDesc.debugName = "UIEffectIndexBuffer";
            RHIBufferUploadDesc indexUpload;
            indexUpload.data = indices;
            indexUpload.dataSize = sizeof(indices);
            m_effectIndexBuffer = device.CreateBuffer(indexDesc, indexUpload);
            if (m_effectVertexBuffer == nullptr || m_effectIndexBuffer == nullptr)
            {
                result.message = "UI effect pass failed to create fullscreen geometry";
                return result;
            }
            (void)frameResourceSlot;
        }

        if (m_effectSourceView != sourceView || m_effectSourceBindingSet == nullptr)
        {
            if (m_fontAtlasBindingLayout == nullptr || m_fontAtlas.Sampler() == nullptr)
            {
                result.message = "UI effect pass has no texture binding layout";
                return result;
            }
            RHIBindingSetDesc bindingSetDesc;
            bindingSetDesc.layout = m_fontAtlasBindingLayout;
            bindingSetDesc.debugName = "UIEffectSourceBindingSet";
            bindingSetDesc.entries.push_back({
                0u, BindingType::Texture, nullptr, 0u, 0u, 0u, sourceView, nullptr
            });
            bindingSetDesc.entries.push_back({
                1u, BindingType::Sampler, nullptr, 0u, 0u, 0u, nullptr, m_fontAtlas.Sampler()
            });
            m_effectSourceBindingSet = device.CreateBindingSet(bindingSetDesc);
            if (m_effectSourceBindingSet == nullptr)
            {
                result.message = "UI effect pass failed to create the source binding set";
                return result;
            }
            m_effectSourceView = sourceView;
        }

        if (effectLayerView != nullptr)
        {
            if (m_effectLayerView != effectLayerView || m_effectLayerBindingSet == nullptr)
            {
                RHIBindingSetDesc layerDesc;
                layerDesc.layout = m_fontAtlasBindingLayout;
                layerDesc.debugName = "UIEffectLayerBindingSet";
                layerDesc.entries.push_back({
                    0u, BindingType::Texture, nullptr, 0u, 0u, 0u, effectLayerView, nullptr
                });
                layerDesc.entries.push_back({
                    1u, BindingType::Sampler, nullptr, 0u, 0u, 0u, nullptr, m_fontAtlas.Sampler()
                });
                m_effectLayerBindingSet = device.CreateBindingSet(layerDesc);
                m_effectLayerView = effectLayerView;
            }
        }

        commandBuffer.BindGraphicsPipeline(m_graphicsPipeline);
        commandBuffer.BindBindingSet(0u, m_effectSourceBindingSet);
        if (m_clipBindingSet != nullptr)
            commandBuffer.BindBindingSet(1u, m_clipBindingSet);
        commandBuffer.BindVertexBuffer(0u, { m_effectVertexBuffer, 0u, static_cast<uint32_t>(sizeof(UiDrawVertex)) });
        commandBuffer.BindIndexBuffer({ m_effectIndexBuffer, 0u, IndexType::UInt32 });
        commandBuffer.SetViewport({ 0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f });
        commandBuffer.SetScissor({ 0, 0, width, height });

        OverlayProjectionConstants constants;
        constants.scale[0] = 2.0f;
        constants.scale[1] = -2.0f;
        constants.translate[0] = -1.0f;
        constants.translate[1] = 1.0f;
        constants.clip[0] = 0.0f;
        constants.clip[1] = 0.0f;
        constants.clip[2] = static_cast<float>(width);
        constants.clip[3] = static_cast<float>(height);
        constants.clipIndex = 0u;
        switch (effect.type)
        {
        case NLS::UI::UIRenderEffectType::DropShadow:
            constants.effectMode = 2.0f;
            break;
        case NLS::UI::UIRenderEffectType::Backdrop:
            constants.effectMode = 3.0f;
            break;
        case NLS::UI::UIRenderEffectType::Blur:
        case NLS::UI::UIRenderEffectType::None:
        default:
            constants.effectMode = 1.0f;
            break;
        }
        constants.blurRadius = effect.radius > 0.0f ? effect.radius : 8.0f;
        constants.effectPad[0] = effect.offsetX;
        constants.effectPad[1] = effect.offsetY;
        // 1) Base overlay (without effect elements) reaches the backbuffer.
        constants.effectMode = 0.0f;
        constants.effectColor[0] = 0.0f;
        constants.effectColor[1] = 0.0f;
        constants.effectColor[2] = 0.0f;
        constants.effectColor[3] = 0.0f;
        commandBuffer.PushConstants(ShaderStageMask::Vertex | ShaderStageMask::Fragment,
            0u, static_cast<uint32_t>(sizeof(constants)), &constants);
        auto drawResult = commandBuffer.DrawIndexedChecked(6u, 1u, 0u, 0, 0u);

        if (drawResult.Succeeded() && effect.type != NLS::UI::UIRenderEffectType::None &&
            m_effectLayerBindingSet != nullptr)
        {
            commandBuffer.BindBindingSet(0u, m_effectLayerBindingSet);
            constants.effectColor[0] = effect.color[0];
            constants.effectColor[1] = effect.color[1];
            constants.effectColor[2] = effect.color[2];
            constants.effectColor[3] = effect.color[3];
            if (effect.type == NLS::UI::UIRenderEffectType::DropShadow)
            {
                constants.effectMode = 2.0f;
                commandBuffer.PushConstants(ShaderStageMask::Vertex | ShaderStageMask::Fragment,
                    0u, static_cast<uint32_t>(sizeof(constants)), &constants);
                drawResult = commandBuffer.DrawIndexedChecked(6u, 1u, 0u, 0, 0u);
                if (drawResult.Succeeded())
                {
                    constants.effectMode = 0.0f;
                    commandBuffer.PushConstants(ShaderStageMask::Vertex | ShaderStageMask::Fragment,
                        0u, static_cast<uint32_t>(sizeof(constants)), &constants);
                    drawResult = commandBuffer.DrawIndexedChecked(6u, 1u, 0u, 0, 0u);
                }
            }
            else
            {
                constants.effectMode =
                    effect.type == NLS::UI::UIRenderEffectType::Backdrop ? 3.0f : 1.0f;
                commandBuffer.PushConstants(ShaderStageMask::Vertex | ShaderStageMask::Fragment,
                    0u, static_cast<uint32_t>(sizeof(constants)), &constants);
                drawResult = commandBuffer.DrawIndexedChecked(6u, 1u, 0u, 0, 0u);
            }
        }
        if (!drawResult.Succeeded())
        {
            result.message = drawResult.message.empty()
                ? "UI effect fullscreen draw failed"
                : drawResult.message;
            return result;
        }
        result.success = true;
        result.recordedDraws = true;
        result.message = "recorded UI effect composite";
        static bool loggedEffectPath = false;
        if (!loggedEffectPath)
        {
            loggedEffectPath = true;
            NLS_LOG_INFO("[UIEffect] offscreen overlay composite recorded");
        }
        return result;
    }

    NLS::UI::UIRenderEffect RHIUiOverlayRenderer::GetLastEffect() const
    {
        std::lock_guard lock(m_mutex);
        return m_lastEffect;
    }

    RHIUiOverlayRecordingResult RHIUiOverlayRenderer::RecordPrepared(
        RHICommandBuffer& commandBuffer,
        const UiDrawDataSnapshot& snapshot,
        const size_t frameResourceSlot,
        const RHIUiCommandFilter filter)
    {
        NLS_PROFILE_NAMED_SCOPE("UIOverlay::RecordPrepared");
        std::unique_lock<std::mutex> lock;
        {
            NLS_PROFILE_NAMED_SCOPE("UIOverlay::RecordLockWait");
            lock = std::unique_lock<std::mutex>(m_mutex);
        }
        return RecordInternal(commandBuffer, snapshot, frameResourceSlot, true, filter);
    }

    RHIUiOverlayPreparedResourceSnapshot RHIUiOverlayRenderer::GetPreparedResourceSnapshot(
        const UiDrawDataSnapshot& snapshot,
        const size_t frameResourceSlot) const
    {
        std::lock_guard lock(m_mutex);
        RHIUiOverlayPreparedResourceSnapshot resources;
        const auto buffersIt = m_dynamicBuffersByFrameSlot.find(frameResourceSlot);
        if (buffersIt == m_dynamicBuffersByFrameSlot.end())
            return resources;

        const auto& buffers = buffersIt->second;
        if (!buffers.hasPreparedSnapshot ||
            buffers.preparedSnapshotAddress != &snapshot ||
            buffers.preparedFrameId != snapshot.frameId ||
            buffers.preparedContentSignature != ResolveUiDrawDataContentSignature(snapshot) ||
            buffers.preparedVertexCount != snapshot.totalVertexCount ||
            buffers.preparedIndexCount != snapshot.totalIndexCount)
        {
            return resources;
        }

        resources.vertexBuffer = buffers.vertexBuffer;
        resources.indexBuffer = buffers.indexBuffer;
        if (!buffers.preparedFontAtlasTextureViews.empty())
        {
            resources.fontAtlasTextureViews = buffers.preparedFontAtlasTextureViews;
            resources.fontAtlasUploadedTextureViews = buffers.preparedFontAtlasUploadedTextureViews;
        }

        resources.registeredTextureViews = buffers.preparedRegisteredTextureViews;

        return resources;
    }

    void RHIUiOverlayRenderer::SetTextureRegistry(RHIUiTextureRegistry* textureRegistry)
    {
        std::lock_guard lock(m_mutex);
        m_textureRegistry = textureRegistry;
    }

    void RHIUiOverlayRenderer::InvalidateFontAtlas(const uint64_t retireFrameId)
    {
        std::lock_guard lock(m_mutex);
        m_fontAtlas.Invalidate(retireFrameId);
    }

    void RHIUiOverlayRenderer::ReleaseRetiredResourcesUpTo(const uint64_t completedFrameId)
    {
        std::lock_guard lock(m_mutex);
        m_fontAtlas.ReleaseRetiredResourcesUpTo(completedFrameId);
    }

    bool RHIUiOverlayRenderer::EnsureDynamicBuffers(
        const size_t frameResourceSlot,
        RHIDevice& device,
        const size_t vertexBytes,
        const size_t indexBytes,
        std::string& errorMessage)
    {
        if (vertexBytes == 0u || indexBytes == 0u)
        {
            errorMessage = "UI overlay dynamic buffers require non-empty vertex and index data";
            return false;
        }

        auto& buffers = m_dynamicBuffersByFrameSlot[frameResourceSlot];
        const uint64_t deviceCacheIdentity = device.GetCacheIdentity();
        if (buffers.deviceCacheIdentity != 0u && buffers.deviceCacheIdentity != deviceCacheIdentity)
        {
            buffers.vertexBuffer.reset();
            buffers.indexBuffer.reset();
            buffers.vertexBufferCapacityBytes = 0u;
            buffers.indexBufferCapacityBytes = 0u;
            buffers.preparedFrameId = 0u;
            buffers.preparedContentSignature = 0u;
            buffers.preparedVertexCount = 0u;
            buffers.preparedIndexCount = 0u;
            buffers.preparedSnapshotAddress = nullptr;
            buffers.hasPreparedSnapshot = false;
            buffers.preparedDeviceGeneration = 0u;
            buffers.gpuBuffersRecreated = true;
            buffers.preparedFontAtlasTextureViews.clear();
            buffers.preparedFontAtlasUploadedTextureViews.clear();
            buffers.preparedRegisteredTextureViews.clear();
            buffers.preparedDrawCommands.clear();
        }
        buffers.deviceCacheIdentity = deviceCacheIdentity;

        if (buffers.vertexBuffer == nullptr || buffers.vertexBufferCapacityBytes < vertexBytes)
        {
            if (buffers.vertexBuffer != nullptr)
                ++m_dynamicBufferTelemetry.reallocationCount;
            else
                ++m_dynamicBufferTelemetry.allocationCount;
            RHIBufferDesc desc;
            desc.size = vertexBytes;
            desc.usage = BufferUsageFlags::Vertex;
            desc.memoryUsage = MemoryUsage::CPUToGPU;
            desc.debugName = "RHIUiOverlayVertexBuffer";
            buffers.vertexBuffer = device.CreateBuffer(desc);
            if (buffers.vertexBuffer == nullptr)
            {
                errorMessage = "failed to create UI overlay dynamic vertex buffer";
                buffers.vertexBufferCapacityBytes = 0u;
                return false;
            }
            buffers.vertexBufferCapacityBytes = desc.size;
            buffers.gpuBuffersRecreated = true;
        }

        if (buffers.indexBuffer == nullptr || buffers.indexBufferCapacityBytes < indexBytes)
        {
            if (buffers.indexBuffer != nullptr)
                ++m_dynamicBufferTelemetry.reallocationCount;
            else
                ++m_dynamicBufferTelemetry.allocationCount;
            RHIBufferDesc desc;
            desc.size = indexBytes;
            desc.usage = BufferUsageFlags::Index;
            desc.memoryUsage = MemoryUsage::CPUToGPU;
            desc.debugName = "RHIUiOverlayIndexBuffer";
            buffers.indexBuffer = device.CreateBuffer(desc);
            if (buffers.indexBuffer == nullptr)
            {
                errorMessage = "failed to create UI overlay dynamic index buffer";
                buffers.indexBufferCapacityBytes = 0u;
                return false;
            }
            buffers.indexBufferCapacityBytes = desc.size;
            buffers.gpuBuffersRecreated = true;
        }

        return true;
    }

    RHIUiOverlayDynamicBufferTelemetry RHIUiOverlayRenderer::GetDynamicBufferTelemetry() const
    {
        std::lock_guard lock(m_mutex);
        return m_dynamicBufferTelemetry;
    }

    bool RHIUiOverlayRenderer::EnsureRegisteredTextureBindingSets(
        RHIDevice& device,
        const UiDrawDataSnapshot& snapshot,
        std::string& errorMessage)
    {
        if (m_textureRegistry == nullptr)
            return true;

        std::unordered_set<uint64_t> ensuredTextureIds;
        for (const auto& drawList : snapshot.drawLists)
        {
            for (const auto& command : drawList.commands)
            {
                if (command.elementCount == 0u ||
                    command.callbackKind == UiDrawCallbackKind::Unsupported ||
                    command.hasUnsupportedTextureId ||
                    command.usesFontAtlas ||
                    command.textureId.IsFontAtlas())
                {
                    continue;
                }

                const uint64_t packedTextureId = PackUiTextureId(command.textureId);
                if (!ensuredTextureIds.insert(packedTextureId).second)
                    continue;

                if (!m_textureRegistry->EnsureBindingSet(
                    device,
                    m_fontAtlasBindingLayout,
                    m_fontAtlas.Sampler(),
                    command.textureId,
                    snapshot.frameId,
                    errorMessage))
                {
                    return false;
                }
            }
        }

        return true;
    }

    void RHIUiOverlayRenderer::ReportUnresolvedDrawTexture(
        const uint64_t packedTextureId,
        const uint32_t elementCount)
    {
        if (!m_reportedUnresolvedTextures.insert(packedTextureId).second)
            return;
        NLS_LOG_WARNING(
            "[UIOverlay] draw command skipped: UI texture id " +
            std::to_string(packedTextureId >> 32u) + "/" +
            std::to_string(packedTextureId & 0xffffffffu) +
            " (elementCount=" + std::to_string(elementCount) +
            ") is not sampled this frame; the command that looks it up is dropped "
            "before recording, so the geometry it carries never reaches the GPU.");
    }

    bool RHIUiOverlayRenderer::PrepareDrawCommands(
        const UiDrawDataSnapshot& snapshot,
        const size_t frameResourceSlot,
        const uint64_t contentSignature,
        std::string& errorMessage)
    {
        const auto buffersIt = m_dynamicBuffersByFrameSlot.find(frameResourceSlot);
        if (buffersIt == m_dynamicBuffersByFrameSlot.end())
        {
            errorMessage = "UI overlay draw commands require prepared dynamic buffers";
            return false;
        }

        auto& buffers = buffersIt->second;
        const bool rebuildDrawMetadata =
            buffers.preparedContentSignature != contentSignature ||
            buffers.preparedDrawCommands.empty();
        if (rebuildDrawMetadata)
        {
            buffers.preparedDrawCommands.clear();
            buffers.preparedDrawCommands.reserve(snapshot.copyDiagnostics.copiedCommandCount);
            uint64_t globalVertexOffset = 0u;
            uint64_t globalIndexOffset = 0u;
            for (const auto& drawList : snapshot.drawLists)
            {
                for (const auto& command : drawList.commands)
                {
                    if (command.elementCount == 0u ||
                        command.callbackKind == UiDrawCallbackKind::Unsupported ||
                        command.hasUnsupportedTextureId)
                    {
                        continue;
                    }

                    const uint64_t indexEnd =
                        static_cast<uint64_t>(command.indexOffset) +
                        static_cast<uint64_t>(command.elementCount);
                    if (indexEnd > drawList.indices.size() ||
                        command.vertexOffset > drawList.vertices.size())
                    {
                        errorMessage =
                            "UI draw command references vertices or indices outside the copied snapshot";
                        return false;
                    }
                    if (globalIndexOffset + static_cast<uint64_t>(command.indexOffset) >
                        static_cast<uint64_t>((std::numeric_limits<uint32_t>::max)()))
                    {
                        errorMessage = "UI draw command global index offset exceeds RHI DrawIndexed range";
                        return false;
                    }
                    if (globalVertexOffset + static_cast<uint64_t>(command.vertexOffset) >
                        static_cast<uint64_t>((std::numeric_limits<int32_t>::max)()))
                    {
                        errorMessage = "UI draw command global vertex offset exceeds RHI DrawIndexed range";
                        return false;
                    }

                    const auto scissor = BuildScissor(snapshot, command);
                    if (!scissor.has_value())
                        continue;

                    DynamicBufferSet::PreparedDrawCommand preparedCommand;
                    preparedCommand.elementCount = command.elementCount;
                    preparedCommand.firstIndex =
                        static_cast<uint32_t>(globalIndexOffset + command.indexOffset);
                    preparedCommand.vertexOffset =
                        static_cast<int32_t>(globalVertexOffset + command.vertexOffset);
                    preparedCommand.scissorX = scissor->x;
                    preparedCommand.scissorY = scissor->y;
                    preparedCommand.scissorWidth = scissor->width;
                    preparedCommand.scissorHeight = scissor->height;
                    preparedCommand.textureId = command.textureId;
                    preparedCommand.effect = command.effect;
                    preparedCommand.clipTextureIndex = command.clipTextureIndex;
                    preparedCommand.maskStackIndex = command.maskStackIndex;
                    preparedCommand.stencilWriteRef = command.stencilWriteRef;
                    preparedCommand.stencilClear = command.stencilClear;
                    preparedCommand.usesFontAtlas = command.usesFontAtlas;
                    // A non-zero texture id that is not one of the font-atlas sentinels
                    // always names a registered UI texture. Presenter metadata may have
                    // classified it as font-backed, which would sample the atlas instead
                    // of the real image.
                    if (preparedCommand.usesFontAtlas &&
                        preparedCommand.textureId.value != 0u &&
                        !preparedCommand.textureId.IsFontAtlas() &&
                        !(NLS::UI::HasUiFontAtlasTextureId() &&
                            preparedCommand.textureId.value == NLS::UI::GetUiFontAtlasTextureId()))
                    {
                        preparedCommand.usesFontAtlas = false;
                    }
                    if (command.clipRect[2] > command.clipRect[0] && command.clipRect[3] > command.clipRect[1])
                    {
                        preparedCommand.clipRect[0] = command.clipRect[0] * snapshot.framebufferScale[0];
                        preparedCommand.clipRect[1] = command.clipRect[1] * snapshot.framebufferScale[1];
                        preparedCommand.clipRect[2] = command.clipRect[2] * snapshot.framebufferScale[0];
                        preparedCommand.clipRect[3] = command.clipRect[3] * snapshot.framebufferScale[1];
                    }
                    else
                    {
                        preparedCommand.clipRect[0] = 0.0f;
                        preparedCommand.clipRect[1] = 0.0f;
                        preparedCommand.clipRect[2] = snapshot.displaySize[0] * snapshot.framebufferScale[0];
                        preparedCommand.clipRect[3] = snapshot.displaySize[1] * snapshot.framebufferScale[1];
                    }

                    if (!buffers.preparedDrawCommands.empty())
                    {
                        auto& previous = buffers.preparedDrawCommands.back();
                        const bool contiguous =
                            static_cast<uint64_t>(previous.firstIndex) +
                                static_cast<uint64_t>(previous.elementCount) ==
                            static_cast<uint64_t>(preparedCommand.firstIndex);
                        const bool sameTexture = previous.textureId.value == preparedCommand.textureId.value && previous.textureId.generation == preparedCommand.textureId.generation && previous.usesFontAtlas == preparedCommand.usesFontAtlas;
                        const bool sameClip = previous.clipTextureIndex == preparedCommand.clipTextureIndex && std::equal(std::begin(previous.clipRect), std::end(previous.clipRect), preparedCommand.clipRect);
                        const bool sameScissor = previous.scissorX == preparedCommand.scissorX && previous.scissorY == preparedCommand.scissorY && previous.scissorWidth == preparedCommand.scissorWidth && previous.scissorHeight == preparedCommand.scissorHeight;
                        const bool sameMask = previous.maskStackIndex == preparedCommand.maskStackIndex && previous.stencilWriteRef == preparedCommand.stencilWriteRef && previous.stencilClear == preparedCommand.stencilClear;
                        const bool plainDraws = previous.effect.type == NLS::UI::UIRenderEffectType::None && preparedCommand.effect.type == NLS::UI::UIRenderEffectType::None;
                        const bool sameState = previous.vertexOffset == preparedCommand.vertexOffset && sameTexture && sameClip && sameScissor && sameMask && plainDraws;
                        if (contiguous &&
                            sameState &&
                            preparedCommand.elementCount <=
                                (std::numeric_limits<uint32_t>::max)() - previous.elementCount)
                        {
                            previous.elementCount += preparedCommand.elementCount;
                            continue;
                        }
                    }

                    buffers.preparedDrawCommands.push_back(std::move(preparedCommand));
                }

                globalVertexOffset += static_cast<uint64_t>(drawList.vertices.size());
                globalIndexOffset += static_cast<uint64_t>(drawList.indices.size());
            }
        }

        buffers.preparedRegisteredTextureViews.clear();
        std::unordered_map<uint64_t, RHIUiTextureRegistryEntry> resolvedTextureEntries;
        for (auto& preparedCommand : buffers.preparedDrawCommands)
        {
            if (preparedCommand.usesFontAtlas || preparedCommand.textureId.IsFontAtlas())
            {
                preparedCommand.bindingSet = m_fontAtlas.BindingSetForPage(
                    NLS::UI::DecodeUiFontAtlasPage(preparedCommand.textureId.value));
                continue;
            }

            preparedCommand.bindingSet.reset();
            if (m_textureRegistry == nullptr)
                continue;

            const uint64_t packedTextureId = PackUiTextureId(preparedCommand.textureId);
            auto resolvedIt = resolvedTextureEntries.find(packedTextureId);
            if (resolvedIt == resolvedTextureEntries.end())
            {
                const auto resolved =
                    m_textureRegistry->ResolveForFrame(preparedCommand.textureId, snapshot.frameId);
                if (!resolved.has_value())
                {
                    ReportUnresolvedDrawTexture(packedTextureId, preparedCommand.elementCount);
                    continue;
                }
                resolvedIt = resolvedTextureEntries.emplace(packedTextureId, *resolved).first;
            }

            preparedCommand.bindingSet = resolvedIt->second.bindingSet;
            if (resolvedIt->second.textureView != nullptr &&
                std::find(
                    buffers.preparedRegisteredTextureViews.begin(),
                    buffers.preparedRegisteredTextureViews.end(),
                    resolvedIt->second.textureView) ==
                    buffers.preparedRegisteredTextureViews.end())
            {
                buffers.preparedRegisteredTextureViews.push_back(resolvedIt->second.textureView);
            }
        }

        return true;
    }

    bool RHIUiOverlayRenderer::EnsureGraphicsPipeline(
        RHIDevice& device,
        const RHIRenderTargetLayoutDesc& renderTargetLayout,
        std::string& errorMessage)
    {
        if (renderTargetLayout.colorFormats.empty())
        {
            errorMessage = "UI overlay requires a color render target layout";
            return false;
        }
        const uint64_t deviceCacheIdentity = device.GetCacheIdentity();
        if (m_pipelineDeviceCacheIdentity != 0u && m_pipelineDeviceCacheIdentity != deviceCacheIdentity)
        {
            ResetOverlayPipelineCache(
                m_fontAtlasBindingLayout,
                m_pipelineLayout,
                m_vertexShaderModule,
                m_fragmentShaderModule,
                m_graphicsPipeline,
                m_pipelineDeviceCacheIdentity);
            m_maskWritePipelines.clear();
            m_maskTestPipelines.clear();
            m_maskClearPipeline.reset();
            m_stencilSupported = false;
        }

        if (m_graphicsPipeline != nullptr)
        {
            const auto& previous = m_graphicsPipeline->GetDesc().renderTargetLayout;
            bool compatible = previous.colorFormats == renderTargetLayout.colorFormats &&
                previous.hasDepth == renderTargetLayout.hasDepth &&
                (!previous.hasDepth || previous.depthFormat == renderTargetLayout.depthFormat) &&
                previous.sampleCount == renderTargetLayout.sampleCount;
            for (size_t index = 0u; compatible && index < previous.colorFormats.size(); ++index)
                compatible = previous.GetColorSpace(index) == renderTargetLayout.GetColorSpace(index);
            if (compatible)
            {
                m_stencilSupported = renderTargetLayout.hasDepth;
                return true;
            }
            m_graphicsPipeline.reset();
            m_maskWritePipelines.clear();
            m_maskTestPipelines.clear();
            m_maskClearPipeline.reset();
            m_stencilSupported = false;
        }

        m_pipelineDeviceCacheIdentity = deviceCacheIdentity;
        if (m_pipelineLayout == nullptr)
        {
            if (m_fontAtlasBindingLayout == nullptr)
            {
                RHIBindingLayoutDesc bindingLayoutDesc;
                bindingLayoutDesc.debugName = "RHIUiFontAtlasBindingLayout";
                bindingLayoutDesc.entries.push_back({
                    "FontAtlasTexture",
                    BindingType::Texture,
                    0u,
                    0u,
                    1u,
                    ShaderStageMask::Fragment,
                    0u,
                    0u
                });
                bindingLayoutDesc.entries.push_back({
                    "FontAtlasSampler",
                    BindingType::Sampler,
                    0u,
                    1u,
                    1u,
                    ShaderStageMask::Fragment,
                    0u,
                    0u
                });
                m_fontAtlasBindingLayout = device.CreateBindingLayout(bindingLayoutDesc);
                if (m_fontAtlasBindingLayout == nullptr)
                {
                    errorMessage = "failed to create UI font atlas binding layout";
                    return false;
                }
            }
            RHIPipelineLayoutDesc layoutDesc;
            layoutDesc.debugName = "RHIUiOverlayPipelineLayout";
            layoutDesc.bindingLayouts.push_back(m_fontAtlasBindingLayout);
            if (m_clipBindingLayout != nullptr)
                layoutDesc.bindingLayouts.push_back(m_clipBindingLayout);
            layoutDesc.pushConstants.push_back({
                ShaderStageMask::Vertex | ShaderStageMask::Fragment,
                0u,
                static_cast<uint32_t>(sizeof(OverlayProjectionConstants)),
                0u,
                0u
            });
            m_pipelineLayout = device.CreatePipelineLayout(layoutDesc);
            if (m_pipelineLayout == nullptr)
            {
                errorMessage = "failed to create UI overlay pipeline layout";
                return false;
            }
        }

        auto* overlayShader = ResolveOverlayShader();
        if (overlayShader == nullptr)
        {
            errorMessage = "failed to load UI overlay shader artifact";
            return false;
        }

        const auto deviceHandle = MakeNonOwningDeviceHandle(device);
        if (m_vertexShaderModule == nullptr)
        {
            m_vertexShaderModule = overlayShader->GetOrCreateExplicitShaderModule(
                deviceHandle,
                ShaderCompilationStage::Vertex);
            if (m_vertexShaderModule == nullptr)
            {
                errorMessage = "failed to create UI overlay vertex shader module";
                return false;
            }
        }

        if (m_fragmentShaderModule == nullptr)
        {
            m_fragmentShaderModule = overlayShader->GetOrCreateExplicitShaderModule(
                deviceHandle,
                ShaderCompilationStage::Pixel);
            if (m_fragmentShaderModule == nullptr)
            {
                errorMessage = "failed to create UI overlay fragment shader module";
                return false;
            }
        }

        RHIGraphicsPipelineDesc desc;
        desc.debugName = "RHIUiOverlayPipeline";
        desc.pipelineLayout = m_pipelineLayout;
        desc.vertexShader = m_vertexShaderModule;
        desc.fragmentShader = m_fragmentShaderModule;
        desc.renderTargetLayout = renderTargetLayout;
        desc.rasterState.cullEnabled = false;
        desc.depthStencilState.depthTest = false;
        desc.depthStencilState.depthWrite = false;
        desc.blendState.enabled = true;
        desc.blendState.renderTargets.push_back({
            true,
            RHIBlendFactor::SrcAlpha,
            RHIBlendFactor::InvSrcAlpha,
            RHIBlendOp::Add,
            RHIBlendFactor::One,
            RHIBlendFactor::InvSrcAlpha,
            RHIBlendOp::Add,
            RHIColorWriteMask::All
        });
        desc.vertexBuffers.push_back({ 0u, static_cast<uint32_t>(sizeof(UiDrawVertex)), false });
        desc.vertexAttributes.push_back({ 0u, 0u, 0u, sizeof(float) * 2u });
        desc.vertexAttributes.push_back({ 1u, 0u, sizeof(float) * 2u, sizeof(float) * 2u });
        desc.vertexAttributes.push_back({
            2u,
            0u,
            sizeof(float) * 4u,
            sizeof(float) * 4u,
            RHIVertexSemantic::TexCoord,
            1u
        });
        desc.vertexAttributes.push_back({
            3u,
            0u,
            sizeof(float) * 8u,
            sizeof(float),
            RHIVertexSemantic::TexCoord,
            2u
        });

        m_graphicsPipeline = device.CreateGraphicsPipeline(desc);
        if (m_graphicsPipeline == nullptr)
        {
            errorMessage = "failed to create UI overlay graphics pipeline";
            return false;
        }
        m_stencilSupported = renderTargetLayout.hasDepth;

        return true;
    }

    bool RHIUiOverlayRenderer::EnsureStencilPipelines(
        RHIDevice& device,
        const UiDrawDataSnapshot& snapshot,
        std::string& errorMessage)
    {
        if (!m_stencilSupported || m_graphicsPipeline == nullptr)
            return true;

        const RHIGraphicsPipelineDesc baseDesc = m_graphicsPipeline->GetDesc();
        if (m_maskClearPipeline == nullptr)
        {
            RHIGraphicsPipelineDesc desc = baseDesc;
            desc.depthStencilState.depthTest = false;
            desc.depthStencilState.depthWrite = false;
            desc.depthStencilState.stencilTest = true;
            desc.depthStencilState.stencilReference = 0u;
            desc.depthStencilState.stencilReadMask = 0xFFu;
            desc.depthStencilState.stencilWriteMask = 0xFFu;
            desc.depthStencilState.stencilCompare = NLS::Render::EComparaisonAlgorithm::ALWAYS;
            desc.depthStencilState.stencilFailOp = NLS::Render::EOperation::KEEP;
            desc.depthStencilState.stencilDepthFailOp = NLS::Render::EOperation::KEEP;
            desc.depthStencilState.stencilPassOp = NLS::Render::EOperation::ZERO;
            desc.blendState.colorWrite = false;
            if (!desc.blendState.renderTargets.empty())
                desc.blendState.renderTargets.front().colorWriteMask = RHIColorWriteMask::None;
            desc.debugName = "RHIUiMaskClearPipeline";
            m_maskClearPipeline = device.CreateGraphicsPipeline(desc);
            if (m_maskClearPipeline == nullptr)
            {
                errorMessage = "failed to create UI mask-clear pipeline";
                return false;
            }
        }

        for (const auto& layer : snapshot.maskLayers)
        {
            if (layer.kind != NLS::UI::UIMaskKind::Stencil || layer.stencilDepth == 0u)
                continue;

            const uint64_t testKey = static_cast<uint64_t>(layer.stencilDepth) |
                (layer.inverted ? (1ull << 32u) : 0ull);
            if (m_maskTestPipelines.find(testKey) == m_maskTestPipelines.end())
            {
                RHIGraphicsPipelineDesc desc = baseDesc;
                desc.depthStencilState.depthTest = false;
                desc.depthStencilState.depthWrite = false;
                desc.depthStencilState.stencilTest = true;
                desc.depthStencilState.stencilReference = layer.stencilDepth;
                desc.depthStencilState.stencilReadMask = 0xFFu;
                desc.depthStencilState.stencilWriteMask = 0u;
                // Normal masks keep content whose stencil is at least their depth: an outer scope's later content is
                // still visible inside a nested mask region, where the stencil was incremented further. Inverted masks
                // keep only the area outside their shape, which is stencil below the mask's depth.
                desc.depthStencilState.stencilCompare = layer.inverted
                    ? NLS::Render::EComparaisonAlgorithm::LESS
                    : NLS::Render::EComparaisonAlgorithm::GREATER_EQUAL;
                desc.depthStencilState.stencilFailOp = NLS::Render::EOperation::KEEP;
                desc.depthStencilState.stencilDepthFailOp = NLS::Render::EOperation::KEEP;
                desc.depthStencilState.stencilPassOp = NLS::Render::EOperation::KEEP;
                desc.debugName = layer.inverted ? "RHIUiMaskTestNotEqualPipeline" : "RHIUiMaskTestPipeline";
                auto pipeline = device.CreateGraphicsPipeline(desc);
                if (pipeline == nullptr)
                {
                    errorMessage = "failed to create UI mask-test pipeline";
                    return false;
                }
                m_maskTestPipelines.emplace(testKey, std::move(pipeline));
            }

            const uint32_t parentReference = layer.stencilDepth - 1u;
            if (m_maskWritePipelines.find(parentReference) == m_maskWritePipelines.end())
            {
                RHIGraphicsPipelineDesc desc = baseDesc;
                desc.depthStencilState.depthTest = false;
                desc.depthStencilState.depthWrite = false;
                desc.depthStencilState.stencilTest = true;
                desc.depthStencilState.stencilReference = parentReference;
                desc.depthStencilState.stencilReadMask = 0xFFu;
                desc.depthStencilState.stencilWriteMask = 0xFFu;
                desc.depthStencilState.stencilCompare = parentReference == 0u
                    ? NLS::Render::EComparaisonAlgorithm::ALWAYS
                    : NLS::Render::EComparaisonAlgorithm::EQUAL;
                desc.depthStencilState.stencilFailOp = NLS::Render::EOperation::KEEP;
                desc.depthStencilState.stencilDepthFailOp = NLS::Render::EOperation::KEEP;
                desc.depthStencilState.stencilPassOp = NLS::Render::EOperation::INCREMENT;
                desc.blendState.colorWrite = false;
                if (!desc.blendState.renderTargets.empty())
                    desc.blendState.renderTargets.front().colorWriteMask = RHIColorWriteMask::None;
                desc.debugName = parentReference == 0u
                    ? "RHIUiMaskWriteFirstPipeline"
                    : "RHIUiMaskWriteNestedPipeline";
                auto pipeline = device.CreateGraphicsPipeline(desc);
                if (pipeline == nullptr)
                {
                    errorMessage = "failed to create UI mask-write pipeline";
                    return false;
                }
                m_maskWritePipelines.emplace(parentReference, std::move(pipeline));
            }
        }

        return true;
    }

    bool RHIUiOverlayRenderer::UploadDynamicBuffers(
        const size_t frameResourceSlot,
        const UiDrawDataSnapshot& snapshot,
        std::string& errorMessage,
        uint64_t& uploadedVertexBytes,
        uint64_t& uploadedIndexBytes)
    {
        uploadedVertexBytes = 0u;
        uploadedIndexBytes = 0u;

        const auto buffersIt = m_dynamicBuffersByFrameSlot.find(frameResourceSlot);
        if (buffersIt == m_dynamicBuffersByFrameSlot.end() ||
            buffersIt->second.vertexBuffer == nullptr ||
            buffersIt->second.indexBuffer == nullptr)
        {
            errorMessage = "UI overlay dynamic buffers are not allocated";
            return false;
        }
        auto& buffers = buffersIt->second;

        // The command-stream path keeps its page prefix append-only within one device generation. When this slot has
        // already uploaded that generation and the new totals only extend it, only the appended tail has to go to the
        // GPU. Adapted draw lists are rebuilt wholesale, and a reset/compact or a recreated buffer needs a full upload.
        const bool incremental =
            snapshot.fromCommandStream &&
            buffers.hasPreparedSnapshot &&
            !buffers.gpuBuffersRecreated &&
            buffers.preparedDeviceGeneration == snapshot.deviceGeneration &&
            snapshot.totalVertexCount >= buffers.preparedVertexCount &&
            snapshot.totalIndexCount >= buffers.preparedIndexCount;

        const uint32_t previousVertices = incremental ? buffers.preparedVertexCount : 0u;
        const uint32_t previousIndices = incremental ? buffers.preparedIndexCount : 0u;

        m_cpuVertices.clear();
        m_cpuIndices.clear();
        if (snapshot.totalVertexCount > previousVertices)
        {
            m_cpuVertices.reserve(snapshot.totalVertexCount - previousVertices);
            size_t skip = previousVertices;
            for (const auto& drawList : snapshot.drawLists)
            {
                if (skip >= drawList.vertices.size())
                {
                    skip -= drawList.vertices.size();
                    continue;
                }
                m_cpuVertices.insert(m_cpuVertices.end(),
                    drawList.vertices.begin() + static_cast<std::ptrdiff_t>(skip), drawList.vertices.end());
                skip = 0u;
            }
        }
        if (snapshot.totalIndexCount > previousIndices)
        {
            m_cpuIndices.reserve(snapshot.totalIndexCount - previousIndices);
            size_t skip = previousIndices;
            for (const auto& drawList : snapshot.drawLists)
            {
                if (skip >= drawList.indices.size())
                {
                    skip -= drawList.indices.size();
                    continue;
                }
                m_cpuIndices.insert(m_cpuIndices.end(),
                    drawList.indices.begin() + static_cast<std::ptrdiff_t>(skip), drawList.indices.end());
                skip = 0u;
            }
        }

        // An empty tail is a valid no-op: command order can change while the page bytes stay put.
        if (!m_cpuVertices.empty())
        {
            RHIBufferUploadDesc upload;
            upload.data = m_cpuVertices.data();
            upload.dataSize = m_cpuVertices.size() * sizeof(UiDrawVertex);
            upload.destinationOffset = static_cast<uint64_t>(previousVertices) * sizeof(UiDrawVertex);
            upload.debugName = "RHIUiOverlayVertexUpload";
            const auto result = buffers.vertexBuffer->UpdateData(upload);
            if (!result.Succeeded())
            {
                errorMessage = result.message.empty()
                    ? "failed to upload UI overlay dynamic vertex buffer"
                    : result.message;
                return false;
            }
            uploadedVertexBytes = upload.dataSize;
        }

        if (!m_cpuIndices.empty())
        {
            RHIBufferUploadDesc upload;
            upload.data = m_cpuIndices.data();
            upload.dataSize = m_cpuIndices.size() * sizeof(uint32_t);
            upload.destinationOffset = static_cast<uint64_t>(previousIndices) * sizeof(uint32_t);
            upload.debugName = "RHIUiOverlayIndexUpload";
            const auto result = buffers.indexBuffer->UpdateData(upload);
            if (!result.Succeeded())
            {
                errorMessage = result.message.empty()
                    ? "failed to upload UI overlay dynamic index buffer"
                    : result.message;
                return false;
            }
            uploadedIndexBytes = upload.dataSize;
        }

        // Later prepares on this slot can take the incremental path.
        buffers.gpuBuffersRecreated = false;
        return true;
    }

    bool RHIUiOverlayRenderer::BindPreparedDynamicBuffers(
        const size_t frameResourceSlot,
        const UiDrawDataSnapshot& snapshot,
        RHICommandBuffer& commandBuffer,
        std::string& errorMessage)
    {
        const auto buffersIt = m_dynamicBuffersByFrameSlot.find(frameResourceSlot);
        if (buffersIt == m_dynamicBuffersByFrameSlot.end() ||
            buffersIt->second.vertexBuffer == nullptr ||
            buffersIt->second.indexBuffer == nullptr)
        {
            errorMessage = "UI overlay dynamic buffers are not prepared for this frame resource slot";
            return false;
        }

        const auto& buffers = buffersIt->second;
        if (!buffers.hasPreparedSnapshot ||
            buffers.preparedSnapshotAddress != &snapshot ||
            buffers.preparedFrameId != snapshot.frameId ||
            buffers.preparedContentSignature != ResolveUiDrawDataContentSignature(snapshot) ||
            buffers.preparedVertexCount != snapshot.totalVertexCount ||
            buffers.preparedIndexCount != snapshot.totalIndexCount)
        {
            errorMessage = "prepared UI overlay dynamic buffers do not match the snapshot being recorded";
            return false;
        }

        commandBuffer.BindVertexBuffer(0u, { buffers.vertexBuffer, 0u, static_cast<uint32_t>(sizeof(UiDrawVertex)) });
        commandBuffer.BindIndexBuffer({ buffers.indexBuffer, 0u, IndexType::UInt32 });
        return true;
    }

    void RHIUiOverlayRenderer::RecordDynamicBufferUploadVisibilityBarrier(
        const size_t frameResourceSlot,
        RHICommandBuffer& commandBuffer)
    {
        const auto buffersIt = m_dynamicBuffersByFrameSlot.find(frameResourceSlot);
        if (buffersIt == m_dynamicBuffersByFrameSlot.end() ||
            buffersIt->second.vertexBuffer == nullptr ||
            buffersIt->second.indexBuffer == nullptr)
        {
            return;
        }

        const auto& buffers = buffersIt->second;
        RHIBarrierDesc uploadVisibility;
        uploadVisibility.bufferBarriers.reserve(2u);
        uploadVisibility.bufferBarriers.push_back({
            buffers.vertexBuffer,
            ResourceState::GenericRead,
            ResourceState::GenericRead,
            PipelineStageMask::Host,
            PipelineStageMask::VertexInput,
            AccessMask::HostWrite,
            AccessMask::VertexRead
        });
        uploadVisibility.bufferBarriers.push_back({
            buffers.indexBuffer,
            ResourceState::GenericRead,
            ResourceState::GenericRead,
            PipelineStageMask::Host,
            PipelineStageMask::VertexInput,
            AccessMask::HostWrite,
            AccessMask::IndexRead
        });
        commandBuffer.Barrier(uploadVisibility);
    }

    RHIUiOverlayRecordingResult RHIUiOverlayRenderer::RecordInternal(
        RHICommandBuffer& commandBuffer,
        const UiDrawDataSnapshot& snapshot,
        const size_t frameResourceSlot,
        const bool bindPreparedDynamicBuffers,
        const RHIUiCommandFilter filter)
    {
        NLS_PROFILE_NAMED_SCOPE("UIOverlay::RecordInternal");
        RHIUiOverlayRecordingResult result;
        if (!IsSnapshotRecordable(snapshot))
        {
            result.success = true;
            result.message = "UI snapshot has no recordable visible draws";
            return result;
        }

        {
            NLS_PROFILE_NAMED_SCOPE("UIOverlay::RecordStateSetup");
            if (bindPreparedDynamicBuffers)
            {
                if (!BindPreparedDynamicBuffers(frameResourceSlot, snapshot, commandBuffer, result.message))
                {
                    result.success = false;
                    return result;
                }
                const auto& pipeline = m_dynamicBuffersByFrameSlot.at(frameResourceSlot).preparedGraphicsPipeline;
                if (pipeline == nullptr)
                {
                    result.success = false;
                    result.message = "UI overlay graphics pipeline is not prepared";
                    return result;
                }
                commandBuffer.BindGraphicsPipeline(pipeline);
                if (m_clipBindingSet != nullptr)
                    commandBuffer.BindBindingSet(1u, m_clipBindingSet);
            }

            commandBuffer.SetViewport({
                0.0f,
                0.0f,
                snapshot.displaySize[0] * snapshot.framebufferScale[0],
                snapshot.displaySize[1] * snapshot.framebufferScale[1],
                0.0f,
                1.0f
            });
            const auto projectionConstants = BuildProjectionConstants(snapshot);
            commandBuffer.PushConstants(
                ShaderStageMask::Vertex | ShaderStageMask::Fragment,
                0u,
                static_cast<uint32_t>(sizeof(projectionConstants)),
                &projectionConstants);
        }

        uint64_t recordedDrawCount = 0u;
        uint64_t globalVertexOffset = 0u;
        uint64_t globalIndexOffset = 0u;
        std::shared_ptr<RHIBindingSet> currentBindingSet;
        NLS_PROFILE_NAMED_SCOPE("UIOverlay::RecordDrawLoop");
        if (bindPreparedDynamicBuffers)
        {
            const auto buffersIt = m_dynamicBuffersByFrameSlot.find(frameResourceSlot);
            if (buffersIt == m_dynamicBuffersByFrameSlot.end())
            {
                result.success = false;
                result.message = "UI overlay prepared draw commands are unavailable";
                return result;
            }

            auto& buffers = m_dynamicBuffersByFrameSlot.at(frameResourceSlot);
            std::shared_ptr<RHIGraphicsPipeline> currentPipeline = buffers.preparedGraphicsPipeline;
            for (const auto& command : buffers.preparedDrawCommands)
            {
                const bool isEffectCommand = command.effect.type != NLS::UI::UIRenderEffectType::None;
                if (filter == RHIUiCommandFilter::BaseOnly && isEffectCommand)
                    continue;
                if (filter == RHIUiCommandFilter::EffectsOnly && !isEffectCommand)
                    continue;
                if (command.bindingSet == nullptr)
                    continue;

                const NLS::UI::UIDrawMaskLayer* stencilLayer = nullptr;
                if (command.maskStackIndex != NLS::UI::UIMaskStackNone)
                {
                    stencilLayer = NLS::UI::FindInnermostMaskLayer(
                        snapshot, command.maskStackIndex, NLS::UI::UIMaskKind::Stencil);
                }

                std::shared_ptr<RHIGraphicsPipeline> desiredPipeline = currentPipeline;
                if (command.stencilClear)
                {
                    if (!m_stencilSupported || m_maskClearPipeline == nullptr)
                        continue;
                    desiredPipeline = m_maskClearPipeline;
                }
                else if (command.stencilWriteRef != 0u)
                {
                    if (!m_stencilSupported)
                        continue;
                    const uint32_t parentReference = stencilLayer != nullptr ? stencilLayer->stencilDepth : 0u;
                    const auto found = m_maskWritePipelines.find(parentReference);
                    if (found == m_maskWritePipelines.end())
                        continue;
                    desiredPipeline = found->second;
                }
                else if (stencilLayer != nullptr)
                {
                    const uint64_t key = static_cast<uint64_t>(stencilLayer->stencilDepth) |
                        (stencilLayer->inverted ? (1ull << 32u) : 0ull);
                    const auto found = m_maskTestPipelines.find(key);
                    if (found != m_maskTestPipelines.end())
                        desiredPipeline = found->second;
                }

                if (desiredPipeline != currentPipeline)
                {
                    commandBuffer.BindGraphicsPipeline(desiredPipeline);
                    currentPipeline = desiredPipeline;
                }

                if (command.bindingSet != currentBindingSet)
                {
                    commandBuffer.BindBindingSet(0u, command.bindingSet);
                    currentBindingSet = command.bindingSet;
                }

                RHIRect2D scissor;
                scissor.x = command.scissorX;
                scissor.y = command.scissorY;
                scissor.width = command.scissorWidth;
                scissor.height = command.scissorHeight;
                commandBuffer.SetScissor(scissor);
                auto clipConstants = BuildProjectionConstants(snapshot);
                clipConstants.clip[0] = command.clipRect[0];
                clipConstants.clip[1] = command.clipRect[1];
                clipConstants.clip[2] = command.clipRect[2];
                clipConstants.clip[3] = command.clipRect[3];
                clipConstants.clipIndex = command.clipTextureIndex;
                ApplyMaskConstants(snapshot, command.maskStackIndex, clipConstants);
                // Image-alpha stencil writes discard texels below half alpha in the shader;
                // the flag rides in the unused third mask parameter so ordinary draws (and
                // geometric stencil writes, which carry no texture) are unaffected.
                if (command.stencilWriteRef != 0u && command.textureId.value != 0u)
                    clipConstants.maskParams[2] = 1.0f;
                commandBuffer.PushConstants(ShaderStageMask::Vertex | ShaderStageMask::Fragment,
                    0u, static_cast<uint32_t>(sizeof(clipConstants)), &clipConstants);
                const auto drawResult = commandBuffer.DrawIndexedChecked(
                    command.elementCount,
                    1u,
                    command.firstIndex,
                    command.vertexOffset,
                    0u);
                if (!drawResult.Succeeded())
                {
                    result.success = false;
                    result.recordedDraws = recordedDrawCount > 0u;
                    result.message = drawResult.message.empty()
                        ? "UI overlay DrawIndexed failed"
                        : drawResult.message;
                    return result;
                }
                ++recordedDrawCount;
            }

            result.success = true;
            result.recordedDraws = recordedDrawCount > 0u;
            std::ostringstream message;
            message << "recorded " << recordedDrawCount << " UI draw command(s)";
            result.message = message.str();
            return result;
        }

        for (const auto& drawList : snapshot.drawLists)
        {
            for (const auto& command : drawList.commands)
            {
                if (command.elementCount == 0u ||
                    command.callbackKind == UiDrawCallbackKind::Unsupported ||
                    command.hasUnsupportedTextureId)
                {
                    continue;
                }
                // Mask writes and clears are only meaningful through the prepared pipeline path, which binds the
                // stencil variants. Drawing them with the base pipeline would paint the mask shape as colour.
                if (command.stencilWriteRef != 0u || command.stencilClear)
                    continue;

                const uint64_t indexEnd =
                    static_cast<uint64_t>(command.indexOffset) + static_cast<uint64_t>(command.elementCount);
                if (indexEnd > drawList.indices.size() ||
                    command.vertexOffset > drawList.vertices.size())
                {
                    result.success = false;
                    result.recordedDraws = recordedDrawCount > 0u;
                    result.message = "UI draw command references vertices or indices outside the copied snapshot";
                    return result;
                }
                if (bindPreparedDynamicBuffers &&
                    globalIndexOffset + static_cast<uint64_t>(command.indexOffset) >
                        static_cast<uint64_t>((std::numeric_limits<uint32_t>::max)()))
                {
                    result.success = false;
                    result.recordedDraws = recordedDrawCount > 0u;
                    result.message = "UI draw command global index offset exceeds RHI DrawIndexed range";
                    return result;
                }
                if (bindPreparedDynamicBuffers &&
                    globalVertexOffset + static_cast<uint64_t>(command.vertexOffset) >
                        static_cast<uint64_t>((std::numeric_limits<int32_t>::max)()))
                {
                    result.success = false;
                    result.recordedDraws = recordedDrawCount > 0u;
                    result.message = "UI draw command global vertex offset exceeds RHI DrawIndexed range";
                    return result;
                }

                const auto scissor = BuildScissor(snapshot, command);
                if (!scissor.has_value())
                    continue;

                const uint32_t firstIndex = bindPreparedDynamicBuffers
                    ? static_cast<uint32_t>(globalIndexOffset + command.indexOffset)
                    : command.indexOffset;
                const int32_t vertexOffset = bindPreparedDynamicBuffers
                    ? static_cast<int32_t>(globalVertexOffset + command.vertexOffset)
                    : static_cast<int32_t>(command.vertexOffset);

                if (bindPreparedDynamicBuffers)
                {
                    std::shared_ptr<RHIBindingSet> desiredBindingSet;
                    if (command.textureId.IsFontAtlas())
                    {
                        desiredBindingSet = m_fontAtlas.BindingSetForPage(
                            NLS::UI::DecodeUiFontAtlasPage(command.textureId.value));
                    }
                    else if (m_textureRegistry != nullptr)
                    {
                        const auto textureEntry = m_textureRegistry->ResolveForFrame(command.textureId, snapshot.frameId);
                        if (!textureEntry.has_value() || textureEntry->bindingSet == nullptr)
                            continue;

                        desiredBindingSet = textureEntry->bindingSet;
                    }
                    else
                    {
                        continue;
                    }

                    if (desiredBindingSet == nullptr)
                        continue;

                    if (desiredBindingSet != currentBindingSet)
                    {
                        commandBuffer.BindBindingSet(0u, desiredBindingSet);
                        currentBindingSet = std::move(desiredBindingSet);
                    }
                }

                commandBuffer.SetScissor(*scissor);
                auto maskConstants = BuildProjectionConstants(snapshot);
                maskConstants.clip[0] = command.clipRect[0];
                maskConstants.clip[1] = command.clipRect[1];
                maskConstants.clip[2] = command.clipRect[2];
                maskConstants.clip[3] = command.clipRect[3];
                maskConstants.clipIndex = command.clipTextureIndex;
                ApplyMaskConstants(snapshot, command.maskStackIndex, maskConstants);
                commandBuffer.PushConstants(ShaderStageMask::Vertex | ShaderStageMask::Fragment,
                    0u, static_cast<uint32_t>(sizeof(maskConstants)), &maskConstants);
                const auto drawResult = commandBuffer.DrawIndexedChecked(
                    command.elementCount,
                    1u,
                    firstIndex,
                    vertexOffset,
                    0u);
                if (!drawResult.Succeeded())
                {
                    result.success = false;
                    result.recordedDraws = recordedDrawCount > 0u;
                    result.message = drawResult.message.empty()
                        ? "UI overlay DrawIndexed failed"
                        : drawResult.message;
                    return result;
                }
                ++recordedDrawCount;
            }
            globalVertexOffset += static_cast<uint64_t>(drawList.vertices.size());
            globalIndexOffset += static_cast<uint64_t>(drawList.indices.size());
        }

        result.success = true;
        result.recordedDraws = recordedDrawCount > 0u;
        std::ostringstream message;
        message << "recorded " << recordedDrawCount << " UI draw command(s)";
        result.message = message.str();
        return result;
    }
}
