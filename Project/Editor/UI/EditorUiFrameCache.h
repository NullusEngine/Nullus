#pragma once

#include <Rendering/UI/RHIUiOverlayRenderer.h>
#include <UI/Rendering/UIRenderCommandAdapter.h>
#include <UI/Rendering/UIRenderTreeManager.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <memory>

namespace NLS::Editor
{
/** @brief Keeps a window's retained geometry separate from snapshots still owned by the renderer. */
class EditorUiFrameCache final
{
public:
    /** @brief Builds an owned presentation for a single window.
     * @param frame Source geometry after glyph expansion.
     * @param windowSize Logical window dimensions.
     * @param framebufferSize Physical framebuffer dimensions.
     * @param frameId Submission identifier for this presentation.
     * @param fontTexture Current atlas binding.
     * @param whitePixelUv Atlas coordinates for untextured draws.
     * @return Metadata with a command stream that remains valid across later builds.
     */
    std::shared_ptr<UI::UiDrawDataSnapshot> Build(UI::UIDrawSnapshot frame, Maths::Vector2 windowSize,
                                                  Maths::Vector2 framebufferSize, uint64_t frameId, UI::UiTextureId fontTexture,
                                                  std::array<float, 2> whitePixelUv)
    {
        CombineGlyphDraws(frame);
        m_tree.SetSnapshot(frame);
        if (m_tree.ProcessChanges())
            m_metadata.reset();

        if (!m_metadata || windowSize != m_windowSize || framebufferSize != m_framebufferSize || fontTexture.value != m_fontTexture.value || fontTexture.generation != m_fontTexture.generation)
        {
            m_metadata = UI::BuildUIRenderCommandMetadata(m_tree.GetCommands(), windowSize, framebufferSize, frameId, fontTexture);
            m_windowSize = windowSize;
            m_framebufferSize = framebufferSize;
            m_fontTexture = fontTexture;
            m_preparedDrawSignature.reset();
        }
        if (!m_preparedDrawSignature || m_whitePixelUv != whitePixelUv)
        {
            m_whitePixelUv = whitePixelUv;
            m_preparedDrawSignature = std::make_shared<std::atomic<uint64_t>>(0u);
        }

        auto snapshot = std::make_shared<UI::UiDrawDataSnapshot>(*m_metadata);
        snapshot->frameId = frameId;
        auto stream = AcquireStream();
        stream->params = {};
        stream->params.frameId = frameId;
        stream->params.viewportWidth = static_cast<uint32_t>(windowSize.x);
        stream->params.viewportHeight = static_cast<uint32_t>(windowSize.y);
        stream->params.dpiScale = snapshot->framebufferScale[0];
        stream->params.framebufferScaleY = snapshot->framebufferScale[1];
        if (fontTexture.IsValid())
        {
            stream->params.adaptOptions.whitePixelUv = whitePixelUv;
            stream->params.adaptOptions.untexturedTextureId = fontTexture.value;
            stream->params.adaptOptions.untexturedTextureGeneration = fontTexture.generation;
        }
        stream->contentSignature = snapshot->contentSignature;
        stream->preparedDrawSignature = m_preparedDrawSignature;
        snapshot->commandStream = std::move(stream);
        return snapshot;
    }

private:
    /// @brief Combines contiguous glyph quads only in the window's private submission.
    /// @param frame Expanded geometry in paint order.
    static void CombineGlyphDraws(UI::UIDrawSnapshot& frame)
    {
        size_t output = 0u;
        bool previousGlyph = false;
        for (size_t index = 0u; index < frame.batches.size(); ++index)
        {
            const auto& batch = frame.batches[index];
            const bool glyph = batch.textureId != 0u && UI::UiTextureId{batch.textureId, batch.textureGeneration}.IsFontAtlas() && batch.vertexCount == 4u && batch.indexCount == 6u && batch.effect.type == UI::UIRenderEffectType::None && !batch.stencilClear && batch.stencilWriteRef == 0u && size_t{batch.firstVertex} + 4u <= frame.vertices.size() && size_t{batch.firstIndex} + 6u <= frame.indices.size() && std::all_of(frame.indices.data() + batch.firstIndex, frame.indices.data() + batch.firstIndex + 6u, [](uint32_t i)
                                                                                                                                                                                                                                                                                                                                                                                                                                   { return i < 4u; });
            if (glyph && previousGlyph)
            {
                auto& tail = frame.batches[output - 1u];
                if (tail.textureId == batch.textureId && tail.textureGeneration == batch.textureGeneration && tail.clipIndex == batch.clipIndex && tail.sortKey == batch.sortKey && tail.maskStackIndex == batch.maskStackIndex && tail.firstVertex + tail.vertexCount == batch.firstVertex && tail.firstIndex + tail.indexCount == batch.firstIndex && tail.vertexCount + 4u <= UI::UIRenderDevice::MaxVerticesPerPage && tail.indexCount + 6u <= UI::UIRenderDevice::MaxIndicesPerPage)
                {
                    for (uint32_t i = 0; i < batch.indexCount; ++i)
                        frame.indices[batch.firstIndex + i] += tail.vertexCount;
                    tail.vertexCount += batch.vertexCount;
                    tail.indexCount += batch.indexCount;
                    continue;
                }
            }
            if (output != index)
                frame.batches[output] = batch;
            previousGlyph = glyph;
            ++output;
        }
        frame.batches.resize(output);
        frame.diagnostics.batchCount = static_cast<uint32_t>(output);
    }
    struct Slot
    {
        std::shared_ptr<Render::RHIUiCommandStreamSnapshot> stream;
        uint32_t version = 0u;
    };

