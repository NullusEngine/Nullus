#include "UI/Rendering/UIRenderCommandAdapter.h"

#include <algorithm>
#include <type_traits>

#define XXH_INLINE_ALL
#include "zstd/lib/common/xxhash.h"

namespace NLS::UI
{
std::shared_ptr<UiDrawDataSnapshot> BuildUIRenderCommandMetadata(
    const UIRenderCommandList& commands,
    const NLS::Maths::Vector2 windowSize,
    const NLS::Maths::Vector2 framebufferSize,
    const uint64_t frameId,
    const UiTextureId fontTexture)
{
    auto snapshot = std::make_shared<UiDrawDataSnapshot>();
    snapshot->frameId = frameId;
    snapshot->displaySize[0] = windowSize.x;
    snapshot->displaySize[1] = windowSize.y;
    snapshot->framebufferScale[0] = windowSize.x > 0.0f ? framebufferSize.x / windowSize.x : 1.0f;
    snapshot->framebufferScale[1] = windowSize.y > 0.0f ? framebufferSize.y / windowSize.y : 1.0f;
    const float viewport[] = {windowSize.x, windowSize.y, snapshot->framebufferScale[0], snapshot->framebufferScale[1]};
    uint64_t signature = XXH64(viewport, sizeof(viewport), 0u);
    UiDrawListSnapshot drawList;
    drawList.commands.reserve(commands.GetCount());
    for (const auto& command : commands.GetCommands())
    {
        if (command.indices.empty())
            continue;
        auto& output = drawList.commands.emplace_back();
        output.elementCount = static_cast<uint32_t>(command.indices.size());
        output.clipTextureIndex = command.clipTextureIndex;
        output.maskStackIndex = command.maskStackIndex;
        output.stencilWriteRef = command.stencilWriteRef;
        output.stencilClear = command.stencilClear;
        const bool atlasPage = command.textureId != 0u && UiTextureId{command.textureId, command.textureGeneration}.IsFontAtlas();
        output.usesFontAtlas = command.textureId == 0u || atlasPage || (fontTexture.IsValid() && command.textureId == fontTexture.value);
        const uint64_t textureId = output.usesFontAtlas && !atlasPage ? MakeUiFontAtlasTextureId(0u) : command.textureId;
        output.textureId = {textureId, command.textureGeneration == 0u ? 1u : command.textureGeneration};
        output.clipRect[0] = command.clip.left;
        output.clipRect[1] = command.clip.top;
        output.clipRect[2] = command.clip.right;
        output.clipRect[3] = command.clip.bottom;
        output.effect = command.effect;
        // Hash only visible state, with no padding, frame id or transient owner key.
        // Geometry must participate even when metadata is unchanged (e.g. a moving caret).
        struct CommandState
        {
            uint64_t geometry[4];
            uint32_t state[7];
            float clip[4];
            float effect[7];
        };
        static_assert(sizeof(CommandState) == 4u * sizeof(uint64_t) + 7u * sizeof(uint32_t) + 11u * sizeof(float));
        static_assert(std::has_unique_object_representations_v<uint32_t>);
        static_assert(sizeof(UIDrawVertex) == 9u * sizeof(float));
        const auto& effect = output.effect;
        const CommandState key{
            {command.vertices.size(), command.indices.size(), command.sortKey, output.textureId.value},
            {output.textureId.generation, command.shaderInfoIndex, output.clipTextureIndex, output.maskStackIndex, output.stencilWriteRef, static_cast<uint32_t>(output.stencilClear), static_cast<uint32_t>(effect.type)},
            {output.clipRect[0], output.clipRect[1], output.clipRect[2], output.clipRect[3]},
            {effect.radius, effect.offsetX, effect.offsetY, effect.color[0], effect.color[1], effect.color[2], effect.color[3]}};
        signature = XXH64(&key, sizeof(key), signature);
        if (!command.vertices.empty())
            signature = XXH64(command.vertices.data(), command.vertices.size() * sizeof(UIDrawVertex), signature);
        signature = XXH64(command.indices.data(), command.indices.size() * sizeof(uint32_t), signature);
    }
    snapshot->hasVisibleDraws = !drawList.commands.empty();
    if (snapshot->hasVisibleDraws)
    {
        snapshot->drawListCount = 1u;
        snapshot->drawLists.push_back(std::move(drawList));
    }

    snapshot->contentSignature = signature == 0u ? 1u : signature;
    return snapshot;
}

std::shared_ptr<UiDrawDataSnapshot> AdaptUIRenderCommands(
    const UIRenderCommandList& commands,
    const std::vector<UIDrawTextRun>& textRuns,
    const uint64_t frameId,
    const uint32_t viewportWidth,
    const uint32_t viewportHeight,
    const float dpiScale,
    const UIRenderCommandAdaptOptions& options)
{
    auto target = std::make_shared<UiDrawDataSnapshot>();
    target->frameId = frameId;
    target->displaySize[0] = static_cast<float>(viewportWidth);
    target->displaySize[1] = static_cast<float>(viewportHeight);
    target->framebufferScale[0] = dpiScale > 0.0f ? dpiScale : 1.0f;
    target->framebufferScale[1] = target->framebufferScale[0];

    UiDrawListSnapshot drawList;
    for (const auto& command : commands.GetCommands())
    {
        if (command.vertices.empty() || command.indices.empty())
            continue;

        const auto vertexOffset = static_cast<uint32_t>(drawList.vertices.size());
        const auto indexOffset = static_cast<uint32_t>(drawList.indices.size());
        drawList.vertices.reserve(drawList.vertices.size() + command.vertices.size());
        for (const auto& source : command.vertices)
        {
            UiDrawVertex vertex;
            vertex.position[0] = source.position[0];
            vertex.position[1] = source.position[1];
            vertex.uv[0] = command.textureId == 0u ? options.whitePixelUv[0] : source.uv[0];
            vertex.uv[1] = command.textureId == 0u ? options.whitePixelUv[1] : source.uv[1];
            std::copy(std::begin(source.color), std::end(source.color), std::begin(vertex.color));
            vertex.sdf = source.sdf;
            drawList.vertices.push_back(vertex);
        }
        drawList.indices.insert(drawList.indices.end(), command.indices.begin(), command.indices.end());

        UiDrawCommandSnapshot output;
        output.elementCount = static_cast<uint32_t>(command.indices.size());
        output.indexOffset = indexOffset;
        output.vertexOffset = vertexOffset;
        output.clipRect[0] = command.clip.left;
        output.clipRect[1] = command.clip.top;
        output.clipRect[2] = command.clip.right;
        output.clipRect[3] = command.clip.bottom;
        output.textureId = command.textureId == 0u
            ? UiTextureId{ options.untexturedTextureId, options.untexturedTextureGeneration }
            : UiTextureId{ command.textureId, command.textureGeneration == 0u ? 1u : command.textureGeneration };
        drawList.commands.push_back(output);
    }

    target->totalVertexCount = static_cast<uint32_t>(drawList.vertices.size());
    target->totalIndexCount = static_cast<uint32_t>(drawList.indices.size());
    target->drawListCount = drawList.commands.empty() ? 0u : 1u;
    target->hasVisibleDraws = !drawList.commands.empty();
    target->copyDiagnostics.copiedVertexBytes =
        static_cast<uint64_t>(drawList.vertices.size() * sizeof(UiDrawVertex));
    target->copyDiagnostics.copiedIndexBytes =
        static_cast<uint64_t>(drawList.indices.size() * sizeof(uint32_t));
    target->copyDiagnostics.copiedCommandCount = static_cast<uint32_t>(drawList.commands.size());
    target->drawLists.push_back(std::move(drawList));

    target->textRuns.reserve(textRuns.size());
    for (const auto& source : textRuns)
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
        target->textRuns.push_back(std::move(run));
    }
    target->containsDeferredText = !target->textRuns.empty();
    target->contentSignature = ComputeUiDrawDataContentSignature(*target);
    return target;
}
}
