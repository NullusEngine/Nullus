#include "UI/Rendering/UIDrawSnapshotAdapter.h"

#include <UI/Text/UIFontAtlas.h>

#include <algorithm>
#include <iterator>

namespace NLS::UI
{
    namespace
    {
        UiTextureId AdaptTextureId(const uint64_t textureId)
        {
            if (textureId == 0u)
                return {};

            // UIDrawSnapshot uses a backend-neutral identity. The legacy
            // overlay registry additionally requires a non-zero generation;
            // generation one denotes a static/current retained-mode resource.
            return { textureId, 1u };
        }

        void CopyTextRuns(
            const UIDrawSnapshot& source,
            UiDrawDataSnapshot& target)
        {
            target.textRuns.reserve(source.textRuns.size());
            for (const auto& sourceRun : source.textRuns)
            {
                UiTextRunSnapshot targetRun;
                targetRun.text = sourceRun.text;
                targetRun.x = sourceRun.x;
                targetRun.y = sourceRun.y;
                targetRun.width = sourceRun.width;
                targetRun.height = sourceRun.height;
                targetRun.fontSize = sourceRun.fontSize;
                std::copy(
                    sourceRun.color.begin(),
                    sourceRun.color.end(),
                    std::begin(targetRun.color));
                targetRun.clipIndex = sourceRun.clipIndex;
                targetRun.fontAssetId = sourceRun.fontAssetId;
                targetRun.sortKey = sourceRun.sortKey;
                targetRun.fontPixelSize = sourceRun.fontPixelSize;
                targetRun.maskStackIndex = sourceRun.maskStackIndex;
                target.textRuns.push_back(std::move(targetRun));
            }
            target.containsDeferredText = !target.textRuns.empty();
        }
    }

    std::shared_ptr<UiDrawDataSnapshot> AdaptUIDrawSnapshot(
        const UIDrawSnapshot& source, const UIDrawSnapshotUvOptions& uvOptions)
    {
        auto target = std::make_shared<UiDrawDataSnapshot>();
        target->frameId = source.frameId;
        target->displayPos[0] = 0.0f;
        target->displayPos[1] = 0.0f;
        target->displaySize[0] = static_cast<float>(source.viewportWidth);
        target->displaySize[1] = static_cast<float>(source.viewportHeight);
        target->framebufferScale[0] = source.dpiScale > 0.0f ? source.dpiScale : 1.0f;
        target->framebufferScale[1] = target->framebufferScale[0];
        target->totalVertexCount = static_cast<uint32_t>(source.vertices.size());
        target->totalIndexCount = static_cast<uint32_t>(source.indices.size());
        target->drawListCount = source.vertices.empty() && source.indices.empty() ? 0u : 1u;
        target->copyDiagnostics.copiedVertexBytes =
            static_cast<uint64_t>(source.vertices.size() * sizeof(UiDrawVertex));
        target->copyDiagnostics.copiedIndexBytes =
            static_cast<uint64_t>(source.indices.size() * sizeof(uint32_t));
        target->copyDiagnostics.copiedCommandCount =
            static_cast<uint32_t>(source.batches.size());
        target->maskLayers = source.maskLayers;
        target->maskStacks = source.maskStacks;

        if (target->drawListCount != 0u)
        {
            // Untextured quads are bound to the UI font atlas like every other draw, and the
            // shader multiplies the sampled texel by the vertex colour. They therefore have to
            // sample the atlas' reserved opaque-white texel rather than its corner, which is
            // unwritten and transparent.
            const auto& whiteUv = uvOptions.whitePixelUv;
            UiDrawListSnapshot drawList;
            drawList.vertices.reserve(source.vertices.size());
            for (const auto& sourceVertex : source.vertices)
            {
                UiDrawVertex targetVertex;
                targetVertex.position[0] = sourceVertex.position[0];
                targetVertex.position[1] = sourceVertex.position[1];
                targetVertex.uv[0] = sourceVertex.uv[0];
                targetVertex.uv[1] = sourceVertex.uv[1];
                std::copy(
                    std::begin(sourceVertex.color),
                    std::end(sourceVertex.color),
                    std::begin(targetVertex.color));
                targetVertex.sdf = sourceVertex.sdf;
                drawList.vertices.push_back(targetVertex);
            }
            drawList.indices = source.indices;
            drawList.commands.reserve(source.batches.size());
            for (const auto& sourceBatch : source.batches)
            {
                // A zero texture id means the batch is untextured, which the renderer binds to the
                // font atlas; those vertices need the reserved white texel so the sampled texel
                // multiplies the vertex colour by one.
                if (sourceBatch.textureId == 0u)
                {
                    const auto end = std::min<size_t>(drawList.vertices.size(),
                        static_cast<size_t>(sourceBatch.firstVertex) + sourceBatch.vertexCount);
                    for (size_t index = sourceBatch.firstVertex; index < end; ++index)
                    {
                        drawList.vertices[index].uv[0] = whiteUv[0];
                        drawList.vertices[index].uv[1] = whiteUv[1];
                    }
                }
                UiDrawCommandSnapshot command;
                command.elementCount = sourceBatch.indexCount;
                command.indexOffset = sourceBatch.firstIndex;
                command.vertexOffset = sourceBatch.firstVertex;
                if (sourceBatch.clipIndex < source.clips.size())
                {
                    const auto& clip = source.clips[sourceBatch.clipIndex];
                    command.clipRect[0] = clip.left;
                    command.clipRect[1] = clip.top;
                    command.clipRect[2] = clip.right;
                    command.clipRect[3] = clip.bottom;
                }
                else
                {
                    command.clipRect[0] = 0.0f;
                    command.clipRect[1] = 0.0f;
                    command.clipRect[2] = target->displaySize[0];
                    command.clipRect[3] = target->displaySize[1];
                }
                command.textureId = sourceBatch.textureId == 0u
                    // An untextured quad samples the atlas its white UV came from, so it names that
                    // texture when the caller supplied one. Left empty when it did not, which keeps the
                    // renderer's font-atlas fallback for callers that already write ImGui-atlas UVs.
                    ? UiTextureId {uvOptions.untexturedTextureId, uvOptions.untexturedTextureGeneration}
                    : UiTextureId {
                        sourceBatch.textureId,
                        sourceBatch.textureGeneration == 0u ? 1u : sourceBatch.textureGeneration };
                command.maskStackIndex = sourceBatch.maskStackIndex;
                command.stencilWriteRef = sourceBatch.stencilWriteRef;
                command.stencilClear = sourceBatch.stencilClear;
                drawList.commands.push_back(command);
            }
            target->drawLists.push_back(std::move(drawList));
        }

        target->hasVisibleDraws = std::any_of(
            source.batches.begin(),
            source.batches.end(),
            [](const UIDrawBatch& batch) { return batch.indexCount != 0u; });
        CopyTextRuns(source, *target);
        target->contentSignature = ComputeUiDrawDataContentSignature(*target);
        return target;
    }

    std::shared_ptr<UiDrawDataSnapshot> AdaptUIDrawSnapshot(const UIDrawSnapshot& source)
    {
        // Kept for callers whose renderer binds the shared UIFontAtlas. Passing an explicit option
        // is what a caller must do when it renders through a different atlas.
        return AdaptUIDrawSnapshot(source, UIDrawSnapshotUvOptions {});
    }

    std::shared_ptr<const UiDrawDataSnapshot> AdaptUIDrawSnapshot(
        const std::shared_ptr<const UIDrawSnapshot>& source)
    {
        if (!source)
            return nullptr;
        return AdaptUIDrawSnapshot(*source);
    }
}