    std::shared_ptr<Render::RHIUiCommandStreamSnapshot> AcquireStream()
    {
        // A pending submission and its metadata may outlive the next editor tick.
        Slot transient;
        Slot* available = &transient;
        for (auto& slot : m_slots)
        {
            if (!slot.stream || slot.stream.use_count() == 1)
            {
                available = &slot;
                break;
            }
        }

        const bool refresh = !available->stream || available->version != m_tree.GetVersion();
        if (!available->stream)
            available->stream = std::make_shared<Render::RHIUiCommandStreamSnapshot>();
        auto& stream = *available->stream;
        if (refresh)
        {
            stream.commands = m_tree.GetCommands();
            stream.device = m_tree.GetDevice();
            stream.shaderInfos = m_tree.GetShaderInfos();
            stream.clipTexture = m_tree.GetClipTexture();
            stream.textRuns = m_tree.GetTextRuns();
            stream.maskLayers = m_tree.GetMaskLayers();
            stream.maskStacks = m_tree.GetMaskStacks();
            available->version = m_tree.GetVersion();
        }
        else
        {
            // Reconciliation can replace owner keys without changing the visual version.
            auto& commands = stream.commands.MutableCommands();
            const auto& source = m_tree.GetCommands().GetCommands();
            for (size_t i = 0; i < commands.size(); ++i)
            {
                commands[i].renderKey = source[i].renderKey;
                commands[i].contentSignature = source[i].contentSignature;
            }
            for (size_t i = 0; i < stream.textRuns.size(); ++i)
                stream.textRuns[i].renderKey = m_tree.GetTextRuns()[i].renderKey;
        }
        return available->stream;
    }

    UI::UIRenderTreeManager m_tree;
    std::array<Slot, 2> m_slots;
    std::shared_ptr<const UI::UiDrawDataSnapshot> m_metadata;
    Maths::Vector2 m_windowSize{};
    Maths::Vector2 m_framebufferSize{};
    UI::UiTextureId m_fontTexture{};
    std::array<float, 2> m_whitePixelUv{};
    std::shared_ptr<std::atomic<uint64_t>> m_preparedDrawSignature;
};
} // namespace NLS::Editor
